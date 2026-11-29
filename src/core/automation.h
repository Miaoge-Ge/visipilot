/**
 * @file  automation.h
 * @brief `AutomationActor`：单工作线程串行执行屏幕/输入命令，可中止、可超时。
 *
 * 架构 §6 把本类定为进程内**唯一**允许调用 `ScreenBackend`/`InputSink` 的线程：
 * UI 线程、CLI 线程、Python 绑定都只提交命令（`submit`），由工作线程串行执行，
 * 复刻上游"任意客户端不得交叠点击"的语义。跨进程再由 `platform::IpcLock` 兜一层
 * （见各命令的动作段）。
 *
 * ## 线程模型
 *
 * - 构造时启动一个工作线程；所有命令进入 `std::function<void()>` 队列，由
 *   `std::condition_variable` 唤醒，**严格串行**执行；
 * - 每个命令带一份 `std::promise<Result<T>>`/`std::future<Result<T>>`：工作线程写结果，
 *   调用线程最多等 `default_timeout()`；
 * - `platform::Platform` 由 actor 独占持有（move 进来），工作线程是它唯一的调用者，
 *   因此平台接口本身不需要加锁（backend.h 的约定）；
 * - 公共方法可以从任意线程并发调用（内部用互斥体保护队列、用原子量保护状态）；
 *   同一时刻只有一条命令在跑，其余排队。
 *
 * ## 超时语义
 *
 * 每个命令的等待上限是构造时给定的 `default_timeout`（默认 1000 ms，小于 1 ms 的
 * 取值按 1 ms 处理）。超时从**提交**开始算，包含排队时间：
 *
 * - 等待到期返回 `ErrorCode::Timeout`（detail 形如 `command timed out after 20 ms`），
 *   调用线程立刻返回；工作线程**不会被杀掉**，它稍后完成的结果被丢弃（`promise` 由
 *   队列里的闭包持有，写进一个没人观察的共享状态，不会泄漏也不会抛异常）；
 * - 超时不取消已经发出的动作：`SendInput`/`GDI` 调用本身不可中断，actor 能做的是
 *   不把迟到的结果交给调用方。排队中但尚未开始的命令仍会在轮到时执行——这是"超时是
 *   调用方等待上限，不是动作取消"的直接后果，调用方要取消请用 `request_abort()`。
 *
 * ## 中止语义（为什么复用 `ErrorCode::Timeout`）
 *
 * `ErrorCode` 是冻结的枚举（core/errors.h 被 CLI/Python 共享），Step 8 不新增
 * `Aborted`，而是复用 `ErrorCode::Timeout` + detail **`"aborted"`** 表达"命令因中止
 * 未执行"。判断方式固定为 `code == Timeout && detail == "aborted"`；两者不能只靠
 * detail 区分，因为真实超时的 detail 形如 `command timed out after N ms`。
 *
 * 中止是**闩锁**：
 * - `request_abort()` 置位后，尚未开始的命令在工作线程里直接返回 aborted，**不会
 *   触碰屏幕**（队列被快速抽干）；
 * - 正在执行的命令在动作返回后立刻改写成 aborted（原结果丢弃）：中止优先于成功，
 *   也优先于后端自己的错误；
 * - 置位之后**新提交**的命令在提交点直接返回 aborted，不再入队；没有"清除中止"的
 *   接口——与"一次脚本运行一个 actor"的生命周期一致（IDE 的停止按钮结束本次运行，
 *   下一次运行重建 actor）；
 * - `request_abort()` 可以重复调用（幂等），也可以与 `shutdown()`/析构并发调用。
 *
 * 中止不中断已经进入平台的阻塞调用（与超时同理）：最坏情况是调用方等到自己的
 * `default_timeout` 到期。工作线程仍会在这个动作返回后把结果改写成 aborted 并退出
 * 该命令，之后继续抽干队列。
 *
 * ## 输入时序（InputTiming）
 *
 * 每个动作都按构造时由 `Screen` 注入的 `InputTiming` 执行：
 * `click` = 移动前等待 → 按下 → 保持 → 抬起 →（双击）间隔后重复一次 → 点击后等待；
 * `move_to`/`scroll` 在动前等待；`key` = key_down → 保持 → key_up → 键间隔；
 * `type_text` 按 UTF-8 码点逐字符 `text()` 并在字符之间等待。
 *
 * 所有等待都在工作线程上用 `sleep_interruptible()` 分段执行：`request_abort()` 之后
 * 最迟约 50 ms 返回（远小于 200 ms 的验收线），不会让停止按钮等满 5 s 配置值。
 * 保持期间中止时仍会补发 mouse_up/key_up，避免真实桌面留下按住的键。
 *
 * ## 动作段与跨进程锁
 *
 * 每条命令都是"动作段"：工作线程先构造 `platform::ScopedIpcLock`（来自
 * `platform.lock`），拿到锁才执行后端调用，作用域结束自动 `unlock()`。lock 失败
 * （例如 `PermissionDenied`/`InputBlocked`）直接作为命令结果上报，**不执行**动作，
 * 因此失败路径也不会留下"没锁就点了一下"的副作用。`ScopedIpcLock` 只在 lock 成功
 * 时才 unlock，配对关系由它保证。
 *
 * ## 生命周期
 *
 * `shutdown()`（析构函数等价于调用它）：
 * 1. 置停止标志并 `notify_all` 唤醒工作线程；
 * 2. 工作线程把队列里剩下的命令逐条抽出来，但只把它们标记为
 *    `ErrorCode::NotInitialized`（detail 见下），**不执行**后端动作；
 * 3. `join` 工作线程。
 *
 * 停止之后（含 `Platform` 三件套不完整导致工作线程从未启动的情形）所有命令返回
 * `ErrorCode::NotInitialized`，detail 为 `"automation actor is not running"`。
 * 显式 `shutdown()` 是幂等的，也让"停止后的表现"可以被测试直接观察，而不必在对象
 * 销毁后调用成员函数（那是未定义行为）。
 *
 * 不要把 `shutdown()`/析构与正在阻塞命令的调用线程并发使用：析构期间对象已经不可
 * 用，调用线程必须先返回；`shutdown()` 会等当前动作结束，因此要在另一个线程里先
 * 放行被阻塞的平台调用（正常运行时不会发生，平台调用都有上限）。
 *
 * 异常：工作线程内任何异常（后端抛异常、`std::bad_alloc`）都在工作线程里被捕获并
 * 转成 `ErrorCode::ScriptError`，绝不穿出线程（否则 `std::terminate`）。
 */
#pragma once

#include <atomic>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "core/geometry.h"
#include "core/image.h"
#include "core/result.h"
#include "core/settings.h"
#include "platform/backend.h"

namespace visipilot
{

/**
 * @brief 鼠标/键盘动作的细粒度时序（毫秒）。
 *
 * 从 `Settings` 的八个毫秒字段派生（见 `input_timing_from`），由 `Screen` 在构造时
 * 注入到 `AutomationActor`。所有 sleep 都在工作线程上执行，并**分段轮询中止闩锁**：
 * `request_abort()` 之后最迟一个分段（5 ms）就会返回，不会等满 5 秒的配置值。
 *
 * 字段顺序与语义和 settings.json 的 `*Ms` 键一一对应：
 * 移动前等待、按下保持、双击两次按下之间、点击后等待、按键保持、键间隔、
 * 逐字符间隔、滚动前等待。
 */
struct InputTiming
{
  std::chrono::milliseconds mouse_move_delay{250};
  std::chrono::milliseconds mouse_click_hold{40};
  std::chrono::milliseconds mouse_double_click_interval{120};
  std::chrono::milliseconds mouse_post_click_delay{20};
  std::chrono::milliseconds key_press_duration{30};
  std::chrono::milliseconds key_interval{20};
  std::chrono::milliseconds text_typing_interval{10};
  std::chrono::milliseconds scroll_delay{50};

  bool operator==(const InputTiming&) const = default;
};

/**
 * @brief 单次点击的覆盖参数（可选）。
 *
 * 空 optional 表示沿用 `InputTiming`（Settings / 环境）里的对应值；有值时只覆盖本次
 * 点击，不改全局设置。这是 `click(..., hold_ms=..., button=...)` 的 C++ 承载。
 */
struct ClickOptions
{
  platform::MouseButton button = platform::MouseButton::left;
  int count = 1;
  std::optional<std::chrono::milliseconds> hold;
  std::optional<std::chrono::milliseconds> move_delay;
  std::optional<std::chrono::milliseconds> double_click_interval;
  std::optional<std::chrono::milliseconds> post_delay;
};

/**
 * @brief 从 `Settings` 的八个毫秒字段构造时序。
 *
 * 负值按 0 处理（settings 读盘已经钳制，这里防御直接构造的 Settings）；旧秒字段
 * （`move_mouse_delay` / `click_delay`）不参与——它们只由 load_settings 在缺少新键时
 * 迁移一次，之后以毫秒字段为准。
 *
 * @param settings 用户设置。
 * @return 时序；每项都不小于 0。
 */
[[nodiscard]] InputTiming input_timing_from(const Settings& settings);

/**
 * @brief 单个输入命令的建议等待上限。
 *
 * 时序可以配置到 5 s/项，若仍用固定的 1 s 命令超时，一个合法的双击会先返回
 * `Timeout`（动作仍在后台完成）。这里取"最坏一次点击"（移动 + 两次保持 + 双击间隔
 * + 点击后等待）加 500 ms 余量，且不小于 `AutomationActor::kDefaultCommandTimeout`。
 * 文本长度无法预知，逐字符输入的等待仍由调用方按需配置。
 *
 * @param timing 输入时序。
 * @return 不小于 1000 ms 的命令超时。
 */
[[nodiscard]] std::chrono::milliseconds command_timeout_for(const InputTiming& timing);

/**
 * @brief 串行执行屏幕/输入命令的工作线程门面。
 *
 * 见文件头注释：一个 actor 一个线程，命令按提交顺序串行执行，可超时、可中止。
 * 对象不可拷贝、不可移动（持有线程与平台对象）。
 */
class AutomationActor
{
public:
  /// 命令默认等待上限：1000 ms（Step 8 的约定值）。
  static constexpr std::chrono::milliseconds kDefaultCommandTimeout{1000};

  /// 允许的最小等待上限：1 ms。<= 0 的配置没有可用的 `wait_for` 语义，统一收到这里。
  static constexpr std::chrono::milliseconds kMinCommandTimeout{1};

  /**
   * @brief 接管平台对象并启动工作线程。
   *
   * `Platform` 三件套必须非空（`create_platform()` 的返回值保证这一点）。若为空，
   * 构造**不启动线程**，actor 处于"未初始化"状态：所有命令返回 `NotInitialized`，
   * 而不是解引用空指针。之所以不在构造函数里抛异常：构造失败没有 `Result` 通道，
   * 而"坏平台对象 = 每条命令都报错"是调用方已经必须处理的分支。
   *
   * @param platform        平台三件套（move 进来，actor 独占）。
   * @param default_timeout 每条命令的等待上限；<= 0 时按 `kMinCommandTimeout` 处理。
   */
  explicit AutomationActor(platform::Platform platform,
                           std::chrono::milliseconds default_timeout = kDefaultCommandTimeout);

  /**
   * @brief 停止工作线程并等待它退出（等价于 `shutdown()`）。
   *
   * 析构期间会阻塞到当前动作结束（平台调用不可中断）；队列里未开始的动作不会执行。
   */
  ~AutomationActor();

  AutomationActor(const AutomationActor&) = delete;
  AutomationActor& operator=(const AutomationActor&) = delete;
  AutomationActor(AutomationActor&&) = delete;
  AutomationActor& operator=(AutomationActor&&) = delete;

  /**
   * @brief 捕获一块屏幕区域（在工作线程上，持跨进程锁）。
   *
   * @param area 逻辑坐标区域（可越界、可为负；裁剪由后端负责）。
   * @return 成功时为物理像素帧；后端错误（`CaptureFailed`/`ScreenUnavailable` 等）、
   *         锁失败、超时或中止时返回对应错误。
   */
  Result<Image> capture(const Rect& area);

  /**
   * @brief 把光标移动到逻辑坐标 `point`。
   * @param point 目标点。
   * @return 成功为空；后端/锁/超时/中止错误见文件头。
   */
  Result<void> move_to(Point point);

  /**
   * @brief 在 `point` 处点击。
   * @param point        目标逻辑坐标。
   * @param mouse_button 鼠标键。
   * @param count        连击次数（1 = 单击，2 = 双击）；合法性由后端校验。
   * @return 成功为空；后端/锁/超时/中止错误见文件头。
   */
  Result<void> click(Point point, platform::MouseButton mouse_button, int count);

  /**
   * @brief 带单次覆盖参数的点击。
   *
   * `ClickOptions` 的空字段沿用当前 `InputTiming`；非空字段只作用于本次动作。
   * @param point   目标逻辑坐标。
   * @param options 鼠标键、次数与可选的 timing 覆盖。
   * @return 成功为空；后端/锁/超时/中止错误见文件头。
   */
  Result<void> click(Point point, const ClickOptions& options);

  /**
   * @brief 在 `point` 处按下鼠标键（不抬起）。
   *
   * 调用方必须保证随后有 `mouse_up`；用于拖拽或需要长按的场景。
   */
  Result<void> mouse_down(Point point, platform::MouseButton mouse_button);

  /// @brief 在 `point` 处抬起鼠标键。
  Result<void> mouse_up(Point point, platform::MouseButton mouse_button);

  /**
   * @brief 从 `from` 拖到 `to`：移动 → 按下 → 保持 → 移动 → 抬起。
   *
   * 任何一步失败或中止都会尽力补发 `mouse_up`，避免桌面停在按住状态。
   */
  Result<void> drag(Point from, Point to, platform::MouseButton mouse_button,
                    std::chrono::milliseconds hold);

  /**
   * @brief 在 `point` 处滚动滚轮。
   * @param point 目标逻辑坐标。
   * @param delta 滚动格数（正数向上/远离用户）。
   * @return 成功为空；后端/锁/超时/中止错误见文件头。
   */
  Result<void> scroll(Point point, int delta);

  /**
   * @brief 输入一段 UTF-8 文本。
   *
   * 文本在提交时**拷贝**进队列：调用方的 `string_view` 不必活到命令执行完。
   *
   * @param utf8 UTF-8 文本。
   * @return 成功为空；后端/锁/超时/中止错误见文件头。
   */
  Result<void> type_text(std::string_view utf8);
  [[nodiscard]] bool native_pixel_coordinates() const noexcept { return platform_.screen->native_pixel_coordinates(); }
  Result<void> paste(std::string_view utf8);
  Result<void> wheel(int delta);

  /**
   * @brief 敲一下组合键。
   * @param combo 组合键（提交时拷贝）。
   * @return 成功为空；后端/锁/超时/中止错误见文件头。
   */
  Result<void> key(const platform::KeyCombo& combo);

  /**
   * @brief 请求中止（幂等，可从任意线程调用，可与析构并发）。
   *
   * 语义见文件头：未开始的命令不执行，进行中的命令返回 aborted，新提交的命令被拒绝。
   */
  void request_abort() noexcept;

  /// @brief 是否已经请求过中止（一旦为 true 不会变回 false）。
  [[nodiscard]] bool abort_requested() const noexcept;

  /**
   * @brief 停止工作线程并等待它退出；幂等。
   *
   * 停止后所有命令返回 `NotInitialized`。析构函数等价于调用本函数；显式调用只是让
   * "停止后的表现"可以在对象仍然有效时被观察/测试。
   */
  void shutdown();

  /// @brief actor 是否还在接受命令（构造成功且尚未 `shutdown()`）。
  [[nodiscard]] bool running() const noexcept;

  /// @brief 每条命令的等待上限（构造时配置，恒 >= `kMinCommandTimeout`）。
  [[nodiscard]] std::chrono::milliseconds default_timeout() const noexcept;

  /**
   * @brief 替换输入时序（可从任意线程调用，只影响之后提交的命令）。
   *
   * `Screen` 在构造时用 `input_timing_from(settings)` 调用它；Python `Runtime` 重建
   * `Screen` 或 CLI 传入新设置后，后续动作立即使用新时序。正在执行的命令保持提交时
   * 那一刻的快照，因此中途改设置不会让一次点击的按下/抬起使用两套时长。
   *
   * @param timing 新时序（成员已是 `std::chrono` 时长，负值在动作里按 0 处理）。
   */
  void set_timing(const InputTiming& timing);

  /// @brief 当前输入时序的副本。
  [[nodiscard]] InputTiming timing() const;

private:
  /// 停止状态下的错误（detail 固定，便于断言与日志检索）。
  static constexpr std::string_view kStoppedDetail = "automation actor is not running";

  /// 中止状态下的错误（`Timeout` + 这个 detail，原因见文件头）。
  static constexpr std::string_view kAbortedDetail = "aborted";

  /// `NotInitialized` + kStoppedDetail。
  static Error stopped_error()
  {
    return Error{ErrorCode::NotInitialized, std::string{kStoppedDetail}};
  }

  /// `Timeout` + kAbortedDetail。
  static Error aborted_error()
  {
    return Error{ErrorCode::Timeout, std::string{kAbortedDetail}};
  }

  /// `Timeout` + "command timed out after N ms" 由 submit() 就地构造（超时时长随本次
  /// 命令的时序下限变化，不能再用固定成员生成）。

  /**
   * @brief 把一份工作包装成任务提交给工作线程，并在 `timeout` 内等结果。
   *
   * 停止/中止两个闩锁都在 `mutex_` 内检查：`shutdown()` 也在同一把锁内置位，新任务
   * 在同一把锁内入队，因此不会出现"shutdown 已经抽干队列并 join 之后又有任务入队、
   * 永远没人执行"的窗口。停止优先于中止（两个都置位时返回 `NotInitialized`）。
   *
   * @param action  后端动作（在工作线程上、持有跨进程锁执行）。
   * @param timeout 本次等待上限；<= 0 时使用构造时的 `default_timeout_`。输入指令用它
   *                覆盖"配置的毫秒时序比默认 1 s 更长"的情况（见 `command_wait`）。
   * @return 动作结果；停止/中止/超时/取消映射见文件头。
   */
  template <class T>
  Result<T> submit(std::function<Result<T>()> action,
                   std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
  {
    const std::chrono::milliseconds wait =
        timeout > std::chrono::milliseconds{0} ? timeout : default_timeout_;
    // promise 由队列里的闭包持有：调用方超时返回后，工作线程仍能安全地写入（结果被
    // 丢弃），也不会出现"promise 先销毁 → broken_promise 异常"。
    auto promise = std::make_shared<std::promise<Result<T>>>();
    std::future<Result<T>> future = promise->get_future();

    {
      std::lock_guard<std::mutex> guard{mutex_};
      if (stopping_.load(std::memory_order_acquire))
      {
        return stopped_error();
      }
      if (abort_.load(std::memory_order_acquire))
      {
        return aborted_error();
      }
      queue_.push_back([this, promise, action = std::move(action)]() mutable
                       { promise->set_value(run_action(action)); });
    }
    condition_.notify_one();

    if (future.wait_for(wait) != std::future_status::ready)
    {
      return Error{ErrorCode::Timeout,
                   "command timed out after " + std::to_string(wait.count()) + " ms"};
    }

    try
    {
      return future.get();
    }
    catch (const std::future_error& error)
    {
      // 只可能发生在结果通道本身出错（例如 promise 在写入前被销毁）；这属于内部
      // 故障，不能让它以异常形式穿出返回 `Result` 的接口。
      return Error{ErrorCode::ScriptError, std::string{"result channel failed: "} + error.what()};
    }
  }

  /**
   * @brief 时序推导出的等待下限：`max(default_timeout_, required + 100 ms)`。
   *
   * 只在"配置的按住/移动时长确实超过默认 1 s"时放大等待，不会把测试里显式的
   * 100 ms 超时抬高（zero timing 的 required 为 0）。
   *
   * @param required 动作本身至少要花的时间。
   * @return 本次命令实际使用的等待上限。
   */
  [[nodiscard]] std::chrono::milliseconds command_wait(
      std::chrono::milliseconds required) const noexcept
  {
    const std::chrono::milliseconds margin{100};
    return std::max(default_timeout_, required + margin);
  }

  /**
   * @brief 工作线程上的单个任务：检查停止/中止 → 持锁执行 → 复查中止。
   *
   * `noexcept`：所有异常在这里转成 `ScriptError`，绝不穿出工作线程。
   *
   * @param action 后端动作。
   * @return 动作结果（或停止/中止/内部错误）。
   */
  template <class T> Result<T> run_action(std::function<Result<T>()>& action) noexcept
  {
    try
    {
      if (stopping_.load(std::memory_order_acquire))
      {
        return stopped_error();
      }
      if (abort_.load(std::memory_order_acquire))
      {
        return aborted_error();
      }

      // 动作段：锁的生存期覆盖且仅覆盖后端调用，调用一返回就 unlock（这里用立即
      // 执行的 lambda 拿到作用域，结果拷出后 guard 析构）。
      Result<T> result = [this, &action]() -> Result<T>
      {
        platform::ScopedIpcLock guard{*platform_.lock};
        if (!guard.locked())
        {
          return guard.status().error();
        }
        return action();
      }();

      // 中止优先：动作已经发生（无法撤销），但不能让调用方看到"成功"。
      if (abort_.load(std::memory_order_acquire))
      {
        return aborted_error();
      }
      return result;
    }
    catch (const std::exception& exception)
    {
      return Error{ErrorCode::ScriptError, std::string{"automation: "} + exception.what()};
    }
    catch (...)
    {
      return Error{ErrorCode::ScriptError, "automation: unknown exception"};
    }
  }

  /// 工作线程主循环：等待任务、执行、在停止且队列为空时退出。
  void run();

  /// @brief 取当前时序的副本（`mutex_` 保护，提交前快照一次）。
  [[nodiscard]] InputTiming timing_snapshot() const;

  /**
   * @brief 分段睡眠，期间轮询中止闩锁。
   *
   * `std::this_thread::sleep_for` 一次睡满 5 s 会让 `request_abort()` 等 5 s 才生效；
   * 这里按 5 ms 分段（长睡眠多几次唤醒，代价可忽略），中止后最迟一个分段返回 false。
   *
   * @param duration 总时长；<= 0 时只检查一次中止标志。
   * @return 睡满且未中止返回 true；期间观察到中止返回 false。
   */
  [[nodiscard]] bool sleep_interruptible(std::chrono::milliseconds duration) const;

  platform::Platform platform_;
  std::chrono::milliseconds default_timeout_;

  /// 输入时序；由 `set_timing` 写入、动作提交时快照。用 `mutex_` 保护。
  InputTiming timing_;

  std::thread worker_;
  mutable std::mutex mutex_;
  std::condition_variable condition_;
  std::deque<std::function<void()>> queue_;

  /// 保证 `shutdown()` 只真正执行一次（显式调用 + 析构，或多线程重复调用）。
  std::once_flag shutdown_once_;

  /// 停止闩锁：`shutdown()` 置位；构造时平台不完整也直接置位（此时无线程）。
  std::atomic<bool> stopping_{false};

  /// 中止闩锁：`request_abort()` 置位，只增不减。
  std::atomic<bool> abort_{false};
};

} // namespace visipilot
