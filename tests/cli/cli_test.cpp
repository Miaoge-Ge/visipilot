/**
 * @file  cli_test.cpp
 * @brief Step 12 CLI 单元测试：参数解析、退出码、文件源 find/click、fake 失败路径。
 *
 * 覆盖口径：
 * - **参数解析**：`version`/`--version`/`-v`、`--help`/`-h`/无参、子命令帮助、未知参数、
 *   `--version --help` 冲突、必填项缺失、非法 `--region`/`--similarity`/`--button`/
 *   `--count`/`--backend`；
 * - **文件源**：OpenCV 现场生成源图与模板（不依赖外部 PNG/桌面），断言命中坐标、
 *   JSON schema、`--region` 平移、未命中退出码 1、IO 出错退出码 2、`click --source`
 *   只回显坐标（不创建平台对象）、中文路径；
 * - **实时失败路径**：`--backend fake` 下 capture/find/click/wait 的失败退出码与错误码；
 * - **占位命令**：`run` 的文本与 JSON 输出、退出码 2；`mcp` 子命令已移除。
 *
 * 临时文件统一放在 `<build>/test-tmp`，每个用例一个子目录并在析构时清理。
 */

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <process.h>

#include <catch2/catch_test_macros.hpp>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <nlohmann/json.hpp>

#include "cli/cli_app.h"
#include "core/image.h"
#include "visipilot/core/version.h"

namespace
{

namespace fs = std::filesystem;

using visipilot::Image;

/// 一次 CLI 调用的结果。
struct CliResult
{
  int code = 0;
  std::string out;
  std::string err;
};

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
            (std::string{name} + "-" + std::to_string(::_getpid()) + "-" + std::to_string(index));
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

/// UTF-8 文本转路径（Windows 上避免 ANSI 代码页解释）。
fs::path path_from_utf8(std::string_view text)
{
  const auto* begin = reinterpret_cast<const char8_t*>(text.data());
  return fs::path{std::u8string{begin, begin + text.size()}};
}

/// 路径转 UTF-8，供 CLI 参数与 JSON 断言使用。
std::string path_to_utf8(const fs::path& path)
{
  const std::u8string text = path.u8string();
  return std::string{reinterpret_cast<const char*>(text.data()), text.size()};
}

/// 用可测试入口跑一次 CLI；参数不含程序名。
CliResult run(const std::vector<std::string>& arguments)
{
  CliResult result;
  std::ostringstream out;
  std::ostringstream err;
  result.code = visipilot::cli::run_cli(arguments, out, err);
  result.out = out.str();
  result.err = err.str();
  return result;
}

/// 生成确定性伪随机 BGR 图块；固定种子保证跨运行一致。
cv::Mat make_tile(int width, int height, std::uint32_t seed)
{
  cv::Mat tile(height, width, CV_8UC3);
  std::mt19937 engine(seed);
  std::uniform_int_distribution<int> distribution(0, 255);
  for (int y = 0; y < height; ++y)
  {
    for (int x = 0; x < width; ++x)
    {
      tile.at<cv::Vec3b>(y, x) = cv::Vec3b(static_cast<unsigned char>(distribution(engine)),
                                           static_cast<unsigned char>(distribution(engine)),
                                           static_cast<unsigned char>(distribution(engine)));
    }
  }
  return tile;
}

/// 平滑渐变背景 + 一个噪声图块，图块左上角固定为 (120, 80)。
cv::Mat make_source_mat()
{
  cv::Mat source(240, 320, CV_8UC3);
  for (int y = 0; y < source.rows; ++y)
  {
    for (int x = 0; x < source.cols; ++x)
    {
      source.at<cv::Vec3b>(y, x) =
          cv::Vec3b(static_cast<unsigned char>((x * 255) / 320),
                    static_cast<unsigned char>((y * 255) / 240), static_cast<unsigned char>(128));
    }
  }
  make_tile(40, 40, 1234U).copyTo(source(cv::Rect(120, 80, 40, 40)));
  return source;
}

/// 写 PNG（带 DPI）；失败时把核心错误打出来。
void write_png(const fs::path& path, const cv::Mat& mat)
{
  const Image image = Image::from_bgr(mat);
  REQUIRE_FALSE(image.empty());
  const auto saved = image.to_png(path);
  INFO("to_png detail: " << (saved.has_value() ? std::string{} : saved.error().detail));
  REQUIRE(saved.has_value());
}

/// 写一个不是图像的文本文件（用于覆盖解码失败路径）。
void write_corrupt(const fs::path& path)
{
  std::ofstream stream{path, std::ios::binary};
  stream << "this is not a png";
}

/// 临时设置一个环境变量，析构时恢复原值。
class ScopedEnvironment
{
public:
  ScopedEnvironment(std::string name, std::string value) : name_(std::move(name))
  {
    const char* current = std::getenv(name_.c_str());
    if (current != nullptr)
    {
      had_value_ = true;
      old_value_ = current;
    }
    _putenv_s(name_.c_str(), value.c_str());
  }

  ~ScopedEnvironment()
  {
    _putenv_s(name_.c_str(), had_value_ ? old_value_.c_str() : "");
  }

  ScopedEnvironment(const ScopedEnvironment&) = delete;
  ScopedEnvironment& operator=(const ScopedEnvironment&) = delete;

private:
  std::string name_;
  std::string old_value_;
  bool had_value_ = false;
};

/// 解析 JSON；解析失败时让 Catch2 给出原始输出。
nlohmann::json parse_json(const std::string& text)
{
  INFO("raw stdout: " << text);
  return nlohmann::json::parse(text);
}

/// 文件源测试夹具：源图、模板、缺失模板都在同一临时目录。
struct ImageFixture
{
  TempDir directory{"cli-images"};
  fs::path source;
  fs::path target;
  fs::path missing_target;

  ImageFixture()
  {
    const cv::Mat source_mat = make_source_mat();
    const cv::Mat target_mat = source_mat(cv::Rect(120, 80, 40, 40)).clone();
    source = directory.path() / "screenshot.png";
    target = directory.path() / "target.png";
    missing_target = directory.path() / "other.png";
    write_png(source, source_mat);
    write_png(target, target_mat);
    write_png(missing_target, make_tile(40, 40, 9999U));
  }
};

} // namespace

TEST_CASE("cli: version, help and no-argument paths", "[cli][parse]")
{
  const std::string banner = "visipilot " + std::string{visipilot::version_string()} + " (" +
                             std::string{visipilot::version_stage()} + ")\n";
  CHECK(banner.rfind("visipilot " + std::string{visipilot::version_string()} + " (", 0) == 0);
  CHECK(banner.back() == '\n');

  SECTION("version subcommand")
  {
    const CliResult result = run({"version"});
    CHECK(result.code == 0);
    CHECK(result.out == banner);
    CHECK(result.err.empty());
  }

  SECTION("--version and -v")
  {
    CHECK(run({"--version"}).out == banner);
    CHECK(run({"-v"}).out == banner);
    CHECK(run({"--version"}).code == 0);
    CHECK(run({"-v"}).code == 0);
  }

  SECTION("--version --json")
  {
    const CliResult result = run({"version", "--json"});
    CHECK(result.code == 0);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("ok").get<bool>());
    CHECK(body.at("version").get<std::string>() == std::string{visipilot::version_string()});
    CHECK(body.at("stage").get<std::string>() == visipilot::version_stage());
  }

  SECTION("--help, -h and no arguments print usage")
  {
    for (const std::vector<std::string>& arguments :
         std::vector<std::vector<std::string>>{{"--help"}, {"-h"}, {}})
    {
      const CliResult result = run(arguments);
      CHECK(result.code == 0);
      CHECK(result.out.find("Usage: visipilot") != std::string::npos);
      CHECK(result.out.find("find") != std::string::npos);
      // --backend is hidden from help but still parsed.
      CHECK(result.out.find("backend") == std::string::npos);
      // The MCP subcommand was removed; it must not appear in the help text.
      CHECK(result.out.find("mcp") == std::string::npos);
    }
  }

  SECTION("subcommand help")
  {
    const CliResult result = run({"find", "--help"});
    CHECK(result.code == 0);
    CHECK(result.out.find("Usage: find") != std::string::npos);
    CHECK(result.out.find("--image") != std::string::npos);
    CHECK(result.out.find("--similarity") != std::string::npos);
    CHECK(result.out.find("--algorithm") != std::string::npos);
  }
}

TEST_CASE("cli: usage errors exit with 2", "[cli][parse]")
{
  SECTION("unknown argument")
  {
    const CliResult result = run({"--definitely-not-an-option"});
    CHECK(result.code == 2);
    CHECK(result.err.find("unknown argument") != std::string::npos);
    CHECK(result.out.empty());
  }

  SECTION("unknown subcommand")
  {
    const CliResult result = run({"definitely-not-a-command"});
    CHECK(result.code == 2);
    CHECK(result.err.find("unknown argument") != std::string::npos);
  }

  SECTION("--version and --help conflict")
  {
    const CliResult result = run({"--version", "--help"});
    CHECK(result.code == 2);
    CHECK(result.err.find("too many arguments") != std::string::npos);
  }

  SECTION("missing required options")
  {
    CHECK(run({"find"}).code == 2);
    CHECK(run({"click"}).code == 2);
    CHECK(run({"wait"}).code == 2);
    CHECK(run({"capture"}).code == 2);
    CHECK(run({"run"}).code == 2);
  }

  SECTION("invalid values")
  {
    ImageFixture fixture;
    const std::string target = path_to_utf8(fixture.target);
    const std::string source = path_to_utf8(fixture.source);

    CHECK(run({"find", "--image", target, "--source", source, "--region", "1,2,3"}).code == 2);
    CHECK(run({"find", "--image", target, "--source", source, "--region", "1;2;3;4"}).code == 2);
    CHECK(run({"find", "--image", target, "--source", source, "--region", "1,2,3,4x"}).code == 2);
    CHECK(run({"find", "--image", target, "--source", source, "--region", "0,0,-1,10"}).code == 2);
    CHECK(run({"find", "--image", target, "--source", source, "--similarity", "1.5"}).code == 2);
    CHECK(run({"click", "--image", target, "--source", source, "--button", "sideways"}).code == 2);
    CHECK(run({"click", "--image", target, "--source", source, "--count", "3"}).code == 2);
    CHECK(run({"find", "--image", target, "--source", source, "--algorithm", "bogus"}).code == 2);
    CHECK(
        run({"click", "--image", target, "--source", source, "--algorithm", "sqdiff_norm"}).code ==
        2);
    CHECK(run({"find", "--image", target, "--backend", "not-a-backend"}).code == 2);
  }

  SECTION("a directory is not a valid input file")
  {
    ImageFixture fixture;
    const CliResult result = run({"find", "--image", path_to_utf8(fixture.directory.path())});
    CHECK(result.code == 2);
    CHECK(result.err.find("not a regular file") != std::string::npos);
  }

  SECTION("global flags without a subcommand are a usage error")
  {
    const CliResult result = run({"--json"});
    CHECK(result.code == 2);
    const nlohmann::json body = parse_json(result.out);
    CHECK_FALSE(body.at("ok").get<bool>());
    CHECK(body.at("error").at("code").get<std::string>() == "InvalidArgument");
  }

  SECTION("corrupt template and source images are IO errors")
  {
    ImageFixture fixture;
    const fs::path corrupt = fixture.directory.path() / "corrupt.png";
    write_corrupt(corrupt);
    const std::string target = path_to_utf8(fixture.target);
    const std::string source = path_to_utf8(fixture.source);

    const CliResult bad_template =
        run({"find", "--image", path_to_utf8(corrupt), "--source", source});
    CHECK(bad_template.code == 2);
    CHECK(bad_template.err.find("ImageDecodeFailed") != std::string::npos);

    const CliResult bad_source =
        run({"find", "--image", target, "--source", path_to_utf8(corrupt)});
    CHECK(bad_source.code == 2);
    CHECK(bad_source.err.find("ImageDecodeFailed") != std::string::npos);
  }

  SECTION("missing input file is an IO error")
  {
    const CliResult result =
        run({"find", "--image", (temp_root() / "no-such-template.png").string()});
    CHECK(result.code == 2);
    CHECK(result.err.find("does not exist") != std::string::npos);
  }

  SECTION("unknown argument with --json still produces a JSON error")
  {
    const CliResult result = run({"--json", "--definitely-not-an-option"});
    CHECK(result.code == 2);
    const nlohmann::json body = parse_json(result.out);
    CHECK_FALSE(body.at("ok").get<bool>());
    CHECK(body.at("error").at("code").get<std::string>() == "InvalidArgument");
  }
}

TEST_CASE("cli: find reads a source image without a desktop", "[cli][find]")
{
  ImageFixture fixture;
  const std::string target = path_to_utf8(fixture.target);
  const std::string source = path_to_utf8(fixture.source);

  SECTION("text output is stable and parseable")
  {
    const CliResult result = run({"find", "--image", target, "--source", source});
    CHECK(result.code == 0);
    CHECK(result.out.rfind("match 120 80 40 40 ", 0) == 0);
    CHECK(result.err.empty());
  }

  SECTION("JSON output")
  {
    const CliResult result = run({"find", "--image", target, "--source", source, "--json"});
    CHECK(result.code == 0);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("ok").get<bool>());
    const nlohmann::json& match = body.at("match");
    CHECK(match.at("x").get<int>() == 120);
    CHECK(match.at("y").get<int>() == 80);
    CHECK(match.at("w").get<int>() == 40);
    CHECK(match.at("h").get<int>() == 40);
    const double score = match.at("score").get<double>();
    CHECK(score > 0.99);
    CHECK(score <= 1.0);
  }

  SECTION("--algorithm ccoeff matches the same target")
  {
    const CliResult result =
        run({"find", "--image", target, "--source", source, "--algorithm", "ccoeff", "--json"});
    CHECK(result.code == 0);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("ok").get<bool>());
    CHECK(body.at("match").at("x").get<int>() == 120);
    CHECK(body.at("match").at("y").get<int>() == 80);
    CHECK(body.at("match").at("score").get<double>() > 0.9);

    // 带 _normed 后缀与大小写混写也走同一套解析。
    const CliResult alias =
        run({"click", "--image", target, "--source", source, "--algorithm", "CCOEFF_NORMED"});
    CHECK(alias.code == 0);
    CHECK(alias.out == "click 140 100\n");
  }

  SECTION("an invalid algorithm is a JSON usage error")
  {
    const CliResult result =
        run({"find", "--image", target, "--source", source, "--algorithm", "bogus", "--json"});
    CHECK(result.code == 2);
    const nlohmann::json body = parse_json(result.out);
    CHECK_FALSE(body.at("ok").get<bool>());
    CHECK(body.at("error").at("code").get<std::string>() == "InvalidArgument");
  }

  SECTION("--region clips the search and keeps absolute coordinates")
  {
    const CliResult result = run(
        {"find", "--image", target, "--source", source, "--region", "100,60,100,100", "--json"});
    CHECK(result.code == 0);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("match").at("x").get<int>() == 120);
    CHECK(body.at("match").at("y").get<int>() == 80);
  }

  SECTION("not found exits 1")
  {
    const CliResult text =
        run({"find", "--image", path_to_utf8(fixture.missing_target), "--source", source});
    CHECK(text.code == 1);
    CHECK(text.err.find("NotFound") != std::string::npos);

    const CliResult result = run(
        {"find", "--image", path_to_utf8(fixture.missing_target), "--source", source, "--json"});
    CHECK(result.code == 1);
    const nlohmann::json body = parse_json(result.out);
    CHECK_FALSE(body.at("ok").get<bool>());
    CHECK(body.at("error").at("code").get<std::string>() == "NotFound");
  }

  SECTION("a region outside the source image is rejected")
  {
    const CliResult result =
        run({"find", "--image", target, "--source", source, "--region", "1000,1000,10,10"});
    CHECK(result.code == 2);
    CHECK(result.err.find("does not intersect") != std::string::npos);
  }
}

TEST_CASE("cli: click on a source image previews the target only", "[cli][click]")
{
  ImageFixture fixture;
  const std::vector<std::string> base{"click", "--image", path_to_utf8(fixture.target), "--source",
                                      path_to_utf8(fixture.source)};

  SECTION("left click prints the center")
  {
    const CliResult result = run(base);
    CHECK(result.code == 0);
    CHECK(result.out == "click 140 100\n");
  }

  SECTION("JSON reports the target and no injection")
  {
    std::vector<std::string> arguments = base;
    arguments.push_back("--json");
    arguments.push_back("--button");
    arguments.push_back("middle");
    arguments.push_back("--count");
    arguments.push_back("2");
    const CliResult result = run(arguments);
    CHECK(result.code == 0);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("ok").get<bool>());
    CHECK(body.at("target").at("x").get<int>() == 140);
    CHECK(body.at("target").at("y").get<int>() == 100);
    CHECK_FALSE(body.at("injected").get<bool>());
  }

  SECTION("not found exits 1")
  {
    const CliResult result = run({"click", "--image", path_to_utf8(fixture.missing_target),
                                  "--source", path_to_utf8(fixture.source), "--json"});
    CHECK(result.code == 1);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("error").at("code").get<std::string>() == "NotFound");
  }
}

TEST_CASE("cli: UTF-8 paths survive argument parsing", "[cli][paths]")
{
  TempDir directory("cli-utf8");
  const cv::Mat source_mat = make_source_mat();
  const fs::path source = directory.path() / path_from_utf8("截图.png");
  const fs::path target = directory.path() / path_from_utf8("按钮.png");
  write_png(source, source_mat);
  write_png(target, source_mat(cv::Rect(120, 80, 40, 40)).clone());

  const CliResult result =
      run({"find", "--image", path_to_utf8(target), "--source", path_to_utf8(source), "--json"});
  CHECK(result.code == 0);
  const nlohmann::json body = parse_json(result.out);
  CHECK(body.at("match").at("x").get<int>() == 120);
}

TEST_CASE("cli: live commands report fake-backend failures", "[cli][live]")
{
  ImageFixture fixture;
  const std::string target = path_to_utf8(fixture.target);

  SECTION("find without a staged capture exits 1")
  {
    const CliResult result = run({"find", "--image", target, "--backend", "fake", "--json"});
    CHECK(result.code == 1);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("error").at("code").get<std::string>() == "CaptureFailed");
  }

  SECTION("click without a staged capture exits 1")
  {
    const CliResult result = run({"click", "--image", target, "--backend", "fake"});
    CHECK(result.code == 1);
    CHECK(result.err.find("CaptureFailed") != std::string::npos);
  }

  SECTION("wait times out because the fake backend has no frame")
  {
    const CliResult result =
        run({"wait", "--image", target, "--timeout", "0", "--backend", "fake", "--json"});
    CHECK(result.code == 1);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("error").at("code").get<std::string>() == "Timeout");
  }

  SECTION("capture fails before writing a file")
  {
    const fs::path output = fixture.directory.path() / "capture.png";
    const CliResult result =
        run({"capture", "--out", path_to_utf8(output), "--backend", "fake", "--json"});
    CHECK(result.code == 1);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("error").at("code").get<std::string>() == "CaptureFailed");
    CHECK_FALSE(fs::exists(output));
  }
}

TEST_CASE("cli: fake backend drives live success paths", "[cli][live][fake]")
{
  ImageFixture fixture;
  const std::string target = path_to_utf8(fixture.target);
  const std::string frame = path_to_utf8(fixture.source);
  const std::vector<std::string> common{"--backend", "fake", "--fake-capture", frame};

  auto run_live = [&](std::vector<std::string> arguments)
  {
    arguments.insert(arguments.end(), common.begin(), common.end());
    return run(arguments);
  };

  SECTION("find")
  {
    const CliResult result = run_live({"find", "--image", target, "--json"});
    CHECK(result.code == 0);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("match").at("x").get<int>() == 120);
    CHECK(body.at("match").at("y").get<int>() == 80);
  }

  SECTION("find and wait accept --algorithm on the live path")
  {
    const CliResult found =
        run_live({"find", "--image", target, "--algorithm", "ccoeff", "--json"});
    CHECK(found.code == 0);
    const nlohmann::json body = parse_json(found.out);
    CHECK(body.at("match").at("x").get<int>() == 120);

    const CliResult waited =
        run_live({"wait", "--image", target, "--timeout", "1", "--algorithm", "sqdiff", "--json"});
    CHECK(waited.code == 0);
    const nlohmann::json wait_body = parse_json(waited.out);
    CHECK(wait_body.at("match").at("x").get<int>() == 120);
  }

  SECTION("click covers every button and count")
  {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"left", "1"}, {"left", "2"}, {"right", "1"}, {"right", "2"}, {"middle", "1"}};
    for (const auto& [button, count] : cases)
    {
      INFO("button=" << button << " count=" << count);
      const CliResult result =
          run_live({"click", "--image", target, "--button", button, "--count", count, "--json"});
      CHECK(result.code == 0);
      const nlohmann::json body = parse_json(result.out);
      CHECK(body.at("target").at("x").get<int>() == 140);
      CHECK(body.at("target").at("y").get<int>() == 100);
      CHECK(body.at("injected").get<bool>());
    }
  }

  SECTION("wait succeeds on the first scan")
  {
    const CliResult result = run_live({"wait", "--image", target, "--timeout", "1", "--json"});
    CHECK(result.code == 0);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("match").at("x").get<int>() == 120);
  }

  SECTION("capture writes a DPI-tagged PNG")
  {
    const fs::path output = fixture.directory.path() / "nested" / "capture.png";
    const CliResult result = run_live({"capture", "--out", path_to_utf8(output), "--json"});
    CHECK(result.code == 0);
    CHECK(fs::is_regular_file(output));
    const nlohmann::json body = parse_json(result.out);
    const nlohmann::json& capture = body.at("capture");
    CHECK(capture.at("path").get<std::string>() == path_to_utf8(output));
    CHECK(capture.at("x").get<int>() == 0);
    CHECK(capture.at("y").get<int>() == 0);
    CHECK(capture.at("w").get<int>() == 320);
    CHECK(capture.at("h").get<int>() == 240);
    CHECK(capture.at("dpi").get<int>() == 96);

    const fs::path text_output = fixture.directory.path() / "text-capture.png";
    const CliResult text = run_live({"capture", "--out", path_to_utf8(text_output)});
    CHECK(text.code == 0);
    CHECK(text.out.rfind("captured ", 0) == 0);
    CHECK(text.out.find("320x240 dpi=96") != std::string::npos);
  }

  SECTION("capture to a directory fails without writing")
  {
    const CliResult result =
        run_live({"capture", "--out", path_to_utf8(fixture.directory.path()), "--json"});
    CHECK(result.code == 2);
    const nlohmann::json body = parse_json(result.out);
    CHECK_FALSE(body.at("ok").get<bool>());
  }
}

TEST_CASE("cli: an invalid VISIPILOT_BACKEND is a usage error", "[cli][live]")
{
  ImageFixture fixture;
  const std::string target = path_to_utf8(fixture.target);
  const fs::path output = fixture.directory.path() / "unused.png";
  ScopedEnvironment environment("VISIPILOT_BACKEND", "bogus");

  const std::vector<std::vector<std::string>> commands{
      {"find", "--image", target},
      {"click", "--image", target},
      {"wait", "--image", target, "--timeout", "0"},
      {"capture", "--out", path_to_utf8(output)},
  };
  for (const std::vector<std::string>& arguments : commands)
  {
    const CliResult result = run(arguments);
    CHECK(result.code == 2);
    CHECK(result.err.find("InvalidArgument") != std::string::npos);
  }
}

TEST_CASE("cli: fake capture is rejected on a real backend", "[cli][live]")
{
  ImageFixture fixture;
  const fs::path output = fixture.directory.path() / "unused.png";
  const CliResult result = run({"capture", "--out", path_to_utf8(output), "--backend", "win32",
                                "--fake-capture", path_to_utf8(fixture.source)});
  CHECK(result.code == 2);
  CHECK(result.err.find("requires the fake backend") != std::string::npos);
}

TEST_CASE("cli: input timing options are documented and validated", "[cli][timing]")
{
  const std::vector<std::string> timing_flags{
      "--move-delay-ms",    "--click-hold-ms",      "--double-click-ms",
      "--post-click-ms",    "--key-press-ms",       "--key-interval-ms",
      "--text-interval-ms", "--scroll-delay-ms"};

  for (const char* command : {"click", "type", "scroll"})
  {
    const CliResult help = run({command, "--help"});
    CHECK(help.code == 0);
    CHECK(help.out.find(std::string{"Usage: "} + command) != std::string::npos);
    for (const std::string& flag : timing_flags)
    {
      CHECK(help.out.find(flag) != std::string::npos);
    }
  }

  ImageFixture fixture;
  const std::string target = path_to_utf8(fixture.target);
  const std::string source = path_to_utf8(fixture.source);

  // 非法值走 CLI11 校验，退出码 2（绝不进入自动化线程）。
  CHECK(run({"click", "--image", target, "--source", source, "--move-delay-ms=5001"}).code == 2);
  CHECK(run({"click", "--image", target, "--source", source, "--click-hold-ms=-1"}).code == 2);
  CHECK(run({"click", "--image", target, "--source", source, "--double-click-ms=abc"}).code == 2);
  CHECK(run({"type", "--image", target, "--text", "x", "--text-interval-ms=9999"}).code == 2);
  CHECK(run({"scroll", "--image", target, "--delta", "1001"}).code == 2);

  // 合法边界值可以通过解析；文件源点击路径不创建平台对象。
  const CliResult boundary =
      run({"click", "--image", target, "--source", source, "--move-delay-ms", "0",
           "--click-hold-ms", "5000", "--post-click-ms", "0"});
  CHECK(boundary.code == 0);
  CHECK(boundary.out == "click 140 100\n");
}

TEST_CASE("cli: type and scroll drive the fake backend with timing options", "[cli][timing][live]")
{
  ImageFixture fixture;
  const std::string target = path_to_utf8(fixture.target);
  const std::string frame = path_to_utf8(fixture.source);
  const std::vector<std::string> common{"--backend", "fake", "--fake-capture", frame,
                                        "--move-delay-ms", "0", "--click-hold-ms", "0",
                                        "--post-click-ms", "0", "--key-press-ms", "0",
                                        "--key-interval-ms", "0", "--text-interval-ms", "0",
                                        "--scroll-delay-ms", "0"};

  SECTION("type finds the target, clicks it and types the text")
  {
    std::vector<std::string> arguments{"type", "--image", target, "--text", "中文🙂"};
    arguments.insert(arguments.end(), common.begin(), common.end());
    const CliResult result = run(arguments);
    CHECK(result.code == 0);
    CHECK(result.out == "type 140 100\n");
  }

  SECTION("type JSON reports the target and the text")
  {
    std::vector<std::string> arguments{"type", "--image", target, "--text", "abc", "--json"};
    arguments.insert(arguments.end(), common.begin(), common.end());
    const CliResult result = run(arguments);
    CHECK(result.code == 0);
    const nlohmann::json body = parse_json(result.out);
    CHECK(body.at("ok").get<bool>());
    CHECK(body.at("target").at("x").get<int>() == 140);
    CHECK(body.at("target").at("y").get<int>() == 100);
    CHECK(body.at("injected").get<bool>());
    CHECK(body.at("text").get<std::string>() == "abc");
  }

  SECTION("scroll finds the target and scrolls by delta")
  {
    std::vector<std::string> arguments{"scroll", "--image", target, "--delta", "3"};
    arguments.insert(arguments.end(), common.begin(), common.end());
    const CliResult result = run(arguments);
    CHECK(result.code == 0);
    CHECK(result.out == "scroll 140 100 3\n");

    std::vector<std::string> json_arguments{"scroll", "--image", target, "--delta=-2", "--json"};
    json_arguments.insert(json_arguments.end(), common.begin(), common.end());
    const CliResult json = run(json_arguments);
    CHECK(json.code == 0);
    const nlohmann::json body = parse_json(json.out);
    CHECK(body.at("ok").get<bool>());
    CHECK(body.at("delta").get<int>() == -2);
  }

  SECTION("missing required arguments are usage errors")
  {
    CHECK(run({"type", "--image", target}).code == 2);
    CHECK(run({"scroll"}).code == 2);
  }
}

TEST_CASE("cli: run reports a missing script and mcp was removed", "[cli][run]")
{
  SECTION("text output")
  {
    const CliResult run_result = run({"run", "script.sikuli"});
    CHECK(run_result.code == 1);
    CHECK(run_result.err.find("script not found") != std::string::npos);
  }

  SECTION("JSON output")
  {
    const CliResult result = run({"run", "script.sikuli", "--json"});
    CHECK(result.code == 1);
    const nlohmann::json body = parse_json(result.out);
    CHECK_FALSE(body.at("ok").get<bool>());
    CHECK(body.at("error").at("code").get<std::string>() == "ScriptError");
    CHECK(body.at("error").at("detail").get<std::string>().find("script not found") !=
          std::string::npos);
  }

  SECTION("mcp is no longer a subcommand")
  {
    const CliResult result = run({"mcp"});
    CHECK(result.code == 2);
    CHECK(result.err.find("mcp") != std::string::npos);
    CHECK(result.err.find("unknown argument") != std::string::npos);
  }
}

TEST_CASE("cli: stable JSON diagnostics and option boundaries", "[cli][robustness]")
{
  CHECK(parse_json(run({"--json", "-v"}).out) == parse_json(run({"version", "--json"}).out));
  const auto conflict = run({"--help", "--version", "--json"});
  CHECK(conflict.code == 2);
  CHECK(conflict.err.empty());
  CHECK(parse_json(conflict.out).at("error").at("code") == "InvalidArgument");
  const auto positional = run({"--bad-option", "--", "--json"});
  CHECK(positional.code == 2);
  CHECK(positional.out.empty());
  CHECK_FALSE(positional.err.empty());
  const auto multiple = run({"doctor", "templates", "--json"});
  CHECK(multiple.code == 2);
  CHECK_FALSE(parse_json(multiple.out).at("ok").get<bool>());
}

TEST_CASE("cli: examples source preview and mutually exclusive copy", "[cli][robustness]")
{
  const auto text = run({"examples", "--show", "hello"});
  CHECK(text.code == 0);
  CHECK(text.out.find("print(") != std::string::npos);
  const auto body = parse_json(run({"examples", "--show", "hello", "--json"}).out);
  CHECK(body.at("source") == text.out);
  CHECK(body.at("id") == "hello");
  CHECK(run({"examples", "--show", "bad-id"}).code == 2);
  TempDir temporary{"preview"};
  CHECK(run({"examples", "--copy", path_to_utf8(temporary.path()), "--show", "hello"}).code == 2);
  CHECK(fs::is_empty(temporary.path()));
}

TEST_CASE("cli: Unicode project and example paths round trip", "[cli][robustness]")
{
  TempDir temporary{"unicode"};
  const fs::path directory = temporary.path() / fs::path(u8"项目-🚀");
  const auto result = run({"init", path_to_utf8(directory) + "/", "--json"});
  REQUIRE(result.code == 0);
  const auto body = parse_json(result.out);
  CHECK(body.at("name") == path_to_utf8(directory.filename()));
  CHECK(fs::is_regular_file(path_from_utf8(body.at("entry").get<std::string>())));
  const auto copy = run({"examples", "--copy", path_to_utf8(directory / "examples"), "--json"});
  REQUIRE(copy.code == 0);
  for (const auto& file : parse_json(copy.out).at("files").get<std::vector<std::string>>())
  {
    CHECK(fs::is_regular_file(path_from_utf8(file)));
  }
}

TEST_CASE("cli: init uses its literal directory and run reports missing bundle entries", "[cli][run]")
{
  TempDir temp{"literal-dir"};
  for (const char* folder : {"plain", "Demo.vpt"})
  {
    const auto directory = temp.path() / folder;
    const auto result = run({"init", path_to_utf8(directory), "--name", "Display", "--json"});
    REQUIRE(result.code == 0);
    const auto body = parse_json(result.out);
    CHECK(body.at("name") == "Display");
    CHECK(path_from_utf8(body.at("entry").get<std::string>()) == directory / "main.py");
    CHECK(fs::is_regular_file(directory / "main.py"));
  }
  const auto bundle = temp.path() / fs::path(u8"空 工程.VPT");
  REQUIRE(fs::create_directory(bundle));
  const auto result = run({"run", path_to_utf8(bundle), "--json"});
  REQUIRE(result.code == 1);
  const auto detail = parse_json(result.out).at("error").at("detail").get<std::string>();
  CHECK(detail.find(path_to_utf8(bundle / "main.py")) != std::string::npos);
}

TEST_CASE("cli: region endpoints must fit signed coordinates", "[cli][robustness]")
{
  for (const auto* region : {"2147483647,0,1,1", "0,2147483640,1,16"})
  {
    const auto result = run({"capture", "--region", region, "--out", "unused.png", "--json"});
    CHECK(result.code == 2);
    CHECK(parse_json(result.out).at("error").at("detail").get<std::string>().find("32-bit") != std::string::npos);
  }
}
