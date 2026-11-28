/**
 * @file  errors.h
 * @brief 错误码与"查找失败"异常。
 *
 * 错误分两类（架构 §8）：
 * - 预期失败（截图失败、输入被拦、模板损坏……）走 `Result<T>` + `ErrorCode`，
 *   调用方按分支处理，不用异常；
 * - 脚本可见的"图没找到"走 `FindFailed` 异常，对齐上游 SikuliX 的脚本语义。
 *
 * 错误码只描述"哪一类失败"，本层不返回面向用户的成品句子——本地化属于 IDE 的职责，
 * `to_string(ErrorCode)` 返回的是稳定的英文标识符，可直接作为 CLI 的 JSON 字段值。
 */
#pragma once

#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

#include "core/geometry.h"

namespace visipilot
{

/**
 * @brief 全部错误码。与 docs/03-architecture.md §8 的错误模型一一对应。
 */
enum class ErrorCode
{
  NotInitialized,    ///< 引擎/后端尚未初始化就收到了动作请求
  ScreenUnavailable, ///< 没有可用屏幕（无头会话、安全桌面切换中）
  CaptureFailed,     ///< 截图失败（锁屏、安全桌面、GDI 失败）
  ImageDecodeFailed, ///< 图像文件存在但解码失败
  TemplateInvalid,   ///< 模板不可用（空图、尺寸非法、路径不是文件）
  NotFound,          ///< 查找有结果地失败了（单次扫描未命中）
  Timeout,           ///< 等待超时
  InputBlocked,      ///< 输入被 UIPI/完整性级别拦截
  PermissionDenied,  ///< 权限不足（文件、注册表、目录）
  OcrUnavailable,    ///< OCR 引擎或语言数据不可用
  ScriptError,       ///< 脚本执行错误
  InvalidArgument,   ///< 调用参数非法（越界、格式错误、空值）
};

/**
 * @brief 全部错误码的规范列表（顺序与枚举声明一致）。
 *
 * 新增错误码时必须同步本列表：测试用它遍历所有取值，保证 `to_string` 没有遗漏；
 * 长度也由测试断言，漏改会直接失败而不是悄悄少测一条分支。
 */
inline constexpr std::array<ErrorCode, 12> k_all_error_codes{
    ErrorCode::NotInitialized,    ErrorCode::ScreenUnavailable, ErrorCode::CaptureFailed,
    ErrorCode::ImageDecodeFailed, ErrorCode::TemplateInvalid,   ErrorCode::NotFound,
    ErrorCode::Timeout,           ErrorCode::InputBlocked,      ErrorCode::PermissionDenied,
    ErrorCode::OcrUnavailable,    ErrorCode::ScriptError,       ErrorCode::InvalidArgument,
};

/**
 * @brief 错误码到稳定英文标识符的映射。
 * @param code 错误码。
 * @return 形如 "NotFound" 的固定字符串；未知取值（非法转换）返回 "Unknown"。
 */
[[nodiscard]] std::string_view to_string(ErrorCode code) noexcept;

/**
 * @brief 查找失败的异常。脚本可捕获；`what()` 返回**稳定英文**消息，不做本地化。
 */
class FindFailed : public std::runtime_error
{
public:
  /**
   * @brief 构造异常并预先生成 `what()` 消息（保证 `what()` 不抛异常）。
   * @param pattern_path 目标模板路径（原样保留，便于定位）。
   * @param score 最佳匹配分数；未命中时通常低于阈值。
   * @param elapsed_ms 查找耗时（毫秒）。
   * @param search_rect 实际搜索区域。
   */
  FindFailed(std::string pattern_path, double score, int elapsed_ms, Rect search_rect);

  /**
   * @brief 目标模板路径。
   * @return 构造时传入的路径。
   */
  [[nodiscard]] const std::string& pattern_path() const noexcept;

  /**
   * @brief 最佳匹配分数。
   * @return 分数（0.0–1.0 为常规区间）。
   */
  [[nodiscard]] double score() const noexcept;

  /**
   * @brief 查找耗时。
   * @return 毫秒数。
   */
  [[nodiscard]] int elapsed_ms() const noexcept;

  /**
   * @brief 搜索矩形。
   * @return 构造时传入的区域。
   */
  [[nodiscard]] const Rect& search_rect() const noexcept;

private:
  std::string pattern_path_;
  double score_{};
  int elapsed_ms_{};
  Rect search_rect_{};
};

} // namespace visipilot
