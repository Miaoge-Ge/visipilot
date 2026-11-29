/**
 * @file  win32_input.cpp
 * @brief `Win32InputSink` 与 UTF-8 → UTF-16 转换的实现。
 *
 * 注入的每一处都检查 `SendInput` 的返回值：它返回**实际插入的事件数**，插入失败
 * （最常见的原因是前台窗口的完整性级别更高，UIPI 丢弃注入）时返回 0 并设置
 * `GetLastError()`。这里把"少于请求数"一律翻译成 `InputBlocked`，detail 带上 Win32
 * 错误码——架构 §8 要求"检测并返回 InputBlocked，不静默失败"。
 */

#include <cstring>
#include "platform/win32/input/win32_input.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace visipilot::platform
{
namespace
{

/**
 * @brief 非法 UTF-8 的错误说明。
 * @param last_error `MultiByteToWideChar` 之后立刻读到的 Win32 错误码。
 * @return 面向开发者的英文 detail（不做本地化）。
 */
std::string invalid_utf8_detail(DWORD last_error)
{
  return "text is not valid UTF-8 (MultiByteToWideChar failed, GetLastError=" +
         std::to_string(last_error) + ")";
}

/**
 * @brief 注入失败的错误说明。
 *
 * `GetLastError()` 只在 `SendInput` 之后、且确实失败时才有意义；调用点保证这一点。
 *
 * @param phase 失败发生的位置（`text`/`key down`/`key up`），便于日志区分。
 * @return 面向开发者的英文 detail。
 */
std::string send_failure_detail(const char* phase)
{
  return std::string(phase) +
         ": SendInput did not insert the event (GetLastError=" + std::to_string(::GetLastError()) +
         "); the foreground window may run at a higher integrity level";
}

} // namespace

Result<std::u16string> utf8_to_utf16(std::string_view utf8)
{
  if (utf8.empty())
  {
    return std::u16string{};
  }

  // 防御性上界：MultiByteToWideChar 的长度参数是 int，超长输入在转换前就拒绝，避免
  // 静默截断。2 GiB 的文本不可能来自编辑器或脚本。
  if (utf8.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
  {
    return Error{ErrorCode::InvalidArgument, "text is too long to convert"};
  }

  const int length = static_cast<int>(utf8.size());

  // 第一趟只问长度；MB_ERR_INVALID_CHARS 让非法序列在这里就失败，而不是被替换成 U+FFFD
  // 打进目标窗口。
  const int units =
      ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), length, nullptr, 0);
  if (units <= 0)
  {
    return Error{ErrorCode::InvalidArgument, invalid_utf8_detail(::GetLastError())};
  }

  std::wstring wide(static_cast<std::size_t>(units), L'\0');
  const int written =
      ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), length, wide.data(), units);
  if (written != units)
  {
    // 两趟之间输入不变，理论上不会走到这里；仍然显式失败，避免把尾部 NUL 当字符发出去。
    return Error{ErrorCode::InvalidArgument, invalid_utf8_detail(::GetLastError())};
  }

  // wchar_t 在 Windows 上是 16 位；逐码元转换而非 reinterpret_cast，保持类型清晰。
  std::u16string result;
  result.reserve(wide.size());
  for (const wchar_t unit : wide)
  {
    result.push_back(static_cast<char16_t>(unit));
  }
  return result;
}

Win32InputSink::Win32InputSink() : Win32InputSink(&::SendInput)
{
}

Win32InputSink::Win32InputSink(SendInputFn send_input) noexcept
    : send_input_(send_input != nullptr ? send_input : &::SendInput)
{
}

Result<void> Win32InputSink::text(std::string_view utf8)
{
  if (utf8.empty())
  {
    return {};
  }

  // 先整段转换再注入：非法字节不会留下"前半段已经打进去"的副作用。
  const Result<std::u16string> utf16 = utf8_to_utf16(utf8);
  if (!utf16)
  {
    return utf16.error();
  }

  for (const char16_t unit : utf16.value())
  {
    // down/up 放在同一次 SendInput 里：一个码元的按下与抬起要么都进队列，要么都不进，
    // 不会因为第二条失败而留下一个按住的字符键。
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = 0;
    inputs[0].ki.wScan = static_cast<WORD>(unit);
    inputs[0].ki.dwFlags = KEYEVENTF_UNICODE;

    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 0;
    inputs[1].ki.wScan = static_cast<WORD>(unit);
    inputs[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;

    const UINT sent = send_input_(2, inputs, static_cast<int>(sizeof(INPUT)));
    if (sent != 2U)
    {
      // 已经送出的字符无法收回；这里只能把"没送完"如实上报。
      return Error{ErrorCode::InputBlocked, send_failure_detail("text")};
    }
  }

  return {};
}

Result<void> Win32InputSink::paste(std::string_view utf8)
{
  if (utf8.empty()) return {};
  if (utf8.find('\0') != utf8.npos) return Error{ErrorCode::InvalidArgument, "clipboard text contains NUL"};
  const auto wide = utf8_to_utf16(utf8);
  if (!wide) return wide.error();
  const auto bytes = (wide.value().size() + 1) * sizeof(char16_t);
  const auto memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (!memory) return Error{ErrorCode::InputBlocked, "cannot allocate clipboard text"};
  void* data = GlobalLock(memory);
  if (!data)
  {
    GlobalFree(memory);
    return Error{ErrorCode::InputBlocked, "cannot lock clipboard text"};
  }
  std::memcpy(data, wide.value().c_str(), bytes);
  GlobalUnlock(memory);
  const HWND owner = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
  bool published = false;
  if (owner && OpenClipboard(owner))
  {
    published = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
    CloseClipboard();
  }
  if (owner) DestroyWindow(owner);
  if (!published)
  {
    GlobalFree(memory);
    return Error{ErrorCode::InputBlocked, "cannot write Windows clipboard"};
  }
  return key(KeyCombo{{"CTRL", "V"}});
}

Result<void> Win32InputSink::key(const KeyCombo& combo)
{
  const Result<ParsedCombo> parsed = parse_combo(combo);
  if (!parsed)
  {
    return parsed.error();
  }

  // `pressed` 记录本次真正按下的键：已经由 key_down 按住的键不在其中，因此不会被本次
  // key() 顺手松开。
  std::vector<WORD> pressed;
  const Result<void> down = press(parsed.value(), pressed);
  if (!down)
  {
    return down; // press 已经回滚，这里不再重复 release。
  }

  return release(pressed);
}

Result<void> Win32InputSink::key_down(const KeyCombo& combo)
{
  const Result<ParsedCombo> parsed = parse_combo(combo);
  if (!parsed)
  {
    return parsed.error();
  }

  std::vector<WORD> pressed;
  return press(parsed.value(), pressed);
}

Result<void> Win32InputSink::key_up(const KeyCombo& combo)
{
  const Result<ParsedCombo> parsed = parse_combo(combo);
  if (!parsed)
  {
    return parsed.error();
  }

  return release(parsed.value().vk);
}

std::size_t Win32InputSink::held_count() const noexcept
{
  return held_.size();
}

Result<void> Win32InputSink::press(const ParsedCombo& combo, std::vector<WORD>& pressed)
{
  for (const WORD vk : combo.vk)
  {
    if (is_held(vk))
    {
      continue;
    }

    const Result<void> result = send_key(vk, false);
    if (!result)
    {
      // 回滚本次已经按下的键：key_down 失败后调用方通常直接放弃，若不抬起就会把
      // Ctrl/Shift 留在按下状态，后续输入全被当成组合键。
      (void)release(pressed);
      return result;
    }

    held_.push_back(vk);
    pressed.push_back(vk);
  }

  return {};
}

Result<void> Win32InputSink::release(const std::vector<WORD>& vks)
{
  // 逆序：主键先抬起，再抬起为它按住的修饰键（与按下顺序严格相反）。
  for (auto it = vks.rbegin(); it != vks.rend(); ++it)
  {
    const WORD vk = *it;
    const auto held = std::find(held_.begin(), held_.end(), vk);
    if (held == held_.end())
    {
      continue; // 幂等：不是本对象按下的键不去动它。
    }

    const Result<void> result = send_key(vk, true);
    if (!result)
    {
      // 保留 held_ 里的记录：调用方可以重试 key_up，而不是永远丢掉"这个键还没抬起"。
      return result;
    }

    held_.erase(held);
  }

  return {};
}

Result<void> Win32InputSink::send_key(WORD vk, bool up)
{
  INPUT input{};
  input.type = INPUT_KEYBOARD;
  input.ki.wVk = vk;
  // 带扫描码注入：按原始扫描码判键的程序（DirectInput、远程桌面）才认得出来。
  input.ki.wScan = scan_from_vk(vk).value_or(0);

  DWORD flags = up ? KEYEVENTF_KEYUP : 0U;
  if (vk_needs_extended_flag(vk))
  {
    flags |= KEYEVENTF_EXTENDEDKEY;
  }
  input.ki.dwFlags = flags;

  const UINT sent = send_input_(1, &input, static_cast<int>(sizeof(INPUT)));
  if (sent != 1U)
  {
    return Error{ErrorCode::InputBlocked, send_failure_detail(up ? "key up" : "key down")};
  }

  return {};
}

bool Win32InputSink::is_held(WORD vk) const noexcept
{
  return std::find(held_.begin(), held_.end(), vk) != held_.end();
}

} // namespace visipilot::platform
