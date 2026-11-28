/**
 * @file  geometry_test.cpp
 * @brief Step 2：几何基元的行为与边界。
 *
 * 覆盖重点：半开区间边界（相邻不相交）、空矩形、负坐标、相交/包含/并集、
 * inflate 的收缩与塌缩边界、center 的取整方向。文件顶部的 static_assert 同时
 * 验证这些成员函数在 C++20 下确实可用于常量表达式。
 */

#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>

#include "core/geometry.h"

using visipilot::Offset;
using visipilot::Point;
using visipilot::Rect;
using visipilot::Size;

namespace
{

// 编译期可用性：丢了 constexpr 这里就编译不过。
static_assert(Rect{0, 0, 10, 10}.right() == 10);
static_assert(Rect{0, 0, 10, 10}.bottom() == 10);
static_assert(Rect{0, 0, 10, 10}.contains(Point{5, 5}));
static_assert(!Rect{0, 0, 10, 10}.contains(Point{10, 5}));
static_assert(!Rect{5, 5, 0, 0}.contains(Point{5, 5}));
static_assert(Rect{0, 0, 10, 10}.intersect(Rect{5, 5, 10, 10}) == Rect{5, 5, 5, 5});
static_assert(Rect{0, 0, 10, 10}.union_with(Rect{20, 20, 1, 1}) == Rect{0, 0, 21, 21});
static_assert(Rect{0, 0, 10, 10}.inflate(1) == Rect{-1, -1, 12, 12});
static_assert(Rect{0, 0, 10, 10}.center() == Point{5, 5});
static_assert(Point{1, 2} != Point{2, 1});
static_assert(Size{1, 2} == Size{1, 2});
static_assert(Offset{1, 2} != Offset{2, 1});

} // namespace

TEST_CASE("geometry: values are aggregates with zero-initialised members", "[core][geometry]")
{
  REQUIRE(Point{} == Point{0, 0});
  REQUIRE(Size{} == Size{0, 0});
  REQUIRE(Offset{} == Offset{0, 0});
  REQUIRE(Rect{} == Rect{0, 0, 0, 0});

  REQUIRE(Point{1, 2} == Point{1, 2});
  REQUIRE(Size{1, 2} == Size{1, 2});
  REQUIRE(Offset{1, 2} == Offset{1, 2});
  REQUIRE(Rect{1, 2, 3, 4} == Rect{1, 2, 3, 4});

  // 逐成员比较：差异出现在任一成员都要判为不相等（默认 operator== 会短路，四个位置都要验）。
  REQUIRE(Point{1, 2} != Point{2, 2});           // x 不同
  REQUIRE(Point{1, 2} != Point{1, 3});           // y 不同
  REQUIRE(Size{1, 2} != Size{3, 2});             // w 不同
  REQUIRE(Size{1, 2} != Size{1, 3});             // h 不同
  REQUIRE(Offset{1, 2} != Offset{3, 2});         // dx 不同
  REQUIRE(Offset{1, 2} != Offset{1, 3});         // dy 不同
  REQUIRE(Rect{1, 2, 3, 4} != Rect{9, 2, 3, 4}); // x 不同
  REQUIRE(Rect{1, 2, 3, 4} != Rect{1, 9, 3, 4}); // y 不同
  REQUIRE(Rect{1, 2, 3, 4} != Rect{1, 2, 9, 4}); // w 不同
  REQUIRE(Rect{1, 2, 3, 4} != Rect{1, 2, 3, 9}); // h 不同
}

TEST_CASE("geometry: right() and bottom() are half-open bounds", "[core][geometry]")
{
  const Rect rect{10, 20, 30, 40};

  REQUIRE(rect.right() == 40);
  REQUIRE(rect.bottom() == 60);

  // 空矩形的边界退化到左上角，不产生"看不见的 1 像素"。
  REQUIRE(Rect{5, 5, 0, 0}.right() == 5);
  REQUIRE(Rect{5, 5, 0, 0}.bottom() == 5);

  // 负坐标与负宽高同样按代数定义计算（调用方不应依赖空矩形的边界语义）。
  REQUIRE(Rect{-5, -7, 3, 4}.right() == -2);
  REQUIRE(Rect{-5, -7, 3, 4}.bottom() == -3);
  REQUIRE(Rect{5, 5, -3, 10}.right() == 2);
}

TEST_CASE("geometry: empty rects", "[core][geometry]")
{
  REQUIRE(Rect{}.empty());
  REQUIRE(Rect{5, 5, 0, 0}.empty());
  REQUIRE(Rect{5, 5, 0, 10}.empty());  // 宽为 0
  REQUIRE(Rect{5, 5, 10, 0}.empty());  // 高为 0
  REQUIRE(Rect{5, 5, -1, 10}.empty()); // 负宽
  REQUIRE(Rect{5, 5, 10, -1}.empty()); // 负高

  REQUIRE_FALSE(Rect{5, 5, 1, 1}.empty());
  REQUIRE_FALSE(Rect{0, 0, 1920, 1080}.empty());
}

TEST_CASE("geometry: contains(Point) follows the half-open interval", "[core][geometry]")
{
  const Rect rect{10, 20, 30, 40}; // x ∈ [10, 40)，y ∈ [20, 60)

  REQUIRE(rect.contains(Point{10, 20})); // 左上角属于矩形
  REQUIRE(rect.contains(Point{39, 59})); // 右下角最后一个像素
  REQUIRE(rect.contains(Point{25, 35}));

  REQUIRE_FALSE(rect.contains(Point{40, 30})); // 右边界不属于矩形
  REQUIRE_FALSE(rect.contains(Point{30, 60})); // 下边界不属于矩形
  REQUIRE_FALSE(rect.contains(Point{9, 30}));  // 左侧外
  REQUIRE_FALSE(rect.contains(Point{30, 19})); // 上方外

  // 空矩形不包含任何点，哪怕点正好落在它的坐标上。
  REQUIRE_FALSE(Rect{10, 20, 0, 40}.contains(Point{10, 20}));
  REQUIRE_FALSE(Rect{10, 20, 30, -40}.contains(Point{10, 20}));

  // 负坐标区域：虚拟桌面左上角可以为负。
  const Rect negative{-10, -20, 10, 20}; // x ∈ [-10, 0)，y ∈ [-20, 0)
  REQUIRE(negative.contains(Point{-10, -20}));
  REQUIRE(negative.contains(Point{-1, -1}));
  REQUIRE_FALSE(negative.contains(Point{0, -1}));
  REQUIRE_FALSE(negative.contains(Point{-1, 0}));
}

TEST_CASE("geometry: contains(Rect) requires full coverage of the other rect", "[core][geometry]")
{
  const Rect rect{10, 20, 30, 40}; // x ∈ [10, 40)，y ∈ [20, 60)

  REQUIRE(rect.contains(rect));                 // 自身包含自身
  REQUIRE(rect.contains(Rect{15, 25, 10, 10})); // 完全在内部
  REQUIRE(rect.contains(Rect{20, 30, 20, 30})); // 右下边界重合仍算包含

  REQUIRE_FALSE(rect.contains(Rect{9, 25, 5, 5}));   // 左边越界
  REQUIRE_FALSE(rect.contains(Rect{15, 19, 5, 5}));  // 上边越界
  REQUIRE_FALSE(rect.contains(Rect{15, 25, 30, 5})); // 右边越界：right() = 45 > 40
  REQUIRE_FALSE(rect.contains(Rect{15, 25, 5, 40})); // 下边越界：bottom() = 65 > 60

  // 空矩形既不包含别人，也不被别人包含。
  REQUIRE_FALSE(Rect{0, 0, 0, 0}.contains(Rect{0, 0, 1, 1}));
  REQUIRE_FALSE(rect.contains(Rect{15, 25, 0, 5}));
  REQUIRE_FALSE(Rect{}.contains(Rect{}));
}

TEST_CASE("geometry: intersect", "[core][geometry]")
{
  const Rect area{0, 0, 100, 50};

  REQUIRE(area.intersect(Rect{50, 25, 100, 50}) == Rect{50, 25, 50, 25}); // 部分重叠
  REQUIRE(area.intersect(Rect{10, 10, 20, 20}) == Rect{10, 10, 20, 20});  // 参数在内部
  REQUIRE(area.intersect(Rect{-10, -10, 20, 20}) == Rect{0, 0, 10, 10});  // 参数跨左上角
  REQUIRE(area.intersect(area) == area);

  // 相邻（只共享一条边界）不算相交：半开区间让 [0, 10) 与 [10, 20) 互斥。
  REQUIRE(area.intersect(Rect{100, 0, 10, 10}).empty());
  REQUIRE(area.intersect(Rect{0, 50, 10, 10}).empty());
  // 完全分离
  REQUIRE(area.intersect(Rect{200, 200, 5, 5}).empty());
  // 任一为空 → 规范空矩形（与位置无关，便于直接判空）
  REQUIRE(area.intersect(Rect{}) == Rect{});
  REQUIRE(Rect{}.intersect(area) == Rect{});
  REQUIRE(Rect{}.intersect(Rect{}) == Rect{});

  // 负坐标
  const Rect negative{-10, -10, 10, 10}; // x ∈ [-10, 0)，y ∈ [-10, 0)
  REQUIRE(negative.intersect(Rect{-5, -5, 10, 10}) == Rect{-5, -5, 5, 5});
  REQUIRE(negative.intersect(Rect{0, 0, 5, 5}).empty());
}

TEST_CASE("geometry: union_with", "[core][geometry]")
{
  const Rect area{0, 0, 10, 10};

  REQUIRE(area.union_with(Rect{20, 20, 5, 5}) == Rect{0, 0, 25, 25}); // 分离 → 最小包围盒
  REQUIRE(area.union_with(Rect{2, 2, 3, 3}) == area);                 // 参数在内部
  REQUIRE(Rect{2, 2, 3, 3}.union_with(area) == area);                 // 对称
  REQUIRE(area.union_with(Rect{-5, -5, 2, 2}) == Rect{-5, -5, 15, 15});

  // 空矩形是并集的中性元素，两个方向都验一遍。
  REQUIRE(area.union_with(Rect{}) == area);
  REQUIRE(Rect{}.union_with(area) == area);
  REQUIRE(Rect{}.union_with(Rect{}).empty());
}

TEST_CASE("geometry: inflate grows, shrinks and clamps at zero", "[core][geometry]")
{
  const Rect rect{10, 20, 30, 40};

  REQUIRE(rect.inflate(2) == Rect{8, 18, 34, 44});
  REQUIRE(rect.inflate(0) == rect);
  REQUIRE(rect.inflate(-3) == Rect{13, 23, 24, 34});

  // 收缩到刚好为零：结果仍是空矩形，左上角按 -amount 平移。
  const Rect square{10, 20, 30, 30};
  REQUIRE(square.inflate(-15) == Rect{25, 35, 0, 0});
  REQUIRE(square.inflate(-15).empty());

  // 收缩过度：宽高截断为 0，不出现负尺寸。
  REQUIRE(rect.inflate(-100) == Rect{110, 120, 0, 0});

  // 只有一个轴塌缩时，另一个轴照常收缩。
  REQUIRE(Rect{0, 0, 10, 3}.inflate(-2) == Rect{2, 2, 6, 0});

  // 空矩形扩张后变成正常矩形（宽高都为正才非空）。
  REQUIRE(Rect{5, 5, 0, 0}.inflate(3) == Rect{2, 2, 6, 6});
  REQUIRE_FALSE(Rect{5, 5, 0, 0}.inflate(3).empty());
}

TEST_CASE("geometry: center truncates towards zero", "[core][geometry]")
{
  REQUIRE(Rect{0, 0, 10, 10}.center() == Point{5, 5});
  REQUIRE(Rect{0, 0, 11, 11}.center() == Point{5, 5}); // 奇数尺寸向下取整
  REQUIRE(Rect{2, 3, 11, 11}.center() == Point{7, 8});
  REQUIRE(Rect{-10, -10, 10, 10}.center() == Point{-5, -5});
  REQUIRE(Rect{}.center() == Point{0, 0});
}

TEST_CASE("geometry: formatting for logs and test failures", "[core][geometry]")
{
  REQUIRE(visipilot::to_string(Point{1, -2}) == "(1, -2)");
  REQUIRE(visipilot::to_string(Size{3, 4}) == "(3, 4)");
  REQUIRE(visipilot::to_string(Rect{1, 2, 3, 4}) == "(1, 2, 3, 4)");
  REQUIRE(visipilot::to_string(Offset{-5, 6}) == "(-5, 6)");

  std::ostringstream stream;
  stream << Point{1, -2} << ' ' << Size{3, 4} << ' ' << Rect{1, 2, 3, 4} << ' ' << Offset{-5, 6};
  REQUIRE(stream.str() == "Point(1, -2) Size(3, 4) Rect(1, 2, 3, 4) Offset(-5, 6)");
}
