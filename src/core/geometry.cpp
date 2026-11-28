/**
 * @file  geometry.cpp
 * @brief 几何基元的格式化辅助实现。
 *
 * 几何运算本身都是 constexpr，直接定义在 geometry.h 里（头文件内联，避免为几个
 * 整数比较引入调用开销，也保证常量表达式可用）。本文件只放需要 <format>/<ostream>
 * 的运行时格式化代码，让头文件的依赖保持在 <algorithm> 级别。
 */

#include "core/geometry.h"

#include <format>
#include <ostream>

namespace visipilot
{

std::string to_string(Point point)
{
  return std::format("({}, {})", point.x, point.y);
}

std::string to_string(Size size)
{
  return std::format("({}, {})", size.w, size.h);
}

std::string to_string(const Rect& rect)
{
  return std::format("({}, {}, {}, {})", rect.x, rect.y, rect.w, rect.h);
}

std::string to_string(Offset offset)
{
  return std::format("({}, {})", offset.dx, offset.dy);
}

std::ostream& operator<<(std::ostream& stream, Point point)
{
  return stream << "Point" << to_string(point);
}

std::ostream& operator<<(std::ostream& stream, Size size)
{
  return stream << "Size" << to_string(size);
}

std::ostream& operator<<(std::ostream& stream, const Rect& rect)
{
  return stream << "Rect" << to_string(rect);
}

std::ostream& operator<<(std::ostream& stream, Offset offset)
{
  return stream << "Offset" << to_string(offset);
}

} // namespace visipilot
