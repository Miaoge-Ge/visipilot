/**
 * @file  screen.cpp
 * @brief `Screen` 的实现：编号解析、边界、捕获与显示器枚举。
 *
 * 两个约定：
 * - `ScreenImage::logical_rect` 的**尺寸由帧推导**（`image.size() * 96 / image.dpi()`），
 *   起点取请求区域的左上角。这样即使后端把请求区域裁小（越界 capture），返回的逻辑矩形
 *   也不会声称一块比实际像素更大的区域；左/上边界被裁剪时的原点补偿留给 Step 22。
 * - 捕获统一走 `AutomationActor`：整屏与任意区域是同一条路径，串行与跨进程锁由 actor
 *   保证，Screen 自己不加锁。
 */

#include "core/screen.h"

#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace visipilot
{
namespace
{

/**
 * @brief 把 UTF-8 字符串转成路径（与 `ImagePath` 内部同一做法）。
 *
 * `std::filesystem::path::string()` 在 Windows 上是 ANSI 代码页，直接用会把中文目录名
 * 弄坏，所以统一经 `std::u8string`（UTF-8）转换。
 */
std::filesystem::path path_from_utf8(std::string_view text)
{
  const auto* begin = reinterpret_cast<const char8_t*>(text.data());
  return std::filesystem::path(std::u8string(begin, begin + text.size()));
}

/**
 * @brief 解析显示器编号：越界回退到主屏，与上游"无效编号走主屏"一致。
 * @param monitors 显示器列表（可空）。
 * @param index    请求的编号。
 * @return 合法编号；列表为空时返回 0。
 */
int resolve_index(const std::vector<platform::MonitorInfo>& monitors, int index)
{
  if (monitors.empty())
  {
    return 0;
  }
  if (index >= 0 && index < static_cast<int>(monitors.size()))
  {
    return index;
  }
  for (std::size_t candidate = 0; candidate < monitors.size(); ++candidate)
  {
    if (monitors[candidate].primary)
    {
      return static_cast<int>(candidate);
    }
  }
  return 0;
}

/**
 * @brief 由捕获帧推导逻辑矩形（见文件头）。
 * @param area  请求的逻辑区域（决定左上角）。
 * @param image 捕获到的物理像素帧。
 * @return 逻辑矩形。
 */
Rect logical_rect_for(const Rect& area, const Image& image)
{
  const double scale = static_cast<double>(kDefaultDpi) / static_cast<double>(image.dpi());
  const Size pixels = image.size();
  return Rect{area.x, area.y, static_cast<int>(std::lround(pixels.w * scale)),
              static_cast<int>(std::lround(pixels.h * scale))};
}

} // namespace

Screen::Screen(AutomationActor& actor, Settings settings, int index)
    : Screen{actor, std::move(settings), std::vector<platform::MonitorInfo>{}, index}
{
}

Screen::Screen(AutomationActor& actor, Settings settings, std::vector<platform::MonitorInfo> monitors,
               int index)
    : actor_(&actor), settings_(std::move(settings)), timing_(input_timing_from(settings_)),
      monitors_(std::move(monitors)), index_(resolve_index(monitors_, index))
{
  // 把设置里的八个毫秒字段注入共享 actor：之后的 click/key/type_text/scroll/move 都按
  // 这一份时序执行。Region 不直接持有 Settings 副本，动作统一经 actor，因此这里就是
  // "Region/Screen 构造时传入时序"的接线点。
  actor_->set_timing(timing_);

  // `Settings::image_path` 是 JSON 里的 UTF-8 字符串列表；转成 ImagePath 的目录条目，
  // 之后的 `Region::find(文件名)` 直接复用它（脚本目录由 Region 的 base_dir 先试）。
  for (const std::string& directory : settings_.image_path)
  {
    image_path_.add(path_from_utf8(directory));
  }
}

int Screen::getNumber() const noexcept
{
  return index_;
}

Rect Screen::getBounds() const noexcept
{
  if (monitors_.empty())
  {
    return Rect{};
  }
  return monitors_[static_cast<std::size_t>(index_)].bounds;
}

Result<ScreenImage> Screen::capture()
{
  const Rect bounds = getBounds();
  if (bounds.empty())
  {
    return Error{ErrorCode::ScreenUnavailable,
                 "screen " + std::to_string(index_) + " has no monitor geometry"};
  }
  return capture(bounds);
}

Result<ScreenImage> Screen::capture(const Rect& area)
{
  if (area.empty())
  {
    return Error{ErrorCode::InvalidArgument, "capture area is empty"};
  }

  Rect request = area;
  if (actor_->native_pixel_coordinates() && !monitors_.empty())
  {
    Rect desktop = monitors_.front().bounds;
    for (const auto& monitor : monitors_) desktop = desktop.union_with(monitor.bounds);
    request = area.intersect(desktop);
    if (request.empty()) return Error{ErrorCode::ScreenUnavailable, "capture area is outside the desktop"};
  }
  VISIPILOT_TRY(auto image, actor_->capture(request));
  if (image.empty())
  {
    // 真实后端自己会把空帧映射成 CaptureFailed；这里再兜一层，让假后端/未来后端也不会
    // 把"捕获成功但没像素"当成成功传给 Region。
    return Error{ErrorCode::CaptureFailed, "backend returned an empty frame"};
  }

  ScreenImage shot;
  shot.image = std::move(image);
  // A DPI-aware Win32 process already uses native desktop pixels for capture
  // and input. DPI still describes the template scale, not the cursor origin.
  shot.logical_dpi = actor_->native_pixel_coordinates() ? shot.image.dpi() : kDefaultDpi;
  shot.logical_rect = actor_->native_pixel_coordinates()
                          ? Rect{request.x, request.y, shot.image.size().w, shot.image.size().h}
                          : logical_rect_for(request, shot.image);
  return shot;
}

std::vector<Screen> Screen::getScreens() const
{
  if (monitors_.empty())
  {
    // 几何未知时也满足"至少主屏"的契约：返回自己这一块。
    return std::vector<Screen>{*this};
  }

  std::vector<Screen> screens;
  screens.reserve(monitors_.size());
  for (int index = 0; index < static_cast<int>(monitors_.size()); ++index)
  {
    screens.push_back(Screen{*actor_, settings_, monitors_, index});
  }
  return screens;
}

AutomationActor& Screen::actor() const noexcept
{
  return *actor_;
}

const Settings& Screen::settings() const noexcept
{
  return settings_;
}

const ImagePath& Screen::image_path() const noexcept
{
  return image_path_;
}

const InputTiming& Screen::input_timing() const noexcept
{
  return timing_;
}

} // namespace visipilot
