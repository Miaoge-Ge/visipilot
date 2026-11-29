/**
 * @file  win32_input.h
 * @brief `InputSink` 的 Win32 实现：UTF-16 文本注入与 VK+扫描码组合键。
 *
 * 架构 §11 的选择在这里落地：文本走 `SendInput` + `KEYEVENTF_UNICODE`（中文/emoji
 * 不依赖输入法、不依赖键盘布局），组合键走 VK + `MapVirtualKeyW` 扫描码。两条路径都
 * **不改**系统键盘布局、**不**安装全局钩子、**不**碰安全桌面（UAC/Winlogon）：安全
 * 桌面根本收不到本进程的注入，`SendInput` 返回 0 而 `GetLastError()` 是
 * `ERROR_ACCESS_DENIED`，这里统一翻译成 `InputBlocked`（架构 §8）。
 *
 * 失败一律走 `Result`，不抛异常（`backend.h` 的约定）。
 *
 * 键的"按下"状态：`key_down`/`key_up` 需要内部记住哪些键是本对象按下的，才能做到
 * 重复调用幂等（再按一次不会发出第二个 keydown，再抬一次也不会送多余的 keyup）。
 * 代价与边界：
 * - **进程退出不保证清理**：如果调用方 `key_down("Ctrl")` 后崩溃，系统仍认为 Ctrl 处于
 *   按下状态，直到用户物理按一下/松一下或另一次注入抬起它。本层不注册 `atexit`、不装
 *   钩子去兜底（那会引入全局状态与安全面）；需要兜底的调用方应在异常路径显式
 *   `key_up`，`AutomationActor`（Step 8）负责这条清理路径；
 * - **只处理本对象按下的键**：别的进程注入或用户自己按住的键不在 `held_` 里，
 *   `key_up` 遇到它们直接跳过——这不是"漏发"，而是不去干扰不归自己管的按键状态。
 *
 * 线程模型：与 `backend.h` 一致，只由 AutomationActor 串行调用，内部不加锁。
 */
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "platform/backend.h"
#include "platform/win32/input/key_combo.h"
#include "platform/win32/input/vk_table.h"

namespace visipilot::platform
{

/**
 * @brief UTF-8 → UTF-16（含代理对）的严格转换。
 *
 * 独立成纯函数是为了让转换的每个分支都能在**无桌面**环境下单测：`text()` 的难点不在
 * `SendInput`，而在"非法 UTF-8 不能送半截"。实现用
 * `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS)`，因此拒绝：过长编码、孤立
 * 续字节、截断的多字节序列、以 UTF-8 编码的代理对（CESU-8）、以及 `0xFF` 一类非法
 * 起始字节。Windows 的 `wchar_t` 是 16 位，U+10000 以上（emoji）自然得到两个码元。
 *
 * @param utf8 源字节；空串是合法输入，返回空串。
 * @return 成功时返回 UTF-16 码元序列；非法 UTF-8 返回 `InvalidArgument`（不返回部分结果）。
 */
[[nodiscard]] Result<std::u16string> utf8_to_utf16(std::string_view utf8);

/**
 * @brief Win32 键盘/文本注入后端。
 *
 * 默认构造使用系统的 `SendInput`；另一个构造函数把注入函数换成替身，用来在单元测试里
 * 覆盖"注入失败 → `InputBlocked`"、"部分按下后回滚"、"重复 `key_down` 幂等"这些**无法
 * 在真实桌面上可靠复现**的分支（真实失败需要更高完整性级别的前台窗口）。替身与真实
 * `SendInput` 同签名，因此测试覆盖的调用序列就是线上会发出的序列。
 */
class Win32InputSink final : public InputSink
{
public:
  /// 与 `::SendInput` 同签名；返回实际插入的事件数（1 或 2 表示成功）。
  using SendInputFn = UINT(WINAPI*)(UINT, LPINPUT, int);

  /// @brief 使用系统 `::SendInput`。
  Win32InputSink();

  /**
   * @brief 使用指定的注入函数。
   * @param send_input 注入函数；传 `nullptr` 等价于系统 `::SendInput`。
   */
  explicit Win32InputSink(SendInputFn send_input) noexcept;

  /**
   * @brief 输入一段 UTF-8 文本。
   *
   * 先整段校验并转换成 UTF-16，再逐码元发送（每个码元一次 `SendInput`，同一次调用里
   * 含 down/up 两条事件）。因此非法 UTF-8 不会留下"前半段已经打进去"的副作用。
   *
   * @param utf8 文本；空串直接成功（不调用 `SendInput`）。
   * @return 成功为空；非法 UTF-8 返回 `InvalidArgument`；注入被拦返回 `InputBlocked`。
   */
  Result<void> text(std::string_view utf8) override;
  Result<void> paste(std::string_view utf8) override;

  /**
   * @brief 敲一下组合键：修饰键按下 → 主键按下 → 主键抬起 → 修饰键逆序抬起。
   *
   * 只抬起本次真正按下的键：若某个键已由先前的 `key_down` 按住，本调用不会替调用方
   * 松开它。
   *
   * @param combo 字符串组合键（解析规则见 `key_combo.h`）。
   * @return 成功为空；解析失败返回 `InvalidArgument`；任一步注入失败返回 `InputBlocked`，
   *         且失败前已按下的键会被尽力抬起，不留悬挂按键。
   */
  Result<void> key(const KeyCombo& combo) override;

  /**
   * @brief 按下组合键但不抬起（长按修饰键等）。
   *
   * 幂等：已在 `held` 集合里的键不会重复发送 keydown。
   *
   * @param combo 组合键；允许只有修饰键。
   * @return 同上；失败时本次已按下的键会被回滚抬起。
   */
  Result<void> key_down(const KeyCombo& combo) override;

  /**
   * @brief 抬起组合键（按解析顺序的逆序）。
   *
   * 幂等：不在 `held` 集合里的键直接跳过。因此先 `key_up` 再 `key_up` 不会发出多余的
   * keyup，也不会去抬别人按住的键。
   *
   * @param combo 组合键；允许只有修饰键。
   * @return 成功为空；解析失败返回 `InvalidArgument`；注入失败返回 `InputBlocked`。
   */
  Result<void> key_up(const KeyCombo& combo) override;

  /**
   * @brief 当前被本对象按住的键数。
   *
   * 只用于诊断与测试（断言 `key()` 之后没有残留、失败回滚后归零）；业务代码不应依赖
   * 它做流程判断。
   */
  [[nodiscard]] std::size_t held_count() const noexcept;

private:
  /// 按下 `combo` 中尚未按下的键；`pressed` 追加本次真正按下的键（按下顺序）。
  Result<void> press(const ParsedCombo& combo, std::vector<WORD>& pressed);

  /// 逆序抬起 `vks` 中被本对象按住的键；未按住的跳过。
  Result<void> release(const std::vector<WORD>& vks);

  /// 发送一条 keydown/keyup；返回非 1 时翻译成 `InputBlocked`。
  Result<void> send_key(WORD vk, bool up);

  /// @brief 该 VK 是否在 `held` 集合里。
  [[nodiscard]] bool is_held(WORD vk) const noexcept;

  SendInputFn send_input_;
  std::vector<WORD> held_;
};

} // namespace visipilot::platform
