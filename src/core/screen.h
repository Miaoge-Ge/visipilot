/**
 * @file  screen.h
 * @brief `Screen`：一块显示器的值语义外观（编号、边界、捕获），`Region` 的宿主。
 *
 * ## 为什么 Screen 要显式拿到显示器列表
 *
 * 上游 `Screen` 直接从平台枚举显示器；本工程把**唯一允许调用平台后端的线程**收紧到
 * `AutomationActor`（架构 §6），`AutomationActor` 又不暴露它独占的 `Platform`（没有
 * `monitors()`）。同时 `visipilot::core` 不能调用 `platform::create_platform()`：`visipilot_platform`
 * 是**依赖 core** 的静态库（`src/platform/CMakeLists.txt` 里 `PUBLIC visipilot::core`），
 * core 反过来链接工厂会形成环。因此显示器几何必须由调用方交进来：
 *
 * @code
 * Result<Platform> platform = create_platform();
 * std::vector<MonitorInfo> monitors = platform.value().screen->monitors();  // actor 启动前
 * AutomationActor actor{std::move(platform).value()};
 * Screen screen{actor, settings, monitors};   // 主屏
 * @endcode
 *
 * 这也是 Step 12 CLI 与 Step 17 IDE 的装配顺序。为了让"主屏"这种最常见场景只写一行，
 * 保留 `Screen(actor, settings, index)`：它把显示器几何视为**未知**（`getBounds()` 为空、
 * `capture()` 报 `ScreenUnavailable`），而不是猜一个 1920x1080——猜错会在真实桌面上
 * 截到错误区域，而且不会有人发现。
 *
 * ## 与上游的偏离
 *
 * - 上游 `Screen extends Region`，v1 的 `Screen` **不是** `Region` 的子类（架构 §5：
 *   "Region 与 Screen 是值语义外观，不做继承"）。需要区域行为时用
 *   `Region screen_region{screen, screen.getBounds()}`；脚本层的 `screen.click(...)`
 *   由 Step 13 的 Python 兼容层用 `Screen` 的主屏 Region 实现。
 * - `getScreens()` 在 v1 只按平台给的显示器列表构造，**不**做逐屏 DPI 校正
 *   （docs/02-scope.md §2 B：逐显示器 DPI 属 v1.5）。
 */

#pragma once

#include <vector>

#include "core/automation.h"
#include "core/geometry.h"
#include "core/image_path.h"
#include "core/screen_image.h"
#include "core/settings.h"
#include "platform/backend.h"

namespace visipilot
{

/**
 * @brief 一块显示器：编号、逻辑边界、整屏或任意区域捕获。
 *
 * 对象持有 `AutomationActor&`（不拥有），拷贝是廉价的（`Settings` + `ImagePath` +
 * 显示器列表的拷贝）；主要用途是作为 `Region` 的宿主与裁剪出口。
 */
class Screen
{
public:
  /**
   * @brief 构造"几何未知"的屏幕（不传显示器列表，见文件头）。
   *
   * @param actor   宿主 actor（必须比本 Screen 活得久）。
   * @param settings 设置（查找阈值、等待参数、`ImagePath` 初值）。
   * @param index    显示器编号；几何未知时恒为 0。
   */
  Screen(AutomationActor& actor, Settings settings, int index = 0);

  /**
   * @brief 构造指定显示器的屏幕。
   *
   * @param actor    宿主 actor（必须比本 Screen 活得久）。
   * @param settings 设置。
   * @param monitors 平台 `monitors()` 的结果（由调用方在把 `Platform` 交给 actor 之前取）。
   * @param index    显示器编号：越界（含负数）时回退到主屏（第一条 `primary == true`），
   *                 没有主屏标记时回退到第 0 块。
   */
  Screen(AutomationActor& actor, Settings settings, std::vector<platform::MonitorInfo> monitors,
         int index = 0);

  /**
   * @brief 显示器编号（构造时解析后的值，恒在 `[0, monitors.size())`；几何未知时为 0）。
   */
  [[nodiscard]] int getNumber() const noexcept;

  /**
   * @brief 显示器逻辑边界。
   * @return 半开区间矩形；几何未知时返回空 `Rect{}`。
   */
  [[nodiscard]] Rect getBounds() const noexcept;

  /**
   * @brief 捕获整屏（即 `capture(getBounds())`）。
   * @return 成功时返回帧 + 逻辑矩形；几何未知时 `ScreenUnavailable`，其余错误透传。
   */
  Result<ScreenImage> capture();

  /**
   * @brief 捕获任意逻辑区域（`Region` 走这条路径）。
   *
   * @param area 逻辑坐标区域；可超出显示器（由后端裁剪）。
   * @return 成功时返回帧 + 逻辑矩形；`area` 为空返回 `InvalidArgument`；后端返回空帧
   *         视为 `CaptureFailed`；后端/actor 错误透传。
   */
  Result<ScreenImage> capture(const Rect& area);

  /**
   * @brief 枚举全部显示器（每块一个 `Screen`）。
   *
   * 几何未知时返回只含 `*this` 的列表（"至少主屏"）；正常情况长度等于显示器数量，
   * 元素编号与 `getNumber()` 一致。逐屏 DPI 校正属 v1.5，这里只按平台数据构造。
   */
  [[nodiscard]] std::vector<Screen> getScreens() const;

  /// @brief 宿主 actor（`Region` 转发动作时用）。
  [[nodiscard]] AutomationActor& actor() const noexcept;

  /// @brief 构造时的设置（阈值、等待参数、高亮开关）。
  [[nodiscard]] const Settings& settings() const noexcept;

  /// @brief 由 `Settings::image_path` 构造的图片搜索路径（脚本目录由 `Region` 补）。
  [[nodiscard]] const ImagePath& image_path() const noexcept;

  /**
   * @brief 构造时由 `Settings` 的毫秒字段派生的输入时序。
   *
   * 构造 `Screen` 会把它注入共享的 `AutomationActor`：一个运行期只有一套设置，因此
   * "最后构造的 Screen"决定时序；`getScreens()` 的副本会重新注入同一份值，无副作用。
   * Python `Runtime::set_settings` 重建 Screen 后，新的时序对后续动作立即生效。
   */
  [[nodiscard]] const InputTiming& input_timing() const noexcept;

private:
  AutomationActor* actor_;
  Settings settings_;
  InputTiming timing_;
  ImagePath image_path_;
  std::vector<platform::MonitorInfo> monitors_;
  int index_ = 0;
};

} // namespace visipilot
