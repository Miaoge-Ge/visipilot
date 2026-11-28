/**
 * @file  fake_backend.cpp
 * @brief 假后端的实现：默认显示器、可编程捕获、事件记录、注入失败。
 */

#include "platform/fake/fake_backend.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace visipilot::platform
{
namespace
{

/// 默认假显示器的逻辑分辨率（主屏、96 dpi）。
constexpr int kDefaultMonitorWidth = 1920;
constexpr int kDefaultMonitorHeight = 1080;

/// 默认假显示器名称；真实后端这里是 GDI 设备名，仅用于日志。
constexpr const char* kDefaultMonitorName = "Fake Display 1";

/// 注入失败时统一的 detail 前缀，便于在测试与日志里区分"假失败"与真实失败。
constexpr const char* kInjectedCaptureDetail = "fake: injected capture failure";

} // namespace

FakeScreenBackend::FakeScreenBackend()
{
  MonitorInfo monitor;
  monitor.bounds = Rect{0, 0, kDefaultMonitorWidth, kDefaultMonitorHeight};
  monitor.dpi = kDefaultDpi;
  monitor.primary = true;
  monitor.name = kDefaultMonitorName;
  monitors_.push_back(std::move(monitor));
}

void FakeScreenBackend::set_monitors(std::vector<MonitorInfo> monitors)
{
  monitors_ = std::move(monitors);
}

void FakeScreenBackend::set_next_capture(Image image)
{
  next_capture_ = std::move(image);
}

void FakeScreenBackend::fail_next_capture(ErrorCode code)
{
  next_capture_error_ = code;
}

const std::vector<ScreenEvent>& FakeScreenBackend::events() const noexcept
{
  return events_;
}

const std::vector<std::chrono::steady_clock::time_point>& FakeScreenBackend::event_times() const
    noexcept
{
  return event_times_;
}

void FakeScreenBackend::record(ScreenEvent event)
{
  event_times_.push_back(std::chrono::steady_clock::now());
  events_.push_back(std::move(event));
}

std::size_t FakeScreenBackend::captures() const noexcept
{
  return captures_;
}

std::vector<MonitorInfo> FakeScreenBackend::monitors() const
{
  return monitors_;
}

Result<Image> FakeScreenBackend::capture(const Rect& /*area*/)
{
  ++captures_;

  // 注入的失败优先于已放好的画面，但只消费一次：这样"失败后重试成功"的路径
  // （Step 8 的重试/超时逻辑）可以直接用同一个 fake 表达。
  if (next_capture_error_.has_value())
  {
    const ErrorCode code = *next_capture_error_;
    next_capture_error_.reset();
    return Error{code, kInjectedCaptureDetail};
  }

  if (!next_capture_.has_value())
  {
    return Error{ErrorCode::CaptureFailed, "fake: no capture staged (call set_next_capture)"};
  }

  // 返回拷贝（Image 的拷贝只共享 cv::Mat 缓冲，廉价）：调用方修改不到 fake 的存档，
  // 也就不必担心"上一次捕获被后续测试改掉"。
  return *next_capture_;
}

Point FakeScreenBackend::cursor_position() const
{
  return cursor_;
}

Result<void> FakeScreenBackend::move_to(Point point)
{
  cursor_ = point;
  record(MoveEvent{point});
  return {};
}

Result<void> FakeScreenBackend::mouse_down(Point point, MouseButton mouse_button)
{
  // 真实后端在按下之前把光标绝对定位到目标点，假后端同步光标以便断言"点击后光标在
  // 命中中心"。
  cursor_ = point;
  record(MouseDownEvent{point, mouse_button});
  return {};
}

Result<void> FakeScreenBackend::mouse_up(Point point, MouseButton mouse_button)
{
  cursor_ = point;
  record(MouseUpEvent{point, mouse_button});
  return {};
}

Result<void> FakeScreenBackend::button(Point point, MouseButton mouse_button, int count)
{
  // 复合原语保持原有的"一条 ButtonEvent"可观察语义（button() 的直接调用者依赖它）；
  // AutomationActor::click 改走 down/up，因此不受这里影响。
  cursor_ = point;
  record(ButtonEvent{point, mouse_button, count});
  return {};
}

Result<void> FakeScreenBackend::scroll(Point point, int delta)
{
  // 滚轮不移动光标（Win32 的 WM_MOUSEWHEEL 也不移动），因此只记事件。
  record(ScrollEvent{point, delta});
  return {};
}

const std::vector<InputEvent>& FakeInputSink::events() const noexcept
{
  return events_;
}

Result<void> FakeInputSink::text(std::string_view utf8)
{
  events_.push_back(TextEvent{std::string{utf8}});
  return {};
}

Result<void> FakeInputSink::key(const KeyCombo& combo)
{
  events_.push_back(KeyPressEvent{combo});
  return {};
}

Result<void> FakeInputSink::key_down(const KeyCombo& combo)
{
  events_.push_back(KeyDownEvent{combo});
  return {};
}

Result<void> FakeInputSink::key_up(const KeyCombo& combo)
{
  events_.push_back(KeyUpEvent{combo});
  return {};
}

Result<void> FakeIpcLock::lock()
{
  ++lock_calls_;

  if (next_lock_error_.has_value())
  {
    const ErrorCode code = *next_lock_error_;
    next_lock_error_.reset();
    return Error{code, "fake: injected ipc lock failure"};
  }

  locked_ = true;
  return {};
}

Result<void> FakeIpcLock::unlock()
{
  ++unlock_calls_;
  locked_ = false;
  return {};
}

void FakeIpcLock::fail_next_lock(ErrorCode code)
{
  next_lock_error_ = code;
}

std::size_t FakeIpcLock::lock_calls() const noexcept
{
  return lock_calls_;
}

std::size_t FakeIpcLock::unlock_calls() const noexcept
{
  return unlock_calls_;
}

bool FakeIpcLock::locked() const noexcept
{
  return locked_;
}

} // namespace visipilot::platform
