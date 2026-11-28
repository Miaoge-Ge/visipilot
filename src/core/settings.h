/**
 * @file  settings.h
 * @brief `%APPDATA%\VisiPilot\settings.json`（format 1）的读写模型。
 */

#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace visipilot
{

/// 输入时序字段的合法下界（毫秒）。
inline constexpr int kMinInputTimingMs = 0;

/// 输入时序字段的合法上界（毫秒）；与 IDE 的 QSpinBox 上限一致。
inline constexpr int kMaxInputTimingMs = 5000;

/**
 * @brief 全量用户设置，字段与 docs/03-architecture.md §9 的 schema 一一对应。
 *
 * JSON 键名沿用上游 Settings 的拼写：
 * `format`、`MinSimilarity`、`MoveMouseDelay`、`ClickDelay`、`WaitScanRate`、
 * `AutoWaitTimeout`、`ImagePath`、`Ocr.{language,dataPath}`、`Highlight`、
 * `Hotkeys.{capture,abort}`，以及本步新增的八个毫秒级输入时序键：
 * `MouseMoveDelayMs`、`MouseClickHoldMs`、`MouseDoubleClickIntervalMs`、
 * `MousePostClickDelayMs`、`KeyPressDurationMs`、`KeyIntervalMs`、
 * `TextTypingIntervalMs`、`ScrollDelayMs`。
 *
 * @par 旧字段兼容（MoveMouseDelay / ClickDelay）
 * `move_mouse_delay` / `click_delay` 是上游的**秒**字段，保留为兼容读写：
 * - 读盘时若存在新的 `MouseMoveDelayMs` / `MousePostClickDelayMs`，它们优先，
 *   旧字段只做普通 round-trip，不再影响实际时序；
 * - 若新键缺失而旧键存在，则把旧秒值迁移成毫秒
 *   （`round(seconds * 1000)`，再按 0–5000 钳制）：`MoveMouseDelay` → 鼠标移动前等待，
 *   `ClickDelay` → 点击后等待；
 * - 写盘时新旧键都写，旧版本程序仍能读到秒值，新版本以毫秒键为准。
 *
 * 因此 `Settings{}` 的旧默认（0.5 s / 0.0 s）与新默认（250 ms / 20 ms）并不相等，
 * 这是有意为之：旧字段只是兼容镜像，`InputTiming`（automation.h）始终取毫秒字段。
 *
 * @par extra
 * 读盘时不认识的键（含 `Ocr`/`Hotkeys` 里不认识的子键）原样保存在 extra 中，
 * 写盘时先铺 extra 再覆盖已知键，因此旧版本 / 未来版本的键不会因一次保存而丢失。
 */
struct Settings
{
  double min_similarity = 0.7;

  /// @brief 旧版"移动前等待"，单位秒；仅兼容读写，实际时序用 mouse_move_delay_ms。
  double move_mouse_delay = 0.5;

  /// @brief 旧版"点击后等待"，单位秒；仅兼容读写，实际时序用 mouse_post_click_delay_ms。
  double click_delay = 0.0;

  double wait_scan_rate = 3.0;
  double auto_wait_timeout = 3.0;
  std::vector<std::string> image_path;
  std::string ocr_language = "eng";
  std::string ocr_data_path;
  bool highlight = true;
  std::string hotkey_capture = "Alt+Shift+2";
  std::string hotkey_abort = "Alt+Shift+C";

  // ---------------------------------------------------------------- 输入时序（毫秒）
  //
  // 全部为毫秒整数，合法区间 [kMinInputTimingMs, kMaxInputTimingMs]；读盘越界按边界
  // 钳制并记 warning（与 MinSimilarity 的策略一致，load_settings 从不失败）。默认值
  // 与 docs 的"合理默认"一致：移动前 250 ms、按下保持 40 ms、双击间隔 120 ms、
  // 点击后 20 ms、按键保持 30 ms、键间隔 20 ms、逐字符 10 ms、滚动前 50 ms。

  /// @brief 鼠标移动前等待（毫秒）。
  int mouse_move_delay_ms = 250;

  /// @brief 鼠标按下到抬起的保持时长（毫秒）。
  int mouse_click_hold_ms = 40;

  /// @brief 双击两次按下之间的间隔（毫秒）。
  int mouse_double_click_interval_ms = 120;

  /// @brief 点击完成后的等待（毫秒）。
  int mouse_post_click_delay_ms = 20;

  /// @brief 每个键按下到抬起的保持时长（毫秒）。
  int key_press_duration_ms = 30;

  /// @brief 组合键/连续按键之间的间隔（毫秒）。
  int key_interval_ms = 20;

  /// @brief 逐字符文本输入的字符间隔（毫秒）。
  int text_typing_interval_ms = 10;

  /// @brief 滚动前的等待（毫秒）。
  int scroll_delay_ms = 50;

  /// 未识别的 JSON 键（对象形态），用于前向/后向兼容。
  nlohmann::json extra = nlohmann::json::object();

  bool operator==(const Settings&) const = default;
};

/**
 * @brief load_settings() 的结果。
 *
 * - `ok == true`：读取成功，或文件不存在（此时 settings 全为默认值）；
 * - `ok == false`：文件存在但无法读取 / 解析不是 JSON 对象，`error` 给出英文原因，
 *   settings 仍是可用的默认值（调用方可以"报错但继续跑"）。
 *
 * 所有越界 / 类型不符的问题都不会失败，只记入 warnings 并按默认值或边界值处理。
 */
struct SettingsLoadResult
{
  Settings settings;
  std::vector<std::string> warnings;
  bool ok = false;
  std::string error;
};

/**
 * @brief 读取设置文件。
 *
 * 文件不存在 → `ok = true` + 默认值（首次启动的正常路径）。
 * 损坏 JSON → `ok = false` + error，绝不抛异常。
 * 只写部分字段 → 缺失字段取默认值。
 * 未知键 → 保留在 `settings.extra`。
 *
 * @param file settings.json 路径。
 * @return 结果，见 SettingsLoadResult。
 */
[[nodiscard]] SettingsLoadResult load_settings(const std::filesystem::path& file);

/**
 * @brief 写回设置文件（UTF-8、两空格缩进、`format: 1`）。
 *
 * 父目录不存在时自动创建；写入失败（目标不可写、目标是目录、磁盘错误等）返回 false，
 * 并（若 error 非空）写入英文错误说明。
 *
 * @param file     settings.json 路径。
 * @param settings 待写入的设置。
 * @param error    可选输出参数，失败时写入原因；可为 nullptr。
 * @return 写入成功返回 true。
 */
bool save_settings(const std::filesystem::path& file, const Settings& settings, std::string* error);

} // namespace visipilot
