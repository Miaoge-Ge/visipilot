/**
 * @file  screen_image.h
 * @brief 屏幕截图结果：物理像素图像 + 它对应的逻辑坐标矩形 + 逻辑 DPI。
 *
 * 语义（docs/07-implementation-plan.md Step 4/Step 9、架构 §7）：
 * - `image` 是捕获到的**物理像素**帧（BGR/BGRA），其 `image.dpi()` 是捕获时的物理 DPI；
 * - `logical_rect` 是这块像素在逻辑坐标系里的位置/尺寸（动作坐标统一用逻辑像素）；
 * - `logical_dpi` 是逻辑坐标的基准 DPI，默认 96。
 *
 * 两者分开保存是为了让 Finder 能按 `image.dpi() / logical_dpi` 缩放模板；本步只定义
 * 容器，不做换算（换算属于 Step 9）。
 */
#pragma once

#include "core/geometry.h"
#include "core/image.h"

namespace visipilot
{

/**
 * @brief 一次屏幕捕获的结果（值语义，可拷贝）。
 */
struct ScreenImage
{
  /// @brief 捕获到的像素。
  Image image;

  /// @brief 像素对应的逻辑矩形（左上角 + 宽高，半开区间）。
  Rect logical_rect{};

  /// @brief 逻辑坐标的 DPI 基准（未知时为 96）。
  int logical_dpi = kDefaultDpi;

  /// @brief 是否没有像素（转发给 image.empty()）。
  [[nodiscard]] bool empty() const noexcept
  {
    return image.empty();
  }

  /// @brief 像素尺寸（转发给 image.size()）。
  [[nodiscard]] Size size() const noexcept
  {
    return image.size();
  }
};

} // namespace visipilot
