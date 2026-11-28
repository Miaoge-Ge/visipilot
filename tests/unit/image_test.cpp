/**
 * @file  image_test.cpp
 * @brief Step 4 Image 测试：解码、BGR/BGRA 保留、16 位归一、裁剪边界、PNG round-trip。
 *
 * 临时文件统一放在构建根的 test-tmp 下（build/step4/test-tmp），每个用例一个子目录，
 * 析构时用 std::error_code 清理，不碰系统 TEMP 之外的受限目录。
 */

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <process.h>

#include <catch2/catch_test_macros.hpp>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include "core/file_io.h"
#include "core/image.h"
#include "core/png_dpi.h"
#include "core/screen_image.h"

namespace
{

namespace fs = std::filesystem;

using visipilot::Image;
using visipilot::Rect;
using visipilot::ScreenImage;
using visipilot::Size;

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

/// 所有测试共用的临时根目录：<build>/test-tmp。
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

/// 生成一张像素互不相同的 BGR 测试图。
cv::Mat make_bgr(int width = 8, int height = 6)
{
  cv::Mat mat(height, width, CV_8UC3);
  for (int y = 0; y < height; ++y)
  {
    for (int x = 0; x < width; ++x)
    {
      mat.at<cv::Vec3b>(y, x) =
          cv::Vec3b{static_cast<uchar>(8 + x * 5 + y * 3), static_cast<uchar>(16 + x * 3 + y * 7),
                    static_cast<uchar>(32 + x * 2 + y * 11)};
    }
  }
  return mat;
}

/// 生成一张带非平凡 alpha 的 BGRA 测试图。
cv::Mat make_bgra(int width = 6, int height = 5)
{
  cv::Mat mat(height, width, CV_8UC4);
  for (int y = 0; y < height; ++y)
  {
    for (int x = 0; x < width; ++x)
    {
      mat.at<cv::Vec4b>(y, x) = cv::Vec4b{
          static_cast<uchar>(8 + x * 5 + y * 3), static_cast<uchar>(16 + x * 3 + y * 7),
          static_cast<uchar>(32 + x * 2 + y * 11), static_cast<uchar>(100 + x * 7 + y * 13)};
    }
  }
  return mat;
}

/// 断言两张非空 Mat 的类型、尺寸与逐像素值完全一致。
void require_same_mat(const cv::Mat& actual, const cv::Mat& expected)
{
  REQUIRE(actual.type() == expected.type());
  REQUIRE(actual.cols == expected.cols);
  REQUIRE(actual.rows == expected.rows);
  REQUIRE(cv::norm(actual, expected, cv::NORM_INF) == 0.0);
}

void write_text_file(const fs::path& file, std::string_view content)
{
  std::ofstream output(file, std::ios::binary | std::ios::trunc);
  output.write(content.data(), static_cast<std::streamsize>(content.size()));
}

} // namespace

TEST_CASE("image: from_file decodes a BGR PNG and keeps pixels", "[core][image]")
{
  TempDir directory("image-bgr");
  const cv::Mat pixels = make_bgr();
  const Image source = Image::from_bgr(pixels);
  REQUIRE_FALSE(source.empty());
  REQUIRE(source.mat().type() == CV_8UC3);

  const fs::path file = directory.path() / "bgr.png";
  REQUIRE(source.to_png(file).has_value());

  const auto decoded = Image::from_file(file);
  REQUIRE(decoded.has_value());
  REQUIRE_FALSE(decoded.value().empty());
  REQUIRE(decoded.value().mat().type() == CV_8UC3);
  REQUIRE(decoded.value().size() == Size{8, 6});
  REQUIRE(decoded.value().dpi() == visipilot::kDefaultDpi);
  REQUIRE(decoded.value().source_path() == file);
  require_same_mat(decoded.value().mat(), pixels);
}

TEST_CASE("image: from_file keeps BGRA alpha and four channels", "[core][image]")
{
  TempDir directory("image-bgra");
  const cv::Mat pixels = make_bgra();
  const Image source = Image::from_bgra(pixels);
  REQUIRE(source.mat().type() == CV_8UC4);

  const fs::path file = directory.path() / "bgra.png";
  REQUIRE(source.to_png(file).has_value());

  const auto decoded = Image::from_file(file);
  REQUIRE(decoded.has_value());
  REQUIRE(decoded.value().mat().type() == CV_8UC4);
  require_same_mat(decoded.value().mat(), pixels);
  // alpha 通道确实被 PNG 保留（而不是被丢弃后补成 255）。
  REQUIRE(decoded.value().mat().at<cv::Vec4b>(0, 0)[3] == pixels.at<cv::Vec4b>(0, 0)[3]);
}

TEST_CASE("image: from_file expands grayscale to BGR", "[core][image]")
{
  TempDir directory("image-gray");
  cv::Mat gray(3, 4, CV_8UC1);
  for (int y = 0; y < gray.rows; ++y)
  {
    for (int x = 0; x < gray.cols; ++x)
    {
      gray.at<uchar>(y, x) = static_cast<uchar>(10 + x + y * 20);
    }
  }

  const fs::path file = directory.path() / "gray.png";
  REQUIRE(cv::imwrite(file.string(), gray));

  const auto decoded = Image::from_file(file);
  REQUIRE(decoded.has_value());
  REQUIRE(decoded.value().mat().type() == CV_8UC3);
  REQUIRE(decoded.value().size() == Size{4, 3});
  // 灰度图没有 pHYs，按默认 96 处理。
  REQUIRE(decoded.value().dpi() == visipilot::kDefaultDpi);
  for (int y = 0; y < gray.rows; ++y)
  {
    for (int x = 0; x < gray.cols; ++x)
    {
      const cv::Vec3b bgr = decoded.value().mat().at<cv::Vec3b>(y, x);
      const uchar value = gray.at<uchar>(y, x);
      REQUIRE(bgr[0] == value);
      REQUIRE(bgr[1] == value);
      REQUIRE(bgr[2] == value);
    }
  }
}

TEST_CASE("image: from_file maps 16-bit samples to 8-bit", "[core][image]")
{
  TempDir directory("image-16bit");

  // 单通道 16 位：0 -> 0，257 -> 1，514 -> 2，65535 -> 255（按 x/257 线性映射）。
  cv::Mat gray(1, 4, CV_16UC1);
  gray.at<std::uint16_t>(0, 0) = 0;
  gray.at<std::uint16_t>(0, 1) = 257;
  gray.at<std::uint16_t>(0, 2) = 514;
  gray.at<std::uint16_t>(0, 3) = 65535;
  const fs::path gray_file = directory.path() / "gray16.png";
  REQUIRE(cv::imwrite(gray_file.string(), gray));

  const auto decoded_gray = Image::from_file(gray_file);
  REQUIRE(decoded_gray.has_value());
  REQUIRE(decoded_gray.value().mat().type() == CV_8UC3);
  REQUIRE(decoded_gray.value().mat().at<cv::Vec3b>(0, 0) == cv::Vec3b{0, 0, 0});
  REQUIRE(decoded_gray.value().mat().at<cv::Vec3b>(0, 1) == cv::Vec3b{1, 1, 1});
  REQUIRE(decoded_gray.value().mat().at<cv::Vec3b>(0, 2) == cv::Vec3b{2, 2, 2});
  REQUIRE(decoded_gray.value().mat().at<cv::Vec3b>(0, 3) == cv::Vec3b{255, 255, 255});

  // 三通道 16 位：每个通道独立按 x/257 映射。
  cv::Mat color(1, 1, CV_16UC3);
  color.at<cv::Vec3w>(0, 0) = cv::Vec3w{257, 32768, 65535};
  const fs::path color_file = directory.path() / "color16.png";
  REQUIRE(cv::imwrite(color_file.string(), color));

  const auto decoded_color = Image::from_file(color_file);
  REQUIRE(decoded_color.has_value());
  REQUIRE(decoded_color.value().mat().type() == CV_8UC3);
  const cv::Vec3b mapped = decoded_color.value().mat().at<cv::Vec3b>(0, 0);
  REQUIRE(mapped[0] == 1);
  REQUIRE(mapped[1] == static_cast<uchar>(cv::saturate_cast<uchar>(32768 / 257.0)));
  REQUIRE(mapped[2] == 255);
}

TEST_CASE("image: from_file rejects missing and corrupt files", "[core][image]")
{
  TempDir directory("image-failures");

  SECTION("missing file")
  {
    const auto decoded = Image::from_file(directory.path() / "does-not-exist.png");
    REQUIRE_FALSE(decoded.has_value());
    REQUIRE(decoded.error().code == visipilot::ErrorCode::ImageDecodeFailed);
  }

  SECTION("corrupt bytes")
  {
    const fs::path file = directory.path() / "corrupt.png";
    write_text_file(file, "this is definitely not a PNG");
    const auto decoded = Image::from_file(file);
    REQUIRE_FALSE(decoded.has_value());
    REQUIRE(decoded.error().code == visipilot::ErrorCode::ImageDecodeFailed);
  }

  SECTION("empty file")
  {
    const fs::path file = directory.path() / "empty.png";
    write_text_file(file, "");
    const auto decoded = Image::from_file(file);
    REQUIRE_FALSE(decoded.has_value());
    REQUIRE(decoded.error().code == visipilot::ErrorCode::ImageDecodeFailed);
  }

  SECTION("directory instead of file")
  {
    const auto decoded = Image::from_file(directory.path());
    REQUIRE_FALSE(decoded.has_value());
    REQUIRE(decoded.error().code == visipilot::ErrorCode::ImageDecodeFailed);
  }
}

TEST_CASE("image: from_file rejects layouts outside BGR/BGRA", "[core][image]")
{
  TempDir directory("image-layout");

  // 手写 PAM（P7）灰度+alpha：DEPTH 2，OpenCV 用 IMREAD_UNCHANGED 解出 CV_8UC2。
  // Image 的契约只有 8UC3/8UC4，这种布局必须明确失败。
  const fs::path file = directory.path() / "gray-alpha.pam";
  std::string pam =
      "P7\nWIDTH 2\nHEIGHT 2\nDEPTH 2\nMAXVAL 255\nTUPLTYPE GRAYSCALE_ALPHA\nENDHDR\n";
  for (int index = 0; index < 8; ++index)
  {
    pam.push_back(static_cast<char>(index * 10));
  }
  write_text_file(file, pam);

  const auto decoded = Image::from_file(file);
  REQUIRE_FALSE(decoded.has_value());
  REQUIRE(decoded.error().code == visipilot::ErrorCode::ImageDecodeFailed);
}

TEST_CASE("image: from_bgr and from_bgra validate the layout and deep-copy", "[core][image]")
{
  cv::Mat bgr = make_bgr();
  const Image from_bgr = Image::from_bgr(bgr);
  REQUIRE_FALSE(from_bgr.empty());
  REQUIRE(from_bgr.mat().type() == CV_8UC3);

  // 深拷贝：改源像素不影响 Image。
  const cv::Mat expected = bgr.clone();
  bgr.at<cv::Vec3b>(0, 0) = cv::Vec3b{1, 2, 3};
  require_same_mat(from_bgr.mat(), expected);

  // 类型不符 / 空输入：返回空 Image，不抛异常。
  REQUIRE(Image::from_bgr(cv::Mat(2, 2, CV_8UC4)).empty());
  REQUIRE(Image::from_bgr(cv::Mat()).empty());

  cv::Mat bgra = make_bgra();
  const Image from_bgra = Image::from_bgra(bgra);
  REQUIRE(from_bgra.mat().type() == CV_8UC4);
  REQUIRE(Image::from_bgra(cv::Mat(2, 2, CV_8UC3)).empty());
  REQUIRE(Image::from_bgra(cv::Mat()).empty());

  // DPI：正数保留，非正数回退默认 96。
  REQUIRE(Image::from_bgr(cv::Mat(1, 1, CV_8UC3), 144).dpi() == 144);
  REQUIRE(Image::from_bgr(cv::Mat(1, 1, CV_8UC3), 0).dpi() == visipilot::kDefaultDpi);
  REQUIRE(Image::from_bgra(cv::Mat(1, 1, CV_8UC4), -7).dpi() == visipilot::kDefaultDpi);
}

TEST_CASE("image: copy assignment replaces pixels and metadata", "[core][image]")
{
  const Image source = Image::from_bgr(make_bgr(3, 2), 144);
  Image target;
  target = source;

  REQUIRE_FALSE(target.empty());
  REQUIRE(target.size() == Size{3, 2});
  REQUIRE(target.dpi() == 144);
  require_same_mat(target.mat(), source.mat());
}

TEST_CASE("image: crop clips to the valid intersection", "[core][image]")
{
  const cv::Mat pixels = make_bgr(10, 8);
  const Image source = Image::from_bgr(pixels, 144);
  REQUIRE(source.size() == Size{10, 8});

  SECTION("fully inside")
  {
    const Image cropped = source.crop(Rect{2, 1, 4, 3});
    REQUIRE(cropped.size() == Size{4, 3});
    REQUIRE(cropped.dpi() == 144);
    REQUIRE(cropped.mat().at<cv::Vec3b>(0, 0) == pixels.at<cv::Vec3b>(1, 2));
  }

  SECTION("partially outside is clipped")
  {
    const Image cropped = source.crop(Rect{8, 6, 10, 10});
    REQUIRE(cropped.size() == Size{2, 2});
    REQUIRE(cropped.mat().at<cv::Vec3b>(0, 0) == pixels.at<cv::Vec3b>(6, 8));
  }

  SECTION("negative origin is clipped")
  {
    const Image cropped = source.crop(Rect{-3, -2, 5, 4});
    REQUIRE(cropped.size() == Size{2, 2});
    REQUIRE(cropped.mat().at<cv::Vec3b>(0, 0) == pixels.at<cv::Vec3b>(0, 0));
  }

  SECTION("fully outside yields an empty image")
  {
    REQUIRE(source.crop(Rect{20, 20, 5, 5}).empty());
    REQUIRE(source.crop(Rect{-20, -20, 5, 5}).empty());
  }

  SECTION("empty or negative-size rect yields an empty image")
  {
    REQUIRE(source.crop(Rect{2, 2, 0, 3}).empty());
    REQUIRE(source.crop(Rect{2, 2, 3, 0}).empty());
    REQUIRE(source.crop(Rect{2, 2, -1, 3}).empty());
  }

  SECTION("empty source stays empty and keeps its DPI")
  {
    const Image empty;
    const Image cropped = empty.crop(Rect{0, 0, 5, 5});
    REQUIRE(cropped.empty());
    REQUIRE(cropped.dpi() == visipilot::kDefaultDpi);
    REQUIRE(cropped.size() == Size{0, 0});
  }

  // 裁剪不改变源图。
  REQUIRE(source.size() == Size{10, 8});
}

TEST_CASE("image: to_png round-trips pixels and DPI", "[core][image]")
{
  TempDir directory("image-to-png");
  const cv::Mat pixels = make_bgr();
  const Image source = Image::from_bgr(pixels, 144);

  const fs::path file = directory.path() / "dpi144.png";
  REQUIRE(source.to_png(file).has_value());
  const std::optional<int> written_dpi = visipilot::png::read_dpi(file);
  REQUIRE(written_dpi.has_value());
  REQUIRE(written_dpi.value() == 144);

  const auto decoded = Image::from_file(file);
  REQUIRE(decoded.has_value());
  REQUIRE(decoded.value().dpi() == 144);
  require_same_mat(decoded.value().mat(), pixels);
}

TEST_CASE("image: to_png reports invalid output targets", "[core][image]")
{
  TempDir directory("image-to-png-errors");

  const Image empty;
  REQUIRE_FALSE(empty.to_png(directory.path() / "empty.png").has_value());
  REQUIRE(empty.to_png(directory.path() / "empty.png").error().code ==
          visipilot::ErrorCode::InvalidArgument);

  const Image source = Image::from_bgr(make_bgr());
  REQUIRE_FALSE(source.to_png(directory.path() / "missing" / "out.png").has_value());
  REQUIRE(source.to_png(directory.path() / "missing" / "out.png").error().code ==
          visipilot::ErrorCode::PermissionDenied);

  REQUIRE_FALSE(source.to_png(directory.path()).has_value());
  REQUIRE(source.to_png(directory.path()).error().code == visipilot::ErrorCode::PermissionDenied);
}

TEST_CASE("image: round-trips a PNG under a Chinese directory and file name", "[core][image]")
{
  TempDir directory("image-unicode");
  const fs::path folder = directory.path() / fs::path(L"截图 测试");
  fs::create_directories(folder);

  const cv::Mat pixels = make_bgr();
  const Image source = Image::from_bgr(pixels, 192);
  const fs::path file = folder / fs::path(L"截图 测试.png");

  REQUIRE(source.to_png(file).has_value());
  REQUIRE(fs::is_regular_file(file));

  const std::optional<int> dpi = visipilot::png::read_dpi(file);
  REQUIRE(dpi.has_value());
  REQUIRE(dpi.value() == 192);

  const auto decoded = Image::from_file(file);
  REQUIRE(decoded.has_value());
  REQUIRE(decoded.value().size() == Size{8, 6});
  REQUIRE(decoded.value().dpi() == 192);
  REQUIRE(decoded.value().source_path() == file);
  require_same_mat(decoded.value().mat(), pixels);
}

TEST_CASE("file_io: round-trips raw bytes under a Unicode path", "[core][file_io]")
{
  TempDir directory("file-io-unicode");
  const fs::path folder = directory.path() / fs::path(L"数据 目录");
  fs::create_directories(folder);
  const fs::path file = folder / fs::path(L"字节 文件.bin");

  const std::vector<std::uint8_t> payload{0x00U, 0x7FU, 0x80U, 0xFFU, 0x89U, 0x50U};
  REQUIRE(visipilot::write_file_bytes(file, payload).has_value());
  REQUIRE(fs::is_regular_file(file));

  const auto bytes = visipilot::read_file_bytes(file);
  REQUIRE(bytes.has_value());
  CHECK(bytes.value() == payload);

  // 空字节流也是合法的：生成 0 字节文件，读回空 vector（内容合法性由解码层判断）。
  REQUIRE(visipilot::write_file_bytes(file, {}).has_value());
  const auto empty = visipilot::read_file_bytes(file);
  REQUIRE(empty.has_value());
  CHECK(empty.value().empty());
}

TEST_CASE("file_io: maps missing, permission and IO failures to error codes", "[core][file_io]")
{
  TempDir directory("file-io-errors");
  const std::array<std::uint8_t, 3> payload{1U, 2U, 3U};

  SECTION("missing file")
  {
    const auto bytes = visipilot::read_file_bytes(directory.path() / "missing.bin");
    REQUIRE_FALSE(bytes.has_value());
    CHECK(bytes.error().code == visipilot::ErrorCode::NotFound);
  }

  SECTION("missing parent directory on read")
  {
    const auto bytes = visipilot::read_file_bytes(directory.path() / "missing" / "file.bin");
    REQUIRE_FALSE(bytes.has_value());
    CHECK(bytes.error().code == visipilot::ErrorCode::NotFound);
  }

  SECTION("directory instead of file")
  {
    const auto bytes = visipilot::read_file_bytes(directory.path());
    REQUIRE_FALSE(bytes.has_value());
    CHECK(bytes.error().code == visipilot::ErrorCode::PermissionDenied);
  }

  SECTION("invalid characters in the file name")
  {
    const auto bytes = visipilot::read_file_bytes(directory.path() / "bad*name.bin");
    REQUIRE_FALSE(bytes.has_value());
    CHECK(bytes.error().code == visipilot::ErrorCode::ImageDecodeFailed);
  }

  SECTION("write into a missing parent directory")
  {
    const auto result = visipilot::write_file_bytes(directory.path() / "missing" / "out.bin", payload);
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().code == visipilot::ErrorCode::PermissionDenied);
  }

  SECTION("write over a directory")
  {
    const auto result = visipilot::write_file_bytes(directory.path(), payload);
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().code == visipilot::ErrorCode::PermissionDenied);
  }
}

TEST_CASE("image: ScreenImage forwards image queries", "[core][image]")
{
  ScreenImage screen;
  REQUIRE(screen.empty());
  REQUIRE(screen.size() == Size{0, 0});
  REQUIRE(screen.logical_dpi == visipilot::kDefaultDpi);
  REQUIRE(screen.logical_rect == Rect{});

  screen.image = Image::from_bgr(make_bgr(5, 4));
  screen.logical_rect = Rect{10, 20, 5, 4};
  screen.logical_dpi = 144;
  REQUIRE_FALSE(screen.empty());
  REQUIRE(screen.size() == Size{5, 4});
  REQUIRE(screen.logical_rect == Rect{10, 20, 5, 4});
}
