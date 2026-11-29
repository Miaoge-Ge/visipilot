/**
 * @file  fake_backend.h
 * @brief 假后端：不触碰真实桌面的 ScreenBackend / InputSink / IpcLock 实现。
 *
 * 用途（docs/07-implementation-plan.md Step 5）：让核心逻辑在无桌面环境下可测。
 * Step 8（Actor）、9（Finder）、11（Region）的测试都通过本文件注入"下一次捕获的
 * 画面"与"下一次捕获的失败"，再断言动作事件序列，因此这里的关键不是仿真度，
 * 而是**确定性**与**可观察性**：
 * - 捕获：`set_next_capture()` 放一张图，之后每次 `capture()` 都返回它的拷贝
 *   （不消费，便于"等待循环里连续抓帧"的测试）；`fail_next_capture()` 注入一次
 *   失败（消费一次），两者可以同时存在——失败的优先级更高；
 * - 鼠标：`move_to`/`button`/`mouse_down`/`mouse_up`/`scroll` 按调用顺序追加到
 *   `events()`；`mouse_down`/`mouse_up` 分别记 `MouseDownEvent`/`MouseUpEvent`，
 *   因此 `AutomationActor::click` 的两个按下/抬起对可以逐条断言（含双击的两组）。
 *   每条事件在 `event_times()` 里有对应的时间戳，用来验证双击间隔、保持时长等
 *   时序而不必依赖被测代码的返回值；
 * - 键盘：`text`/`key`/`key_down`/`key_up` 各成一种事件，顺序即调用顺序；
 * - 互斥：记录 lock/unlock 次数与当前状态，`fail_next_lock()` 可注入获取失败，
 *   用来覆盖 ScopedIpcLock 的失败分支。
 *
 * 假后端**不**做真实后端的校验：`capture(area)` 忽略请求区域、不校验显示器范围、
 * `click` 的 count 由 actor 校验。仿真度会带来"测试通过但真实后端拒绝"的假象，
 * 这里宁可保持最少逻辑——后续步骤需要更真实的行为时再按需加钩子。
 *
 * 事件类型是 `std::variant` 的公开成员类型，测试可以用 `std::get<ButtonEvent>(...)`
 * 取值，也可以直接与构造好的事件比较（全部有 `operator==`）。
 */
#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "core/image.h"
#include "platform/backend.h"

namespace visipilot::platform
{

/// 一次 `move_to` 调用。
struct MoveEvent
{
  Point to{};

  bool operator==(const MoveEvent&) const = default;
};

/// 一次 `button` 调用（复合点击）。
struct ButtonEvent
{
  Point at{};
  MouseButton button{MouseButton::left};
  int count = 0;

  bool operator==(const ButtonEvent&) const = default;
};

/// 一次 `mouse_down` 调用。
struct MouseDownEvent
{
  Point at{};
  MouseButton button{MouseButton::left};

  bool operator==(const MouseDownEvent&) const = default;
};

/// 一次 `mouse_up` 调用。
struct MouseUpEvent
{
  Point at{};
  MouseButton button{MouseButton::left};

  bool operator==(const MouseUpEvent&) const = default;
};

/// 一次 `scroll` 调用。
struct ScrollEvent
{
  Point at{};
  int delta = 0;

  bool operator==(const ScrollEvent&) const = default;
};

/// 屏幕后端记录的事件（按调用顺序）。
using ScreenEvent = std::variant<MoveEvent, ButtonEvent, MouseDownEvent, MouseUpEvent, ScrollEvent>;

/**
 * @brief 可编程的屏幕后端。
 *
 * 默认显示器：一块 1920x1080、96 dpi、主屏、名为 `Fake Display 1` 的屏幕——够 Step 8/9
 * 的测试直接跑，也足够让"默认值"测试有明确的断言目标。
 */
class FakeScreenBackend final : public ScreenBackend
{
public:
  FakeScreenBackend();

  /**
   * @brief 替换显示器列表（原样保存，不做校验）。
   * @param monitors 新的显示器列表；可以为空，`monitors()` 会返回空 vector。
   */
  void set_monitors(std::vector<MonitorInfo> monitors);

  /**
   * @brief 设置后续捕获返回的画面。
   * @param image 画面；之后每次 `capture()` 返回它的拷贝（不消费）。
   */
  void set_next_capture(Image image);

  /**
   * @brief 注入一次捕获失败（只影响下一次 `capture()`，之后恢复正常）。
   * @param code 要注入的错误码（测试用 CaptureFailed/ScreenUnavailable 等）。
   */
  void fail_next_capture(ErrorCode code);

  /// @brief 记录下来的鼠标事件，按调用顺序。
  [[nodiscard]] const std::vector<ScreenEvent>& events() const noexcept;

  /**
   * @brief 与 `events()` 等长的时间戳（`steady_clock`），下标一一对应。
   *
   * 时序测试用它测量"两次按下之间"的间隔、按下到抬起的保持时长；事件本身不带时间，
   * 因此事件比较仍然是纯值的。
   */
  [[nodiscard]] const std::vector<std::chrono::steady_clock::time_point>& event_times() const
      noexcept;

  /// @brief `capture()` 的调用次数（失败也算一次）。
  [[nodiscard]] std::size_t captures() const noexcept;

  [[nodiscard]] std::vector<MonitorInfo> monitors() const override;
  Result<Image> capture(const Rect& area) override;
  bool native_pixel_coordinates() const noexcept override { return native_pixels_; }
  void use_native_pixels() noexcept { native_pixels_ = true; }
private:
  bool native_pixels_ = false;
public:
  [[nodiscard]] Point cursor_position() const override;
  Result<void> move_to(Point point) override;
  Result<void> mouse_down(Point point, MouseButton mouse_button) override;
  Result<void> mouse_up(Point point, MouseButton mouse_button) override;
  Result<void> button(Point point, MouseButton mouse_button, int count) override;
  Result<void> scroll(Point point, int delta) override;

private:
  /// 追加一条事件，并在 `event_times_` 里记录同一时刻。
  void record(ScreenEvent event);

  std::vector<MonitorInfo> monitors_;
  std::optional<Image> next_capture_;
  std::optional<ErrorCode> next_capture_error_;
  std::vector<ScreenEvent> events_;
  std::vector<std::chrono::steady_clock::time_point> event_times_;
  std::size_t captures_ = 0;
  Point cursor_{};
};

/// 一次 `text()` 调用（UTF-8 原样保存）。
struct TextEvent
{
  std::string utf8;

  bool operator==(const TextEvent&) const = default;
};

/// 一次 `key()` 调用（按下并抬起）。
struct KeyPressEvent
{
  KeyCombo combo;

  bool operator==(const KeyPressEvent&) const = default;
};

/// 一次 `key_down()` 调用。
struct KeyDownEvent
{
  KeyCombo combo;

  bool operator==(const KeyDownEvent&) const = default;
};

/// 一次 `key_up()` 调用。
struct KeyUpEvent
{
  KeyCombo combo;

  bool operator==(const KeyUpEvent&) const = default;
};

/// 输入后端记录的事件（按调用顺序）。
using InputEvent = std::variant<TextEvent, KeyPressEvent, KeyDownEvent, KeyUpEvent>;

/**
 * @brief 记录型输入后端：只追加事件，不注入失败（Step 8 的输入失败场景用
 *        ScreenBackend 的捕获失败或后续步骤的专用假对象覆盖）。
 */
class FakeInputSink final : public InputSink
{
public:
  Result<void> text(std::string_view utf8) override;
  Result<void> paste(std::string_view utf8) override { return text(utf8); }
  Result<void> key(const KeyCombo& combo) override;
  Result<void> key_down(const KeyCombo& combo) override;
  Result<void> key_up(const KeyCombo& combo) override;

  /// @brief 记录下来的输入事件，按调用顺序。
  [[nodiscard]] const std::vector<InputEvent>& events() const noexcept;

private:
  std::vector<InputEvent> events_;
};

/**
 * @brief 记录型互斥锁。
 *
 * `lock()` 成功时把 `locked()` 置 true 并计数；`unlock()` 无条件计数并把状态置回
 * false（假后端不模拟"未持有就解锁"的 Win32 错误）。`fail_next_lock()` 注入一次
 * 获取失败（消费一次），用于覆盖 ScopedIpcLock 的失败分支。
 */
class FakeIpcLock final : public IpcLock
{
public:
  Result<void> lock() override;
  Result<void> unlock() override;

  /**
   * @brief 注入一次 lock() 失败（只影响下一次调用，且不会把状态置为已锁定）。
   * @param code 要注入的错误码（如 PermissionDenied / InputBlocked）。
   */
  void fail_next_lock(ErrorCode code);

  /// @brief `lock()` 的调用次数（失败也算一次）。
  [[nodiscard]] std::size_t lock_calls() const noexcept;

  /// @brief `unlock()` 的调用次数。
  [[nodiscard]] std::size_t unlock_calls() const noexcept;

  /// @brief 当前是否处于已锁定状态（按 lock/unlock 调用推进）。
  [[nodiscard]] bool locked() const noexcept;

private:
  std::size_t lock_calls_ = 0;
  std::size_t unlock_calls_ = 0;
  bool locked_ = false;
  std::optional<ErrorCode> next_lock_error_;
};

} // namespace visipilot::platform
