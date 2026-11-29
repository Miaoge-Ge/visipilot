/**
 * @file  automation.cpp
 * @brief `AutomationActor` 的实现：工作线程循环、命令队列、超时/中止、动作段加锁。
 */

#include "core/automation.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace visipilot
{
namespace
{

/**
 * @brief 中止睡眠的分段粒度。
 *
 * 5 ms 的分段在 Windows 上会被系统时钟粒度（默认 ~15.6 ms）放大成 ~16 ms/段，一次
 * 250 ms 的等待实际要 800 ms，配置的时序完全失真。50 ms 既能把中止延迟控制在
 * < 200 ms 的验收线内（最坏一段 + 调度），又只让整段等待多出不到一格时钟。
 */
constexpr std::chrono::milliseconds kSleepSlice{50};

/**
 * @brief 把配置的超时收到可用范围。
 *
 * `std::future::wait_for` 对 <= 0 的时长会立即返回，等于"每条命令必超时"，几乎肯定
 * 不是配置者想要的；统一抬到 `kMinCommandTimeout`，让"极小超时但动作能完成"仍可通过。
 *
 * @param timeout 调用方给的等待上限。
 * @return 不小于 `AutomationActor::kMinCommandTimeout` 的值。
 */
std::chrono::milliseconds clamp_timeout(std::chrono::milliseconds timeout)
{
  return timeout < AutomationActor::kMinCommandTimeout ? AutomationActor::kMinCommandTimeout
                                                       : timeout;
}

/// 一段 UTF-8 码点在原串里的字节区间。
struct Utf8Chunk
{
  std::size_t offset = 0;
  std::size_t length = 0;
};

/// UTF-8 续字节（`10xxxxxx`）。
bool is_continuation_byte(unsigned char byte) noexcept
{
  return (byte & 0xC0U) == 0x80U;
}

/**
 * @brief 严格按 UTF-8 码点拆分字符串（不拆代理对、不拆多字节序列）。
 *
 * 接受 1–4 字节的合法序列，拒绝：孤立续字节、截断序列、过长编码（overlong）、
 * UTF-16 代理区码点（U+D800–U+DFFF）与大于 U+10FFFF 的值。Windows 的 `wchar_t`
 * 是 16 位，emoji 在 `InputSink` 内部自然变成代理对；这里保证交给 `text()` 的每一段
 * 都是完整的一个码点，因此中文/emoji 不会被拆坏。
 *
 * @param text UTF-8 文本。
 * @return 每个码点的字节区间；非法 UTF-8 返回 `std::nullopt`。
 */
std::optional<std::vector<Utf8Chunk>> split_utf8_code_points(std::string_view text)
{
  std::vector<Utf8Chunk> chunks;
  chunks.reserve(text.size());

  std::size_t index = 0;
  while (index < text.size())
  {
    const unsigned char lead = static_cast<unsigned char>(text[index]);
    std::size_t length = 0;
    std::uint32_t minimum = 0;
    std::uint32_t maximum = 0;
    std::uint32_t code = 0;

    if (lead < 0x80U)
    {
      length = 1;
      code = lead;
    }
    else if ((lead & 0xE0U) == 0xC0U)
    {
      length = 2;
      minimum = 0x80U;
      maximum = 0x7FFU;
      code = lead & 0x1FU;
    }
    else if ((lead & 0xF0U) == 0xE0U)
    {
      length = 3;
      minimum = 0x800U;
      maximum = 0xFFFFU;
      code = lead & 0x0FU;
    }
    else if ((lead & 0xF8U) == 0xF0U)
    {
      length = 4;
      minimum = 0x10000U;
      maximum = 0x10FFFFU;
      code = lead & 0x07U;
    }
    else
    {
      return std::nullopt;
    }

    if (index + length > text.size())
    {
      return std::nullopt;
    }
    for (std::size_t offset = 1; offset < length; ++offset)
    {
      const unsigned char continuation = static_cast<unsigned char>(text[index + offset]);
      if (!is_continuation_byte(continuation))
      {
        return std::nullopt;
      }
      code = (code << 6U) | (continuation & 0x3FU);
    }
    if (length > 1 && (code < minimum || code > maximum))
    {
      return std::nullopt; // overlong 或超出 Unicode 范围
    }
    if (code >= 0xD800U && code <= 0xDFFFU)
    {
      return std::nullopt; // UTF-16 代理区不是合法码点
    }

    chunks.push_back(Utf8Chunk{index, length});
    index += length;
  }
  return chunks;
}

} // namespace

InputTiming input_timing_from(const Settings& settings)
{
  // 直接构造的 Settings 可能绕过 load_settings 的钳制，这里再防御一次。
  const auto to_milliseconds = [](int value)
  {
    return std::chrono::milliseconds{std::clamp(value, kMinInputTimingMs, kMaxInputTimingMs)};
  };
  InputTiming timing;
  timing.mouse_move_delay = to_milliseconds(settings.mouse_move_delay_ms);
  timing.mouse_click_hold = to_milliseconds(settings.mouse_click_hold_ms);
  timing.mouse_double_click_interval =
      to_milliseconds(settings.mouse_double_click_interval_ms);
  timing.mouse_post_click_delay = to_milliseconds(settings.mouse_post_click_delay_ms);
  timing.key_press_duration = to_milliseconds(settings.key_press_duration_ms);
  timing.key_interval = to_milliseconds(settings.key_interval_ms);
  timing.text_typing_interval = to_milliseconds(settings.text_typing_interval_ms);
  timing.scroll_delay = to_milliseconds(settings.scroll_delay_ms);
  return timing;
}

std::chrono::milliseconds command_timeout_for(const InputTiming& timing)
{
  const std::chrono::milliseconds worst_click =
      timing.mouse_move_delay + 2 * timing.mouse_click_hold +
      timing.mouse_double_click_interval + timing.mouse_post_click_delay;
  const std::chrono::milliseconds worst_key =
      timing.key_press_duration + timing.key_interval;
  const std::chrono::milliseconds margin{500};
  const std::chrono::milliseconds bound =
      std::max(worst_click, worst_key) + margin;
  return std::max(AutomationActor::kDefaultCommandTimeout, bound);
}

AutomationActor::AutomationActor(platform::Platform platform,
                                 std::chrono::milliseconds default_timeout)
    : platform_(std::move(platform)), default_timeout_(clamp_timeout(default_timeout))
{
  // 工厂保证三件套非空；这里的判空是防御：拿不到平台对象时宁可变成一个"每条命令都报
  // NotInitialized"的 actor，也不要启动线程后在解引用空指针时崩溃。
  if (platform_.screen == nullptr || platform_.input == nullptr || platform_.lock == nullptr)
  {
    stopping_.store(true, std::memory_order_release);
    return;
  }

  worker_ = std::thread{[this] { run(); }};
}

AutomationActor::~AutomationActor()
{
  try
  {
    shutdown();
  }
  catch (...)
  {
    // 析构不能抛。join 失败只可能是"在工作线程上 join 自己"这种编程错误，此时进程
    // 已经处在无法安全继续的状态，但没有比 std::terminate 更好的处理方式。
  }
}

Result<Image> AutomationActor::capture(const Rect& area)
{
  return submit<Image>([this, area] { return platform_.screen->capture(area); });
}

Result<void> AutomationActor::move_to(Point point)
{
  const InputTiming timing = timing_snapshot();
  const std::chrono::milliseconds wait = command_wait(timing.mouse_move_delay);
  return submit<void>([this, point, timing]() -> Result<void>
                      {
                        if (!sleep_interruptible(timing.mouse_move_delay))
                        {
                          return aborted_error();
                        }
                        return platform_.screen->move_to(point);
                      },
                      wait);
}

Result<void> AutomationActor::click(Point point, platform::MouseButton mouse_button, int count)
{
  ClickOptions options;
  options.button = mouse_button;
  options.count = count;
  return click(point, options);
}

Result<void> AutomationActor::click(Point point, const ClickOptions& options)
{
  const platform::MouseButton mouse_button = options.button;
  const int count = options.count;
  InputTiming timing = timing_snapshot();
  if (options.move_delay.has_value())
  {
    timing.mouse_move_delay = *options.move_delay;
  }
  if (options.hold.has_value())
  {
    timing.mouse_click_hold = *options.hold;
  }
  if (options.double_click_interval.has_value())
  {
    timing.mouse_double_click_interval = *options.double_click_interval;
  }
  if (options.post_delay.has_value())
  {
    timing.mouse_post_click_delay = *options.post_delay;
  }
  const std::chrono::milliseconds required =
      timing.mouse_move_delay + 2 * timing.mouse_click_hold +
      timing.mouse_double_click_interval + timing.mouse_post_click_delay;
  const std::chrono::milliseconds wait = command_wait(required);
  return submit<void>([this, point, mouse_button, count, timing]() -> Result<void>
                      {
                        // 与 Win32ScreenBackend::button 的校验保持一致：actor 是点击的
                        // 唯一入口，校验放在动作段里，停止/中止闩锁仍然优先。
                        if (count <= 0)
                        {
                          return Error{ErrorCode::InvalidArgument,
                                       "click count must be positive"};
                        }
                        if (count > 2)
                        {
                          return Error{
                              ErrorCode::InvalidArgument,
                              "only single (1) and double (2) clicks are supported"};
                        }
                        // 1) 移动前等待，然后定位到目标点。
                        if (!sleep_interruptible(timing.mouse_move_delay))
                        {
                          return aborted_error();
                        }
                        Result<void> result = platform_.screen->move_to(point);
                        if (!result.has_value())
                        {
                          return result;
                        }
                        // 2) 按下并保持。中止时仍然抬起：宁可留下一个 aborted，也不能让
                        //    真实桌面卡在"左键按住"状态。
                        result = platform_.screen->mouse_down(point, mouse_button);
                        if (!result.has_value())
                        {
                          return result;
                        }
                        if (!sleep_interruptible(timing.mouse_click_hold))
                        {
                          (void)platform_.screen->mouse_up(point, mouse_button);
                          return aborted_error();
                        }
                        result = platform_.screen->mouse_up(point, mouse_button);
                        if (!result.has_value())
                        {
                          return result;
                        }
                        // 3) 双击：间隔后重复一次按下/保持/抬起。
                        if (count == 2)
                        {
                          if (!sleep_interruptible(timing.mouse_double_click_interval))
                          {
                            return aborted_error();
                          }
                          result = platform_.screen->mouse_down(point, mouse_button);
                          if (!result.has_value())
                          {
                            return result;
                          }
                          if (!sleep_interruptible(timing.mouse_click_hold))
                          {
                            (void)platform_.screen->mouse_up(point, mouse_button);
                            return aborted_error();
                          }
                          result = platform_.screen->mouse_up(point, mouse_button);
                          if (!result.has_value())
                          {
                            return result;
                          }
                        }
                        // 4) 点击后等待。
                        if (!sleep_interruptible(timing.mouse_post_click_delay))
                        {
                          return aborted_error();
                        }
                        return {};
                      },
                      wait);
}

Result<void> AutomationActor::mouse_down(Point point, platform::MouseButton mouse_button)
{
  return submit<void>([this, point, mouse_button]()
                      { return platform_.screen->mouse_down(point, mouse_button); },
                      command_wait(std::chrono::milliseconds{0}));
}

Result<void> AutomationActor::mouse_up(Point point, platform::MouseButton mouse_button)
{
  return submit<void>([this, point, mouse_button]()
                      { return platform_.screen->mouse_up(point, mouse_button); },
                      command_wait(std::chrono::milliseconds{0}));
}

Result<void> AutomationActor::drag(Point from, Point to, platform::MouseButton mouse_button,
                                   std::chrono::milliseconds hold)
{
  if (hold < std::chrono::milliseconds{0})
  {
    hold = std::chrono::milliseconds{0};
  }
  const std::chrono::milliseconds wait =
      command_wait(hold + std::chrono::milliseconds{500});
  return submit<void>([this, from, to, mouse_button, hold]() -> Result<void>
                      {
                        Result<void> result = platform_.screen->move_to(from);
                        if (!result.has_value())
                        {
                          return result;
                        }
                        result = platform_.screen->mouse_down(from, mouse_button);
                        if (!result.has_value())
                        {
                          return result;
                        }
                        const auto release = [this, to, mouse_button]()
                        { (void)platform_.screen->mouse_up(to, mouse_button); };
                        if (!sleep_interruptible(hold))
                        {
                          release();
                          return aborted_error();
                        }
                        result = platform_.screen->move_to(to);
                        if (!result.has_value())
                        {
                          release();
                          return result;
                        }
                        result = platform_.screen->mouse_up(to, mouse_button);
                        if (!result.has_value())
                        {
                          release();
                          return result;
                        }
                        return {};
                      },
                      wait);
}

Result<void> AutomationActor::scroll(Point point, int delta)
{
  const InputTiming timing = timing_snapshot();
  const std::chrono::milliseconds wait = command_wait(timing.scroll_delay);
  return submit<void>([this, point, delta, timing]() -> Result<void>
                      {
                        if (!sleep_interruptible(timing.scroll_delay))
                        {
                          return aborted_error();
                        }
                        return platform_.screen->scroll(point, delta);
                      },
                      wait);
}

Result<void> AutomationActor::paste(std::string_view utf8)
{
  return submit<void>([this, text = std::string(utf8)] { return platform_.input->paste(text); });
}

Result<void> AutomationActor::wheel(int delta)
{
  const auto delay = timing_snapshot().scroll_delay;
  return submit<void>([this, delta, delay]() -> Result<void> {
    if (!sleep_interruptible(delay)) return aborted_error();
    return platform_.screen->scroll(platform_.screen->cursor_position(), delta);
  }, command_wait(delay));
}

Result<void> AutomationActor::type_text(std::string_view utf8)
{
  // 拷贝进任务：调用方的 string_view 不必活到命令真正执行（排队期间可能已失效）。
  const std::string text{utf8};
  const InputTiming timing = timing_snapshot();
  // 字节数 >= 码点数，作为等待上限的输入足够（最后一个字符之后不等待）。
  const std::chrono::milliseconds required =
      timing.text_typing_interval * static_cast<std::int64_t>(text.size());
  const std::chrono::milliseconds wait = command_wait(required);
  return submit<void>([this, text, timing]() -> Result<void>
                      {
                        const std::optional<std::vector<Utf8Chunk>> chunks =
                            split_utf8_code_points(text);
                        if (!chunks.has_value())
                        {
                          return Error{ErrorCode::InvalidArgument,
                                       "text is not valid UTF-8 (cannot split into code points)"};
                        }
                        const std::string_view whole{text};
                        for (std::size_t index = 0; index < chunks->size(); ++index)
                        {
                          const Utf8Chunk& chunk = (*chunks)[index];
                          Result<void> typed =
                              platform_.input->text(whole.substr(chunk.offset, chunk.length));
                          if (!typed.has_value())
                          {
                            return typed;
                          }
                          // 字符之间等待；最后一个字符之后不再等，避免给后续动作加一次
                          // 无意义的尾延迟。
                          if (index + 1 < chunks->size() &&
                              !sleep_interruptible(timing.text_typing_interval))
                          {
                            return aborted_error();
                          }
                        }
                        return {};
                      },
                      wait);
}

Result<void> AutomationActor::key(const platform::KeyCombo& combo)
{
  const platform::KeyCombo copied = combo;
  const InputTiming timing = timing_snapshot();
  const std::chrono::milliseconds required =
      timing.key_press_duration + timing.key_interval;
  const std::chrono::milliseconds wait = command_wait(required);
  return submit<void>([this, copied, timing]() -> Result<void>
                      {
                        // 保留"组合键按下/抬起"语义：修饰键由 key_down 按顺序按下，
                        // key_up 逆序抬起（实现见 Win32InputSink）。
                        Result<void> result = platform_.input->key_down(copied);
                        if (!result.has_value())
                        {
                          return result;
                        }
                        if (!sleep_interruptible(timing.key_press_duration))
                        {
                          (void)platform_.input->key_up(copied);
                          return aborted_error();
                        }
                        result = platform_.input->key_up(copied);
                        if (!result.has_value())
                        {
                          return result;
                        }
                        // 连续按键之间的间隔；放在抬起之后，单次按键也不会被前置延迟。
                        if (!sleep_interruptible(timing.key_interval))
                        {
                          return aborted_error();
                        }
                        return {};
                      },
                      wait);
}

void AutomationActor::set_timing(const InputTiming& timing)
{
  const std::lock_guard<std::mutex> guard{mutex_};
  timing_ = timing;
}

InputTiming AutomationActor::timing() const
{
  return timing_snapshot();
}

InputTiming AutomationActor::timing_snapshot() const
{
  const std::lock_guard<std::mutex> guard{mutex_};
  return timing_;
}

bool AutomationActor::sleep_interruptible(std::chrono::milliseconds duration) const
{
  if (duration <= std::chrono::milliseconds{0})
  {
    return !abort_.load(std::memory_order_acquire);
  }

  // 用绝对截止时间而不是逐段累加固定时长：Windows 的 sleep_for 会被系统时钟粒度
  // 向上取整，按分段数累加会把 250 ms 放大到 800 ms；按真实流逝时间重算剩余量，
  // 总时长就只会多出最后一次取整（< 一格时钟），中止延迟仍不超过一个分段。
  const std::chrono::steady_clock::time_point deadline =
      std::chrono::steady_clock::now() + duration;
  for (;;)
  {
    if (abort_.load(std::memory_order_acquire))
    {
      return false;
    }
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    if (now >= deadline)
    {
      return true;
    }
    const std::chrono::milliseconds remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
    // remaining 可能被截成 0 ms（还差不到 1 ms）：睡 1 ms 避免忙等。
    std::this_thread::sleep_for(std::min(std::max(remaining, std::chrono::milliseconds{1}),
                                         kSleepSlice));
  }
}

void AutomationActor::request_abort() noexcept
{
  // 只置位 + 不 notify：工作线程不在"等中止"上阻塞（它等的是队列），而调用方等的是
  // 自己的 future；进行中的命令会在动作返回时看到这个标志。见 automation.h 的说明。
  abort_.store(true, std::memory_order_release);
}

bool AutomationActor::abort_requested() const noexcept
{
  return abort_.load(std::memory_order_acquire);
}

void AutomationActor::shutdown()
{
  std::call_once(shutdown_once_,
                 [this]
                 {
                   {
                     std::lock_guard<std::mutex> guard{mutex_};
                     stopping_.store(true, std::memory_order_release);
                   }
                   condition_.notify_all();

                   if (worker_.joinable())
                   {
                     worker_.join();
                   }
                 });
}

bool AutomationActor::running() const noexcept
{
  return !stopping_.load(std::memory_order_acquire);
}

std::chrono::milliseconds AutomationActor::default_timeout() const noexcept
{
  return default_timeout_;
}

void AutomationActor::run()
{
  for (;;)
  {
    std::function<void()> task;
    {
      std::unique_lock<std::mutex> lock{mutex_};
      condition_.wait(lock, [this]
                      { return stopping_.load(std::memory_order_acquire) || !queue_.empty(); });

      // 停止后仍要把队列抽干：每条任务在 run_action 里看到 stopping_，立刻以
      // NotInitialized 结束，既不会碰后端，也不会让调用方拿到 broken_promise。
      if (queue_.empty())
      {
        break;
      }

      task = std::move(queue_.front());
      queue_.pop_front();
    }

    // 任务闭包自己把动作异常转成 Error；这一层是最后的防线：任何异常穿出工作线程都会
    // 触发 std::terminate。
    try
    {
      task();
    }
    catch (...)
    {
      // 结果通道写入失败（理论上只有 promise 已被满足/内存不足）：丢弃该任务，
      // 工作线程继续服务后面的命令。
    }
  }
}

} // namespace visipilot
