/**
 * @file  win32_coords_test.cpp
 * @brief `Win32ScreenBackend` 的纯坐标逻辑测试：区域裁剪与绝对坐标归一化。
 *
 * 这两个 helper 是 win32_screen.cpp 里唯一"可以脱离桌面验证"的部分，也是多显示器
 * 负坐标最容易错的地方（架构 §11 的"多显示器：SM_XVIRTUALSCREEN 等取虚拟桌面"）。
 * 测试只包含 win32_screen.h，不调用任何 Win32 API，因此在无桌面/无用户会话的 CI 上
 * 也能跑；真实桌面的行为由 tests/integration/capture_test.cpp（VISIPILOT_IT=1）覆盖。
 *
 * 覆盖分支：
 * - 裁剪：空请求、空桌面、完全在内、四边越界、跨屏、负原点桌面、完全在外（含只相切）、
 *   覆盖整个桌面、1x1 角点；
 * - 归一化：端点 0/65535、65536 宽桌面的恒等映射、宽度 2/3 的取整、负原点、越界钳制、
 *   单像素/空桌面、单调性。
 */

#include <cstddef>
#include <string>
#include <type_traits>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_tostring.hpp>

#include "core/geometry.h"
#include "core/result.h"
#include "platform/backend.h"
#include "platform/win32/capture/win32_screen.h"

namespace Catch
{

/// 让断言失败时直接看到归一化坐标的两个分量，而不是 Catch2 的 `{?}`。
template <> struct StringMaker<visipilot::platform::win32::NormalizedPoint>
{
  static std::string convert(const visipilot::platform::win32::NormalizedPoint& value)
  {
    return "NormalizedPoint(" + std::to_string(value.x) + ", " + std::to_string(value.y) + ")";
  }
};

} // namespace Catch

namespace
{

using visipilot::ErrorCode;
using visipilot::Point;
using visipilot::Rect;
using visipilot::Result;
using visipilot::platform::ScreenBackend;
using visipilot::platform::win32::clamp_to_virtual_desktop;
using visipilot::platform::win32::normalize_absolute;
using visipilot::platform::win32::NormalizedPoint;
using visipilot::platform::win32::Win32ScreenBackend;

/// 左边主屏 1920x1080 + 右边副屏的虚拟桌面（原点 0，宽 3840）。
constexpr Rect kDualDesktop{0, 0, 3840, 1080};

/// 副屏挂在左侧的虚拟桌面：原点是负值，覆盖 [-1920, 1920) x [0, 1080)。
constexpr Rect kLeftMonitorDesktop{-1920, 0, 3840, 1080};

/// 断言 `Result<Rect>` 失败且错误码符合预期（成功时给出实际矩形，便于定位）。
void check_error(const Result<Rect>& result, ErrorCode expected)
{
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code == expected);
}

/// 断言裁剪成功并等于期望矩形。
void check_clamped(const Rect& area, const Rect& desktop, const Rect& expected)
{
  const Result<Rect> result = clamp_to_virtual_desktop(area, desktop);
  REQUIRE(result.has_value());
  CHECK(result.value() == expected);
}

// 后端必须真的实现 ScreenBackend，且不可拷贝（backend.h 的约定）。
static_assert(std::is_base_of_v<ScreenBackend, Win32ScreenBackend>);
static_assert(!std::is_abstract_v<Win32ScreenBackend>);
static_assert(!std::is_copy_constructible_v<Win32ScreenBackend>);
static_assert(!std::is_copy_assignable_v<Win32ScreenBackend>);

TEST_CASE("clamp_to_virtual_desktop rejects empty capture areas", "[platform][win32][coords]")
{
  // 四种"非正尺寸"都要在进入 GDI 之前被挡住，否则 CreateCompatibleBitmap 会失败，
  // 错误就从 InvalidArgument 退化成 CaptureFailed。
  check_error(clamp_to_virtual_desktop(Rect{}, kDualDesktop), ErrorCode::InvalidArgument);
  check_error(clamp_to_virtual_desktop(Rect{10, 10, 0, 20}, kDualDesktop),
              ErrorCode::InvalidArgument);
  check_error(clamp_to_virtual_desktop(Rect{10, 10, 20, 0}, kDualDesktop),
              ErrorCode::InvalidArgument);
  check_error(clamp_to_virtual_desktop(Rect{10, 10, -5, 20}, kDualDesktop),
              ErrorCode::InvalidArgument);
  check_error(clamp_to_virtual_desktop(Rect{10, 10, 20, -5}, kDualDesktop),
              ErrorCode::InvalidArgument);
}

TEST_CASE("clamp_to_virtual_desktop rejects an unusable virtual desktop",
          "[platform][win32][coords]")
{
  // 空请求优先于空桌面：请求本身非法时不该把责任推给桌面。
  check_error(clamp_to_virtual_desktop(Rect{0, 0, 10, 10}, Rect{}), ErrorCode::CaptureFailed);
  check_error(clamp_to_virtual_desktop(Rect{0, 0, 10, 10}, Rect{0, 0, -100, 100}),
              ErrorCode::CaptureFailed);
  check_error(clamp_to_virtual_desktop(Rect{0, 0, 10, 10}, Rect{0, 0, 100, -100}),
              ErrorCode::CaptureFailed);
}

TEST_CASE("clamp_to_virtual_desktop keeps areas fully inside the desktop unchanged",
          "[platform][win32][coords]")
{
  check_clamped(Rect{10, 20, 100, 50}, kDualDesktop, Rect{10, 20, 100, 50});
  check_clamped(Rect{0, 0, 1, 1}, kDualDesktop, Rect{0, 0, 1, 1});
  check_clamped(Rect{3839, 1079, 1, 1}, kDualDesktop, Rect{3839, 1079, 1, 1});

  // 区域恰好等于虚拟桌面（半开区间：right/bottom 可以不碰）。
  check_clamped(kDualDesktop, kDualDesktop, kDualDesktop);

  // 覆盖整个桌面再多出去的请求被裁回桌面本身。
  check_clamped(Rect{-100, -100, 5000, 2000}, kDualDesktop, kDualDesktop);
}

TEST_CASE("clamp_to_virtual_desktop trims overflow on each edge", "[platform][win32][coords]")
{
  // 左、上、右、下各裁一次，最后是左下角同时越界。
  check_clamped(Rect{-100, 200, 300, 100}, kDualDesktop, Rect{0, 200, 200, 100});
  check_clamped(Rect{100, -50, 200, 100}, kDualDesktop, Rect{100, 0, 200, 50});
  check_clamped(Rect{3740, 100, 200, 50}, kDualDesktop, Rect{3740, 100, 100, 50});
  check_clamped(Rect{100, 1040, 50, 100}, kDualDesktop, Rect{100, 1040, 50, 40});
  check_clamped(Rect{-10, -10, 30, 30}, kDualDesktop, Rect{0, 0, 20, 20});
}

TEST_CASE("clamp_to_virtual_desktop handles a negative-origin desktop", "[platform][win32][coords]")
{
  // 副屏在左：左侧 1920 像素是负坐标，完全落在副屏内的请求必须原样保留。
  check_clamped(Rect{-1800, 100, 200, 60}, kLeftMonitorDesktop, Rect{-1800, 100, 200, 60});
  check_clamped(kLeftMonitorDesktop, kLeftMonitorDesktop, kLeftMonitorDesktop);

  // 跨越虚拟桌面左边界时只保留负原点到 0 之间的部分。
  check_clamped(Rect{-2000, 10, 200, 50}, kLeftMonitorDesktop, Rect{-1920, 10, 120, 50});

  // 右侧越界（虚拟桌面右边界是 1920）。
  check_clamped(Rect{1800, 0, 200, 50}, kLeftMonitorDesktop, Rect{1800, 0, 120, 50});
}

TEST_CASE("clamp_to_virtual_desktop rejects areas entirely outside the desktop",
          "[platform][win32][coords]")
{
  // 只与边界相切（半开区间：right() == desktop.x 时没有交集像素）也算在外。
  check_error(clamp_to_virtual_desktop(Rect{3840, 100, 100, 100}, kDualDesktop),
              ErrorCode::CaptureFailed);
  check_error(clamp_to_virtual_desktop(Rect{4000, 100, 100, 100}, kDualDesktop),
              ErrorCode::CaptureFailed);
  check_error(clamp_to_virtual_desktop(Rect{-200, 100, 200, 100}, kDualDesktop),
              ErrorCode::CaptureFailed);
  check_error(clamp_to_virtual_desktop(Rect{100, -100, 100, 100}, kDualDesktop),
              ErrorCode::CaptureFailed);
  check_error(clamp_to_virtual_desktop(Rect{100, 1080, 100, 100}, kDualDesktop),
              ErrorCode::CaptureFailed);
  check_error(clamp_to_virtual_desktop(Rect{100, 2000, 100, 100}, kDualDesktop),
              ErrorCode::CaptureFailed);
  check_error(clamp_to_virtual_desktop(Rect{-100000, -100000, 10, 10}, kLeftMonitorDesktop),
              ErrorCode::CaptureFailed);
}

TEST_CASE("normalize_absolute maps the desktop corners to 0 and 65535", "[platform][win32][coords]")
{
  // 3840 宽：最左列 0，最右列（3839）映射到 65535，而不是按宽度 3840 缩放得到的 65518。
  CHECK(normalize_absolute(Point{0, 0}, kDualDesktop) == NormalizedPoint{0, 0});
  CHECK(normalize_absolute(Point{3839, 1079}, kDualDesktop) == NormalizedPoint{65535, 65535});

  // 65536 宽/高的桌面是恒等映射：n * 65535 / 65535 == n，可用来验证取整没有偏差。
  constexpr Rect kIdentityDesktop{0, 0, 65536, 65536};
  CHECK(normalize_absolute(Point{12345, 6789}, kIdentityDesktop) == NormalizedPoint{12345, 6789});
  CHECK(normalize_absolute(Point{0, 0}, kIdentityDesktop) == NormalizedPoint{0, 0});
  CHECK(normalize_absolute(Point{65535, 65535}, kIdentityDesktop) == NormalizedPoint{65535, 65535});

  // 宽度 2 只有两列：左列 0、右列 65535。
  constexpr Rect kTwoPixelDesktop{0, 0, 2, 2};
  CHECK(normalize_absolute(Point{0, 0}, kTwoPixelDesktop) == NormalizedPoint{0, 0});
  CHECK(normalize_absolute(Point{1, 1}, kTwoPixelDesktop) == NormalizedPoint{65535, 65535});

  // 宽度 3：中间列四舍五入到 (65535 + 1) / 2 == 32768。
  constexpr Rect kThreePixelDesktop{0, 0, 3, 3};
  CHECK(normalize_absolute(Point{1, 1}, kThreePixelDesktop) == NormalizedPoint{32768, 32768});
  CHECK(normalize_absolute(Point{2, 2}, kThreePixelDesktop) == NormalizedPoint{65535, 65535});
}

TEST_CASE("normalize_absolute handles a negative desktop origin", "[platform][win32][coords]")
{
  // 虚拟桌面原点 (-1920, 0)：副屏最左列归一化为 0，主屏最右列归一化为 65535。
  CHECK(normalize_absolute(Point{-1920, 0}, kLeftMonitorDesktop) == NormalizedPoint{0, 0});
  CHECK(normalize_absolute(Point{1919, 1079}, kLeftMonitorDesktop) ==
        NormalizedPoint{65535, 65535});

  // 主屏左上角 (0, 0) 位于虚拟桌面的正中间（3840 宽），归一化后应在 32767 附近。
  const NormalizedPoint middle = normalize_absolute(Point{0, 0}, kLeftMonitorDesktop);
  CHECK(middle.x >= 32700);
  CHECK(middle.x <= 32800);
  CHECK(middle.y == 0);
}

TEST_CASE("normalize_absolute clamps points outside the desktop", "[platform][win32][coords]")
{
  // 桌面外一律钳到边界：SendInput 也钳，但先钳一次让结果确定、可测。
  CHECK(normalize_absolute(Point{-10000, -10000}, kDualDesktop) == NormalizedPoint{0, 0});
  CHECK(normalize_absolute(Point{10000, 10000}, kDualDesktop) == NormalizedPoint{65535, 65535});
  CHECK(normalize_absolute(Point{3840, 1080}, kDualDesktop) == NormalizedPoint{65535, 65535});
  CHECK(normalize_absolute(Point{-2000, 0}, kLeftMonitorDesktop) == NormalizedPoint{0, 0});
  CHECK(normalize_absolute(Point{-1921, 500}, kLeftMonitorDesktop).x == 0);
}

TEST_CASE("normalize_absolute handles degenerate desktops", "[platform][win32][coords]")
{
  // 宽/高 <= 1 时分母为 0，约定该轴为 0，不能除零。
  CHECK(normalize_absolute(Point{10, 20}, Rect{}) == NormalizedPoint{0, 0});
  CHECK(normalize_absolute(Point{10, 20}, Rect{0, 0, -10, -5}) == NormalizedPoint{0, 0});
  CHECK(normalize_absolute(Point{10, 20}, Rect{0, 0, 1, 1}) == NormalizedPoint{0, 0});

  // 只有一列：x 恒为 0，y 仍按高度归一化。
  CHECK(normalize_absolute(Point{5, 5}, Rect{5, 5, 1, 100}) == NormalizedPoint{0, 0});
  CHECK(normalize_absolute(Point{5, 104}, Rect{5, 5, 1, 100}) == NormalizedPoint{0, 65535});

  // 高度退化不影响 x：点 10 被钳到最后一列（4），归一化为 65535，y 轴为 0。
  CHECK(normalize_absolute(Point{10, 20}, Rect{0, 0, 5, -10}) == NormalizedPoint{65535, 0});
}

TEST_CASE("normalize_absolute is monotonic across the desktop", "[platform][win32][coords]")
{
  // 逐像素递增不能出现回落（取整 + 钳制的组合最容易在这里出错）。
  int previous_x = -1;
  for (int x = -10; x <= 1930; x += 7)
  {
    const int normalized = normalize_absolute(Point{x, 0}, kDualDesktop).x;
    CHECK(normalized >= previous_x);
    CHECK(normalized >= 0);
    CHECK(normalized <= 65535);
    previous_x = normalized;
  }

  int previous_y = -1;
  for (int y = -10; y <= 1090; y += 11)
  {
    const int normalized = normalize_absolute(Point{0, y}, kDualDesktop).y;
    CHECK(normalized >= previous_y);
    CHECK(normalized >= 0);
    CHECK(normalized <= 65535);
    previous_y = normalized;
  }
}

} // namespace
