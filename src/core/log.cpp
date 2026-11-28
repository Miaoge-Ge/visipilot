/**
 * @file  log.cpp
 * @brief spdlog 默认 logger 的装配、级别映射与降级策略。
 */

#include "core/log.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include <spdlog/sinks/null_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_sinks.h>

namespace visipilot::log
{
namespace
{

/// 默认 logger 名称，出现在 spdlog 注册表与日志行里。
constexpr std::string_view kLoggerName = "visipilot";

/// 滚动策略：5 MB × 3 个文件，见 docs/03-architecture.md §9。
constexpr std::size_t kMaxFileSize = 5U * 1024U * 1024U;
constexpr std::size_t kMaxFiles = 3U;

/// 时间戳 + 级别 + 线程号 + 消息。
constexpr const char* kPattern = "%Y-%m-%d %H:%M:%S.%e [%l] [%t] %v";

/// init()/shutdown() 之间串行化；日志写入本身由 spdlog 保证线程安全。
std::mutex g_init_mutex;

/// 降级到 stderr 的警告每个进程只打印一次。
bool g_fallback_warned = false;

struct LevelName
{
  std::string_view name;
  Level level;
};

constexpr std::array<LevelName, 7> kLevelNames{{
    {"trace", Level::trace},
    {"debug", Level::debug},
    {"info", Level::info},
    {"warn", Level::warn},
    {"warning", Level::warn},
    {"error", Level::error},
    {"off", Level::off},
}};

/// Level 的枚举顺序即 spdlog 级别顺序，下标可直接当级别值使用。
constexpr std::array<spdlog::level::level_enum, 6> kSpdlogLevels{
    spdlog::level::trace, spdlog::level::debug, spdlog::level::info,
    spdlog::level::warn,  spdlog::level::err,   spdlog::level::off};

static_assert(static_cast<std::size_t>(Level::off) + 1U == kSpdlogLevels.size(),
              "Level and kSpdlogLevels must stay in sync");

std::string to_utf8(const std::filesystem::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

spdlog::level::level_enum to_spdlog(Level level) noexcept
{
  return kSpdlogLevels[static_cast<std::size_t>(level)];
}

std::shared_ptr<spdlog::logger> make_stderr_logger()
{
  auto sink = std::make_shared<spdlog::sinks::stderr_sink_mt>();
  return std::make_shared<spdlog::logger>(std::string(kLoggerName), std::move(sink));
}

/// 统一设置格式、级别与刷盘策略，并安装为默认 logger。
void install(const std::shared_ptr<spdlog::logger>& logger, Level level)
{
  logger->set_pattern(kPattern);
  logger->set_level(to_spdlog(level));
  // 每条消息立即刷盘：日志量很小，崩溃现场比吞吐更重要。
  logger->flush_on(spdlog::level::trace);
  spdlog::set_default_logger(logger);
}

} // namespace

void init(const std::filesystem::path& log_file, Level level)
{
  const std::lock_guard<std::mutex> lock(g_init_mutex);

  std::shared_ptr<spdlog::logger> logger;
  try
  {
    const std::filesystem::path directory = log_file.parent_path();
    if (!directory.empty())
    {
      std::error_code ec;
      std::filesystem::create_directories(directory, ec);
    }
    auto sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(to_utf8(log_file),
                                                                       kMaxFileSize, kMaxFiles);
    logger = std::make_shared<spdlog::logger>(std::string(kLoggerName), std::move(sink));
  }
  catch (const std::exception& error)
  {
    logger = make_stderr_logger();
    if (!g_fallback_warned)
    {
      g_fallback_warned = true;
      logger->warn("cannot open log file '{}': {}; logging to stderr", to_utf8(log_file),
                   error.what());
    }
  }

  install(logger, level);
}

void shutdown()
{
  const std::lock_guard<std::mutex> lock(g_init_mutex);
  spdlog::shutdown();
  // 关掉文件后仍留一个空 logger：shutdown() 之后再写日志不会解引用空指针。
  auto sink = std::make_shared<spdlog::sinks::null_sink_mt>();
  auto logger = std::make_shared<spdlog::logger>(std::string(kLoggerName), std::move(sink));
  logger->set_level(spdlog::level::off);
  spdlog::set_default_logger(std::move(logger));
}

Level level_from_string(std::string_view name)
{
  std::string lowered(name);
  std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char character)
                 { return static_cast<char>(std::tolower(character)); });
  for (const LevelName& entry : kLevelNames)
  {
    if (lowered == entry.name)
    {
      return entry.level;
    }
  }
  return Level::info;
}

} // namespace visipilot::log
