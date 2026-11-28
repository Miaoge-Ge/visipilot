/**
 * @file  ocr_test.cpp
 * @brief Step 10 行级 OCR 测试：初始化/语言/目录校验、BGR/BGRA 识别、空图/未初始化、
 *        重初始化失败保留旧会话、行排序与几何合法性。
 *
 * 测试图全部用 OpenCV 现画（白底黑字、`FONT_HERSHEY_DUPLEX`），不引入外部 PNG：
 * - 英文字样固定为 "VISIPILOT 12345"；断言只要求"含 VISIPILOT（ASCII 大小写不敏感）"
 *   与"至少 4 位连续数字"，不比较整行——Tesseract 对合成字体的数字偶有误读，
 *   精确等值会变成脆弱测试（docs/07 Step 10 允许单独标注 OCR 误差）；
 * - 中文无法用 `cv::putText` 渲染，因此中文只验证 `chi_sim+eng` 初始化成功，
 *   不测中文识别准确率（不引入外部图片/系统字体）。
 *
 * tessdata 路径优先取 CMake 注入的 `VISIPILOT_DEFAULT_TESSDATA_DIR`，其次环境变量
 * `VISIPILOT_TESSDATA`；两者都没有时用 `SKIP` 明确跳过（而不是把测试悄悄变成空跑）。
 * 没有 Tesseract 的构建（`VISIPILOT_HAS_TESSERACT` 未定义）整组测试 SKIP。
 */

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <process.h>

#include <catch2/catch_test_macros.hpp>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include "core/image.h"
#include "core/ocr.h"
#include "core/text_search.h"

#if defined(VISIPILOT_HAS_TESSERACT)

namespace
{

namespace fs = std::filesystem;

using visipilot::ErrorCode;
using visipilot::Image;
using visipilot::OcrEngine;
using visipilot::TextLine;

/// 从当前目录向上找含 CMakeCache.txt 的构建根（ctest 的工作目录是 <build>/tests）。
fs::path find_build_root()
{
  std::error_code error;
  fs::path directory = fs::current_path(error);
  if (error)
  {
    return {};
  }
  while (!directory.empty())
  {
    if (fs::exists(directory / "CMakeCache.txt", error))
    {
      return directory;
    }
    const fs::path parent = directory.parent_path();
    if (parent == directory)
    {
      break;
    }
    directory = parent;
  }
  return fs::current_path(error);
}

/// 所有用例共用的临时根目录：<build>/test-tmp。
const fs::path& temp_root()
{
  static const fs::path root = []
  {
    const fs::path path = find_build_root() / "test-tmp";
    std::error_code error;
    fs::create_directories(path, error);
    return path;
  }();
  return root;
}

/// 每个用例一个唯一子目录，析构时静默清理。
class TempDir
{
public:
  explicit TempDir(std::string_view name)
  {
    static std::atomic<int> counter{0};
    const int index = counter.fetch_add(1);
    path_ = temp_root() /
            (std::string(name) + "-" + std::to_string(::_getpid()) + "-" + std::to_string(index));
    std::error_code error;
    fs::remove_all(path_, error);
    fs::create_directories(path_, error);
  }

  ~TempDir()
  {
    std::error_code error;
    fs::remove_all(path_, error);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  [[nodiscard]] const fs::path& path() const noexcept
  {
    return path_;
  }

private:
  fs::path path_;
};

/// 构建期默认 tessdata；退回环境变量 VISIPILOT_TESSDATA；都没有返回空路径。
fs::path tessdata_dir()
{
#if defined(VISIPILOT_DEFAULT_TESSDATA_DIR)
  return fs::path{VISIPILOT_DEFAULT_TESSDATA_DIR};
#else
  const char* from_env = std::getenv("VISIPILOT_TESSDATA");
  if (from_env != nullptr)
  {
    return fs::path{from_env};
  }
  return {};
#endif
}

/// 白底黑字 "VISIPILOT 12345"（FONT_HERSHEY_DUPLEX、scale 2.5、thickness 4）。
cv::Mat make_text_mat()
{
  cv::Mat mat(160, 900, CV_8UC3, cv::Scalar(255, 255, 255));
  cv::putText(mat, "VISIPILOT 12345", cv::Point(30, 110), cv::FONT_HERSHEY_DUPLEX, 2.5,
              cv::Scalar(0, 0, 0), 4, cv::LINE_AA);
  return mat;
}

/// 三行白底黑字，用于验证行顺序与包围盒；行距足够大，Tesseract 不会合并。
cv::Mat make_three_line_mat()
{
  cv::Mat mat(380, 1000, CV_8UC3, cv::Scalar(255, 255, 255));
  cv::putText(mat, "ALPHA 111", cv::Point(40, 90), cv::FONT_HERSHEY_DUPLEX, 2.0,
              cv::Scalar(0, 0, 0), 3, cv::LINE_AA);
  cv::putText(mat, "BRAVO 222", cv::Point(40, 210), cv::FONT_HERSHEY_DUPLEX, 2.0,
              cv::Scalar(0, 0, 0), 3, cv::LINE_AA);
  cv::putText(mat, "CHARLIE 333", cv::Point(40, 330), cv::FONT_HERSHEY_DUPLEX, 2.0,
              cv::Scalar(0, 0, 0), 3, cv::LINE_AA);
  return mat;
}

/// 文本里是否有至少 `length` 位连续 ASCII 数字（不要求整行等值）。
bool has_digit_run(std::string_view text, std::size_t length)
{
  std::size_t run = 0;
  for (const char value : text)
  {
    if (value >= '0' && value <= '9')
    {
      ++run;
      if (run >= length)
      {
        return true;
      }
    }
    else
    {
      run = 0;
    }
  }
  return false;
}

/// 初始化失败时把 detail 一并打印出来，避免只看到错误码。
void require_init_error(const visipilot::Result<void>& result, ErrorCode expected)
{
  INFO("initialize error detail: " << (result.has_value() ? std::string{} : result.error().detail));
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code == expected);
}

} // namespace

TEST_CASE("ocr: reads a synthetic English line", "[core][ocr]")
{
  const fs::path data_dir = tessdata_dir();
  REQUIRE_FALSE(data_dir.empty());
  REQUIRE(fs::is_directory(data_dir));

  OcrEngine engine;
  CHECK_FALSE(engine.initialized());
  CHECK(engine.languages().empty());

  const auto initialized = engine.initialize(data_dir, "eng");
  INFO("initialize detail: " << (initialized.has_value() ? std::string{}
                                                         : initialized.error().detail));
  REQUIRE(initialized.has_value());
  CHECK(engine.initialized());
  CHECK(engine.languages() == "eng");

  const Image image = Image::from_bgr(make_text_mat());
  REQUIRE_FALSE(image.empty());

  const auto result = engine.lines(image);
  REQUIRE(result.has_value());
  REQUIRE_FALSE(result.value().empty());

  std::string joined;
  for (const TextLine& line : result.value())
  {
    joined += "[" + line.text + "] ";
    CHECK_FALSE(line.text.empty());
    CHECK(line.rect.w > 0);
    CHECK(line.rect.h > 0);
    CHECK(line.confidence >= 0.0);
    CHECK(line.confidence <= 100.0);
  }
  // 用 SUCCEED 把真实识别文本带进 `-s` 输出，方便人工核对（不影响通过/失败）。
  SUCCEED("recognized: " + joined);

  const auto visipilot_hit = find_text(result.value(), "VISIPILOT");
  REQUIRE(visipilot_hit.has_value());
  REQUIRE(visipilot_hit.value().has_value());

  const bool digits = std::any_of(result.value().begin(), result.value().end(),
                                  [](const TextLine& line) { return has_digit_run(line.text, 4); });
  CHECK(digits);
}

TEST_CASE("ocr: initialize defaults the language to eng", "[core][ocr]")
{
  OcrEngine engine;
  const auto initialized = engine.initialize({}, "");
  REQUIRE(initialized.has_value());
  CHECK(engine.initialized());
  CHECK(engine.languages() == "eng");
}

TEST_CASE("ocr: chi_sim+eng initializes and reads an English line", "[core][ocr]")
{
  OcrEngine engine;
  const auto initialized = engine.initialize({}, "chi_sim+eng");
  INFO("initialize detail: " << (initialized.has_value() ? std::string{}
                                                         : initialized.error().detail));
  REQUIRE(initialized.has_value());
  CHECK(engine.languages() == "chi_sim+eng");

  const auto result = engine.lines(Image::from_bgr(make_text_mat()));
  REQUIRE(result.has_value());
  REQUIRE_FALSE(result.value().empty());
  const auto hit = find_text(result.value(), "visipilot");
  REQUIRE(hit.has_value());
  REQUIRE(hit.value().has_value());
}

TEST_CASE("ocr: initialize validates directory, model and language list", "[core][ocr]")
{
  TempDir directory("ocr-init-errors");

  SECTION("missing directory")
  {
    OcrEngine engine;
    const auto result = engine.initialize(directory.path() / "does-not-exist", "eng");
    require_init_error(result, ErrorCode::OcrUnavailable);
    CHECK(result.error().detail.find("not found") != std::string::npos);
    CHECK(result.error().detail.find("eng") != std::string::npos);
    CHECK_FALSE(engine.initialized());
    CHECK(engine.languages().empty());
  }

  SECTION("path is a file, not a directory")
  {
    const fs::path file = directory.path() / "tessdata-file";
    std::ofstream(file, std::ios::binary) << "not a directory";
    OcrEngine engine;
    const auto result = engine.initialize(file, "eng");
    require_init_error(result, ErrorCode::OcrUnavailable);
    CHECK(result.error().detail.find("not a directory") != std::string::npos);
  }

  SECTION("missing traineddata model")
  {
    OcrEngine engine;
    const fs::path empty_dir = directory.path() / "empty-tessdata";
    REQUIRE(fs::create_directories(empty_dir));
    const auto result = engine.initialize(empty_dir, "xyz_missing");
    require_init_error(result, ErrorCode::OcrUnavailable);
    CHECK(result.error().detail.find("xyz_missing.traineddata") != std::string::npos);
    CHECK(result.error().detail.find(empty_dir.string()) != std::string::npos);

    // 一次缺多个模型：detail 用逗号连接，且两个文件名都在。
    const auto many = engine.initialize(empty_dir, "aa_missing+bb_missing");
    require_init_error(many, ErrorCode::OcrUnavailable);
    CHECK(many.error().detail.find("aa_missing.traineddata") != std::string::npos);
    CHECK(many.error().detail.find("bb_missing.traineddata") != std::string::npos);
    CHECK(many.error().detail.find(", ") != std::string::npos);
  }

  SECTION("empty language segment")
  {
    OcrEngine engine;
    const auto result = engine.initialize({}, "eng+");
    require_init_error(result, ErrorCode::InvalidArgument);
    CHECK(result.error().detail.find("eng+") != std::string::npos);
  }
}

TEST_CASE("ocr: unknown language is OcrUnavailable", "[core][ocr]")
{
  OcrEngine engine;
  const auto result = engine.initialize({}, "zz_missing");
  require_init_error(result, ErrorCode::OcrUnavailable);
  CHECK(result.error().detail.find("zz_missing.traineddata") != std::string::npos);
  CHECK_FALSE(engine.initialized());
}

TEST_CASE("ocr: successful re-initialize replaces the previous session", "[core][ocr]")
{
  OcrEngine engine;
  REQUIRE(engine.initialize({}, "eng").has_value());
  const Image image = Image::from_bgr(make_text_mat());
  REQUIRE(engine.lines(image).has_value());

  // 同一个引擎再初始化一次：旧会话被 End()，新会话接管后可继续识别。
  const auto again = engine.initialize({}, "eng");
  INFO("re-initialize detail: " << (again.has_value() ? std::string{} : again.error().detail));
  REQUIRE(again.has_value());
  CHECK(engine.initialized());
  CHECK(engine.languages() == "eng");
  const auto after = engine.lines(image);
  REQUIRE(after.has_value());
  REQUIRE_FALSE(after.value().empty());
}

TEST_CASE("ocr: failed re-initialize keeps the previous session", "[core][ocr]")
{
  TempDir directory("ocr-reinit");
  // 目录与文件名都合法，但内容不是 traineddata：通过前置校验、在 Init 阶段失败。
  std::ofstream(directory.path() / "eng.traineddata", std::ios::binary)
      << "this is not a tesseract model";

  OcrEngine engine;
  REQUIRE(engine.initialize({}, "eng").has_value());
  const Image image = Image::from_bgr(make_text_mat());
  REQUIRE(engine.lines(image).has_value());

  const auto failed = engine.initialize(directory.path(), "eng");
  require_init_error(failed, ErrorCode::OcrUnavailable);
  CHECK(failed.error().detail.find("Init failed") != std::string::npos);

  // 旧会话保持可用：initialized/languages 不变，且还能识别。
  CHECK(engine.initialized());
  CHECK(engine.languages() == "eng");
  const auto after = engine.lines(image);
  REQUIRE(after.has_value());
  REQUIRE_FALSE(after.value().empty());
}

TEST_CASE("ocr: lines rejects an uninitialized engine and empty images", "[core][ocr]")
{
  OcrEngine engine;
  const auto uninitialized = engine.lines(Image::from_bgr(make_text_mat()));
  REQUIRE_FALSE(uninitialized.has_value());
  CHECK(uninitialized.error().code == ErrorCode::NotInitialized);

  REQUIRE(engine.initialize({}, "eng").has_value());
  const auto empty = engine.lines(Image{});
  REQUIRE_FALSE(empty.has_value());
  CHECK(empty.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("ocr: lines accepts BGRA input and ignores alpha", "[core][ocr]")
{
  cv::Mat bgra;
  cv::cvtColor(make_text_mat(), bgra, cv::COLOR_BGR2BGRA);
  std::vector<cv::Mat> channels;
  cv::split(bgra, channels);
  channels[3].setTo(0); // alpha 全 0；若实现没丢掉 alpha，OCR 会失败
  cv::merge(channels, bgra);

  OcrEngine engine;
  REQUIRE(engine.initialize({}, "eng").has_value());
  const auto result = engine.lines(Image::from_bgra(bgra));
  REQUIRE(result.has_value());
  REQUIRE_FALSE(result.value().empty());
  const auto hit = find_text(result.value(), "VISIPILOT");
  REQUIRE(hit.has_value());
  REQUIRE(hit.value().has_value());
}

TEST_CASE("ocr: a blank image has no text lines", "[core][ocr]")
{
  const cv::Mat blank(120, 480, CV_8UC3, cv::Scalar(255, 255, 255));

  OcrEngine engine;
  REQUIRE(engine.initialize({}, "eng").has_value());
  const auto result = engine.lines(Image::from_bgr(blank));
  REQUIRE(result.has_value());
  CHECK(result.value().empty());
}

TEST_CASE("ocr: lines are sorted by y and carry valid geometry", "[core][ocr]")
{
  const cv::Mat mat = make_three_line_mat();

  OcrEngine engine;
  REQUIRE(engine.initialize({}, "eng").has_value());
  const auto result = engine.lines(Image::from_bgr(mat));
  REQUIRE(result.has_value());
  REQUIRE(result.value().size() >= 2);

  const std::vector<TextLine>& lines = result.value();
  for (std::size_t index = 0; index < lines.size(); ++index)
  {
    CHECK(lines[index].rect.w > 0);
    CHECK(lines[index].rect.h > 0);
    CHECK(lines[index].rect.x >= 0);
    CHECK(lines[index].rect.y >= 0);
    CHECK(lines[index].rect.right() <= mat.cols);
    CHECK(lines[index].rect.bottom() <= mat.rows);
    if (index > 0)
    {
      CHECK(lines[index - 1].rect.y <= lines[index].rect.y);
    }
  }
}

#else

TEST_CASE("ocr: skipped because the build has no Tesseract", "[core][ocr]")
{
  SKIP("VISIPILOT_HAS_TESSERACT is not defined; configure with Tesseract to run OCR tests");
}

#endif
