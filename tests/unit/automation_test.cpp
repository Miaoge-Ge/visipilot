/**
 * @file  automation_test.cpp
 * @brief Step 8 的 `AutomationActor` 测试：串行执行、返回值透传、超时、中止、生命周期、
 *        跨进程锁失败与配对。
 *
 * 覆盖口径（docs/07-implementation-plan.md Step 8）：
 * - **串行**：连续 20 次 click 的事件顺序与提交顺序一致；4 个调用线程并发提交时，
 *   后端记录的"并发深度"最大值为 1，且所有调用都落在同一个非调用方线程上；
 * - **返回值**：capture 成功（帧/DPI）、capture 注入失败（CaptureFailed/
 *   ScreenUnavailable 原样透传）、move/scroll/click/type_text/key 成功；
 * - **超时**：用一个会把 `button()` 阻塞到显式放行的后端，确定性地让命令等到
 *   `default_timeout`；超时返回 Timeout 且 detail 含 "timed out"，工作线程随后恢复可用；
 * - **中止**：进行中的命令被改写成 `Timeout` + detail "aborted"；已排队未开始的命令
 *   不执行（后端只看到 1 次调用）；中止是闩锁，后续提交直接返回 aborted；
 * - **生命周期**：`shutdown()` 后命令返回 NotInitialized，幂等；平台三件套不完整时
 *   不启动线程、命令返回 NotInitialized；`shutdown()` 抽干队列时未开始的动作不执行；
 * - **锁**：fake 注入 lock 失败 → 命令返回该错误、动作不执行、不 unlock；成功路径
 *   每条命令恰好 lock/unlock 一次；
 * - **异常**：后端抛 `std::exception` 与非标准异常都在工作线程内转成 ScriptError，
 *   线程继续可用。
 *
 * 时间敏感的分支都用条件变量（`GatedScreenBackend`）而不是 sleep 等待动作完成，
 * 只有"确认对方仍未获得锁/仍未返回"这类**否定**断言才用短暂的固定等待。
 */

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <future>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <opencv2/core.hpp>

#include "core/automation.h"
#include "core/geometry.h"
#include "core/image.h"
#include "core/result.h"
#include "core/screen.h"
#include "core/settings.h"
#include "platform/backend.h"
#include "platform/fake/fake_backend.h"

namespace
{

using visipilot::AutomationActor;
using visipilot::ErrorCode;
using visipilot::Image;
using visipilot::InputTiming;
using visipilot::kDefaultDpi;
using visipilot::Point;
using visipilot::Rect;
using visipilot::Result;
using visipilot::Size;
using visipilot::platform::ButtonEvent;
using visipilot::platform::FakeInputSink;
using visipilot::platform::FakeIpcLock;
using visipilot::platform::FakeScreenBackend;
using visipilot::platform::InputEvent;
using visipilot::platform::KeyCombo;
using visipilot::platform::KeyDownEvent;
using visipilot::platform::KeyPressEvent;
using visipilot::platform::KeyUpEvent;
using visipilot::platform::MonitorInfo;
using visipilot::platform::MouseButton;
using visipilot::platform::MouseDownEvent;
using visipilot::platform::MouseUpEvent;
using visipilot::platform::MoveEvent;
using visipilot::platform::Platform;
using visipilot::platform::ScreenBackend;
using visipilot::platform::ScrollEvent;
using visipilot::platform::TextEvent;

/// 全零时序：既有行为/超时/中止测试不需要真实的毫秒等待，避免每条命令慢 300 ms。
InputTiming zero_timing()
{
  return InputTiming{std::chrono::milliseconds{0}, std::chrono::milliseconds{0},
                     std::chrono::milliseconds{0}, std::chrono::milliseconds{0},
                     std::chrono::milliseconds{0}, std::chrono::milliseconds{0},
                     std::chrono::milliseconds{0}, std::chrono::milliseconds{0}};
}

/// 只设置需要观察的那两项，其余为零。
InputTiming timing_with(std::chrono::milliseconds InputTiming::*field,
                        std::chrono::milliseconds value)
{
  InputTiming timing = zero_timing();
  timing.*field = value;
  return timing;
}

/// 纯色 BGR 图，用来验证 capture 是否原样返回 fake 暂存的画面。
Image make_image(int width, int height, int dpi = kDefaultDpi)
{
  const cv::Mat mat(height, width, CV_8UC3, cv::Scalar(11, 22, 33));
  return Image::from_bgr(mat, dpi);
}

/**
 * @brief 用 fake 三件套装配 actor，并保留三个 fake 的观察指针。
 *
 * 观察指针指向的对象随 `Platform` 一起被 actor 独占，因此只要 actor 活着就有效；
 * 每个 rig 只能造一个 actor（`Platform` 是 move-only）。
 */
struct FakeRig
{
  FakeScreenBackend* screen = nullptr;
  FakeInputSink* input = nullptr;
  FakeIpcLock* lock = nullptr;
  std::unique_ptr<AutomationActor> actor;

  explicit FakeRig(std::chrono::milliseconds timeout = AutomationActor::kDefaultCommandTimeout)
  {
    auto screen_backend = std::make_unique<FakeScreenBackend>();
    auto input_sink = std::make_unique<FakeInputSink>();
    auto ipc_lock = std::make_unique<FakeIpcLock>();

    screen = screen_backend.get();
    input = input_sink.get();
    lock = ipc_lock.get();

    Platform platform;
    platform.screen = std::move(screen_backend);
    platform.input = std::move(input_sink);
    platform.lock = std::move(ipc_lock);
    actor = std::make_unique<AutomationActor>(std::move(platform), timeout);
    actor->set_timing(zero_timing());
  }
};

/// 用指定的屏幕后端起一个 actor（输入/锁用 fake）。
std::unique_ptr<AutomationActor> make_actor_with_screen(std::unique_ptr<ScreenBackend> screen,
                                                        std::chrono::milliseconds timeout)
{
  Platform platform;
  platform.screen = std::move(screen);
  platform.input = std::make_unique<FakeInputSink>();
  platform.lock = std::make_unique<FakeIpcLock>();
  auto actor = std::make_unique<AutomationActor>(std::move(platform), timeout);
  actor->set_timing(zero_timing());
  return actor;
}

/**
 * @brief `button()`（或 `gate_capture()` 之后的 `capture()`）会阻塞到显式 `release()`
 *        的屏幕后端。
 *
 * 用途：把"命令正在执行"变成可由测试观察的状态。主线程等到 `wait_until_entered()`
 * 后，worker 一定卡在动作里，于是超时/中止的断言不需要 sleep 猜时序。
 */
class GatedScreenBackend final : public ScreenBackend
{
public:
  [[nodiscard]] std::vector<MonitorInfo> monitors() const override
  {
    return {};
  }

  Result<Image> capture(const Rect& /*area*/) override
  {
    if (capture_gated_.load(std::memory_order_acquire))
    {
      capture_calls_.fetch_add(1, std::memory_order_acq_rel);
      wait_for_release();
    }
    return Image{};
  }

  [[nodiscard]] Point cursor_position() const override
  {
    return {};
  }

  Result<void> move_to(Point /*point*/) override
  {
    return {};
  }

  Result<void> mouse_down(Point /*point*/, MouseButton /*mouse_button*/) override
  {
    button_calls_.fetch_add(1, std::memory_order_acq_rel);
    wait_for_release();
    return {};
  }

  Result<void> mouse_up(Point /*point*/, MouseButton /*mouse_button*/) override
  {
    return {};
  }

  Result<void> button(Point point, MouseButton mouse_button, int /*count*/) override
  {
    const Result<void> down = mouse_down(point, mouse_button);
    if (!down.has_value())
    {
      return down;
    }
    return mouse_up(point, mouse_button);
  }

  Result<void> scroll(Point /*point*/, int /*delta*/) override
  {
    return {};
  }

  /// @brief 让之后的每次 `capture()` 都阻塞（与 `button()` 共用同一个门闩）。
  void gate_capture() noexcept
  {
    capture_gated_.store(true, std::memory_order_release);
  }

  /// @brief 等到 worker 真正进入被门闩拦住的调用；返回是否在超时前进入。
  bool wait_until_entered(std::chrono::milliseconds timeout)
  {
    std::unique_lock<std::mutex> lock{mutex_};
    return condition_.wait_for(lock, timeout, [this] { return entered_; });
  }

  /// @brief 放行被拦住的调用（可重复调用，放行后所有后续调用立即返回）。
  void release()
  {
    std::lock_guard<std::mutex> lock{mutex_};
    released_ = true;
    condition_.notify_all();
  }

  /// @brief `button()` 的调用次数（含被阻塞的那次）。
  [[nodiscard]] std::size_t button_calls() const noexcept
  {
    return button_calls_.load(std::memory_order_acquire);
  }

  /// @brief 被门闩拦住的 `capture()` 调用次数。
  [[nodiscard]] std::size_t capture_calls() const noexcept
  {
    return capture_calls_.load(std::memory_order_acquire);
  }

private:
  /// 置位 entered 并阻塞到 `release()`。
  void wait_for_release()
  {
    std::unique_lock<std::mutex> lock{mutex_};
    entered_ = true;
    condition_.notify_all();
    condition_.wait(lock, [this] { return released_; });
  }

  std::mutex mutex_;
  std::condition_variable condition_;
  bool entered_ = false;
  bool released_ = false;
  std::atomic<bool> capture_gated_{false};
  std::atomic<std::size_t> button_calls_{0};
  std::atomic<std::size_t> capture_calls_{0};
};

/**
 * @brief 记录"后端并发深度"的屏幕后端。
 *
 * 每次 `button()` 停留 1 ms 再返回：如果 actor 不是单线程串行，多个调用会同时进入，
 * `max_active()` 就会大于 1。同时记录调用点集合，用来断言所有动作都发生在同一个
 * （非测试线程的）工作线程上。
 */
class ProbeScreenBackend final : public ScreenBackend
{
public:
  [[nodiscard]] std::vector<MonitorInfo> monitors() const override
  {
    return {};
  }

  Result<Image> capture(const Rect& /*area*/) override
  {
    return Image{};
  }

  [[nodiscard]] Point cursor_position() const override
  {
    return {};
  }

  Result<void> move_to(Point /*point*/) override
  {
    return {};
  }

  Result<void> mouse_down(Point point, MouseButton /*mouse_button*/) override
  {
    const int active = active_.fetch_add(1, std::memory_order_acq_rel) + 1;
    int observed = max_active_.load(std::memory_order_acquire);
    while (active > observed &&
           !max_active_.compare_exchange_weak(observed, active, std::memory_order_acq_rel))
    {
    }

    {
      std::lock_guard<std::mutex> lock{mutex_};
      points_.push_back(point);
      threads_.insert(std::this_thread::get_id());
    }

    // 拉长临界区，让"交叠执行"有机会发生；串行实现下总耗时 20 ms 左右。
    std::this_thread::sleep_for(std::chrono::milliseconds{1});

    active_.fetch_sub(1, std::memory_order_acq_rel);
    calls_.fetch_add(1, std::memory_order_acq_rel);
    return {};
  }

  Result<void> mouse_up(Point /*point*/, MouseButton /*mouse_button*/) override
  {
    return {};
  }

  Result<void> button(Point point, MouseButton mouse_button, int /*count*/) override
  {
    const Result<void> down = mouse_down(point, mouse_button);
    if (!down.has_value())
    {
      return down;
    }
    return mouse_up(point, mouse_button);
  }

  Result<void> scroll(Point /*point*/, int /*delta*/) override
  {
    return {};
  }

  [[nodiscard]] int max_active() const noexcept
  {
    return max_active_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::size_t calls() const noexcept
  {
    return calls_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::vector<Point> points() const
  {
    std::lock_guard<std::mutex> lock{mutex_};
    return points_;
  }

  [[nodiscard]] std::set<std::thread::id> threads() const
  {
    std::lock_guard<std::mutex> lock{mutex_};
    return threads_;
  }

private:
  mutable std::mutex mutex_;
  std::vector<Point> points_;
  std::set<std::thread::id> threads_;
  std::atomic<int> active_{0};
  std::atomic<int> max_active_{0};
  std::atomic<std::size_t> calls_{0};
};

/// 每次 `button()` 都抛异常：第一次是 `std::runtime_error`，第二次是非标准类型。
class ThrowingScreenBackend final : public ScreenBackend
{
public:
  [[nodiscard]] std::vector<MonitorInfo> monitors() const override
  {
    return {};
  }

  Result<Image> capture(const Rect& /*area*/) override
  {
    return Image{};
  }

  [[nodiscard]] Point cursor_position() const override
  {
    return {};
  }

  Result<void> move_to(Point /*point*/) override
  {
    return {};
  }

  Result<void> mouse_down(Point /*point*/, MouseButton /*mouse_button*/) override
  {
    if (calls_.fetch_add(1, std::memory_order_acq_rel) == 0)
    {
      throw std::runtime_error{"backend exploded"};
    }
    throw 42; // NOLINT: 故意的非标准异常，覆盖 catch (...)
  }

  Result<void> mouse_up(Point /*point*/, MouseButton /*mouse_button*/) override
  {
    return {};
  }

  Result<void> button(Point point, MouseButton mouse_button, int /*count*/) override
  {
    return mouse_down(point, mouse_button);
  }

  Result<void> scroll(Point /*point*/, int /*delta*/) override
  {
    return {};
  }

private:
  std::atomic<std::size_t> calls_{0};
};

/// `capture()` 抛异常：覆盖 `Result<Image>` 实例化的异常路径。
class ThrowingCaptureBackend final : public ScreenBackend
{
public:
  [[nodiscard]] std::vector<MonitorInfo> monitors() const override
  {
    return {};
  }

  Result<Image> capture(const Rect& /*area*/) override
  {
    throw std::runtime_error{"capture exploded"};
  }

  [[nodiscard]] Point cursor_position() const override
  {
    return {};
  }

  Result<void> move_to(Point /*point*/) override
  {
    return {};
  }

  Result<void> mouse_down(Point /*point*/, MouseButton /*mouse_button*/) override
  {
    return {};
  }

  Result<void> mouse_up(Point /*point*/, MouseButton /*mouse_button*/) override
  {
    return {};
  }

  Result<void> button(Point /*point*/, MouseButton /*mouse_button*/, int /*count*/) override
  {
    return {};
  }

  Result<void> scroll(Point /*point*/, int /*delta*/) override
  {
    return {};
  }
};

// ---------------------------------------------------------------------------
// 返回值与动作顺序
// ---------------------------------------------------------------------------

TEST_CASE("automation: capture returns the backend frame", "[automation]")
{
  FakeRig rig;
  rig.screen->set_next_capture(make_image(4, 3, 144));

  const Result<Image> result = rig.actor->capture(Rect{0, 0, 4, 3});

  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == Size{4, 3});
  REQUIRE(result.value().dpi() == 144);
  REQUIRE(rig.screen->captures() == 1);

  // 动作段持锁：capture 也是动作，lock/unlock 各一次。
  REQUIRE(rig.lock->lock_calls() == 1);
  REQUIRE(rig.lock->unlock_calls() == 1);
}

TEST_CASE("automation: capture forwards backend capture errors", "[automation]")
{
  FakeRig rig;

  rig.screen->fail_next_capture(ErrorCode::CaptureFailed);
  const Result<Image> failed = rig.actor->capture(Rect{0, 0, 10, 10});
  REQUIRE_FALSE(failed.has_value());
  REQUIRE(failed.error().code == ErrorCode::CaptureFailed);
  REQUIRE_FALSE(failed.error().detail.empty());

  rig.screen->fail_next_capture(ErrorCode::ScreenUnavailable);
  const Result<Image> unavailable = rig.actor->capture(Rect{});
  REQUIRE_FALSE(unavailable.has_value());
  REQUIRE(unavailable.error().code == ErrorCode::ScreenUnavailable);
}

TEST_CASE("automation: mouse commands reach the backend in order", "[automation]")
{
  FakeRig rig;

  REQUIRE(rig.actor->move_to(Point{10, 20}).has_value());
  REQUIRE(rig.actor->click(Point{30, 40}, MouseButton::right, 2).has_value());
  REQUIRE(rig.actor->scroll(Point{50, 60}, -3).has_value());

  const std::vector<visipilot::platform::ScreenEvent>& events = rig.screen->events();
  REQUIRE(events.size() == 7);

  REQUIRE(std::holds_alternative<MoveEvent>(events[0]));
  REQUIRE(std::get<MoveEvent>(events[0]) == MoveEvent{Point{10, 20}});

  // 点击先 move 到目标点，然后两组 down/up（双击）。
  REQUIRE(std::holds_alternative<MoveEvent>(events[1]));
  REQUIRE(std::get<MoveEvent>(events[1]) == MoveEvent{Point{30, 40}});
  REQUIRE(std::holds_alternative<MouseDownEvent>(events[2]));
  REQUIRE(std::get<MouseDownEvent>(events[2]) == MouseDownEvent{Point{30, 40}, MouseButton::right});
  REQUIRE(std::holds_alternative<MouseUpEvent>(events[3]));
  REQUIRE(std::get<MouseUpEvent>(events[3]) == MouseUpEvent{Point{30, 40}, MouseButton::right});
  REQUIRE(std::holds_alternative<MouseDownEvent>(events[4]));
  REQUIRE(std::get<MouseDownEvent>(events[4]) == MouseDownEvent{Point{30, 40}, MouseButton::right});
  REQUIRE(std::holds_alternative<MouseUpEvent>(events[5]));
  REQUIRE(std::get<MouseUpEvent>(events[5]) == MouseUpEvent{Point{30, 40}, MouseButton::right});

  REQUIRE(std::holds_alternative<ScrollEvent>(events[6]));
  REQUIRE(std::get<ScrollEvent>(events[6]) == ScrollEvent{Point{50, 60}, -3});

  REQUIRE(rig.screen->cursor_position() == Point{30, 40});
}

TEST_CASE("automation: text and key reach the input sink", "[automation]")
{
  FakeRig rig;
  const KeyCombo combo{{"Ctrl", "A"}};

  REQUIRE(rig.actor->type_text("中文🙂").has_value());
  REQUIRE(rig.actor->key(combo).has_value());

  const std::vector<InputEvent>& events = rig.input->events();
  // 文本按 UTF-8 码点逐字符调用 text()：中 / 文 / 🙂 各一条。
  REQUIRE(events.size() == 5);
  REQUIRE(std::holds_alternative<TextEvent>(events[0]));
  REQUIRE(std::get<TextEvent>(events[0]).utf8 == "中");
  REQUIRE(std::get<TextEvent>(events[1]).utf8 == "文");
  REQUIRE(std::get<TextEvent>(events[2]).utf8 == "🙂");
  // 组合键走 down → up，不再有复合的 KeyPressEvent。
  REQUIRE(std::holds_alternative<KeyDownEvent>(events[3]));
  REQUIRE(std::get<KeyDownEvent>(events[3]).combo == combo);
  REQUIRE(std::holds_alternative<KeyUpEvent>(events[4]));
  REQUIRE(std::get<KeyUpEvent>(events[4]).combo == combo);

  REQUIRE(rig.lock->lock_calls() == 2);
  REQUIRE(rig.lock->unlock_calls() == 2);
}

TEST_CASE("automation: every command holds the ipc lock around its action", "[automation]")
{
  FakeRig rig;
  rig.screen->set_next_capture(make_image(1, 1));

  REQUIRE(rig.actor->capture(Rect{0, 0, 1, 1}).has_value());
  REQUIRE(rig.actor->move_to(Point{1, 2}).has_value());
  REQUIRE(rig.actor->click(Point{3, 4}, MouseButton::left, 1).has_value());
  REQUIRE(rig.actor->scroll(Point{5, 6}, 1).has_value());
  REQUIRE(rig.actor->type_text("x").has_value());
  REQUIRE(rig.actor->key(KeyCombo{{"F5"}}).has_value());

  REQUIRE(rig.lock->lock_calls() == 6);
  REQUIRE(rig.lock->unlock_calls() == 6);
  REQUIRE_FALSE(rig.lock->locked());
}

TEST_CASE("automation: twenty clicks keep submission order", "[automation]")
{
  FakeRig rig;

  std::vector<Point> expected;
  for (int index = 0; index < 20; ++index)
  {
    const Point point{index, index * 2};
    REQUIRE(rig.actor->click(point, MouseButton::left, 1).has_value());
    expected.push_back(point);
  }

  const std::vector<visipilot::platform::ScreenEvent>& events = rig.screen->events();
  // 每次单击 = move + down + up。
  REQUIRE(events.size() == 3 * expected.size());
  for (std::size_t index = 0; index < expected.size(); ++index)
  {
    const std::size_t base = 3 * index;
    REQUIRE(std::holds_alternative<MoveEvent>(events[base]));
    REQUIRE(std::get<MoveEvent>(events[base]) == MoveEvent{expected[index]});
    REQUIRE(std::holds_alternative<MouseDownEvent>(events[base + 1]));
    REQUIRE(std::get<MouseDownEvent>(events[base + 1]) ==
            MouseDownEvent{expected[index], MouseButton::left});
    REQUIRE(std::holds_alternative<MouseUpEvent>(events[base + 2]));
    REQUIRE(std::get<MouseUpEvent>(events[base + 2]) ==
            MouseUpEvent{expected[index], MouseButton::left});
  }

  REQUIRE(rig.screen->cursor_position() == Point{19, 38});
}

TEST_CASE("automation: concurrent callers never overlap backend calls", "[automation]")
{
  auto probe = std::make_unique<ProbeScreenBackend>();
  ProbeScreenBackend* backend = probe.get();
  auto actor = make_actor_with_screen(std::move(probe), std::chrono::seconds{5});

  constexpr int kCallers = 4;
  constexpr int kPerCaller = 5;
  std::atomic<int> failures{0};

  std::vector<std::thread> callers;
  callers.reserve(kCallers);
  for (int caller = 0; caller < kCallers; ++caller)
  {
    callers.emplace_back(
        [&actor, &failures, caller]
        {
          for (int index = 0; index < kPerCaller; ++index)
          {
            const Result<void> result = actor->click(Point{caller, index}, MouseButton::left, 1);
            if (!result.has_value())
            {
              failures.fetch_add(1, std::memory_order_acq_rel);
            }
          }
        });
  }
  for (std::thread& caller : callers)
  {
    caller.join();
  }

  REQUIRE(failures.load() == 0);
  REQUIRE(backend->calls() == static_cast<std::size_t>(kCallers * kPerCaller));
  REQUIRE(backend->max_active() == 1);
  REQUIRE(backend->points().size() == static_cast<std::size_t>(kCallers * kPerCaller));

  // 所有动作都来自同一个工作线程，而且不是调用方线程——复刻架构 §6 的"唯一自动化线程"。
  const std::set<std::thread::id> threads = backend->threads();
  REQUIRE(threads.size() == 1);
  REQUIRE(*threads.begin() != std::this_thread::get_id());
}

// ---------------------------------------------------------------------------
// 时序（InputTiming）
// ---------------------------------------------------------------------------

TEST_CASE("automation: Screen injects the Settings timing into the actor",
          "[automation][timing]")
{
  FakeRig rig;

  visipilot::Settings settings;
  settings.mouse_move_delay_ms = 12;
  settings.mouse_click_hold_ms = 34;
  settings.mouse_double_click_interval_ms = 56;
  settings.mouse_post_click_delay_ms = 78;
  settings.key_press_duration_ms = 90;
  settings.key_interval_ms = 11;
  settings.text_typing_interval_ms = 22;
  settings.scroll_delay_ms = 33;

  visipilot::Screen screen{*rig.actor, settings, rig.screen->monitors()};
  REQUIRE(rig.actor->timing() == visipilot::input_timing_from(settings));
  REQUIRE(screen.input_timing() == visipilot::input_timing_from(settings));
  REQUIRE(rig.actor->timing().mouse_click_hold == std::chrono::milliseconds{34});
  REQUIRE(rig.actor->timing().scroll_delay == std::chrono::milliseconds{33});
}

TEST_CASE("automation: timing is configurable and readable", "[automation][timing]")
{
  FakeRig rig;
  const InputTiming timing{std::chrono::milliseconds{11}, std::chrono::milliseconds{22},
                           std::chrono::milliseconds{33}, std::chrono::milliseconds{44},
                           std::chrono::milliseconds{55}, std::chrono::milliseconds{66},
                           std::chrono::milliseconds{77}, std::chrono::milliseconds{88}};
  rig.actor->set_timing(timing);
  REQUIRE(rig.actor->timing() == timing);
}

TEST_CASE("automation: click holds the button and waits before/after", "[automation][timing]")
{
  FakeRig rig;
  rig.actor->set_timing(InputTiming{std::chrono::milliseconds{40}, std::chrono::milliseconds{50},
                                   std::chrono::milliseconds{0}, std::chrono::milliseconds{30},
                                   std::chrono::milliseconds{0}, std::chrono::milliseconds{0},
                                   std::chrono::milliseconds{0}, std::chrono::milliseconds{0}});

  const auto started = std::chrono::steady_clock::now();
  REQUIRE(rig.actor->click(Point{3, 4}, MouseButton::left, 1).has_value());
  const auto elapsed = std::chrono::steady_clock::now() - started;

  REQUIRE(elapsed >= std::chrono::milliseconds{40 + 50 + 30});
  REQUIRE(rig.screen->events().size() == 3);
  REQUIRE(std::holds_alternative<MoveEvent>(rig.screen->events()[0]));
  REQUIRE(std::holds_alternative<MouseDownEvent>(rig.screen->events()[1]));
  REQUIRE(std::holds_alternative<MouseUpEvent>(rig.screen->events()[2]));

  // 按下到抬起的间隔就是 hold（事件时间戳来自 fake 的记录时刻）。
  const std::vector<std::chrono::steady_clock::time_point>& times = rig.screen->event_times();
  REQUIRE(times.size() == 3);
  REQUIRE(std::chrono::duration_cast<std::chrono::milliseconds>(times[2] - times[1]) >=
          std::chrono::milliseconds{50});
}

TEST_CASE("automation: double click emits two pairs separated by the configured interval",
          "[automation][timing]")
{
  FakeRig rig;
  rig.actor->set_timing(InputTiming{std::chrono::milliseconds{0}, std::chrono::milliseconds{10},
                                   std::chrono::milliseconds{80}, std::chrono::milliseconds{0},
                                   std::chrono::milliseconds{0}, std::chrono::milliseconds{0},
                                   std::chrono::milliseconds{0}, std::chrono::milliseconds{0}});

  const auto started = std::chrono::steady_clock::now();
  REQUIRE(rig.actor->click(Point{7, 8}, MouseButton::left, 2).has_value());
  const auto elapsed = std::chrono::steady_clock::now() - started;
  REQUIRE(elapsed >= std::chrono::milliseconds{80 + 2 * 10});

  const std::vector<visipilot::platform::ScreenEvent>& events = rig.screen->events();
  REQUIRE(events.size() == 5);
  REQUIRE(std::holds_alternative<MoveEvent>(events[0]));
  REQUIRE(std::holds_alternative<MouseDownEvent>(events[1]));
  REQUIRE(std::holds_alternative<MouseUpEvent>(events[2]));
  REQUIRE(std::holds_alternative<MouseDownEvent>(events[3]));
  REQUIRE(std::holds_alternative<MouseUpEvent>(events[4]));

  // 第一次抬起（events[2]）到第二次按下（events[3]）之间至少隔了双击间隔。
  const std::vector<std::chrono::steady_clock::time_point>& times = rig.screen->event_times();
  REQUIRE(times.size() == 5);
  const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(times[3] - times[2]);
  REQUIRE(gap >= std::chrono::milliseconds{80});
}

TEST_CASE("automation: key down is held for key_press_duration then released",
          "[automation][timing]")
{
  FakeRig rig;
  rig.actor->set_timing(timing_with(&InputTiming::key_press_duration,
                                    std::chrono::milliseconds{45}));

  const auto started = std::chrono::steady_clock::now();
  REQUIRE(rig.actor->key(KeyCombo{{"Ctrl", "A"}}).has_value());
  const auto elapsed = std::chrono::steady_clock::now() - started;

  REQUIRE(elapsed >= std::chrono::milliseconds{45});
  const std::vector<InputEvent>& events = rig.input->events();
  REQUIRE(events.size() == 2);
  REQUIRE(std::holds_alternative<KeyDownEvent>(events[0]));
  REQUIRE(std::holds_alternative<KeyUpEvent>(events[1]));
}

TEST_CASE("automation: consecutive keys are separated by key_interval", "[automation][timing]")
{
  FakeRig rig;
  InputTiming timing = zero_timing();
  timing.key_press_duration = std::chrono::milliseconds{10};
  timing.key_interval = std::chrono::milliseconds{30};
  rig.actor->set_timing(timing);

  const auto started = std::chrono::steady_clock::now();
  REQUIRE(rig.actor->key(KeyCombo{{"A"}}).has_value());
  REQUIRE(rig.actor->key(KeyCombo{{"B"}}).has_value());
  const auto elapsed = std::chrono::steady_clock::now() - started;

  // 每个键 = duration + interval。
  REQUIRE(elapsed >= std::chrono::milliseconds{2 * (10 + 30)});
  REQUIRE(rig.input->events().size() == 4);
}

TEST_CASE("automation: type_text sends one code point per text() call", "[automation][timing]")
{
  FakeRig rig;
  rig.actor->set_timing(zero_timing());

  REQUIRE(rig.actor->type_text("中文🙂").has_value());
  const std::vector<InputEvent>& events = rig.input->events();
  REQUIRE(events.size() == 3);
  REQUIRE(std::get<TextEvent>(events[0]).utf8 == "中");
  REQUIRE(std::get<TextEvent>(events[1]).utf8 == "文");
  REQUIRE(std::get<TextEvent>(events[2]).utf8 == "🙂");

  // 空文本不调用 text()，直接成功。
  REQUIRE(rig.actor->type_text("").has_value());
  REQUIRE(rig.input->events().size() == 3);
}

TEST_CASE("automation: type_text sleeps between characters", "[automation][timing]")
{
  FakeRig rig;
  rig.actor->set_timing(
      timing_with(&InputTiming::text_typing_interval, std::chrono::milliseconds{25}));

  const auto started = std::chrono::steady_clock::now();
  REQUIRE(rig.actor->type_text("abcd").has_value());
  const auto elapsed = std::chrono::steady_clock::now() - started;

  // 4 个字符之间 3 次等待（最后一个字符之后不再等）。
  REQUIRE(elapsed >= std::chrono::milliseconds{3 * 25});
  REQUIRE(rig.input->events().size() == 4);
}

TEST_CASE("automation: type_text rejects invalid UTF-8 without partial input",
          "[automation][timing]")
{
  FakeRig rig;
  rig.actor->set_timing(zero_timing());

  const Result<void> result = rig.actor->type_text(std::string{"\xF0\x9F\x99", 3});
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::InvalidArgument);
  REQUIRE(rig.input->events().empty());
}

TEST_CASE("automation: scroll waits scroll_delay before scrolling", "[automation][timing]")
{
  FakeRig rig;
  rig.actor->set_timing(
      timing_with(&InputTiming::scroll_delay, std::chrono::milliseconds{40}));

  const auto started = std::chrono::steady_clock::now();
  REQUIRE(rig.actor->scroll(Point{1, 2}, 3).has_value());
  const auto elapsed = std::chrono::steady_clock::now() - started;

  REQUIRE(elapsed >= std::chrono::milliseconds{40});
  REQUIRE(rig.screen->events().size() == 1);
  REQUIRE(std::holds_alternative<ScrollEvent>(rig.screen->events()[0]));
}

TEST_CASE("automation: abort interrupts a long timing sleep promptly", "[automation][timing]")
{
  FakeRig rig;
  rig.actor->set_timing(
      timing_with(&InputTiming::mouse_move_delay, std::chrono::milliseconds{5000}));

  auto future = std::async(std::launch::async,
                           [&rig] { return rig.actor->click(Point{1, 2}, MouseButton::left, 1); });
  std::this_thread::sleep_for(std::chrono::milliseconds{50});

  const auto started = std::chrono::steady_clock::now();
  rig.actor->request_abort();
  REQUIRE(future.wait_for(std::chrono::seconds{1}) == std::future_status::ready);
  const auto elapsed = std::chrono::steady_clock::now() - started;
  REQUIRE(elapsed < std::chrono::milliseconds{200});

  const Result<void> result = future.get();
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::Timeout);
  REQUIRE(result.error().detail == "aborted");

  // 移动前的等待被中止，动作没有碰到后端。
  REQUIRE(rig.screen->events().empty());
}

TEST_CASE("automation: abort during the hold still releases the button", "[automation][timing]")
{
  FakeRig rig;
  rig.actor->set_timing(
      timing_with(&InputTiming::mouse_click_hold, std::chrono::milliseconds{5000}));

  auto future = std::async(std::launch::async,
                           [&rig] { return rig.actor->click(Point{4, 5}, MouseButton::left, 1); });
  // 等 worker 走过 move delay（0）并按下；50 ms 足够稳定，不依赖后端门闩。
  std::this_thread::sleep_for(std::chrono::milliseconds{50});

  const auto started = std::chrono::steady_clock::now();
  rig.actor->request_abort();
  REQUIRE(future.wait_for(std::chrono::seconds{1}) == std::future_status::ready);
  REQUIRE(std::chrono::steady_clock::now() - started < std::chrono::milliseconds{200});

  const Result<void> result = future.get();
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().detail == "aborted");

  const std::vector<visipilot::platform::ScreenEvent>& events = rig.screen->events();
  REQUIRE(events.size() == 3);
  REQUIRE(std::holds_alternative<MoveEvent>(events[0]));
  REQUIRE(std::holds_alternative<MouseDownEvent>(events[1]));
  REQUIRE(std::holds_alternative<MouseUpEvent>(events[2]));
}

TEST_CASE("automation: click validates the click count", "[automation][timing]")
{
  FakeRig rig;
  for (const int count : {0, -1, 3})
  {
    const Result<void> result = rig.actor->click(Point{1, 1}, MouseButton::left, count);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::InvalidArgument);
  }
  REQUIRE(rig.screen->events().empty());
}

// ---------------------------------------------------------------------------
// 超时与中止
// ---------------------------------------------------------------------------

TEST_CASE("automation: command times out while the action blocks", "[automation]")
{
  auto gated = std::make_unique<GatedScreenBackend>();
  GatedScreenBackend* backend = gated.get();
  auto actor = make_actor_with_screen(std::move(gated), std::chrono::milliseconds{100});

  const auto started = std::chrono::steady_clock::now();
  const Result<void> result = actor->click(Point{1, 2}, MouseButton::left, 1);
  const auto elapsed = std::chrono::steady_clock::now() - started;

  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::Timeout);
  REQUIRE(result.error().detail.find("timed out") != std::string::npos);
  REQUIRE(elapsed >= std::chrono::milliseconds{100});

  // 迟到的结果被丢弃，但 worker 随后恢复服务：放行动作后下一条命令正常完成。
  REQUIRE(backend->wait_until_entered(std::chrono::seconds{2}));
  backend->release();

  REQUIRE(actor->move_to(Point{5, 6}).has_value());
  REQUIRE(actor->running());
}

TEST_CASE("automation: abort rewrites an in-flight command to aborted", "[automation]")
{
  auto gated = std::make_unique<GatedScreenBackend>();
  GatedScreenBackend* backend = gated.get();
  auto actor = make_actor_with_screen(std::move(gated), std::chrono::seconds{5});

  auto future = std::async(std::launch::async,
                           [&actor] { return actor->click(Point{7, 8}, MouseButton::left, 1); });
  REQUIRE(backend->wait_until_entered(std::chrono::seconds{2}));

  actor->request_abort();
  REQUIRE(actor->abort_requested());
  actor->request_abort(); // 幂等
  REQUIRE(actor->abort_requested());

  backend->release();

  REQUIRE(future.wait_for(std::chrono::seconds{2}) == std::future_status::ready);
  const Result<void> result = future.get();
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::Timeout);
  REQUIRE(result.error().detail == "aborted");

  // 闩锁：新命令在提交点被拒绝，不再入队，也不触碰后端。
  const Result<void> rejected = actor->click(Point{9, 10}, MouseButton::left, 1);
  REQUIRE_FALSE(rejected.has_value());
  REQUIRE(rejected.error().code == ErrorCode::Timeout);
  REQUIRE(rejected.error().detail == "aborted");
  REQUIRE(backend->button_calls() == 1);
}

TEST_CASE("automation: abort drains queued commands without running them", "[automation]")
{
  auto gated = std::make_unique<GatedScreenBackend>();
  GatedScreenBackend* backend = gated.get();
  auto actor = make_actor_with_screen(std::move(gated), std::chrono::seconds{5});

  auto in_flight = std::async(std::launch::async,
                              [&actor] { return actor->click(Point{1, 1}, MouseButton::left, 1); });
  REQUIRE(backend->wait_until_entered(std::chrono::seconds{2}));

  std::vector<std::future<Result<void>>> queued;
  for (int index = 0; index < 3; ++index)
  {
    queued.push_back(
        std::async(std::launch::async, [&actor, index]
                   { return actor->click(Point{index, index}, MouseButton::left, 1); }));
  }

  // 给提交线程一点时间入队；即使某个提交晚于 abort，提交点也会直接返回 aborted，
  // 下面的断言对两种先后顺序都成立。
  std::this_thread::sleep_for(std::chrono::milliseconds{50});
  actor->request_abort();
  backend->release();

  REQUIRE(in_flight.wait_for(std::chrono::seconds{2}) == std::future_status::ready);
  const Result<void> in_flight_result = in_flight.get();
  REQUIRE_FALSE(in_flight_result.has_value());
  REQUIRE(in_flight_result.error().detail == "aborted");

  for (auto& future : queued)
  {
    REQUIRE(future.wait_for(std::chrono::seconds{2}) == std::future_status::ready);
    const Result<void> result = future.get();
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::Timeout);
    REQUIRE(result.error().detail == "aborted");
  }

  // 排队的命令一条都没执行：后端只见过进行中的那一次调用。
  REQUIRE(backend->button_calls() == 1);
}

TEST_CASE("automation: abort latches and rejects later commands", "[automation]")
{
  FakeRig rig;

  rig.actor->request_abort();
  rig.actor->request_abort();
  REQUIRE(rig.actor->abort_requested());

  const Result<Image> capture = rig.actor->capture(Rect{0, 0, 2, 2});
  const Result<void> click = rig.actor->click(Point{1, 1}, MouseButton::left, 1);

  REQUIRE_FALSE(capture.has_value());
  REQUIRE(capture.error().code == ErrorCode::Timeout);
  REQUIRE(capture.error().detail == "aborted");
  REQUIRE_FALSE(click.has_value());
  REQUIRE(click.error().code == ErrorCode::Timeout);
  REQUIRE(click.error().detail == "aborted");

  REQUIRE(rig.screen->captures() == 0);
  REQUIRE(rig.screen->events().empty());
  REQUIRE(rig.lock->lock_calls() == 0);
}

// ---------------------------------------------------------------------------
// 锁失败与异常
// ---------------------------------------------------------------------------

TEST_CASE("automation: ipc lock failure aborts the action", "[automation]")
{
  FakeRig rig;
  rig.lock->fail_next_lock(ErrorCode::PermissionDenied);

  const Result<void> blocked = rig.actor->click(Point{1, 2}, MouseButton::left, 1);
  REQUIRE_FALSE(blocked.has_value());
  REQUIRE(blocked.error().code == ErrorCode::PermissionDenied);
  REQUIRE(blocked.error().detail.find("fake") != std::string::npos);

  // 没拿到锁就不执行动作；ScopedIpcLock 也不会对失败的 lock 调 unlock。
  REQUIRE(rig.screen->events().empty());
  REQUIRE(rig.lock->lock_calls() == 1);
  REQUIRE(rig.lock->unlock_calls() == 0);

  // 注入只影响一次：下一条命令正常取锁、执行、释放。
  REQUIRE(rig.actor->click(Point{1, 2}, MouseButton::left, 1).has_value());
  REQUIRE(rig.lock->lock_calls() == 2);
  REQUIRE(rig.lock->unlock_calls() == 1);
  REQUIRE(rig.screen->events().size() == 3); // move + down + up
}

TEST_CASE("automation: backend exceptions become ScriptError", "[automation]")
{
  auto actor =
      make_actor_with_screen(std::make_unique<ThrowingScreenBackend>(), std::chrono::seconds{5});

  const Result<void> standard = actor->click(Point{0, 0}, MouseButton::left, 1);
  REQUIRE_FALSE(standard.has_value());
  REQUIRE(standard.error().code == ErrorCode::ScriptError);
  REQUIRE(standard.error().detail.find("backend exploded") != std::string::npos);

  const Result<void> unknown = actor->click(Point{0, 0}, MouseButton::left, 1);
  REQUIRE_FALSE(unknown.has_value());
  REQUIRE(unknown.error().code == ErrorCode::ScriptError);
  REQUIRE(unknown.error().detail.find("unknown exception") != std::string::npos);

  // 异常没有穿出工作线程：线程仍在，后续命令正常。
  REQUIRE(actor->running());
  REQUIRE(actor->move_to(Point{3, 4}).has_value());
}

// ---------------------------------------------------------------------------
// capture（Result<Image> 实例化）的超时/中止/锁失败/异常
// ---------------------------------------------------------------------------

TEST_CASE("automation: capture lock failure skips the capture", "[automation]")
{
  FakeRig rig;
  rig.lock->fail_next_lock(ErrorCode::InputBlocked);

  const Result<Image> result = rig.actor->capture(Rect{0, 0, 4, 3});
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::InputBlocked);

  // 没拿到锁就不执行动作：假后端的捕获计数保持 0。
  REQUIRE(rig.screen->captures() == 0);
}

TEST_CASE("automation: capture times out while the capture blocks", "[automation]")
{
  auto gated = std::make_unique<GatedScreenBackend>();
  GatedScreenBackend* backend = gated.get();
  backend->gate_capture();
  auto actor = make_actor_with_screen(std::move(gated), std::chrono::milliseconds{100});

  const Result<Image> result = actor->capture(Rect{0, 0, 2, 2});
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::Timeout);
  REQUIRE(result.error().detail.find("timed out") != std::string::npos);

  // 迟到的结果被丢弃，worker 放行后恢复服务。
  REQUIRE(backend->wait_until_entered(std::chrono::seconds{2}));
  backend->release();
  REQUIRE(actor->move_to(Point{1, 1}).has_value());
}

TEST_CASE("automation: abort rewrites an in-flight capture to aborted", "[automation]")
{
  auto gated = std::make_unique<GatedScreenBackend>();
  GatedScreenBackend* backend = gated.get();
  backend->gate_capture();
  auto actor = make_actor_with_screen(std::move(gated), std::chrono::seconds{5});

  auto future =
      std::async(std::launch::async, [&actor] { return actor->capture(Rect{0, 0, 2, 2}); });
  REQUIRE(backend->wait_until_entered(std::chrono::seconds{2}));

  actor->request_abort();
  backend->release();

  REQUIRE(future.wait_for(std::chrono::seconds{2}) == std::future_status::ready);
  const Result<Image> result = future.get();
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::Timeout);
  REQUIRE(result.error().detail == "aborted");
  REQUIRE(backend->capture_calls() == 1);
}

TEST_CASE("automation: capture exception becomes ScriptError", "[automation]")
{
  auto actor =
      make_actor_with_screen(std::make_unique<ThrowingCaptureBackend>(), std::chrono::seconds{5});

  const Result<Image> result = actor->capture(Rect{0, 0, 1, 1});
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::ScriptError);
  REQUIRE(result.error().detail.find("capture exploded") != std::string::npos);
  REQUIRE(actor->running());
}

// ---------------------------------------------------------------------------
// 生命周期与超时配置
// ---------------------------------------------------------------------------

TEST_CASE("automation: default timeout is configurable and clamped", "[automation]")
{
  FakeRig configured{std::chrono::milliseconds{250}};
  REQUIRE(configured.actor->default_timeout() == std::chrono::milliseconds{250});

  FakeRig zero{std::chrono::milliseconds{0}};
  REQUIRE(zero.actor->default_timeout() == AutomationActor::kMinCommandTimeout);

  FakeRig negative{std::chrono::milliseconds{-50}};
  REQUIRE(negative.actor->default_timeout() == AutomationActor::kMinCommandTimeout);

  FakeRig defaults;
  REQUIRE(defaults.actor->default_timeout() == AutomationActor::kDefaultCommandTimeout);
}

TEST_CASE("automation: shutdown makes commands return NotInitialized", "[automation]")
{
  FakeRig rig;
  REQUIRE(rig.actor->running());
  REQUIRE(rig.actor->click(Point{1, 1}, MouseButton::left, 1).has_value());

  rig.actor->shutdown();
  REQUIRE_FALSE(rig.actor->running());

  const Result<Image> capture = rig.actor->capture(Rect{0, 0, 2, 2});
  REQUIRE_FALSE(capture.has_value());
  REQUIRE(capture.error().code == ErrorCode::NotInitialized);
  REQUIRE(capture.error().detail == "automation actor is not running");
  REQUIRE(rig.screen->captures() == 0);

  // 幂等：再调 shutdown（以及之后的析构）都不会重复 join 或崩溃。
  rig.actor->shutdown();
  REQUIRE_FALSE(rig.actor->running());
}

TEST_CASE("automation: shutdown drains queued commands without running them", "[automation]")
{
  auto gated = std::make_unique<GatedScreenBackend>();
  GatedScreenBackend* backend = gated.get();
  auto actor = make_actor_with_screen(std::move(gated), std::chrono::milliseconds{100});

  // 第一条命令占住 worker：调用方 100 ms 后超时，但 worker 仍阻塞在动作里。
  auto in_flight = std::async(std::launch::async,
                              [&actor] { return actor->click(Point{1, 1}, MouseButton::left, 1); });
  REQUIRE(backend->wait_until_entered(std::chrono::seconds{2}));

  // 第二条命令排在队尾；它同样在 100 ms 后超时，而"超时（而不是 NotInitialized/
  // aborted）"本身就证明它已经入队——不靠 sleep 猜时序。
  auto queued = std::async(std::launch::async,
                           [&actor] { return actor->click(Point{2, 2}, MouseButton::left, 1); });
  REQUIRE(queued.wait_for(std::chrono::seconds{2}) == std::future_status::ready);
  const Result<void> queued_result = queued.get();
  REQUIRE_FALSE(queued_result.has_value());
  REQUIRE(queued_result.error().code == ErrorCode::Timeout);
  REQUIRE(queued_result.error().detail.find("timed out") != std::string::npos);

  // shutdown 等当前动作结束；由第三个线程放行它。worker 随后把队列里的第二条命令抽出来，
  // 在 run_action 的停止检查处直接结束（不执行后端调用）。
  std::thread releaser{[backend]
                       {
                         std::this_thread::sleep_for(std::chrono::milliseconds{50});
                         backend->release();
                       }};

  actor->shutdown();
  releaser.join();

  // 第一条命令的调用方早已超时返回，结果被丢弃。
  REQUIRE(in_flight.wait_for(std::chrono::seconds{2}) == std::future_status::ready);
  REQUIRE_FALSE(in_flight.get().has_value());

  // 第二条命令从未执行：后端只见过第一条的调用。
  REQUIRE(backend->button_calls() == 1);
}

TEST_CASE("automation: incomplete platform reports NotInitialized", "[automation]")
{
  // 全部为空：`platform_.screen == nullptr` 命中。
  AutomationActor actor{Platform{}};

  REQUIRE_FALSE(actor.running());
  REQUIRE(actor.default_timeout() == AutomationActor::kDefaultCommandTimeout);

  const Result<void> result = actor.click(Point{0, 0}, MouseButton::left, 1);
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::NotInitialized);
  REQUIRE(result.error().detail == "automation actor is not running");

  // 只有 screen：第二项（input）判定命中，且同样不开线程。
  Platform screen_only;
  screen_only.screen = std::make_unique<FakeScreenBackend>();
  AutomationActor missing_input{std::move(screen_only)};
  REQUIRE_FALSE(missing_input.running());
  REQUIRE_FALSE(missing_input.type_text("x").has_value());

  // screen + input 但缺 lock：第三项判定命中。
  Platform missing_lock_platform;
  missing_lock_platform.screen = std::make_unique<FakeScreenBackend>();
  missing_lock_platform.input = std::make_unique<FakeInputSink>();
  AutomationActor missing_lock{std::move(missing_lock_platform)};
  REQUIRE_FALSE(missing_lock.running());
  REQUIRE_FALSE(missing_lock.capture(Rect{0, 0, 1, 1}).has_value());
}

TEST_CASE("automation: actor is neither copyable nor movable", "[automation]")
{
  STATIC_REQUIRE(!std::is_copy_constructible_v<AutomationActor>);
  STATIC_REQUIRE(!std::is_copy_assignable_v<AutomationActor>);
  STATIC_REQUIRE(!std::is_move_constructible_v<AutomationActor>);
  STATIC_REQUIRE(!std::is_move_assignable_v<AutomationActor>);
}

} // namespace
