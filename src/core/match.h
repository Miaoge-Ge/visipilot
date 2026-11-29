/**
 * @file  match.h
 * @brief 模板匹配结果：命中矩形 + 相似度分数（v1 的最小值类型）。
 *
 * 坐标语义与 geometry.h 一致：`rect` 是**源图像素坐标**下的模板矩形，左上角 + 宽高，
 * 半开区间。DPI 缩放或多尺度命中时，`rect` 的宽高是真正参与匹配的模板尺寸，而不是
 * Pattern 里那张原始模板的尺寸——调用方点到的必须是屏幕上实际的那块区域。
 *
 * `score` 恒在 [0, 1]：1.0 表示与模板完全一致，越大越像。内部即使走的是差异度量
 * （TM_SQDIFF_NORMED 会先取反），也统一折算成"越大越像"，调用方不需要知道用了哪种
 * 方法，也不需要为两种方向写两套判断。
 *
 * 这里刻意只有 rect + score：`target_offset` 属于 Step 11 的 Region/Pattern 层
 * （`Match::target()` 会把 rect 中心加上偏移），v1 的 Finder 不提前扩展它。
 */
#pragma once

#include "core/geometry.h"
#include <cmath>
#include <limits>

namespace visipilot
{

/**
 * @brief 一次模板命中。
 */
struct Match
{
  /// @brief 命中矩形（源图像素坐标，半开区间）。
  Rect rect{};

  /// @brief 相似度分数，clamp 到 [0, 1]；越大越像。
  double score = 0.0;

  double units_per_dip = 1.0;

  /// The editor stores target offsets relative to the match centre.
  [[nodiscard]] Point target(Offset offset = {}) const noexcept
  {
    const auto center = rect.center();
    const auto shifted = [this](int coordinate, int delta) {
      const auto value = coordinate + std::round(delta * units_per_dip);
      return static_cast<int>(std::clamp(value, double(std::numeric_limits<int>::min()),
                                          double(std::numeric_limits<int>::max())));
    };
    return {shifted(center.x, offset.dx), shifted(center.y, offset.dy)};
  }

  constexpr bool operator==(const Match&) const = default;
};

} // namespace visipilot
