/**
 * @file  log_test.cpp
 * @brief Step 3 日志测试：初始化、级别过滤、重复 init、降级到 stderr。
 */

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

#include <process.h>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/log.h"

namespace
{

namespace fs = std::filesystem;

std::atomic<int> g_temp_counter{0};

/**
 * @brief 每个用例一个唯一临时目录：visipilot-tests-<pid>-<n>，析构时静默清理。
 */
class TempDir
{
public:
  TempDir()
  {
    const int index = g_temp_counter.fetch_add(1);
    path_ = fs::temp_directory_path() /
            ("visipilot-tests-" + std::to_string(::_getpid()) + "-" + std::to_string(index));
    std::error_code ec;
    fs::remove_all(path_, ec);
    fs::create_directories(path_, ec);
  }

  ~TempDir()
  {
    std::error_code ec;
    fs::remove_all(path_, ec);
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

/**
 * @brief 临时切换当前工作目录，析构时恢复（失败也静默）。
 */
class ScopedCurrentPath
{
public:
  explicit ScopedCurrentPath(const fs::path& path) : original_(fs::current_path())
  {
    fs::current_path(path);
  }

  ~ScopedCurrentPath()
  {
    std::error_code ec;
    fs::current_path(original_, ec);
  }

  ScopedCurrentPath(const ScopedCurrentPath&) = delete;
  ScopedCurrentPath& operator=(const ScopedCurrentPath&) = delete;

private:
  fs::path original_;
};

std::string read_file(const fs::path& file)
{
  std::ifstream input(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::size_t count_occurrences(std::string_view text, std::string_view needle)
{
  std::size_t count = 0;
  std::size_t position = text.find(needle);
  while (position != std::string_view::npos)
  {
    ++count;
    position = text.find(needle, position + needle.size());
  }
  return count;
}

} // namespace

TEST_CASE("log::init writes every level and formats arguments", "[core][log]")
{
  TempDir temp;
  const fs::path log_file = temp.path() / "nested" / "deeper" / "visipilot.log";

  visipilot::log::init(log_file, visipilot::log::Level::trace);
  // 日志目录不存在时由 init() 创建。
  REQUIRE(fs::is_directory(log_file.parent_path()));

  LOG_TRACE("trace {} {}", 1, "alpha");
  LOG_DEBUG("debug {} {}", 2, "beta");
  LOG_INFO("info {} {}", 3, "gamma");
  LOG_WARN("warn {} {}", 4, "delta");
  LOG_ERROR("error {} {}", 5, "epsilon");
  visipilot::log::shutdown();

  REQUIRE(fs::is_regular_file(log_file));
  const std::string text = read_file(log_file);
  CHECK(text.find("trace 1 alpha") != std::string::npos);
  CHECK(text.find("debug 2 beta") != std::string::npos);
  CHECK(text.find("info 3 gamma") != std::string::npos);
  CHECK(text.find("warn 4 delta") != std::string::npos);
  CHECK(text.find("error 5 epsilon") != std::string::npos);
  // Level::trace 下所有级别都应落盘。
  CHECK(count_occurrences(text, "\n") == 5U);
}

TEST_CASE("log level filters which macros reach the file", "[core][log]")
{
  TempDir temp;

  struct Expectation
  {
    visipilot::log::Level level;
    std::size_t visible;
  };

  const Expectation expectations[] = {
      {visipilot::log::Level::trace, 5U}, {visipilot::log::Level::debug, 4U},
      {visipilot::log::Level::info, 3U},  {visipilot::log::Level::warn, 2U},
      {visipilot::log::Level::error, 1U}, {visipilot::log::Level::off, 0U}};

  int index = 0;
  for (const Expectation& expectation : expectations)
  {
    INFO("level index " << index);
    const fs::path log_file = temp.path() / ("level-" + std::to_string(index) + ".log");
    ++index;

    visipilot::log::init(log_file, expectation.level);
    LOG_TRACE("marker-trace");
    LOG_DEBUG("marker-debug");
    LOG_INFO("marker-info");
    LOG_WARN("marker-warn");
    LOG_ERROR("marker-error");
    visipilot::log::shutdown();

    const std::string text = read_file(log_file);
    const char* markers[] = {"marker-trace", "marker-debug", "marker-info", "marker-warn",
                             "marker-error"};
    std::size_t visible = 0;
    for (const char* marker : markers)
    {
      if (text.find(marker) != std::string::npos)
      {
        ++visible;
      }
    }
    CHECK(visible == expectation.visible);
  }
}

TEST_CASE("log::init is idempotent and does not duplicate sinks", "[core][log]")
{
  TempDir temp;
  const fs::path log_file = temp.path() / "logs" / "repeat.log";

  visipilot::log::init(log_file, visipilot::log::Level::info);
  LOG_INFO("first phase message");
  visipilot::log::init(log_file, visipilot::log::Level::info);
  LOG_INFO("second phase message");
  visipilot::log::shutdown();

  const std::string text = read_file(log_file);
  CHECK(count_occurrences(text, "first phase message") == 1U);
  CHECK(count_occurrences(text, "second phase message") == 1U);
}

TEST_CASE("log::init accepts a bare file name relative to the working directory", "[core][log]")
{
  TempDir temp;
  const ScopedCurrentPath guard(temp.path());
  const fs::path expected = temp.path() / "relative-name.log";

  visipilot::log::init(fs::path("relative-name.log"), visipilot::log::Level::info);
  LOG_INFO("relative target message");
  visipilot::log::shutdown();

  REQUIRE(fs::is_regular_file(expected));
  CHECK(read_file(expected).find("relative target message") != std::string::npos);
}

TEST_CASE("log::init falls back to stderr when the file cannot be opened", "[core][log]")
{
  TempDir temp;
  // 父路径是普通文件 → create_directories 与文件打开都会失败。
  const fs::path blocker = temp.path() / "blocker";
  {
    std::ofstream output(blocker);
    output << "not a directory";
  }
  const fs::path log_file = blocker / "logs" / "visipilot.log";

  CHECK_NOTHROW(visipilot::log::init(log_file, visipilot::log::Level::info));
  LOG_INFO("fallback message");
  // 第二次降级不再重复打印警告，但也不能崩。
  CHECK_NOTHROW(visipilot::log::init(log_file, visipilot::log::Level::info));
  LOG_WARN("fallback still alive");
  CHECK_NOTHROW(visipilot::log::shutdown());

  CHECK_FALSE(fs::exists(log_file));
  CHECK_FALSE(fs::is_directory(blocker));
}

TEST_CASE("log::init falls back to stderr when the log path is under a regular file", "[core][log]")
{
  TempDir temp;
  const fs::path blocker = temp.path() / "blocker";
  {
    std::ofstream output(blocker);
    output << "not a directory";
  }
  const fs::path log_file = blocker / "x.log";

  // create_directories 与 rotating_file_sink 的构造都会失败；必须回退 stderr、不抛。
  CHECK_NOTHROW(visipilot::log::init(log_file, visipilot::log::Level::info));
  LOG_INFO("direct blocker fallback message");
  CHECK_NOTHROW(visipilot::log::shutdown());

  CHECK_FALSE(fs::exists(log_file));
  CHECK(fs::is_regular_file(blocker));
}

TEST_CASE("log::shutdown is repeatable and logging afterwards is a no-op", "[core][log]")
{
  TempDir temp;
  const fs::path log_file = temp.path() / "visipilot.log";

  visipilot::log::init(log_file, visipilot::log::Level::trace);
  LOG_INFO("before shutdown");
  visipilot::log::shutdown();
  CHECK_NOTHROW(visipilot::log::shutdown());
  // 空 sink：既不崩溃也不写文件。
  LOG_ERROR("dropped after shutdown");
  CHECK_NOTHROW(visipilot::log::init(log_file, visipilot::log::Level::info));
  LOG_INFO("after reinit");
  visipilot::log::shutdown();

  const std::string text = read_file(log_file);
  CHECK(text.find("before shutdown") != std::string::npos);
  CHECK(text.find("dropped after shutdown") == std::string::npos);
  CHECK(text.find("after reinit") != std::string::npos);
}

TEST_CASE("log::level_from_string maps names and falls back to info", "[core][log]")
{
  using visipilot::log::Level;
  using visipilot::log::level_from_string;

  CHECK(level_from_string("trace") == Level::trace);
  CHECK(level_from_string("debug") == Level::debug);
  CHECK(level_from_string("info") == Level::info);
  CHECK(level_from_string("warn") == Level::warn);
  CHECK(level_from_string("warning") == Level::warn);
  CHECK(level_from_string("error") == Level::error);
  CHECK(level_from_string("off") == Level::off);

  // 大小写不敏感。
  CHECK(level_from_string("DEBUG") == Level::debug);
  CHECK(level_from_string("Info") == Level::info);

  // 未知字符串回退 info。
  CHECK(level_from_string("verbose") == Level::info);
  CHECK(level_from_string("") == Level::info);
}
