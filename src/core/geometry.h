/**
 * @file  geometry.h
 * @brief 整数几何基元：Point / Size / Rect / Offset（像素坐标，无浮点）。
 *
 * 坐标语义（全库统一，后续 Region/Screen/Finder 都按此约定）：
 * - 像素坐标原点在左上角，x 向右增大、y 向下增大；
 * - Rect 用左上角 (x, y) 加宽高 (w, h) 表示，right() / bottom() 是**半开区间**上界
 *   （right() == x + w，不含该列/行）。因此 [0, 10) 与 [10, 20) 是相邻而不相交的两块，
 *   Rect{0, 0, 10, 10}.contains(Point{10, 0}) == false；
 * - 坐标允许为负（多显示器虚拟桌面左上角可为负），所有运算按有符号整数处理；
 * - w <= 0 或 h <= 0 即空矩形：不包含任何点，也不被任何矩形包含。空矩形只作为
 *   "无结果"的载体，其 x / y 不具几何意义（除非运算显式保留）；
 * - center() 用整数除法向下取整（对负数向零取整），不做四舍五入。
 *
 * 溢出约定：本文件直接用 int 运算，不做饱和、截断或宽类型中转。调用方保证坐标与尺寸
 * 来自真实屏幕（|值| 远小于 INT_MAX）；要防御敌意输入应在解析入口（CLI / JSON / 脚本
 * 参数）做范围校验，而不是在几何层加入魔法行为——那样只会让错误在更远处才暴露。
 *
 * 所有值类型都是可比较的聚合（operator== 默认实现），Rect 的成员函数在 C++20 下均为
 * constexpr，可在常量表达式里使用（见 tests/unit/geometry_test.cpp 的 static_assert）。
 */
#pragma once

#include <algorithm>
#include <iosfwd>
#include <string>

namespace visipilot
{

/**
 * @brief 单个像素坐标点。
 */
struct Point
{
  int x{};
  int y{};

  constexpr bool operator==(const Point&) const = default;
};

/**
 * @brief 尺寸（宽度、高度），允许为 0 或负数以表示"无尺寸"。
 */
struct Size
{
  int w{};
  int h{};

  constexpr bool operator==(const Size&) const = default;
};

/**
 * @brief 位移量，用于 Offset 目标点等场景。
 */
struct Offset
{
  int dx{};
  int dy{};

  constexpr bool operator==(const Offset&) const = default;
};

/**
 * @brief 矩形区域（左上角 + 宽高，半开区间）。
 */
struct Rect
{
  int x{};
  int y{};
  int w{};
  int h{};

  /**
   * @brief 半开区间右边界：x + w，不含该列。
   * @return 右边界坐标；空矩形时等于 x。
   */
  [[nodiscard]] constexpr int right() const noexcept
  {
    return x + w;
  }

  /**
   * @brief 半开区间下边界：y + h，不含该行。
   * @return 下边界坐标；空矩形时等于 y。
   */
  [[nodiscard]] constexpr int bottom() const noexcept
  {
    return y + h;
  }

  /**
   * @brief 是否为空矩形（宽或高不为正）。
   * @return w <= 0 或 h <= 0 时返回 true。
   */
  [[nodiscard]] constexpr bool empty() const noexcept
  {
    return w <= 0 || h <= 0;
  }

  /**
   * @brief 是否包含某个像素（半开区间：左边/上边含，右边/下边不含）。
   * @param point 待判断的点。
   * @return 点落在矩形内时返回 true；空矩形永远返回 false。
   */
  [[nodiscard]] constexpr bool contains(Point point) const noexcept
  {
    if (empty())
    {
      return false;
    }
    return point.x >= x && point.x < right() && point.y >= y && point.y < bottom();
  }

  /**
   * @brief 是否完整包含另一个矩形（允许两者边界重合）。
   * @param other 待判断的矩形。
   * @return other 的像素集合是本矩形的子集时返回 true；任一为空则返回 false。
   */
  [[nodiscard]] constexpr bool contains(const Rect& other) const noexcept
  {
    if (empty() || other.empty())
    {
      return false;
    }
    return other.x >= x && other.y >= y && other.right() <= right() && other.bottom() <= bottom();
  }

  /**
   * @brief 求交集。
   * @param other 另一个矩形。
   * @return 交集矩形；不相交、相邻（仅共享边界）或任一为空时返回规范空矩形 Rect{}。
   */
  [[nodiscard]] constexpr Rect intersect(const Rect& other) const noexcept
  {
    if (empty() || other.empty())
    {
      return Rect{};
    }
    const int left = std::max(x, other.x);
    const int top = std::max(y, other.y);
    const int right_edge = std::min(right(), other.right());
    const int bottom_edge = std::min(bottom(), other.bottom());
    if (right_edge <= left || bottom_edge <= top)
    {
      return Rect{};
    }
    return Rect{left, top, right_edge - left, bottom_edge - top};
  }

  /**
   * @brief 求并集（最小包围盒）。
   * @param other 另一个矩形。
   * @return 包围两者的最小矩形；other 为空时返回 *this，*this 为空时返回 other。
   */
  [[nodiscard]] constexpr Rect union_with(const Rect& other) const noexcept
  {
    if (other.empty())
    {
      return *this;
    }
    if (empty())
    {
      return other;
    }
    const int left = std::min(x, other.x);
    const int top = std::min(y, other.y);
    const int right_edge = std::max(right(), other.right());
    const int bottom_edge = std::max(bottom(), other.bottom());
    return Rect{left, top, right_edge - left, bottom_edge - top};
  }

  /**
   * @brief 向四周扩张（amount > 0）或收缩（amount < 0）。
   * @param amount 每一边的增量，单位像素。
   * @return 新矩形；收缩过度时宽/高被截断为 0（结果为空矩形），左上角仍按 -amount 平移。
   */
  [[nodiscard]] constexpr Rect inflate(int amount) const noexcept
  {
    const int grown_w = w + 2 * amount;
    const int grown_h = h + 2 * amount;
    return Rect{x - amount, y - amount, grown_w < 0 ? 0 : grown_w, grown_h < 0 ? 0 : grown_h};
  }

  /**
   * @brief 几何中心（整数除法向零取整，奇数尺寸时略偏左上）。
   * @return 中心点坐标。
   */
  [[nodiscard]] constexpr Point center() const noexcept
  {
    return Point{x + w / 2, y + h / 2};
  }

  constexpr bool operator==(const Rect&) const = default;
};

/**
 * @brief 生成可读文本，形如 "(x, y)"；用于日志与测试失败信息，不面向终端用户。
 * @param point 待格式化的点。
 * @return 格式化结果。
 */
[[nodiscard]] std::string to_string(Point point);

/**
 * @brief 生成可读文本，形如 "(w, h)"。
 * @param size 待格式化的尺寸。
 * @return 格式化结果。
 */
[[nodiscard]] std::string to_string(Size size);

/**
 * @brief 生成可读文本，形如 "(x, y, w, h)"。
 * @param rect 待格式化的矩形。
 * @return 格式化结果。
 */
[[nodiscard]] std::string to_string(const Rect& rect);

/**
 * @brief 生成可读文本，形如 "(dx, dy)"。
 * @param offset 待格式化的位移。
 * @return 格式化结果。
 */
[[nodiscard]] std::string to_string(Offset offset);

/// @brief 输出 "Point(x, y)"；让 Catch2 断言失败时能直接看到坐标。
std::ostream& operator<<(std::ostream& stream, Point point);

/// @brief 输出 "Size(w, h)"。
std::ostream& operator<<(std::ostream& stream, Size size);

/// @brief 输出 "Rect(x, y, w, h)"。
std::ostream& operator<<(std::ostream& stream, const Rect& rect);

/// @brief 输出 "Offset(dx, dy)"。
std::ostream& operator<<(std::ostream& stream, Offset offset);

} // namespace visipilot
