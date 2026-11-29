/**
 * @file  capture_test.cpp
 * @brief 真实桌面的捕获集成测试：显示器枚举、主屏捕获、纯色窗口像素校验。
 *
 * 只在设置了 `VISIPILOT_IT=1` 时运行，否则 Catch2 `SKIP`（与 docs/07-implementation-plan.md
 * Step 6 的"`VISIPILOT_IT` 未设置时 SKIP"一致）。真实桌面不可用（GetDC 失败、锁屏、
 * 无显示器）时同样 SKIP 而不是失败——这些是环境状态，不是实现缺陷。
 *
 * 为什么自己建一个纯色窗口：捕获的正确性最终要看"屏幕上的像素是不是真的被搬到
 * `Image` 里"。桌面壁纸、其他程序的窗口都不可控，而一个 `WS_POPUP` 纯色窗口在
 * 任意分辨率的机器上都能给出确定的期望值（RGB(17, 200, 90)）。
 *
 * 容差：BitBlt 拿的是 DWM 合成后的像素，色值理论上与 GDI 填充色一致，但不同显卡
 * 驱动/色彩配置可能带来细微差异；这里允许每个通道 ±24，远小于"抓到别的窗口"的偏差。
 */

// windows.h 的 min/max 宏会破坏 geometry.h 里的 std::min/std::max，必须先关掉。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/geometry.h"
#include "core/image.h"
#include "core/result.h"
#include "platform/backend.h"
#include "platform/win32/capture/win32_screen.h"

namespace
{

using visipilot::ErrorCode;
using visipilot::Image;
using visipilot::Point;
using visipilot::Rect;
using visipilot::Result;
using visipilot::platform::MonitorInfo;
using visipilot::platform::MouseButton;
using visipilot::platform::win32::ensure_dpi_awareness;
using visipilot::platform::win32::Win32ScreenBackend;

/// 测试窗口的填充色（RGB）与对应的期望 BGR 分量。
constexpr COLORREF kWindowColor = RGB(17, 200, 90);
constexpr int kExpectedRed = 17;
constexpr int kExpectedGreen = 200;
constexpr int kExpectedBlue = 90;

/// 单通道允许的偏差（见文件头注释）。
constexpr int kChannelTolerance = 24;

/// 窗口类名；注册一次后整个测试进程复用。
constexpr const wchar_t* kWindowClassName = L"VisiPilotCaptureTestWindow";

/// 读取环境变量；MSVC 下 `getenv` 被标记为不安全（C4996 → /WX 下是错误）。
std::optional<std::string> read_env(const char* name)
{
#if defined(_MSC_VER)
  char* raw = nullptr;
  std::size_t size = 0;
  if (_dupenv_s(&raw, &size, name) != 0 || raw == nullptr)
  {
    return std::nullopt;
  }
  std::string value{raw};
  std::free(raw);
  return value;
#else
  const char* raw = std::getenv(name);
  if (raw == nullptr)
  {
    return std::nullopt;
  }
  return std::string{raw};
#endif
}

/// `VISIPILOT_IT` 是否存在且不为 "0"。
bool integration_enabled()
{
  const std::optional<std::string> value = read_env("VISIPILOT_IT");
  if (!value.has_value())
  {
    return false;
  }
  const std::string_view text{*value};
  return !text.empty() && text != "0";
}

/// 未设置 `VISIPILOT_IT` 时跳过整个用例。
void require_integration()
{
  if (!integration_enabled())
  {
    SKIP("set VISIPILOT_IT=1 to run tests against the real desktop");
  }
}

/// 真实桌面是否可用：连 GetDC 都失败时后续捕获必然失败，属于环境问题。
bool desktop_available()
{
  const HDC dc = GetDC(nullptr);
  if (dc == nullptr)
  {
    return false;
  }
  (void)ReleaseDC(nullptr, dc);
  return true;
}

/**
 * @brief 一个固定纯色的弹出窗口，用来给捕获提供确定的期望像素。
 *
 * `WS_POPUP` 没有标题栏与边框，客户区 == 窗口矩形；`WS_EX_TOPMOST` 让它不被普通
 * 窗口压住（仍有极少数情况会被其他置顶窗口遮挡，那时本用例会失败而不是静默通过）。
 */
class SolidColorWindow
{
public:
  SolidColorWindow(COLORREF color, const Rect& bounds) : color_(color)
  {
    // 窗口类只需注册一次；第二次 RegisterClassExW 会返回 ALREADY_EXISTS。
    static const bool registered = register_class();
    (void)registered;

    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kWindowClassName, L"",
                            WS_POPUP | WS_VISIBLE, bounds.x, bounds.y, bounds.w, bounds.h, nullptr,
                            nullptr, GetModuleHandleW(nullptr), this);
    if (hwnd_ != nullptr)
    {
      ShowWindow(hwnd_, SW_SHOW);
      // UpdateWindow 同步发送 WM_PAINT，保证捕获前窗口已经画过一次。
      (void)UpdateWindow(hwnd_);
    }
  }

  SolidColorWindow(const SolidColorWindow&) = delete;
  SolidColorWindow& operator=(const SolidColorWindow&) = delete;
  SolidColorWindow(SolidColorWindow&&) = delete;
  SolidColorWindow& operator=(SolidColorWindow&&) = delete;

  ~SolidColorWindow()
  {
    if (hwnd_ != nullptr)
    {
      (void)DestroyWindow(hwnd_);
    }
  }

  /// @brief 窗口是否创建成功。
  [[nodiscard]] bool valid() const noexcept
  {
    return hwnd_ != nullptr;
  }

  /// @brief 客户区在屏幕上的矩形（逻辑坐标，可能是负值）。
  [[nodiscard]] Rect client_rect_on_screen() const
  {
    if (hwnd_ == nullptr)
    {
      return Rect{};
    }

    RECT client{};
    if (GetClientRect(hwnd_, &client) == FALSE)
    {
      return Rect{};
    }

    POINT origin{client.left, client.top};
    if (ClientToScreen(hwnd_, &origin) == FALSE)
    {
      return Rect{};
    }

    return Rect{origin.x, origin.y, client.right - client.left, client.bottom - client.top};
  }

private:
  static bool register_class()
  {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(WNDCLASSEXW);
    window_class.lpfnWndProc = &SolidColorWindow::window_proc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    // IDC_ARROW 在未定义 UNICODE 的编译单元里展开为 LPSTR，这里显式转成 W 版本的类型。
    window_class.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    window_class.lpszClassName = kWindowClassName;
    return RegisterClassExW(&window_class) != 0;
  }

  static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
  {
    if (message == WM_NCCREATE)
    {
      const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
      return DefWindowProcW(hwnd, message, wparam, lparam);
    }

    auto* window = reinterpret_cast<SolidColorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message)
    {
    case WM_ERASEBKGND:
      // 背景由 WM_PAINT 一次填满，避免先擦成默认色再覆盖（会闪一下）。
      return 1;
    case WM_PAINT:
    {
      PAINTSTRUCT paint{};
      const HDC dc = BeginPaint(hwnd, &paint);
      if (dc != nullptr)
      {
        RECT client{};
        (void)GetClientRect(hwnd, &client);
        const COLORREF color = window != nullptr ? window->color_ : RGB(0, 0, 0);
        const HBRUSH brush = CreateSolidBrush(color);
        if (brush != nullptr)
        {
          (void)FillRect(dc, &client, brush);
          (void)DeleteObject(brush);
        }
        (void)EndPaint(hwnd, &paint);
      }
      return 0;
    }
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
    }
  }

  COLORREF color_ = RGB(0, 0, 0);
  HWND hwnd_ = nullptr;
};

/// 一个像素的 BGR 分量（`Image` 只有 BGR/BGRA 两种布局）。
struct Bgr
{
  int blue = 0;
  int green = 0;
  int red = 0;
};

/// 取图像中心像素；布局不是 8 位 3/4 通道时返回 nullopt。
std::optional<Bgr> centre_pixel(const Image& image)
{
  const cv::Mat& mat = image.mat();
  if (mat.empty())
  {
    return std::nullopt;
  }

  const int x = mat.cols / 2;
  const int y = mat.rows / 2;
  if (mat.type() == CV_8UC4)
  {
    const cv::Vec4b pixel = mat.at<cv::Vec4b>(y, x);
    return Bgr{pixel[0], pixel[1], pixel[2]};
  }
  if (mat.type() == CV_8UC3)
  {
    const cv::Vec3b pixel = mat.at<cv::Vec3b>(y, x);
    return Bgr{pixel[0], pixel[1], pixel[2]};
  }
  return std::nullopt;
}

/// 所有显示器矩形的包围盒，即虚拟桌面（与 `SM_XVIRTUALSCREEN` 等价的等价物）。
Rect virtual_desktop(const std::vector<MonitorInfo>& monitors)
{
  Rect desktop{};
  for (const MonitorInfo& monitor : monitors)
  {
    desktop = desktop.union_with(monitor.bounds);
  }
  return desktop;
}

/// 在主屏里挑一块不会被任务栏挡住的小窗口区域。
Rect pick_window_bounds(const Rect& monitor)
{
  const int width = std::min(240, monitor.w / 2);
  const int height = std::min(180, monitor.h / 2);
  return Rect{monitor.x + monitor.w / 4, monitor.y + monitor.h / 4, width, height};
}

/// 中心像素是否落在期望颜色的容差内。
bool matches_expected(const Bgr& pixel)
{
  return std::abs(pixel.blue - kExpectedBlue) <= kChannelTolerance &&
         std::abs(pixel.green - kExpectedGreen) <= kChannelTolerance &&
         std::abs(pixel.red - kExpectedRed) <= kChannelTolerance;
}

/// 一次轮询捕获的结果：最后一次的图片、像素与错误（都可能是空的）。
struct CaptureAttempt
{
  std::optional<Image> image;
  std::optional<Bgr> pixel;
  std::string error;
};

/**
 * @brief 反复捕获 `area`，直到中心像素变成期望颜色或超时。
 *
 * 为什么不能"创建窗口后立刻捕获"：DWM 把新窗口合成进桌面需要几帧，UpdateWindow
 * 只保证窗口自己画过了，不保证屏幕输出已经更新；刚创建就 BitBlt 会抓到窗口下面的
 * 旧内容。轮询比固定 `Sleep` 更快也更稳（正常情况第一、二次就命中）。
 *
 * @param backend 被测后端。
 * @param area    窗口客户区在屏幕上的矩形。
 * @param timeout 最长等待时间。
 * @return 最后一次尝试的结果（超时且像素不符时 image 仍有效，便于打印实际值）。
 */
CaptureAttempt capture_until_solid(Win32ScreenBackend& backend, const Rect& area,
                                   std::chrono::milliseconds timeout)
{
  CaptureAttempt attempt;
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (true)
  {
    const Result<Image> captured = backend.capture(area);
    if (captured.has_value())
    {
      attempt.image = captured.value();
      attempt.pixel = centre_pixel(*attempt.image);
      attempt.error.clear();
      if (attempt.pixel.has_value() && matches_expected(*attempt.pixel))
      {
        return attempt;
      }
    }
    else
    {
      // 捕获本身失败（锁屏/安全桌面切换中）：保留错误，最后交给调用方决定 SKIP。
      attempt.image.reset();
      attempt.pixel.reset();
      attempt.error = captured.error().detail;
    }

    if (std::chrono::steady_clock::now() >= deadline)
    {
      return attempt;
    }
    Sleep(50);
  }
}

TEST_CASE("win32 backend reports monitors with a unique primary", "[integration][win32]")
{
  require_integration();

  Win32ScreenBackend backend;
  const std::vector<MonitorInfo> monitors = backend.monitors();
  if (monitors.empty())
  {
    SKIP("no monitor reported; the desktop is not available");
  }

  CHECK(monitors.size() >= 1);

  std::size_t primaries = 0;
  for (const MonitorInfo& monitor : monitors)
  {
    INFO("monitor '" << monitor.name << "' at " << visipilot::to_string(monitor.bounds)
                     << " dpi=" << monitor.dpi);
    // 每块屏都要有正尺寸、正 DPI 和设备名；负坐标是合法的（副屏在左/上）。
    CHECK(monitor.bounds.w > 0);
    CHECK(monitor.bounds.h > 0);
    CHECK(monitor.dpi > 0);
    CHECK_FALSE(monitor.name.empty());
    if (monitor.primary)
    {
      ++primaries;
    }
  }
  CHECK(primaries == 1);
}

TEST_CASE("win32 backend captures the primary monitor", "[integration][win32]")
{
  require_integration();
  if (!desktop_available())
  {
    SKIP("GetDC(nullptr) failed; the desktop is not available");
  }

  Win32ScreenBackend backend;
  const std::vector<MonitorInfo> monitors = backend.monitors();
  if (monitors.empty())
  {
    SKIP("no monitor reported; the desktop is not available");
  }

  const auto primary = std::find_if(monitors.begin(), monitors.end(),
                                    [](const MonitorInfo& monitor) { return monitor.primary; });
  REQUIRE(primary != monitors.end());

  const Result<Image> captured = backend.capture(primary->bounds);
  if (!captured.has_value())
  {
    SKIP("desktop capture is unavailable: " + captured.error().detail);
  }

  const Image& image = captured.value();
  CHECK_FALSE(image.empty());
  CHECK(image.size().w == primary->bounds.w);
  CHECK(image.size().h == primary->bounds.h);
  CHECK(image.dpi() > 0);
  // 捕获结果与 `Image` 的通道约定一致：32bpp BGRA。
  CHECK(image.mat().channels() == 4);
}

TEST_CASE("win32 backend captures a known solid-colour window", "[integration][win32]")
{
  require_integration();
  if (!desktop_available())
  {
    SKIP("GetDC(nullptr) failed; the desktop is not available");
  }

  // 必须在创建窗口之前设置 DPI 感知：否则窗口坐标会被系统虚拟化，而捕获拿到的是
  // 物理像素，两者会对不上（这正是 Step 6 要处理的场景）。
  (void)ensure_dpi_awareness();

  Win32ScreenBackend backend;
  const std::vector<MonitorInfo> monitors = backend.monitors();
  if (monitors.empty())
  {
    SKIP("no monitor reported; the desktop is not available");
  }

  const auto primary = std::find_if(monitors.begin(), monitors.end(),
                                    [](const MonitorInfo& monitor) { return monitor.primary; });
  REQUIRE(primary != monitors.end());
  REQUIRE(primary->bounds.w >= 100);
  REQUIRE(primary->bounds.h >= 100);

  SolidColorWindow window{kWindowColor, pick_window_bounds(primary->bounds)};
  if (!window.valid())
  {
    SKIP("CreateWindowExW failed; the desktop is not interactive");
  }

  const Rect area = window.client_rect_on_screen();
  REQUIRE_FALSE(area.empty());

  const CaptureAttempt attempt = capture_until_solid(backend, area, std::chrono::seconds(3));
  if (!attempt.image.has_value())
  {
    SKIP("desktop capture is unavailable: " + attempt.error);
  }

  const Image& image = *attempt.image;
  REQUIRE_FALSE(image.empty());
  INFO("captured " << visipilot::to_string(area) << " as " << image.size().w << "x" << image.size().h);
  CHECK(image.size().w == area.w);
  CHECK(image.size().h == area.h);

  REQUIRE(attempt.pixel.has_value());
  INFO("centre pixel BGR = (" << attempt.pixel->blue << ", " << attempt.pixel->green << ", "
                              << attempt.pixel->red << "), expected (90, 200, 17)");
  CHECK(std::abs(attempt.pixel->blue - kExpectedBlue) <= kChannelTolerance);
  CHECK(std::abs(attempt.pixel->green - kExpectedGreen) <= kChannelTolerance);
  CHECK(std::abs(attempt.pixel->red - kExpectedRed) <= kChannelTolerance);
}

TEST_CASE("win32 backend clamps capture areas to the virtual desktop", "[integration][win32]")
{
  require_integration();
  if (!desktop_available())
  {
    SKIP("GetDC(nullptr) failed; the desktop is not available");
  }

  Win32ScreenBackend backend;
  const std::vector<MonitorInfo> monitors = backend.monitors();
  if (monitors.empty())
  {
    SKIP("no monitor reported; the desktop is not available");
  }

  const Rect desktop = virtual_desktop(monitors);
  REQUIRE_FALSE(desktop.empty());

  SECTION("a request running past the right edge is trimmed")
  {
    const Rect request{desktop.right() - 32, desktop.y + 8, 300, 40};
    const Result<Image> captured = backend.capture(request);
    if (!captured.has_value())
    {
      SKIP("desktop capture is unavailable: " + captured.error().detail);
    }
    CHECK(captured.value().size().w == 32);
    CHECK(captured.value().size().h == 40);
  }

  SECTION("a request entirely outside the desktop fails with CaptureFailed")
  {
    const Rect request{desktop.right(), desktop.y, 100, 100};
    const Result<Image> captured = backend.capture(request);
    REQUIRE_FALSE(captured.has_value());
    CHECK(captured.error().code == ErrorCode::CaptureFailed);
  }

  SECTION("an empty request fails with InvalidArgument")
  {
    const Result<Image> captured = backend.capture(Rect{desktop.x, desktop.y, 0, 10});
    REQUIRE_FALSE(captured.has_value());
    CHECK(captured.error().code == ErrorCode::InvalidArgument);
  }
}

TEST_CASE("win32 backend captures a monitor with negative coordinates", "[integration][win32]")
{
  require_integration();
  if (!desktop_available())
  {
    SKIP("GetDC(nullptr) failed; the desktop is not available");
  }

  Win32ScreenBackend backend;
  const std::vector<MonitorInfo> monitors = backend.monitors();
  if (monitors.empty())
  {
    SKIP("no monitor reported; the desktop is not available");
  }

  // 只有"副屏在主屏左侧/上方"的机器才有负原点；单屏机器上这条用例没有可测对象。
  const auto negative = std::find_if(monitors.begin(), monitors.end(), [](const MonitorInfo& info)
                                     { return info.bounds.x < 0 || info.bounds.y < 0; });
  if (negative == monitors.end())
  {
    SKIP("no monitor with a negative origin on this machine");
  }

  INFO("negative-origin monitor '" << negative->name << "' at "
                                   << visipilot::to_string(negative->bounds));
  const Rect area{negative->bounds.x, negative->bounds.y, std::min(64, negative->bounds.w),
                  std::min(64, negative->bounds.h)};
  const Result<Image> captured = backend.capture(area);
  if (!captured.has_value())
  {
    SKIP("desktop capture is unavailable: " + captured.error().detail);
  }

  // 尺寸对得上说明 BitBlt 的负源坐标没有把请求挪到主屏（那是本用例存在的意义）。
  CHECK(captured.value().size().w == area.w);
  CHECK(captured.value().size().h == area.h);
}

TEST_CASE("win32 backend rejects invalid mouse arguments without injecting input",
          "[integration][win32]")
{
  require_integration();
  if (!desktop_available())
  {
    SKIP("GetDC(nullptr) failed; the desktop is not available");
  }

  Win32ScreenBackend backend;
  // 只读一次光标位置；下面每一步都在调用 SendInput 之前就被拒绝，不会真的点击。
  const Point cursor = backend.cursor_position();

  // count 只接受 1（单击）/ 2（双击）；0 与 >2 必须是 InvalidArgument。
  const Result<void> zero = backend.button(cursor, MouseButton::left, 0);
  REQUIRE_FALSE(zero.has_value());
  CHECK(zero.error().code == ErrorCode::InvalidArgument);

  const Result<void> triple = backend.button(cursor, MouseButton::middle, 3);
  REQUIRE_FALSE(triple.has_value());
  CHECK(triple.error().code == ErrorCode::InvalidArgument);

  // delta == 0 是明确的无操作：成功且不注入滚轮事件。
  CHECK(backend.scroll(cursor, 0).has_value());

  // 换算成 WHEEL_DELTA 后溢出 LONG 的格数同样在注入前被拒绝。
  const Result<void> overflowing = backend.scroll(cursor, std::numeric_limits<int>::max());
  REQUIRE_FALSE(overflowing.has_value());
  CHECK(overflowing.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("win32 backend moves the cursor to its current position", "[integration][win32]")
{
  require_integration();
  if (!desktop_available())
  {
    SKIP("GetDC(nullptr) failed; the desktop is not available");
  }

  Win32ScreenBackend backend;
  const Point cursor = backend.cursor_position();

  // 移到原地：不改变桌面状态，但覆盖 SetCursorPos 成功路径。失败通常是当前会话没有
  // 可交互桌面（锁屏/安全桌面），属环境状态，SKIP 而不是失败。
  const Result<void> moved = backend.move_to(cursor);
  if (!moved.has_value())
  {
    SKIP("cursor injection is unavailable: " + moved.error().detail);
  }
  CHECK(backend.cursor_position() == cursor);
}

} // namespace
