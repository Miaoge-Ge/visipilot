/**
 * @file  log.h
 * @brief 全局日志入口：默认 logger 的装配与 LOG_* 宏。
 */

#pragma once

#include <filesystem>
#include <string_view>

// 编译期级别裁剪默认放到 trace，运行期真正写哪些级别由 init() 的 Level 决定。
#ifndef SPDLOG_ACTIVE_LEVEL
#define SPDLOG_ACTIVE_LEVEL SPDLOG_LEVEL_TRACE
#endif

#include <spdlog/spdlog.h>

namespace visipilot::log
{

/**
 * @brief 运行期日志级别，与 spdlog 的级别一一对应；off 关闭全部输出。
 */
enum class Level
{
  trace,
  debug,
  info,
  warn,
  error,
  off
};

/**
 * @brief 初始化名为 "visipilot" 的默认 logger。
 *
 * 幂等：重复调用只会替换默认 logger，不会叠加 sink，也不会把同一条消息写两遍。
 * 日志目录不存在时自动创建（只创建 log_file 的父目录）。
 * 文件打开失败（父路径是普通文件、路径不可写等）时不抛异常、不终止进程，
 * 而是降级到 stderr；该降级警告在每个进程内只打印一次。
 *
 * 与 shutdown() 一样，只允许在单线程阶段调用：不要在别的线程正在写日志时替换 logger。
 *
 * @param log_file 日志文件路径；滚动策略固定为 5 MB × 3 个文件。
 * @param level    运行期级别；Level::off 表示不写任何日志。
 */
void init(const std::filesystem::path& log_file, Level level);

/**
 * @brief 关闭默认 logger：刷盘、关闭文件并释放 sink。
 *
 * 关闭后 LOG_* 宏仍可安全调用（写入空 sink，不产生输出），随后可以再次 init()。
 */
void shutdown();

/**
 * @brief 把配置字符串解析为日志级别（ASCII 大小写不敏感）。
 *
 * 接受 "trace"、"debug"、"info"、"warn"、"warning"、"error"、"off"；
 * 未知字符串（含空串）回退到 Level::info，便于直接使用 VISIPILOT_LOG 环境变量。
 *
 * @param name 级别名称，例如 "debug" 或 "DEBUG"。
 * @return 解析出的级别；无法识别时为 Level::info。
 */
[[nodiscard]] Level level_from_string(std::string_view name);

} // namespace visipilot::log

// 转发 spdlog 的格式化写法：LOG_INFO("found {} at ({}, {})", name, x, y)。
// 这里直接展开 SPDLOG_LOGGER_CALL，因此不受 SPDLOG_ACTIVE_LEVEL 的编译期裁剪影响：
// trace/debug 宏始终参与编译，是否真正写盘由 init() 传入的 Level 决定。
#define LOG_TRACE(...)                                                                             \
  SPDLOG_LOGGER_CALL(::spdlog::default_logger(), ::spdlog::level::trace, __VA_ARGS__)
#define LOG_DEBUG(...)                                                                             \
  SPDLOG_LOGGER_CALL(::spdlog::default_logger(), ::spdlog::level::debug, __VA_ARGS__)
#define LOG_INFO(...)                                                                              \
  SPDLOG_LOGGER_CALL(::spdlog::default_logger(), ::spdlog::level::info, __VA_ARGS__)
#define LOG_WARN(...)                                                                              \
  SPDLOG_LOGGER_CALL(::spdlog::default_logger(), ::spdlog::level::warn, __VA_ARGS__)
#define LOG_ERROR(...)                                                                             \
  SPDLOG_LOGGER_CALL(::spdlog::default_logger(), ::spdlog::level::err, __VA_ARGS__)
