/**
 * @file  region.cpp
 * @brief `Region` 的实现：几何运算、截图、查找循环与动作转发。
 *
 * 三个实现要点：
 * - **坐标换算集中在一处**（`to_logical_rect`）：Finder 的命中矩形是物理像素坐标，
 *   先按 `logical_dpi / image.dpi()` 缩放、再平移到捕获帧的逻辑原点；
 * - **等待循环的重试语义**：只有 `Timeout`（中止）会立刻结束；其它错误（例如锁屏导致
 *   的 `CaptureFailed`）都按"这一帧没看到"处理，继续扫描到超时——这正是上游 `wait`
 *   在锁屏/切换桌面时的行为；
 * - **动作全部走 actor**：Region 只做坐标计算，不碰平台后端（架构 §6）。
 */

#include "core/region.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <thread>
#include <utility>

#include <opencv2/core.hpp>

#include "core/finder.h"
#include "core/project.h"
#include "core/screen.h"

namespace visipilot
{
namespace
{

using Clock = std::chrono::steady_clock;

/// `keyDown` 的缺口说明。
constexpr std::string_view kKeyDownDetail =
    "keyDown is deferred past step 11: AutomationActor does not expose InputSink::key_down";

/// `keyUp` 的缺口说明。
constexpr std::string_view kKeyUpDetail =
    "keyUp is deferred past step 11: AutomationActor does not expose InputSink::key_up";

/**
 * @brief 把捕获帧里的像素矩形换算成屏幕逻辑坐标。
 *
 * 帧的物理 DPI 与逻辑基准（`logical_dpi`，v1 恒为 96）可能不同：`scale` 是"一个物理
 * 像素等于多少逻辑像素"。缩放后平移到 `shot.logical_rect` 的左上角。
 *
 * @param pixels 帧内像素矩形（Finder 的 `Match::rect`）。
 * @param shot   这次捕获的完整结果。
 * @return 屏幕逻辑坐标下的矩形。
 */
Rect to_logical_rect(Rect pixels, const ScreenImage& shot)
{
  const double scale =
      static_cast<double>(shot.logical_dpi) / static_cast<double>(shot.image.dpi());
  const auto scaled = [scale](int value) { return static_cast<int>(std::lround(value * scale)); };
  return Rect{shot.logical_rect.x + scaled(pixels.x), shot.logical_rect.y + scaled(pixels.y),
              scaled(pixels.w), scaled(pixels.h)};
}

/**
 * @brief 秒数转毫秒（<= 0 收敛到 0，表示"只扫描一次"）。
 * @param seconds 秒；可以是负数或 NaN（都按 0 处理，见 `!(seconds > 0.0)`）。
 * @return 时长。
 */
std::chrono::milliseconds to_duration(double seconds)
{
  // 用 `!(x > 0)` 而不是 `x <= 0`：NaN 也会落进这个分支，不会变成巨大的时长。
  if (!(seconds > 0.0))
  {
    return std::chrono::milliseconds{0};
  }
  // `std::min` 同时挡住 `inf`（`seconds` 极大时乘法溢出为 inf）：没有分支，也没有
  // 有符号溢出（那在 C++ 里是 UB）。
  const double millis = seconds * 1000.0;
  const double limit = static_cast<double>(std::numeric_limits<std::int64_t>::max());
  return std::chrono::milliseconds{static_cast<std::int64_t>(std::min(millis, limit))};
}

/**
 * @brief 两轮扫描之间的间隔（`Settings::wait_scan_rate` 是"每秒扫描次数"）。
 * @param settings 设置。
 * @return 间隔，至少 1 ms；速率非法（<= 0 或 NaN）时按 1 ms 处理，避免除零与忙等。
 */
std::chrono::milliseconds scan_interval(const Settings& settings)
{
  if (!(settings.wait_scan_rate > 0.0))
  {
    return std::chrono::milliseconds{1};
  }
  const double millis = 1000.0 / settings.wait_scan_rate;
  if (!(millis >= 1.0))
  {
    return std::chrono::milliseconds{1};
  }
  return std::chrono::milliseconds{static_cast<std::int64_t>(millis)};
}

/**
 * @brief 睡到下一轮扫描；已经到截止时间则返回 false（调用方据此报超时）。
 * @param deadline 截止时间（steady_clock）。
 * @param interval 期望的扫描间隔。
 * @return 还能再扫一轮时返回 true。
 */
bool wait_for_next_scan(Clock::time_point deadline, std::chrono::milliseconds interval)
{
  const Clock::time_point now = Clock::now();
  if (now >= deadline)
  {
    return false;
  }
  const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
  // 不让最后一轮睡过截止时间：否则"超时 50 ms"的等待要等满一个扫描间隔才报错。
  std::this_thread::sleep_for(std::min(remaining, interval));
  return true;
}

/**
 * @brief 构造超时错误，detail 带上最后一次失败原因（便于诊断锁屏/解码失败）。
 * @param action  方法名（"wait"/"waitVanish"）。
 * @param seconds 请求的超时秒数。
 * @param last    最后一次扫描的错误。
 * @return `Timeout` 错误。
 */
Error timeout_error(std::string_view action, double seconds, const Error& last)
{
  return Error{ErrorCode::Timeout,
               std::string{action} + " timed out after " + std::to_string(seconds) +
                   " s (last error: " + std::string{to_string(last.code)} + ": " + last.detail +
                   ")"};
}

} // namespace

Region::Region(Screen& screen, Rect rect, std::filesystem::path base_dir)
    : screen_(&screen), rect_(rect), base_dir_(std::move(base_dir))
{
}

// ---------------------------------------------------------------- 几何与状态

int Region::x() const noexcept
{
  return rect_.x;
}

int Region::y() const noexcept
{
  return rect_.y;
}

int Region::w() const noexcept
{
  return rect_.w;
}

int Region::h() const noexcept
{
  return rect_.h;
}

const Rect& Region::getRect() const noexcept
{
  return rect_;
}

void Region::setRect(Rect rect)
{
  rect_ = rect;
}

void Region::setX(int x)
{
  rect_.x = x;
}

void Region::setY(int y)
{
  rect_.y = y;
}

void Region::setW(int w)
{
  rect_.w = w;
}

void Region::setH(int h)
{
  rect_.h = h;
}

Point Region::getLocation() const noexcept
{
  return Point{rect_.x, rect_.y};
}

void Region::setLocation(Point location)
{
  rect_.x = location.x;
  rect_.y = location.y;
}

Point Region::getCenter() const noexcept
{
  return rect_.center();
}

void Region::setCenter(Point center)
{
  // 与 `Rect::center()` 互为逆运算：奇数尺寸时中心略偏左上，这里同样按整数除法定心。
  rect_.x = center.x - rect_.w / 2;
  rect_.y = center.y - rect_.h / 2;
}

Region Region::grow(int amount) const
{
  return Region{*screen_, rect_.inflate(amount), base_dir_};
}

Region Region::grow(int width, int height) const
{
  const int grown_w = rect_.w + 2 * width;
  const int grown_h = rect_.h + 2 * height;
  const Rect grown{rect_.x - width, rect_.y - height, std::max(0, grown_w), std::max(0, grown_h)};
  return Region{*screen_, grown, base_dir_};
}

// ---------------------------------------------------------------- 关系运算

Region Region::union_with(const Region& other) const
{
  return Region{*screen_, rect_.union_with(other.rect_), base_dir_};
}

Region Region::intersection(const Region& other) const
{
  return Region{*screen_, rect_.intersect(other.rect_), base_dir_};
}

bool Region::contains(Point point) const noexcept
{
  return rect_.contains(point);
}

bool Region::contains(const Region& other) const noexcept
{
  return rect_.contains(other.rect_);
}

Region Region::offset(int dx, int dy) const
{
  return Region{*screen_, Rect{rect_.x + dx, rect_.y + dy, rect_.w, rect_.h}, base_dir_};
}

Region Region::offset(Point delta) const
{
  return offset(delta.x, delta.y);
}

// ---------------------------------------------------------------- 邻接

Region Region::above(int distance) const
{
  return Region{*screen_, Rect{rect_.x, rect_.y - rect_.h - distance, rect_.w, rect_.h}, base_dir_};
}

Region Region::below(int distance) const
{
  return Region{*screen_, Rect{rect_.x, rect_.y + rect_.h + distance, rect_.w, rect_.h}, base_dir_};
}

Region Region::left(int distance) const
{
  return Region{*screen_, Rect{rect_.x - rect_.w - distance, rect_.y, rect_.w, rect_.h}, base_dir_};
}

Region Region::right(int distance) const
{
  return Region{*screen_, Rect{rect_.x + rect_.w + distance, rect_.y, rect_.w, rect_.h}, base_dir_};
}

Region Region::nearby(int range) const
{
  return grow(range);
}

// ---------------------------------------------------------------- 截图

Result<ScreenImage> Region::capture()
{
  VISIPILOT_TRY(auto shot, screen_->capture(rect_));
  last_screen_image_ = shot;
  return shot;
}

Result<Image> Region::getImage()
{
  if (last_screen_image_.has_value())
  {
    return last_screen_image_->image;
  }
  VISIPILOT_TRY(auto shot, capture());
  return shot.image;
}

Result<ScreenImage> Region::getLastScreenImage() const
{
  if (!last_screen_image_.has_value())
  {
    return Error{ErrorCode::NotInitialized, "region has no captured image yet"};
  }
  return *last_screen_image_;
}

// ---------------------------------------------------------------- 查找

Result<Match> Region::find_once(const Pattern& pattern)
{
  VISIPILOT_TRY(auto shot, capture());
  Finder finder{shot.image};
  VISIPILOT_TRY(auto matches, finder.find(pattern));
  // Finder::find 成功时保证恰好一个元素（docs/07 Step 9：0 个走 NotFound）。
  Match match = matches.front();
  match.rect = to_logical_rect(match.rect, shot);
  match.units_per_dip = static_cast<double>(shot.logical_dpi) / kDefaultDpi;
  return match;
}

Result<std::vector<Match>> Region::find_all_once(const Pattern& pattern)
{
  VISIPILOT_TRY(auto shot, capture());
  Finder finder{shot.image};
  VISIPILOT_TRY(auto matches, finder.find_all(pattern));
  for (Match& match : matches)
  {
    match.rect = to_logical_rect(match.rect, shot);
    match.units_per_dip = static_cast<double>(shot.logical_dpi) / kDefaultDpi;
  }
  return matches;
}

Result<Pattern> Region::load_pattern(std::string_view image_name) const
{
  VISIPILOT_TRY(auto image, resolve_image(base_dir_, image_name, screen_->image_path()));
  return Pattern{std::move(image), screen_->settings().min_similarity};
}

Result<Match> Region::find(const Pattern& pattern)
{
  return find_once(pattern);
}

Result<Match> Region::find(const Image& image)
{
  return find_once(Pattern{image, screen_->settings().min_similarity});
}

Result<Match> Region::find(std::string_view image_name)
{
  VISIPILOT_TRY(auto pattern, load_pattern(image_name));
  return find_once(pattern);
}

Result<std::vector<Match>> Region::findAll(const Pattern& pattern)
{
  return find_all_once(pattern);
}

Result<std::vector<Match>> Region::findAll(const Image& image)
{
  return find_all_once(Pattern{image, screen_->settings().min_similarity});
}

Result<std::vector<Match>> Region::findAll(std::string_view image_name)
{
  VISIPILOT_TRY(auto pattern, load_pattern(image_name));
  return find_all_once(pattern);
}

std::optional<Match> Region::exists(const Pattern& pattern)
{
  auto result = find_once(pattern);
  if (!result.has_value())
  {
    return std::nullopt;
  }
  return std::move(result).value();
}

std::optional<Match> Region::exists(const Image& image)
{
  return exists(Pattern{image, screen_->settings().min_similarity});
}

std::optional<Match> Region::exists(std::string_view image_name)
{
  auto pattern = load_pattern(image_name);
  if (!pattern.has_value())
  {
    return std::nullopt;
  }
  return exists(pattern.value());
}

Result<Match> Region::wait_until_found(const Pattern& pattern, double timeout_seconds)
{
  const Clock::time_point deadline = Clock::now() + to_duration(timeout_seconds);
  Error last_error{ErrorCode::NotFound, "no match"};

  for (;;)
  {
    auto result = find_once(pattern);
    if (result.has_value())
    {
      return result;
    }
    // 中止（Timeout + "aborted"）与 actor 的等待超时必须立刻上报，不能被当成"再等等"。
    if (result.error().code == ErrorCode::Timeout)
    {
      return std::move(result).error();
    }
    last_error = result.error();
    if (!wait_for_next_scan(deadline, scan_interval(screen_->settings())))
    {
      return timeout_error("wait", timeout_seconds, last_error);
    }
  }
}

Result<void> Region::wait_until_vanished(const Pattern& pattern, double timeout_seconds)
{
  const Clock::time_point deadline = Clock::now() + to_duration(timeout_seconds);
  Error last_error{ErrorCode::NotFound, "no match"};

  for (;;)
  {
    auto result = find_once(pattern);
    if (!result.has_value())
    {
      // 目标不在了：这就是 waitVanish 的成功条件。
      if (result.error().code == ErrorCode::NotFound)
      {
        return {};
      }
      if (result.error().code == ErrorCode::Timeout)
      {
        return std::move(result).error();
      }
      // 捕获失败等瞬态错误不算"消失"，记下来继续扫。
      last_error = result.error();
    }
    if (!wait_for_next_scan(deadline, scan_interval(screen_->settings())))
    {
      return timeout_error("waitVanish", timeout_seconds, last_error);
    }
  }
}

Result<Match> Region::wait(const Pattern& pattern)
{
  return wait_until_found(pattern, screen_->settings().auto_wait_timeout);
}

Result<Match> Region::wait(const Pattern& pattern, double timeout_seconds)
{
  return wait_until_found(pattern, timeout_seconds);
}

Result<Match> Region::wait(const Image& image)
{
  return wait_until_found(Pattern{image, screen_->settings().min_similarity},
                          screen_->settings().auto_wait_timeout);
}

Result<Match> Region::wait(std::string_view image_name)
{
  VISIPILOT_TRY(auto pattern, load_pattern(image_name));
  return wait_until_found(pattern, screen_->settings().auto_wait_timeout);
}

Result<void> Region::waitVanish(const Pattern& pattern)
{
  return wait_until_vanished(pattern, screen_->settings().auto_wait_timeout);
}

Result<void> Region::waitVanish(const Pattern& pattern, double timeout_seconds)
{
  return wait_until_vanished(pattern, timeout_seconds);
}

Result<void> Region::waitVanish(const Image& image)
{
  return wait_until_vanished(Pattern{image, screen_->settings().min_similarity},
                             screen_->settings().auto_wait_timeout);
}

Result<void> Region::waitVanish(std::string_view image_name)
{
  VISIPILOT_TRY(auto pattern, load_pattern(image_name));
  return wait_until_vanished(pattern, screen_->settings().auto_wait_timeout);
}

// ---------------------------------------------------------------- 动作

Result<void> Region::click()
{
  return screen_->actor().click(rect_.center(), platform::MouseButton::left, 1);
}

Result<void> Region::click(const Match& target)
{
  return screen_->actor().click(target.rect.center(), platform::MouseButton::left, 1);
}

Result<void> Region::click(const Match& target, const ClickOptions& options)
{
  return screen_->actor().click(target.rect.center(), options);
}

Result<void> Region::doubleClick()
{
  return screen_->actor().click(rect_.center(), platform::MouseButton::left, 2);
}

Result<void> Region::doubleClick(const Match& target)
{
  return screen_->actor().click(target.rect.center(), platform::MouseButton::left, 2);
}

Result<void> Region::doubleClick(const Match& target, const ClickOptions& options)
{
  ClickOptions copy = options;
  copy.button = platform::MouseButton::left;
  copy.count = 2;
  return screen_->actor().click(target.rect.center(), copy);
}

Result<void> Region::rightClick()
{
  return screen_->actor().click(rect_.center(), platform::MouseButton::right, 1);
}

Result<void> Region::rightClick(const Match& target)
{
  return screen_->actor().click(target.rect.center(), platform::MouseButton::right, 1);
}

Result<void> Region::rightClick(const Match& target, const ClickOptions& options)
{
  ClickOptions copy = options;
  copy.button = platform::MouseButton::right;
  copy.count = 1;
  return screen_->actor().click(target.rect.center(), copy);
}

Result<void> Region::hover()
{
  return screen_->actor().move_to(rect_.center());
}

Result<void> Region::hover(const Match& target)
{
  return screen_->actor().move_to(target.rect.center());
}

Result<void> Region::dragDrop(const Region& from, const Region& to)
{
  return screen_->actor().drag(from.rect_.center(), to.rect_.center(),
                               platform::MouseButton::left,
                               std::chrono::milliseconds{40});
}

Result<void> Region::dragDrop(const Match& from, const Match& to)
{
  return screen_->actor().drag(from.rect.center(), to.rect.center(),
                               platform::MouseButton::left,
                               std::chrono::milliseconds{40});
}

Result<void> Region::type(std::string_view utf8)
{
  const Result<void> clicked = click();
  if (!clicked.has_value())
  {
    return clicked;
  }
  return screen_->actor().type_text(utf8);
}

Result<void> Region::type(const Match& where, std::string_view utf8)
{
  const Result<void> clicked = click(where);
  if (!clicked.has_value())
  {
    return clicked;
  }
  return screen_->actor().type_text(utf8);
}

Result<void> Region::paste(std::string_view utf8)
{
  const Result<void> clicked = click();
  if (!clicked.has_value())
  {
    return clicked;
  }
  return screen_->actor().paste(utf8);
}

Result<void> Region::keyDown(const platform::KeyCombo& combo)
{
  (void)combo;
  return Error{ErrorCode::NotInitialized, std::string{kKeyDownDetail}};
}

Result<void> Region::keyUp(const platform::KeyCombo& combo)
{
  (void)combo;
  return Error{ErrorCode::NotInitialized, std::string{kKeyUpDetail}};
}

Result<Color> Region::getColor()
{
  const Point center = rect_.center();
  // 只抓 1x1：真实后端就是中心那个像素，代价与区域大小无关。
  VISIPILOT_TRY(auto shot, screen_->capture(Rect{center.x, center.y, 1, 1}));
  const cv::Mat& pixels = shot.image.mat();
  if (pixels.channels() == 4)
  {
    const cv::Vec4b pixel = pixels.at<cv::Vec4b>(0, 0);
    return Color{pixel[0], pixel[1], pixel[2]};
  }
  const cv::Vec3b pixel = pixels.at<cv::Vec3b>(0, 0);
  return Color{pixel[0], pixel[1], pixel[2]};
}

// ---------------------------------------------------------------- 高亮

void Region::highlight(int seconds)
{
  // Step 19 前没有高亮层：这里刻意不触碰 Actor（不做"闪一下"的假动作）。
  (void)seconds;
}

void Region::highlight()
{
}

} // namespace visipilot
