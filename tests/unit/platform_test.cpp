/**
 * @file  platform_test.cpp
 * @brief 平台抽象测试：MonitorInfo 默认值、fake 捕获成功/失败注入、鼠标与键盘事件顺序、
 *        IpcLock 配对与 ScopedIpcLock 的 RAII/失败分支、Win32 命名互斥体的跨实例互斥与
 *        销毁语义、create_platform 的环境变量分支。
 *
 * 覆盖口径（docs/07-implementation-plan.md §0.6）：
 * - 每个分支：capture 有图/无图/注入失败（失败优先且只消费一次）、monitors 默认与替换、
 *   三类鼠标事件、四类输入事件、lock 成功/注入失败、ScopedIpcLock 锁定/未锁定；
 * - 每个错误码：fake 注入 CaptureFailed/ScreenUnavailable 原样透传；工厂未知取值返回
 *   InvalidArgument；
 * - 工厂按环境变量取值（Step 8：`fake` → fake 三件套，未设置/`win32` → Win32 三件套，
 *   其他 → InvalidArgument），测试用 EnvGuard 临时设置并在析构时恢复（含"原本未设置"）；
 * - Win32 互斥体：同进程两个实例互斥（线程 + 超时验证而非 sleep 猜测）、同一实例递归
 *   lock/unlock、未 lock 就 unlock、重复 unlock 的错误、析构只关句柄不释放持有者的锁。
 */

// 本文件要直接创建一个同名 Win32 对象（事件）来稳定复现 CreateMutexW 失败，因此需要
// windows.h；NOMINMAX / WIN32_LEAN_AND_MEAN 必须在任何头之前定义。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <opencv2/core.hpp>

#include "core/geometry.h"
#include "core/image.h"
#include "core/result.h"
#include "platform/backend.h"
#include "platform/factory.h"
#include "platform/fake/fake_backend.h"
#include "platform/win32/input/win32_input.h"
#include "platform/win32/ipc/win32_ipc_lock.h"
#include "platform/win32/capture/win32_screen.h"

namespace
{

using visipilot::ErrorCode;
using visipilot::Image;
using visipilot::kDefaultDpi;
using visipilot::Point;
using visipilot::Rect;
using visipilot::Result;
using visipilot::Size;
using visipilot::platform::ButtonEvent;
using visipilot::platform::create_platform;
using visipilot::platform::FakeInputSink;
using visipilot::platform::FakeIpcLock;
using visipilot::platform::FakeScreenBackend;
using visipilot::platform::InputEvent;
using visipilot::platform::kBackendEnvVar;
using visipilot::platform::KeyCombo;
using visipilot::platform::KeyDownEvent;
using visipilot::platform::KeyPressEvent;
using visipilot::platform::KeyUpEvent;
using visipilot::platform::MonitorInfo;
using visipilot::platform::MouseButton;
using visipilot::platform::MoveEvent;
using visipilot::platform::ScopedIpcLock;
using visipilot::platform::ScreenEvent;
using visipilot::platform::ScrollEvent;
using visipilot::platform::TextEvent;
using visipilot::platform::Win32InputSink;

namespace win32 = visipilot::platform::win32;
using win32::Win32IpcLock;
using win32::Win32ScreenBackend;

/// 纯色 BGR 图，用来验证 capture 是否原样返回暂存的画面。
Image make_image(int width, int height, int dpi = kDefaultDpi)
{
  const cv::Mat mat(height, width, CV_8UC3, cv::Scalar(11, 22, 33));
  return Image::from_bgr(mat, dpi);
}

/**
 * @brief 临时设置环境变量，析构时恢复原值（包括"原本未设置"）。
 *
 * Windows 上 `_putenv_s(name, "")` 等价于删除变量；设置失败没有更好的处理方式
 * （析构函数不能抛），因此忽略返回值，由用例自己读回断言。
 */
class EnvGuard
{
public:
  EnvGuard(const char* name, std::optional<std::string> value) : name_(name)
  {
    if (const char* current = std::getenv(name); current != nullptr)
    {
      original_ = std::string{current};
    }
    assign(value);
  }

  ~EnvGuard()
  {
    assign(original_);
  }

  EnvGuard(const EnvGuard&) = delete;
  EnvGuard& operator=(const EnvGuard&) = delete;

private:
  void assign(const std::optional<std::string>& value)
  {
    (void)::_putenv_s(name_, value.has_value() ? value->c_str() : "");
  }

  const char* name_;
  std::optional<std::string> original_;
};

/**
 * @brief 断言失败展开时释放 Win32 互斥体，避免把另一个线程上的竞争者永久卡住。
 *
 * 这些用例里 `std::future` 的析构会等待异步任务结束；如果用例在"释放锁"之前断言
 * 失败，异步任务会一直阻塞在 `lock()` 上，测试就会挂死而不是失败。析构顺序是
 * "后构造先析构"，所以把这个守卫声明在 future **之后**，就能保证展开时先解锁。
 */
class UnlockOnExit
{
public:
  UnlockOnExit(Win32IpcLock& lock, int times) noexcept : lock_(&lock), times_(times)
  {
  }

  ~UnlockOnExit()
  {
    for (int index = 0; index < times_; ++index)
    {
      (void)lock_->unlock();
    }
  }

  UnlockOnExit(const UnlockOnExit&) = delete;
  UnlockOnExit& operator=(const UnlockOnExit&) = delete;

private:
  Win32IpcLock* lock_;
  int times_;
};

/**
 * @brief 测试用 Win32 句柄 RAII。
 *
 * 断言失败展开时也要关掉句柄：命名的内核对象在进程存活期间会一直占着名字，泄漏会让
 * 后续用例（以及下一次运行）看到"名字已被占用"的假象。
 */
class TestHandle
{
public:
  explicit TestHandle(HANDLE handle) noexcept : handle_(handle)
  {
  }

  ~TestHandle()
  {
    if (handle_ != nullptr)
    {
      (void)::CloseHandle(handle_);
    }
  }

  TestHandle(const TestHandle&) = delete;
  TestHandle& operator=(const TestHandle&) = delete;

  [[nodiscard]] HANDLE get() const noexcept
  {
    return handle_;
  }

private:
  HANDLE handle_;
};

TEST_CASE("platform: MonitorInfo has documented defaults", "[platform]")
{
  const MonitorInfo monitor;
  REQUIRE(monitor.bounds == Rect{});
  REQUIRE(monitor.dpi == kDefaultDpi);
  REQUIRE_FALSE(monitor.primary);
  REQUIRE(monitor.name.empty());
}

TEST_CASE("platform: MonitorInfo equality distinguishes every field", "[platform]")
{
  const MonitorInfo base{Rect{10, 20, 30, 40}, 120, true, "Panel"};

  // 相等的一侧：默认 operator== 里每个 && 都走 true 边。
  REQUIRE(base == MonitorInfo{Rect{10, 20, 30, 40}, 120, true, "Panel"});

  // 逐字段改一次：每个 && 的 false 边各覆盖一次。bounds 的 x/y/w/h 分开改，
  // 这样 Rect 自己的默认 operator== 内部各 && 的 false 边也走到，而不是只短路在 x。
  REQUIRE(base != MonitorInfo{Rect{11, 20, 30, 40}, 120, true, "Panel"});
  REQUIRE(base != MonitorInfo{Rect{10, 21, 30, 40}, 120, true, "Panel"});
  REQUIRE(base != MonitorInfo{Rect{10, 20, 31, 40}, 120, true, "Panel"});
  REQUIRE(base != MonitorInfo{Rect{10, 20, 30, 41}, 120, true, "Panel"});
  REQUIRE(base != MonitorInfo{Rect{10, 20, 30, 40}, 121, true, "Panel"});
  REQUIRE(base != MonitorInfo{Rect{10, 20, 30, 40}, 120, false, "Panel"});
  REQUIRE(base != MonitorInfo{Rect{10, 20, 30, 40}, 120, true, "Panel "});
}

TEST_CASE("platform: fake backend exposes one primary default monitor", "[platform]")
{
  const FakeScreenBackend backend;
  const std::vector<MonitorInfo> monitors = backend.monitors();
  REQUIRE(monitors.size() == 1);
  REQUIRE(monitors.front().primary);
  REQUIRE(monitors.front().dpi == kDefaultDpi);
  REQUIRE(monitors.front().name == "Fake Display 1");
  REQUIRE(monitors.front().bounds == Rect{0, 0, 1920, 1080});
}

TEST_CASE("platform: set_monitors replaces the list verbatim", "[platform]")
{
  FakeScreenBackend backend;
  backend.set_monitors({MonitorInfo{Rect{-1920, 0, 1920, 1080}, 120, false, "Left"},
                        MonitorInfo{Rect{0, 0, 2560, 1440}, 144, true, "Primary"}});

  const std::vector<MonitorInfo> monitors = backend.monitors();
  REQUIRE(monitors.size() == 2);
  REQUIRE(monitors[0] == MonitorInfo{Rect{-1920, 0, 1920, 1080}, 120, false, "Left"});
  REQUIRE(monitors[1] == MonitorInfo{Rect{0, 0, 2560, 1440}, 144, true, "Primary"});

  // 空列表也是合法输入：fake 不做校验，调用方自己处理"没有屏幕"。
  backend.set_monitors({});
  REQUIRE(backend.monitors().empty());
}

TEST_CASE("platform: fake capture returns the staged frame", "[platform]")
{
  FakeScreenBackend backend;
  backend.set_next_capture(make_image(4, 3, 144));

  const auto first = backend.capture(Rect{0, 0, 4, 3});
  REQUIRE(first.has_value());
  REQUIRE(first.value().size() == Size{4, 3});
  REQUIRE(first.value().dpi() == 144);
  REQUIRE(first.value().mat().at<cv::Vec3b>(0, 0) == cv::Vec3b{11, 22, 33});
  REQUIRE(backend.captures() == 1);

  // staged 画面不消费：等待循环里连续抓帧仍拿到同一张，计数递增。
  const auto second = backend.capture(Rect{10, 10, 4, 3});
  REQUIRE(second.has_value());
  REQUIRE(second.value().size() == Size{4, 3});
  REQUIRE(backend.captures() == 2);

  // capture 不属于鼠标事件。
  REQUIRE(backend.events().empty());
  REQUIRE(backend.cursor_position() == Point{0, 0});
}

TEST_CASE("platform: fake capture without a staged frame fails", "[platform]")
{
  FakeScreenBackend backend;
  const auto result = backend.capture(Rect{0, 0, 10, 10});
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::CaptureFailed);
  REQUIRE_FALSE(result.error().detail.empty());
  REQUIRE(backend.captures() == 1);
}

TEST_CASE("platform: fake capture failure injection is one-shot", "[platform]")
{
  FakeScreenBackend backend;
  backend.set_next_capture(make_image(2, 2));
  backend.fail_next_capture(ErrorCode::CaptureFailed);

  const auto failed = backend.capture(Rect{0, 0, 2, 2});
  REQUIRE_FALSE(failed.has_value());
  REQUIRE(failed.error().code == ErrorCode::CaptureFailed);
  REQUIRE(failed.error().detail.find("fake") != std::string::npos);

  // 注入只影响下一次；已暂存的画面随后仍可返回。
  const auto recovered = backend.capture(Rect{0, 0, 2, 2});
  REQUIRE(recovered.has_value());
  REQUIRE(recovered.value().size() == Size{2, 2});
  REQUIRE(backend.captures() == 2);
}

TEST_CASE("platform: fake capture forwards the injected error code", "[platform]")
{
  FakeScreenBackend backend;
  backend.fail_next_capture(ErrorCode::ScreenUnavailable);

  const auto result = backend.capture(Rect{});
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::ScreenUnavailable);
}

TEST_CASE("platform: fake records mouse events in call order", "[platform]")
{
  FakeScreenBackend backend;
  REQUIRE(backend.cursor_position() == Point{0, 0});

  REQUIRE(backend.move_to(Point{10, 20}).has_value());
  REQUIRE(backend.button(Point{30, 40}, MouseButton::right, 2).has_value());
  REQUIRE(backend.scroll(Point{50, 60}, -3).has_value());

  const std::vector<ScreenEvent>& events = backend.events();
  REQUIRE(events.size() == 3);

  REQUIRE(std::holds_alternative<MoveEvent>(events[0]));
  REQUIRE(std::get<MoveEvent>(events[0]) == MoveEvent{Point{10, 20}});

  REQUIRE(std::holds_alternative<ButtonEvent>(events[1]));
  REQUIRE(std::get<ButtonEvent>(events[1]) == ButtonEvent{Point{30, 40}, MouseButton::right, 2});

  REQUIRE(std::holds_alternative<ScrollEvent>(events[2]));
  REQUIRE(std::get<ScrollEvent>(events[2]) == ScrollEvent{Point{50, 60}, -3});

  // button 同步光标（真实后端也是先移后按）；scroll 不改光标。
  REQUIRE(backend.cursor_position() == Point{30, 40});
  REQUIRE(backend.captures() == 0);
}

TEST_CASE("platform: fake records every mouse button", "[platform]")
{
  FakeScreenBackend backend;
  REQUIRE(backend.button(Point{1, 1}, MouseButton::left, 1).has_value());
  REQUIRE(backend.button(Point{2, 2}, MouseButton::middle, 1).has_value());

  const std::vector<ScreenEvent>& events = backend.events();
  REQUIRE(events.size() == 2);
  REQUIRE(std::get<ButtonEvent>(events[0]).button == MouseButton::left);
  REQUIRE(std::get<ButtonEvent>(events[1]).button == MouseButton::middle);
}

TEST_CASE("platform: fake input sink records events in call order", "[platform]")
{
  FakeInputSink sink;
  REQUIRE(sink.events().empty());

  const KeyCombo combo{{"Ctrl", "A"}};
  REQUIRE(sink.text("héllo 🙂").has_value());
  REQUIRE(sink.key(combo).has_value());
  REQUIRE(sink.key_down(combo).has_value());
  REQUIRE(sink.key_up(combo).has_value());

  const std::vector<InputEvent>& events = sink.events();
  REQUIRE(events.size() == 4);
  REQUIRE(std::holds_alternative<TextEvent>(events[0]));
  REQUIRE(std::get<TextEvent>(events[0]).utf8 == "héllo 🙂");
  REQUIRE(std::holds_alternative<KeyPressEvent>(events[1]));
  REQUIRE(std::get<KeyPressEvent>(events[1]).combo == combo);
  REQUIRE(std::holds_alternative<KeyDownEvent>(events[2]));
  REQUIRE(std::get<KeyDownEvent>(events[2]).combo == combo);
  REQUIRE(std::holds_alternative<KeyUpEvent>(events[3]));
  REQUIRE(std::get<KeyUpEvent>(events[3]).combo == combo);
}

TEST_CASE("platform: MoveEvent equality distinguishes every field", "[platform]")
{
  const MoveEvent event{Point{10, 20}};
  REQUIRE(event == MoveEvent{Point{10, 20}});
  REQUIRE(event != MoveEvent{Point{11, 20}}); // to.x
  REQUIRE(event != MoveEvent{Point{10, 21}}); // to.y
}

TEST_CASE("platform: ButtonEvent equality distinguishes every field", "[platform]")
{
  const ButtonEvent event{Point{30, 40}, MouseButton::left, 3};
  REQUIRE(event == ButtonEvent{Point{30, 40}, MouseButton::left, 3});
  REQUIRE(event != ButtonEvent{Point{31, 40}, MouseButton::left, 3});  // at.x
  REQUIRE(event != ButtonEvent{Point{30, 41}, MouseButton::left, 3});  // at.y
  REQUIRE(event != ButtonEvent{Point{30, 40}, MouseButton::right, 3}); // button
  REQUIRE(event != ButtonEvent{Point{30, 40}, MouseButton::left, 2});  // count
}

TEST_CASE("platform: ScrollEvent equality distinguishes every field", "[platform]")
{
  const ScrollEvent event{Point{50, 60}, -2};
  REQUIRE(event == ScrollEvent{Point{50, 60}, -2});
  REQUIRE(event != ScrollEvent{Point{51, 60}, -2}); // at.x
  REQUIRE(event != ScrollEvent{Point{50, 61}, -2}); // at.y
  REQUIRE(event != ScrollEvent{Point{50, 60}, -3}); // delta
}

TEST_CASE("platform: TextEvent equality distinguishes every field", "[platform]")
{
  const TextEvent event{"中文🙂"};
  REQUIRE(event == TextEvent{"中文🙂"});
  REQUIRE(event != TextEvent{"中文🙂 "}); // utf8
}

TEST_CASE("platform: KeyPressEvent equality distinguishes every field", "[platform]")
{
  const KeyPressEvent event{KeyCombo{{"Ctrl", "A"}}};
  REQUIRE(event == KeyPressEvent{KeyCombo{{"Ctrl", "A"}}});
  REQUIRE(event != KeyPressEvent{KeyCombo{{"Ctrl", "B"}}}); // parts 内容不同
  REQUIRE(event != KeyPressEvent{KeyCombo{{"Ctrl"}}});      // parts 长度不同
}

TEST_CASE("platform: KeyDownEvent equality distinguishes every field", "[platform]")
{
  const KeyDownEvent event{KeyCombo{{"Shift", "F5"}}};
  REQUIRE(event == KeyDownEvent{KeyCombo{{"Shift", "F5"}}});
  REQUIRE(event != KeyDownEvent{KeyCombo{{"Shift", "F6"}}}); // parts 内容不同
  REQUIRE(event != KeyDownEvent{KeyCombo{{"F5"}}});          // parts 长度不同
}

TEST_CASE("platform: KeyUpEvent equality distinguishes every field", "[platform]")
{
  const KeyUpEvent event{KeyCombo{{"Alt", "Tab"}}};
  REQUIRE(event == KeyUpEvent{KeyCombo{{"Alt", "Tab"}}});
  REQUIRE(event != KeyUpEvent{KeyCombo{{"Alt", "Esc"}}}); // parts 内容不同
  REQUIRE(event != KeyUpEvent{KeyCombo{{"Tab"}}});        // parts 长度不同
}

TEST_CASE("platform: fake ipc lock tracks lock/unlock pairing", "[platform]")
{
  FakeIpcLock lock;
  REQUIRE_FALSE(lock.locked());

  REQUIRE(lock.lock().has_value());
  REQUIRE(lock.locked());
  REQUIRE(lock.lock_calls() == 1);
  REQUIRE(lock.unlock_calls() == 0);

  REQUIRE(lock.unlock().has_value());
  REQUIRE_FALSE(lock.locked());
  REQUIRE(lock.lock_calls() == 1);
  REQUIRE(lock.unlock_calls() == 1);
}

TEST_CASE("platform: ScopedIpcLock unlocks at scope exit", "[platform]")
{
  FakeIpcLock lock;

  // 两轮作用域：每轮构造加锁、析构解锁，计数严格配对（不依赖异常路径）。
  for (int round = 0; round < 2; ++round)
  {
    ScopedIpcLock guard{lock};
    REQUIRE(guard.locked());
    REQUIRE(lock.locked());
  }

  REQUIRE_FALSE(lock.locked());
  REQUIRE(lock.lock_calls() == 2);
  REQUIRE(lock.unlock_calls() == 2);
}

TEST_CASE("platform: ScopedIpcLock reports a failed lock and skips unlock", "[platform]")
{
  FakeIpcLock lock;
  lock.fail_next_lock(ErrorCode::InputBlocked);

  {
    ScopedIpcLock guard{lock};
    REQUIRE_FALSE(guard.locked());
    REQUIRE_FALSE(lock.locked());
    REQUIRE(guard.status().error().code == ErrorCode::InputBlocked);
  }

  // lock 失败时析构不再 unlock，避免误放别人的锁。
  REQUIRE(lock.lock_calls() == 1);
  REQUIRE(lock.unlock_calls() == 0);

  // 注入只影响一次：随后可正常获取与释放。
  {
    ScopedIpcLock guard{lock};
    REQUIRE(guard.locked());
  }
  REQUIRE(lock.unlock_calls() == 1);
}

TEST_CASE("platform: ScopedIpcLock is neither copyable nor movable", "[platform]")
{
  STATIC_REQUIRE(!std::is_copy_constructible_v<ScopedIpcLock>);
  STATIC_REQUIRE(!std::is_copy_assignable_v<ScopedIpcLock>);
  STATIC_REQUIRE(!std::is_move_constructible_v<ScopedIpcLock>);
  STATIC_REQUIRE(!std::is_move_assignable_v<ScopedIpcLock>);
}

TEST_CASE("platform: win32 ipc lock uses the documented session-local name", "[platform][win32]")
{
  REQUIRE(std::wstring_view{Win32IpcLock::kMutexName} == L"Local\\VisiPilotScreen");
}

TEST_CASE("platform: win32 ipc lock serializes two instances in one process", "[platform][win32]")
{
  Win32IpcLock first;
  Win32IpcLock second;

  REQUIRE(first.lock().has_value());

  std::atomic<bool> acquired{false};
  auto competitor = std::async(std::launch::async,
                               [&second, &acquired]
                               {
                                 const Result<void> result = second.lock();
                                 acquired.store(result.has_value(), std::memory_order_release);
                                 if (result.has_value())
                                 {
                                   (void)second.unlock();
                                 }
                                 return result.has_value();
                               });
  const UnlockOnExit release_on_exit{first, 1};

  // 否定断言：持有期间第二个实例必须仍在等待。固定等待只用来"确认它没返回"，
  // 真正的同步点是下面的 unlock（随后用 wait_for 等异步任务完成）。
  std::this_thread::sleep_for(std::chrono::milliseconds{100});
  REQUIRE_FALSE(acquired.load(std::memory_order_acquire));

  REQUIRE(first.unlock().has_value());

  REQUIRE(competitor.wait_for(std::chrono::seconds{2}) == std::future_status::ready);
  REQUIRE(competitor.get());
}

TEST_CASE("platform: win32 ipc lock supports repeated lock and unlock", "[platform][win32]")
{
  Win32IpcLock lock;

  // 同线程递归计数：两次 lock 必须两次 unlock 才真正放开。
  REQUIRE(lock.lock().has_value());
  REQUIRE(lock.lock().has_value());
  REQUIRE(lock.unlock().has_value());
  REQUIRE(lock.unlock().has_value());

  // 已经不再持有：第三次 unlock 必须报错，而不是静默成功。
  const Result<void> extra = lock.unlock();
  REQUIRE_FALSE(extra.has_value());
  REQUIRE(extra.error().code == ErrorCode::InputBlocked);
  REQUIRE(extra.error().detail.find("ReleaseMutex") != std::string::npos);
}

TEST_CASE("platform: win32 ipc lock reports unlock before lock", "[platform][win32]")
{
  Win32IpcLock lock;

  const Result<void> result = lock.unlock();
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::InputBlocked);
  REQUIRE(result.error().detail.find("before lock") != std::string::npos);
}

TEST_CASE("platform: win32 ipc lock takes over an abandoned mutex", "[platform][win32]")
{
  // 持有锁的线程直接退出（不 unlock）：内核会把互斥体标记为 abandoned。下一个等待者
  // 立刻拿到所有权（WAIT_ABANDONED），本实现把它当成功，而不是报错卡死后来者。
  Win32IpcLock abandoned;
  std::atomic<bool> locked{false};

  std::thread owner{[&abandoned, &locked]
                    {
                      locked.store(abandoned.lock().has_value(), std::memory_order_release);
                      // 故意不 unlock。
                    }};
  owner.join();
  REQUIRE(locked.load(std::memory_order_acquire));

  Win32IpcLock successor;
  REQUIRE(successor.lock().has_value());
  REQUIRE(successor.unlock().has_value());
}

TEST_CASE("platform: win32 ipc lock reports a failed mutex creation", "[platform][win32]")
{
  // 同名对象已存在且类型不是互斥体（这里是 event）时 CreateMutexW 失败（Win32 error 6）。
  // 这是进程内可以稳定复现的创建失败路径，不需要管理员权限，也不需要注入 API。
  const TestHandle squatter{::CreateEventW(nullptr, FALSE, FALSE, Win32IpcLock::kMutexName)};
  REQUIRE(squatter.get() != nullptr);

  Win32IpcLock lock;
  const Result<void> result = lock.lock();
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::PermissionDenied);
  REQUIRE(result.error().detail.find("CreateMutexW") != std::string::npos);

  // 创建失败时不持有句柄：unlock 如实报告，不会误放别人的锁。
  REQUIRE_FALSE(lock.unlock().has_value());
}

TEST_CASE("platform: win32 ipc lock destructor does not release a held lock", "[platform][win32]")
{
  Win32IpcLock owner;
  REQUIRE(owner.lock().has_value());

  {
    // 同一线程对同一个命名互斥体的递归获取；临时实例析构只关闭自己的句柄，不应把
    // owner 的持有计数"代释放"掉。
    Win32IpcLock temporary;
    REQUIRE(temporary.lock().has_value());
  }

  // 仍然由 owner 持有：竞争者拿不到锁。
  std::atomic<bool> acquired{false};
  auto competitor = std::async(std::launch::async,
                               [&acquired]
                               {
                                 Win32IpcLock probe;
                                 const Result<void> result = probe.lock();
                                 acquired.store(result.has_value(), std::memory_order_release);
                                 if (result.has_value())
                                 {
                                   (void)probe.unlock();
                                 }
                                 return result.has_value();
                               });
  const UnlockOnExit release_on_exit{owner, 2};

  std::this_thread::sleep_for(std::chrono::milliseconds{100});
  REQUIRE_FALSE(acquired.load(std::memory_order_acquire));

  // 两次 unlock 都成功，才证明上面的析构没有减少持有计数（否则第二次会 ERROR_NOT_OWNER）。
  REQUIRE(owner.unlock().has_value());
  REQUIRE(owner.unlock().has_value());

  REQUIRE(competitor.wait_for(std::chrono::seconds{2}) == std::future_status::ready);
  REQUIRE(competitor.get());
}

TEST_CASE("platform: create_platform builds a usable fake trio", "[platform]")
{
  const EnvGuard env{kBackendEnvVar.data(), std::string{"fake"}};

  auto result = create_platform();
  REQUIRE(result.has_value());

  visipilot::platform::Platform& platform = result.value();
  REQUIRE(platform.screen != nullptr);
  REQUIRE(platform.input != nullptr);
  REQUIRE(platform.lock != nullptr);

  // 三件套都能直接工作，且确实是 fake 实现（后续步骤的测试依赖这一点）。
  auto* screen = dynamic_cast<FakeScreenBackend*>(platform.screen.get());
  auto* sink = dynamic_cast<FakeInputSink*>(platform.input.get());
  auto* lock = dynamic_cast<FakeIpcLock*>(platform.lock.get());
  REQUIRE(screen != nullptr);
  REQUIRE(sink != nullptr);
  REQUIRE(lock != nullptr);

  REQUIRE(screen->monitors().size() == 1);
  screen->set_next_capture(make_image(3, 2));
  const auto frame = platform.screen->capture(Rect{0, 0, 3, 2});
  REQUIRE(frame.has_value());
  REQUIRE(frame.value().size() == Size{3, 2});
  REQUIRE(screen->captures() == 1);

  REQUIRE(platform.input->text("ok").has_value());
  REQUIRE(sink->events().size() == 1);

  {
    ScopedIpcLock guard{*platform.lock};
    REQUIRE(guard.locked());
  }
  REQUIRE(lock->lock_calls() == 1);
  REQUIRE(lock->unlock_calls() == 1);
}

TEST_CASE("platform: create_platform defaults to the win32 trio", "[platform]")
{
  // 未设置（以及空串——Windows CRT 把空值当作删除变量）是 CLI/IDE 的正常路径：
  // 必须拿到 Win32 三件套，而不是报错或回退到 fake。
  const std::array<std::optional<std::string>, 2> values{std::nullopt, std::string{}};

  for (const auto& value : values)
  {
    INFO("VISIPILOT_BACKEND=" << (value.has_value() ? *value : std::string{"<unset>"}));
    const EnvGuard env{kBackendEnvVar.data(), value};

    auto result = create_platform();
    REQUIRE(result.has_value());

    visipilot::platform::Platform& platform = result.value();
    REQUIRE(platform.screen != nullptr);
    REQUIRE(platform.input != nullptr);
    REQUIRE(platform.lock != nullptr);

    // 构造不触发系统调用：这里只断言类型，不截图、不建互斥体（真实行为走集成测试）。
    REQUIRE(dynamic_cast<Win32ScreenBackend*>(platform.screen.get()) != nullptr);
    REQUIRE(dynamic_cast<Win32InputSink*>(platform.input.get()) != nullptr);
    REQUIRE(dynamic_cast<Win32IpcLock*>(platform.lock.get()) != nullptr);
    REQUIRE(dynamic_cast<FakeScreenBackend*>(platform.screen.get()) == nullptr);
  }
}

TEST_CASE("platform: create_platform accepts the win32 backend name", "[platform]")
{
  const EnvGuard env{kBackendEnvVar.data(), std::string{"win32"}};

  auto result = create_platform();
  REQUIRE(result.has_value());
  REQUIRE(dynamic_cast<Win32ScreenBackend*>(result.value().screen.get()) != nullptr);
  REQUIRE(dynamic_cast<Win32InputSink*>(result.value().input.get()) != nullptr);
  REQUIRE(dynamic_cast<Win32IpcLock*>(result.value().lock.get()) != nullptr);
}

TEST_CASE("platform: create_platform rejects unknown backends", "[platform]")
{
  // 拼错、大小写不符、带空格：一律 InvalidArgument，detail 带上实际取值与允许值，
  // 绝不静默回退（否则 CI 假通过、真实桌面静默不动）。
  const std::array<std::string, 4> values{std::string{"bogus"}, std::string{"Fake"},
                                          std::string{"fake "}, std::string{" win32"}};

  for (const std::string& value : values)
  {
    INFO("VISIPILOT_BACKEND=" << value);
    const EnvGuard env{kBackendEnvVar.data(), value};

    const auto result = create_platform();
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::InvalidArgument);
    REQUIRE(result.error().detail.find(value) != std::string::npos);
    REQUIRE(result.error().detail.find("fake") != std::string::npos);
    REQUIRE(result.error().detail.find("win32") != std::string::npos);
  }
}

TEST_CASE("platform: create_platform re-reads the environment on each call", "[platform]")
{
  const EnvGuard outer{kBackendEnvVar.data(), std::nullopt};

  // 未设置 → 默认真实后端。
  const auto default_backend = create_platform();
  REQUIRE(default_backend.has_value());
  REQUIRE(dynamic_cast<Win32ScreenBackend*>(default_backend.value().screen.get()) != nullptr);

  {
    const EnvGuard inner{kBackendEnvVar.data(), std::string{"fake"}};
    const auto fake_backend = create_platform();
    REQUIRE(fake_backend.has_value());
    REQUIRE(dynamic_cast<FakeScreenBackend*>(fake_backend.value().screen.get()) != nullptr);
  }

  // 内层 guard 析构后恢复为"未设置"，说明工厂没有缓存上一次的结果。
  const auto restored = create_platform();
  REQUIRE(restored.has_value());
  REQUIRE(dynamic_cast<Win32ScreenBackend*>(restored.value().screen.get()) != nullptr);
}

} // namespace
