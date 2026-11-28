/**
 * @file  errors.cpp
 * @brief 错误码名称与 FindFailed 消息实现。
 *
 * 这里刻意保持英文、固定字段顺序，并预先生成消息：`FindFailed::what()` 必须是
 * noexcept 的，构造之后再格式化会引入抛异常的可能，也会让日志与脚本看到的消息随
 * 调用次数变化。IDE 负责把这套标识符/消息翻译成用户语言，本层不做本地化。
 */

#include "core/errors.h"

#include <format>
#include <utility>

namespace visipilot
{
namespace
{

/**
 * @brief 按固定格式拼出 FindFailed 的消息。
 * @param pattern_path 目标模板路径。
 * @param score 最佳分数。
 * @param elapsed_ms 耗时（毫秒）。
 * @param search_rect 搜索区域。
 * @return 稳定的英文消息。
 */
std::string build_find_failed_message(const std::string& pattern_path, double score, int elapsed_ms,
                                      const Rect& search_rect)
{
  return std::format("FindFailed: pattern '{}' not found (score={:.3f}, elapsed_ms={}, "
                     "search_rect={})",
                     pattern_path, score, elapsed_ms, to_string(search_rect));
}

} // namespace

std::string_view to_string(ErrorCode code) noexcept
{
  // 不写 default：新增枚举值时 -Wswitch 会直接让编译失败，逼着同步这里和测试。
  switch (code)
  {
  case ErrorCode::NotInitialized:
    return "NotInitialized";
  case ErrorCode::ScreenUnavailable:
    return "ScreenUnavailable";
  case ErrorCode::CaptureFailed:
    return "CaptureFailed";
  case ErrorCode::ImageDecodeFailed:
    return "ImageDecodeFailed";
  case ErrorCode::TemplateInvalid:
    return "TemplateInvalid";
  case ErrorCode::NotFound:
    return "NotFound";
  case ErrorCode::Timeout:
    return "Timeout";
  case ErrorCode::InputBlocked:
    return "InputBlocked";
  case ErrorCode::PermissionDenied:
    return "PermissionDenied";
  case ErrorCode::OcrUnavailable:
    return "OcrUnavailable";
  case ErrorCode::ScriptError:
    return "ScriptError";
  case ErrorCode::InvalidArgument:
    return "InvalidArgument";
  }

  // 只可能由 static_cast 越界得到；显式返回而不是 UB，便于日志与协议层自证。
  return "Unknown";
}

FindFailed::FindFailed(std::string pattern_path, double score, int elapsed_ms, Rect search_rect)
    : std::runtime_error(build_find_failed_message(pattern_path, score, elapsed_ms, search_rect)),
      pattern_path_(std::move(pattern_path)), score_(score), elapsed_ms_(elapsed_ms),
      search_rect_(search_rect)
{
}

const std::string& FindFailed::pattern_path() const noexcept
{
  return pattern_path_;
}

double FindFailed::score() const noexcept
{
  return score_;
}

int FindFailed::elapsed_ms() const noexcept
{
  return elapsed_ms_;
}

const Rect& FindFailed::search_rect() const noexcept
{
  return search_rect_;
}

} // namespace visipilot
