/**
 * @file  win32_screen.cpp
 * @brief `Win32ScreenBackend` 的实现：DPI 感知、显示器枚举、GDI 捕获、鼠标注入。
 *
 * 文件合并说明：docs/07-implementation-plan.md Step 6 把工作拆成 monitors.cpp /
 * capture.cpp / dpi.cpp；这里合成一个翻译单元。原因是三者共享同一批内部件
 * （虚拟桌面矩形、`GetDpiForMonitor` 的动态解析、错误文本），拆开就必须新增一个
 * 不在产出清单里的私有头文件，或者把 `<windows.h>` 暴露到公开头里。合并之后
 * 公开头保持平台无关，单测可以直接包含它。
 *
 * 句柄纪律：所有 HDC/HBITMAP 都是函数内局部 RAII 对象，任何一条失败路径都只需要
 * `return Error{...}`，析构负责释放；位图在离开作用域时由 `SelectedObject` 解除选中。
 *
 * 零拷贝捕获：位图是 `CreateDIBSection` 建的 32bpp top-down DIB，`BitBlt` 直接写进
 * GDI 分配的那块像素内存，因此不再需要 `GetDIBits` 的第二份拷贝（旧实现是
 * "DDB + BitBlt + 8 MB vector + 再 clone"）。像素在 `Image::from_bgra` 里 clone 一次，
 * 之后 DIB section 即可随 RAII 释放。
 */

// windows.h 的 min/max 宏会破坏 geometry.h 里的 std::min/std::max，因此这两个宏必须
// 在任何头文件之前定义；WIN32_LEAN_AND_MEAN 只保留本实现需要的子系统声明。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "platform/win32/capture/win32_screen.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace visipilot::platform::win32
{
namespace
{

/// Win32 绝对坐标上界（含）；`MOUSEEVENTF_ABSOLUTE` 把 65535 解释为最后一列/行。
constexpr int kAbsoluteMax = 65535;

/// 一格滚轮在 Win32 里的 `mouseData` 增量。
constexpr int kWheelDelta = 120;

/// 捕获与 DIB 统一用 32bpp（BGRA/BGRX），与 `Image::from_bgra` 对应。
constexpr int kBitsPerPixel = 32;
constexpr std::size_t kBytesPerPixel = kBitsPerPixel / 8;

/// `MONITOR_DPI_TYPE::MDT_EFFECTIVE_DPI` 的取值。故意不包含 shcore.h：那会把
/// `GetDpiForMonitor` 声明成导入符号，而本实现要走 LoadLibrary + GetProcAddress
/// 才能在没有 shcore.dll 的 Win7 上继续工作。
constexpr int kMonitorDpiEffective = 0;

/// 把 Win32 错误码拼进 `Error::detail`（构造 detail 时不再调用 Win32，避免覆盖错误码）。
std::string win32_error_detail(const char* what, DWORD code)
{
  return std::string{what} + " failed (Win32 error " + std::to_string(code) + ")";
}

/// UTF-16 → UTF-8；设备名实际是 ASCII，但走系统转换不依赖"只可能是 ASCII"的假设。
std::string to_utf8(const wchar_t* text)
{
  if (text == nullptr || text[0] == L'\0')
  {
    return {};
  }

  const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 0)
  {
    return {};
  }

  std::string utf8(static_cast<std::size_t>(needed), '\0');
  const int written =
      WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8.data(), needed, nullptr, nullptr);
  if (written != needed)
  {
    return {};
  }

  utf8.resize(static_cast<std::size_t>(needed - 1)); // 去掉结尾的 NUL
  return utf8;
}

// ---------------------------------------------------------------------------
// 句柄 RAII
// ---------------------------------------------------------------------------

/// `GetDC(nullptr)` 的释放器：屏幕 DC 必须用 ReleaseDC，且 hwnd 参数为 nullptr。
struct ScreenDcDeleter
{
  void operator()(HDC dc) const noexcept
  {
    if (dc != nullptr)
    {
      (void)ReleaseDC(nullptr, dc);
    }
  }
};

/// `CreateCompatibleDC` 的释放器。
struct MemoryDcDeleter
{
  void operator()(HDC dc) const noexcept
  {
    if (dc != nullptr)
    {
      (void)DeleteDC(dc);
    }
  }
};

/// GDI 位图的释放器：`CreateDIBSection` / `CreateCompatibleBitmap` 共用。
struct BitmapDeleter
{
  void operator()(HBITMAP bitmap) const noexcept
  {
    if (bitmap != nullptr)
    {
      (void)DeleteObject(bitmap);
    }
  }
};

using ScreenDc = std::unique_ptr<std::remove_pointer_t<HDC>, ScreenDcDeleter>;
using MemoryDc = std::unique_ptr<std::remove_pointer_t<HDC>, MemoryDcDeleter>;
using Bitmap = std::unique_ptr<std::remove_pointer_t<HBITMAP>, BitmapDeleter>;

/**
 * @brief `SelectObject` 的作用域守卫：析构时把原对象选回 DC。
 *
 * 为什么需要它而不是在函数末尾手工恢复：失败路径上（`SelectObject` 返回空、
 * `BitBlt` 返回 FALSE）也必须恢复，否则随后销毁 DC 会带着被选中的位图；同时
 * "位图被选中"与"读 DIB section 的像素"要分开——守卫结束时位图已解选，但像素
 * 仍归 DIB section 所有，读取它是安全的（下一次 GDI 绘制才会改写它）。
 */
class SelectedObject
{
public:
  SelectedObject(HDC dc, HGDIOBJ object) noexcept : dc_(dc), previous_(SelectObject(dc, object))
  {
  }

  SelectedObject(const SelectedObject&) = delete;
  SelectedObject& operator=(const SelectedObject&) = delete;
  SelectedObject(SelectedObject&&) = delete;
  SelectedObject& operator=(SelectedObject&&) = delete;

  ~SelectedObject()
  {
    if (valid())
    {
      (void)SelectObject(dc_, previous_);
    }
  }

  /// @brief `SelectObject` 是否成功（失败返回 nullptr，或对错误对象返回 HGDI_ERROR）。
  [[nodiscard]] bool valid() const noexcept
  {
    return previous_ != nullptr && previous_ != HGDI_ERROR;
  }

private:
  HDC dc_;
  HGDIOBJ previous_;
};

// ---------------------------------------------------------------------------
// DPI：入口动态解析（旧系统降级，不因缺导出而加载失败）
// ---------------------------------------------------------------------------

using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
using SetProcessDpiAwareFn = BOOL(WINAPI*)();
using IsProcessDpiAwareFn = BOOL(WINAPI*)();
using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);

/**
 * @brief 从模块里取函数指针。
 *
 * 先转 `void (*)()` 再转目标类型：GCC 的 `-Wcast-function-type`（`-Wextra` 的一部分）
 * 对"直接"不兼容的函数指针转换告警，`void (*)()` 是它认可的中间类型。
 */
template <class Function> Function resolve_proc(HMODULE module, const char* name) noexcept
{
  return reinterpret_cast<Function>(reinterpret_cast<void (*)()>(GetProcAddress(module, name)));
}

/// `DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2` 的原始值（-4）。
///
/// 写字面量而不是用宏：旧 SDK 的 windef.h 没有这个定义，而动态解析本来就不需要它。
HANDLE per_monitor_aware_v2() noexcept
{
  return reinterpret_cast<HANDLE>(static_cast<std::intptr_t>(-4));
}

/// 真正执行一次 DPI 设置；返回进程最终是否至少 system-aware。
bool apply_dpi_awareness() noexcept
{
  const HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (user32 == nullptr)
  {
    return false;
  }

  const auto set_context =
      resolve_proc<SetProcessDpiAwarenessContextFn>(user32, "SetProcessDpiAwarenessContext");
  if (set_context != nullptr && set_context(per_monitor_aware_v2()) != FALSE)
  {
    return true;
  }

  // Win10 1703 之前没有 V2 入口（GetProcAddress 为 nullptr），Vista..Win8.1 走这里。
  const auto set_legacy = resolve_proc<SetProcessDpiAwareFn>(user32, "SetProcessDPIAware");
  if (set_legacy != nullptr && set_legacy() != FALSE)
  {
    return true;
  }

  // 两步都失败通常意味着进程已被 manifest 或宿主进程设成 aware（再设会被拒），
  // 对本进程而言"已经是 aware"就是目标状态，因此这里不算失败。
  const auto is_aware = resolve_proc<IsProcessDpiAwareFn>(user32, "IsProcessDPIAware");
  return is_aware != nullptr && is_aware() != FALSE;
}

/// `shcore!GetDpiForMonitor` 的懒加载入口；Win7 没有 shcore.dll 时永久为 nullptr。
GetDpiForMonitorFn dpi_for_monitor_entry() noexcept
{
  static const GetDpiForMonitorFn entry = []() noexcept -> GetDpiForMonitorFn
  {
    const HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore == nullptr)
    {
      return nullptr;
    }
    // 故意不 FreeLibrary：函数指针要活到进程结束，提前释放会让它悬空。
    return resolve_proc<GetDpiForMonitorFn>(shcore, "GetDpiForMonitor");
  }();
  return entry;
}

/// 某显示器的有效 DPI；拿不到时回退 96（未知按 96，与 `kDefaultDpi` 一致）。
int monitor_dpi(HMONITOR monitor) noexcept
{
  const GetDpiForMonitorFn entry = dpi_for_monitor_entry();
  if (entry == nullptr)
  {
    return kDefaultDpi;
  }

  UINT dpi_x = 0;
  UINT dpi_y = 0;
  if (FAILED(entry(monitor, kMonitorDpiEffective, &dpi_x, &dpi_y)) || dpi_x == 0)
  {
    return kDefaultDpi;
  }
  return static_cast<int>(dpi_x);
}

// ---------------------------------------------------------------------------
// 虚拟桌面与显示器枚举
// ---------------------------------------------------------------------------

/// 虚拟桌面矩形：原点可为负（副屏在左/上时）。
Rect virtual_desktop_rect() noexcept
{
  const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
  const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
  const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
  const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  return Rect{left, top, width, height};
}

/// 捕获区域所在显示器（最近的那块）的 DPI。
int dpi_for_rect(const Rect& region) noexcept
{
  RECT rect{};
  rect.left = region.x;
  rect.top = region.y;
  rect.right = region.right();
  rect.bottom = region.bottom();

  const HMONITOR monitor = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
  if (monitor == nullptr)
  {
    return kDefaultDpi;
  }
  return monitor_dpi(monitor);
}

/// `EnumDisplayMonitors` 的收集上下文（回调里不能抛异常，失败只置标志）。
struct MonitorCollection
{
  std::vector<MonitorInfo> monitors;
  bool failed = false;
};

BOOL CALLBACK collect_monitor(HMONITOR monitor, HDC /*window_dc*/, LPRECT /*monitor_rect*/,
                              LPARAM data)
{
  auto* collection = reinterpret_cast<MonitorCollection*>(data);
  if (collection == nullptr)
  {
    return FALSE;
  }

  try
  {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(MONITORINFOEXW);
    if (GetMonitorInfoW(monitor, &info) == FALSE)
    {
      collection->failed = true;
      return FALSE;
    }

    MonitorInfo result;
    result.bounds =
        Rect{info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
             info.rcMonitor.bottom - info.rcMonitor.top};
    result.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0U;
    result.dpi = monitor_dpi(monitor);
    result.name = to_utf8(info.szDevice);
    collection->monitors.push_back(std::move(result));
  }
  catch (...)
  {
    // 回调由 Win32 的枚举循环调用（C 栈帧），异常不能穿过去：降级成"枚举失败"，
    // 由 monitors() 返回空列表，而不是让异常逃出线程。
    collection->failed = true;
    return FALSE;
  }

  return TRUE;
}

// ---------------------------------------------------------------------------
// 鼠标输入
// ---------------------------------------------------------------------------

/// 一次绝对移动事件：虚拟桌面坐标归一化到 0..65535。
MOUSEINPUT absolute_move(Point point, const Rect& desktop) noexcept
{
  const NormalizedPoint normalized = normalize_absolute(point, desktop);

  MOUSEINPUT input{};
  input.dx = normalized.x;
  input.dy = normalized.y;
  input.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
  return input;
}

/// 某个鼠标键的按下/抬起标志。
struct ButtonFlags
{
  DWORD down = MOUSEEVENTF_LEFTDOWN;
  DWORD up = MOUSEEVENTF_LEFTUP;
};

ButtonFlags button_flags(MouseButton mouse_button) noexcept
{
  switch (mouse_button)
  {
  case MouseButton::left:
    return ButtonFlags{MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP};
  case MouseButton::right:
    return ButtonFlags{MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP};
  case MouseButton::middle:
    return ButtonFlags{MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP};
  }
  // 枚举已穷举；保留返回值只为满足 -Wreturn-type（非法转换仍会得到左键语义）。
  return ButtonFlags{MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP};
}

/// 追加一条鼠标事件。
void append_mouse(std::vector<INPUT>& inputs, const MOUSEINPUT& mouse)
{
  INPUT input{};
  input.type = INPUT_MOUSE;
  input.mi = mouse;
  inputs.push_back(input);
}

/**
 * @brief 一次性提交整批输入事件。
 *
 * 为什么检查返回值：UIPI 拦截时 `SendInput` 返回 0 且不移动光标，如果忽略返回值，
 * 调用方会以为点击已经发生（架构 §8 明确要求报 `InputBlocked`）。
 */
Result<void> send_inputs(std::vector<INPUT>& inputs)
{
  if (inputs.empty())
  {
    return {};
  }

  const UINT expected = static_cast<UINT>(inputs.size());
  const UINT inserted = SendInput(expected, inputs.data(), sizeof(INPUT));
  if (inserted != expected)
  {
    return Error{ErrorCode::InputBlocked, win32_error_detail("SendInput", GetLastError())};
  }
  return {};
}

} // namespace

bool ensure_dpi_awareness() noexcept
{
  // 函数内静态：C++11 起初始化线程安全，且整个进程只执行一次 apply_dpi_awareness()。
  static const bool aware = apply_dpi_awareness();
  return aware;
}

Result<Rect> clamp_to_virtual_desktop(const Rect& area, const Rect& virtual_rect)
{
  if (area.empty())
  {
    return Error{ErrorCode::InvalidArgument, "capture area must have a positive width and height"};
  }
  if (virtual_rect.empty())
  {
    return Error{ErrorCode::CaptureFailed, "virtual desktop has a non-positive width or height"};
  }

  const Rect clipped = area.intersect(virtual_rect);
  if (clipped.empty())
  {
    return Error{ErrorCode::CaptureFailed, "capture area is outside the virtual desktop"};
  }
  return clipped;
}

NormalizedPoint normalize_absolute(Point point, const Rect& virtual_rect)
{
  /// 单轴换算：钳到 [0, length - 1] 后按 (length - 1) 缩放到 0..65535（四舍五入）。
  const auto scale = [](int value, int origin, int length) noexcept -> int
  {
    if (length <= 1)
    {
      // 只有一列/一行（或空桌面）：分母为 0，约定该轴为 0。
      return 0;
    }

    const long long span = static_cast<long long>(length) - 1;
    const long long relative =
        std::clamp(static_cast<long long>(value) - static_cast<long long>(origin), 0LL, span);
    const long long scaled = (relative * kAbsoluteMax + span / 2) / span;
    return static_cast<int>(std::clamp<long long>(scaled, 0, kAbsoluteMax));
  };

  return NormalizedPoint{scale(point.x, virtual_rect.x, virtual_rect.w),
                         scale(point.y, virtual_rect.y, virtual_rect.h)};
}

std::vector<MonitorInfo> Win32ScreenBackend::monitors() const
{
  // 未做 DPI 感知时，GetMonitorInfo 返回的 rcMonitor 可能被系统换算到"虚拟化坐标"，
  // 与捕获得到的物理像素不在同一空间；先确保感知状态，再枚举。
  (void)ensure_dpi_awareness();

  MonitorCollection collection;
  const BOOL enumerated = EnumDisplayMonitors(nullptr, nullptr, &collect_monitor,
                                              reinterpret_cast<LPARAM>(&collection));
  if (enumerated == FALSE || collection.failed)
  {
    return {};
  }
  return std::move(collection.monitors);
}

Result<Image> Win32ScreenBackend::capture(const Rect& area)
{
  // 捕获坐标按物理像素解释，前提是进程已进入 per-monitor 感知；返回值只影响诊断，
  // 即使这里失败，后面的 GDI 调用仍会把真正的失败原因报出来。
  (void)ensure_dpi_awareness();

  const Rect desktop = virtual_desktop_rect();
  const Result<Rect> clipped = clamp_to_virtual_desktop(area, desktop);
  if (!clipped.has_value())
  {
    return clipped.error();
  }
  const Rect region = clipped.value();

  ScreenDc screen{GetDC(nullptr)};
  if (!screen)
  {
    return Error{ErrorCode::CaptureFailed, win32_error_detail("GetDC(nullptr)", GetLastError())};
  }

  MemoryDc memory{CreateCompatibleDC(screen.get())};
  if (!memory)
  {
    return Error{ErrorCode::CaptureFailed,
                 win32_error_detail("CreateCompatibleDC", GetLastError())};
  }

  // 32bpp top-down DIB section：像素内存由 GDI 一次性分配，BitBlt 直接写进去，
  // 因此不需要 GetDIBits 的第二份拷贝（旧实现是 DDB + BitBlt + 8 MB vector + clone）。
  // 负高度 = 自上而下，与 cv::Mat 的行序一致，省掉一次垂直翻转。
  BITMAPINFO bitmap_info{};
  bitmap_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bitmap_info.bmiHeader.biWidth = region.w;
  bitmap_info.bmiHeader.biHeight = -region.h;
  bitmap_info.bmiHeader.biPlanes = 1;
  bitmap_info.bmiHeader.biBitCount = kBitsPerPixel;
  bitmap_info.bmiHeader.biCompression = BI_RGB;

  void* pixels = nullptr;
  Bitmap bitmap{CreateDIBSection(screen.get(), &bitmap_info, DIB_RGB_COLORS, &pixels, nullptr, 0)};
  if (!bitmap || pixels == nullptr)
  {
    return Error{ErrorCode::CaptureFailed, win32_error_detail("CreateDIBSection", GetLastError())};
  }

  {
    // 屏幕 DC 的逻辑坐标原点在**主屏**左上角，而不是虚拟桌面左上角：虚拟桌面坐标
    // 本身就以主屏为 (0,0)，副屏在左/上时坐标是负值，BitBlt 直接接受负的源坐标。
    // 因此源坐标就是请求区域本身，**不要**再减去 SM_XVIRTUALSCREEN——那样会把左侧
    // 副屏的请求错拷成主屏左侧的像素（silently wrong），这正是 cairo 的 desktop
    // surface 和 Pillow 的 grabscreen_win32 都把虚拟桌面坐标直接传给 BitBlt 的原因。
    SelectedObject selected{memory.get(), bitmap.get()};
    if (!selected.valid())
    {
      return Error{ErrorCode::CaptureFailed, win32_error_detail("SelectObject", GetLastError())};
    }

    // CAPTUREBLT 让分层窗口（含 DWM 合成后的窗口）也进入结果。
    if (BitBlt(memory.get(), 0, 0, region.w, region.h, screen.get(), region.x, region.y,
               SRCCOPY | CAPTUREBLT) == FALSE)
    {
      return Error{ErrorCode::CaptureFailed, win32_error_detail("BitBlt", GetLastError())};
    }
  }
  // 经过上面的作用域，位图已从内存 DC 解选；DIB section 的像素仍然有效，
  // 且归 bitmap 所有，直到本函数返回时由 RAII 释放。

  const std::size_t stride = static_cast<std::size_t>(region.w) * kBytesPerPixel;
  Image image;
  {
    // 直接包住 DIB section 的像素（BGRX，每行 w*4 字节且无行间填充）。
    // Image::from_bgra 内部 clone()，所以 image 不依赖 bitmap 的生命周期；
    // 这里仍显式收窄作用域，避免以后有人把 bgra 挪到 bitmap 之后声明。
    const cv::Mat bgra{region.h, region.w, CV_8UC4, pixels, stride};
    image = Image::from_bgra(bgra, dpi_for_rect(region));
  }
  if (image.empty())
  {
    return Error{ErrorCode::CaptureFailed, "captured frame is empty"};
  }
  return image;
}

Point Win32ScreenBackend::cursor_position() const
{
  POINT point{};
  if (GetCursorPos(&point) == FALSE)
  {
    // 接口没有错误通道；返回 {0, 0} 而不是抛异常（平台层约定见 backend.h）。
    return Point{};
  }
  return Point{point.x, point.y};
}

Result<void> Win32ScreenBackend::move_to(Point point)
{
  (void)ensure_dpi_awareness();

  if (SetCursorPos(point.x, point.y) == FALSE)
  {
    return Error{ErrorCode::InputBlocked, win32_error_detail("SetCursorPos", GetLastError())};
  }
  return {};
}

Result<void> Win32ScreenBackend::mouse_down(Point point, MouseButton mouse_button)
{
  (void)ensure_dpi_awareness();

  const Rect desktop = virtual_desktop_rect();
  const ButtonFlags flags = button_flags(mouse_button);

  std::vector<INPUT> inputs;
  inputs.reserve(2);
  // 绝对移动与按下在同一次 SendInput 里：按下时目标点已经就位，不会出现"在旧位置按下"。
  append_mouse(inputs, absolute_move(point, desktop));
  MOUSEINPUT press{};
  press.dwFlags = flags.down;
  append_mouse(inputs, press);
  return send_inputs(inputs);
}

Result<void> Win32ScreenBackend::mouse_up(Point point, MouseButton mouse_button)
{
  (void)ensure_dpi_awareness();
  // 按下时已经定位，抬起不再移动光标（双击不会多出一次绝对移动）。
  (void)point;

  const ButtonFlags flags = button_flags(mouse_button);
  std::vector<INPUT> inputs;
  inputs.reserve(1);
  MOUSEINPUT release{};
  release.dwFlags = flags.up;
  append_mouse(inputs, release);
  return send_inputs(inputs);
}

Result<void> Win32ScreenBackend::button(Point point, MouseButton mouse_button, int count)
{
  if (count <= 0)
  {
    return Error{ErrorCode::InvalidArgument, "click count must be positive"};
  }
  if (count > 2)
  {
    return Error{ErrorCode::InvalidArgument, "only single (1) and double (2) clicks are supported"};
  }

  // 复用拆分原语：每次点击 = mouse_down + mouse_up；时序由调用方（AutomationActor）
  // 控制，button() 本身不睡。
  for (int index = 0; index < count; ++index)
  {
    Result<void> result = mouse_down(point, mouse_button);
    if (!result.has_value())
    {
      return result;
    }
    result = mouse_up(point, mouse_button);
    if (!result.has_value())
    {
      return result;
    }
  }
  return {};
}

Result<void> Win32ScreenBackend::scroll(Point point, int delta)
{
  (void)ensure_dpi_awareness();

  if (delta == 0)
  {
    // 0 格是明确的"不滚动"，不必为此移动光标或注入事件。
    return {};
  }

  const long long wheel = static_cast<long long>(delta) * kWheelDelta;
  if (wheel < std::numeric_limits<LONG>::min() || wheel > std::numeric_limits<LONG>::max())
  {
    return Error{ErrorCode::InvalidArgument, "scroll delta is too large"};
  }

  const Rect desktop = virtual_desktop_rect();
  std::vector<INPUT> inputs;
  inputs.reserve(2);
  append_mouse(inputs, absolute_move(point, desktop));

  MOUSEINPUT wheel_input{};
  // mouseData 是 DWORD，但滚轮增量按有符号解释：先转 LONG 再转 DWORD 才能保留负号。
  wheel_input.mouseData = static_cast<DWORD>(static_cast<LONG>(wheel));
  wheel_input.dwFlags = MOUSEEVENTF_WHEEL;
  append_mouse(inputs, wheel_input);

  return send_inputs(inputs);
}

} // namespace visipilot::platform::win32
