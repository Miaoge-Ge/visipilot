/**
 * @file  input_test.cpp
 * @brief Step 7 的真实桌面集成测试：向带 `Edit` 控件的 Win32 窗口注入文本与 `Ctrl+A`。
 *
 * 运行方式（docs/07-implementation-plan.md §0.4）：
 * @code
 * $env:VISIPILOT_IT=1; ctest --test-dir build/win32input --output-on-failure
 * @endcode
 * 未设置 `VISIPILOT_IT=1` 时两个用例都用 Catch2 `SKIP` 跳过：CI 与无桌面会话不应该因为
 * "没有键盘焦点"而变红。桌面存在但拿不到前台（远程会话断连、锁屏、UAC 安全桌面、
 * 别的进程抢焦点）同样 SKIP——这些都不是被测实现的缺陷。
 *
 * 为什么必须在**真实**桌面跑：`SendInput` 的成败取决于前台窗口的完整性级别与输入
 * 桌面（UIPI、Winlogon），替身只能证明"我们发出了什么事件"，不能证明"目标控件收到了
 * 正确的字符"。这里的断言只看控件状态（`GetWindowTextW`、`EM_GETSEL`），与被测代码
 * 的内部实现无关。
 *
 * 安全边界：测试窗口是本进程创建的普通顶层窗口；不装钩子、不改键盘布局、不往别的
 * 进程窗口发消息。结束时恢复测试前的前台窗口并销毁自己的窗口，避免把焦点/输入留在
 * 测试窗口上。
 */

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <string_view>

// 与 vk_table.h 相同的收紧：本文件只需要窗口与输入相关的声明。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <catch2/catch_test_macros.hpp>

#include "core/errors.h"
#include "core/result.h"
#include "platform/backend.h"
#include "platform/win32/input/win32_input.h"

namespace
{

using visipilot::ErrorCode;
using visipilot::Result;
using visipilot::platform::KeyCombo;
using visipilot::platform::Win32InputSink;

/// 测试窗口的类名；同一进程里的多个用例复用同一个窗口类。
constexpr const wchar_t* kWindowClass = L"VisiPilotInputIntegrationTest";

/// 等待输入落到目标控件上的上限；正常桌面 100 ms 内就完成，3 s 只是防抖。
constexpr std::chrono::milliseconds kInputTimeout{3000};

/// `VISIPILOT_IT` 的约定取值：只有精确等于 `"1"` 才跑真实桌面用例。
bool integration_enabled()
{
  const char* value = std::getenv("VISIPILOT_IT");
  return value != nullptr && std::string_view(value) == "1";
}

/**
 * @brief 当前是否有一个可注入的输入桌面。
 *
 * 锁屏/UAC/Winlogon 时 `OpenInputDesktop` 要么失败，要么拿到的是用户看不见的桌面；
 * 这种情况下注入会"成功"但落在别处，测试必须跳过而不是给出假通过。
 */
bool input_desktop_available()
{
  const HDESK desktop = ::OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (desktop == nullptr)
  {
    return false;
  }
  ::CloseDesktop(desktop);
  return true;
}

/**
 * @brief 在 `budget` 时间内抽干本线程的消息队列。
 *
 * `SendInput` 只是把输入放进系统队列，`Edit` 控件要收到 WM_CHAR 必须有人
 * `PeekMessage`/`DispatchMessage`；Catch2 的主循环不会替我们做这件事。
 *
 * @param budget 最长泵消息时间。
 */
void pump_messages(std::chrono::milliseconds budget)
{
  const auto deadline = std::chrono::steady_clock::now() + budget;
  MSG message{};

  for (;;)
  {
    while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0)
    {
      ::TranslateMessage(&message);
      ::DispatchMessageW(&message);
    }

    if (std::chrono::steady_clock::now() >= deadline)
    {
      return;
    }
    ::Sleep(1);
  }
}

/**
 * @brief 读回 Edit 控件的文本（UTF-16 码元）。
 * @param edit 控件句柄。
 * @return 控件当前文本；读取失败时返回空串。
 */
std::wstring read_text(HWND edit)
{
  const int length = ::GetWindowTextLengthW(edit);
  if (length <= 0)
  {
    return {};
  }

  // 多留一个位置给结尾的 NUL，再按实际拷贝长度收缩。
  std::wstring text(static_cast<std::size_t>(length) + 1U, L'\0');
  const int copied = ::GetWindowTextW(edit, text.data(), static_cast<int>(text.size()));
  if (copied <= 0)
  {
    return {};
  }
  text.resize(static_cast<std::size_t>(copied));
  return text;
}

/**
 * @brief 轮询等待控件文本变成期望值。
 * @param edit 控件句柄。
 * @param expected 期望文本。
 * @param timeout 超时。
 * @return 在超时前相等返回 true。
 */
bool wait_for_text(HWND edit, std::wstring_view expected, std::chrono::milliseconds timeout)
{
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  for (;;)
  {
    pump_messages(std::chrono::milliseconds(10));
    if (read_text(edit) == expected)
    {
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
    {
      return false;
    }
  }
}

/**
 * @brief 读出 Edit 的当前选中区间（`EM_GETSEL`）。
 *
 * 指针形式而不是返回值打包：打包形式只有 16 位，长文本会截断；同一进程内传指针是
 * `EM_GETSEL` 明确支持的用法。
 *
 * @param edit 控件句柄。
 * @param start 输出：选区起点（字符位置）。
 * @param end 输出：选区终点（不含）。
 * @return 消息返回值（打包的起止位置），仅用于诊断。
 */
DWORD read_selection(HWND edit, DWORD& start, DWORD& end)
{
  start = 0;
  end = 0;
  const DWORD packed = static_cast<DWORD>(::SendMessageW(
      edit, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end)));
  return packed;
}

/**
 * @brief 轮询等待选中区间变成期望值。
 * @param edit 控件句柄。
 * @param expected_start 期望起点。
 * @param expected_end 期望终点。
 * @param timeout 超时。
 * @return 在超时前相等返回 true。
 */
bool wait_for_selection(HWND edit, DWORD expected_start, DWORD expected_end,
                        std::chrono::milliseconds timeout)
{
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  for (;;)
  {
    pump_messages(std::chrono::milliseconds(10));
    DWORD start = 0;
    DWORD end = 0;
    (void)read_selection(edit, start, end);
    if (start == expected_start && end == expected_end)
    {
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline)
    {
      return false;
    }
  }
}

/**
 * @brief 把 UTF-16 转成 UTF-8，只用于失败信息（Catch2 的 INFO 打印窄字符串）。
 * @param text 源文本。
 * @return UTF-8 字节；转换失败时返回占位说明。
 */
std::string to_utf8(std::wstring_view text)
{
  if (text.empty())
  {
    return {};
  }

  const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
  if (size <= 0)
  {
    return "<unconvertible>";
  }

  std::string out(static_cast<std::size_t>(size), '\0');
  const int written = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                            out.data(), size, nullptr, nullptr);
  if (written != size)
  {
    return "<unconvertible>";
  }
  return out;
}

/// 把 `u8"..."` 字面量转成接口收的 UTF-8 字节视图。
std::string_view utf8_view(std::u8string_view text)
{
  return std::string_view(reinterpret_cast<const char*>(text.data()), text.size());
}

/**
 * @brief 拿前台（必要时用 `AttachThreadInput` 兜底），并把焦点交给 Edit 控件。
 * @param window 顶层窗口。
 * @param edit 子控件。
 * @return 拿到前台且焦点在控件上时返回 true。
 */
bool force_foreground(HWND window, HWND edit)
{
  if (::GetForegroundWindow() != window)
  {
    // SetForegroundWindow 对非前台进程会被系统拒绝。把本线程挂到当前前台线程的输入
    // 队列上再调用是文档给出的兜底（架构 §11 "前台切换失败时用 AttachThreadInput"）。
    const HWND foreground = ::GetForegroundWindow();
    const DWORD foreground_thread =
        foreground != nullptr ? ::GetWindowThreadProcessId(foreground, nullptr) : 0;
    const DWORD self_thread = ::GetCurrentThreadId();
    const bool attached = foreground_thread != 0 && foreground_thread != self_thread &&
                          ::AttachThreadInput(self_thread, foreground_thread, TRUE) != 0;

    ::SetForegroundWindow(window);
    ::BringWindowToTop(window);
    ::SetActiveWindow(window);

    if (attached)
    {
      ::AttachThreadInput(self_thread, foreground_thread, FALSE);
    }
  }

  ::SetFocus(edit);
  pump_messages(std::chrono::milliseconds(30));

  return ::GetForegroundWindow() == window && ::GetFocus() == edit;
}

/**
 * @brief 一个带单行 `Edit` 控件的最小真窗口，RAII 负责清理与恢复前台。
 *
 * 不写自定义窗口过程（用 `DefWindowProcW`）：本测试只关心"输入有没有进控件"，任何
 * 自绘/消息处理都会引入与被测代码无关的变量。
 */
class TestWindow
{
public:
  TestWindow()
  {
    previous_foreground_ = ::GetForegroundWindow();
    const HINSTANCE instance = ::GetModuleHandleW(nullptr);

    WNDCLASSEXW description{};
    description.cbSize = sizeof(description);
    description.lpfnWndProc = &::DefWindowProcW;
    description.hInstance = instance;
    description.lpszClassName = kWindowClass;
    // 类已存在（第二个用例）时 RegisterClassExW 返回 0，忽略即可。
    (void)::RegisterClassExW(&description);

    window_ = ::CreateWindowExW(0, kWindowClass, L"VisiPilot input integration test",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 480, 140,
                                nullptr, nullptr, instance, nullptr);
    if (window_ == nullptr)
    {
      return;
    }

    edit_ = ::CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                              WS_CHILD | WS_VISIBLE | ES_LEFT | ES_AUTOHSCROLL, 10, 10, 440, 28,
                              window_, nullptr, instance, nullptr);
    if (edit_ == nullptr)
    {
      return;
    }

    ::ShowWindow(window_, SW_SHOW);
    ::UpdateWindow(window_);
    pump_messages(std::chrono::milliseconds(50));
    focused_ = force_foreground(window_, edit_);
  }

  ~TestWindow()
  {
    if (window_ != nullptr)
    {
      ::DestroyWindow(window_);
    }
    if (previous_foreground_ != nullptr && ::IsWindow(previous_foreground_) != 0)
    {
      ::SetForegroundWindow(previous_foreground_);
    }
    window_ = nullptr;
    edit_ = nullptr;
    pump_messages(std::chrono::milliseconds(20));
  }

  TestWindow(const TestWindow&) = delete;
  TestWindow& operator=(const TestWindow&) = delete;
  TestWindow(TestWindow&&) = delete;
  TestWindow& operator=(TestWindow&&) = delete;

  [[nodiscard]] HWND window() const noexcept
  {
    return window_;
  }

  [[nodiscard]] HWND edit() const noexcept
  {
    return edit_;
  }

  /// @brief 构造时是否成功拿到前台并把焦点放到 Edit 上。
  [[nodiscard]] bool focused() const noexcept
  {
    return focused_;
  }

private:
  HWND window_ = nullptr;
  HWND edit_ = nullptr;
  HWND previous_foreground_ = nullptr;
  bool focused_ = false;
};

} // namespace

TEST_CASE("IT input: text() types Chinese and emoji into a real Edit control", "[integration][input]")
{
  if (!integration_enabled())
  {
    SKIP("set VISIPILOT_IT=1 to run integration tests that inject real keyboard input");
  }
  if (!input_desktop_available())
  {
    SKIP("no interactive input desktop (session locked or secure desktop active)");
  }

  TestWindow window;
  if (window.window() == nullptr || window.edit() == nullptr)
  {
    SKIP("cannot create a Win32 window on this desktop");
  }
  if (!window.focused())
  {
    SKIP("cannot bring the test window to the foreground; desktop is not interactive");
  }

  // 期望值用显式码元写出，不借助被测的转换函数：中(4E2D) 文(6587) 🙂(D83D DE42)。
  const std::wstring expected{L'\u4E2D', L'\u6587', static_cast<wchar_t>(0xD83D),
                              static_cast<wchar_t>(0xDE42)};

  Win32InputSink sink;
  const Result<void> typed = sink.text(utf8_view(u8"中文🙂"));
  if (!typed)
  {
    if (typed.error().code == ErrorCode::InputBlocked)
    {
      SKIP("injection blocked by UIPI (" << typed.error().detail << ")");
    }
    INFO("text() failed: " << typed.error().detail);
    REQUIRE(typed.has_value());
  }

  const bool matched = wait_for_text(window.edit(), expected, kInputTimeout);
  const std::wstring actual = read_text(window.edit());
  INFO("edit control holds: '" << to_utf8(actual) << "' (" << actual.size() << " UTF-16 units)");
  REQUIRE(matched);
  REQUIRE(actual == expected);
  REQUIRE(sink.held_count() == 0U);
}

TEST_CASE("IT input: key(Ctrl+A) selects all in a real Edit control", "[integration][input]")
{
  if (!integration_enabled())
  {
    SKIP("set VISIPILOT_IT=1 to run integration tests that inject real keyboard input");
  }
  if (!input_desktop_available())
  {
    SKIP("no interactive input desktop (session locked or secure desktop active)");
  }

  TestWindow window;
  if (window.window() == nullptr || window.edit() == nullptr)
  {
    SKIP("cannot create a Win32 window on this desktop");
  }
  if (!window.focused())
  {
    SKIP("cannot bring the test window to the foreground; desktop is not interactive");
  }

  // 用 SetWindowTextW 直接铺内容，把变量限制在"组合键是否生效"；再把光标放到末尾，
  // 这样 Ctrl+A 前后有可观察的差异（起点从末尾变成 0）。
  const std::wstring content = L"hello visipilot";
  REQUIRE(::SetWindowTextW(window.edit(), content.c_str()) != 0);
  ::SendMessageW(window.edit(), EM_SETSEL, static_cast<WPARAM>(content.size()),
                 static_cast<LPARAM>(content.size()));
  pump_messages(std::chrono::milliseconds(30));
  REQUIRE(read_text(window.edit()) == content);
  REQUIRE(::GetFocus() == window.edit());

  Win32InputSink sink;
  const Result<void> pressed = sink.key(KeyCombo{{"Ctrl", "A"}});
  if (!pressed)
  {
    if (pressed.error().code == ErrorCode::InputBlocked)
    {
      SKIP("injection blocked by UIPI (" << pressed.error().detail << ")");
    }
    INFO("key() failed: " << pressed.error().detail);
    REQUIRE(pressed.has_value());
  }

  const bool selected =
      wait_for_selection(window.edit(), 0, static_cast<DWORD>(content.size()), kInputTimeout);
  DWORD start = 0;
  DWORD end = 0;
  (void)read_selection(window.edit(), start, end);
  INFO("selection after Ctrl+A: [" << start << ", " << end << ")");
  REQUIRE(selected);
  REQUIRE(start == 0U);
  REQUIRE(end == static_cast<DWORD>(content.size()));

  // 组合键必须干净收尾：Ctrl/A 都不能留在按下状态。
  REQUIRE(sink.held_count() == 0U);
}
