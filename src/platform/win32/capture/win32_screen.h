/**
 * @file  win32_screen.h
 * @brief Windows 屏幕后端：DPI 感知、显示器枚举、GDI 区域捕获、鼠标注入。
 *
 * 与 Step 6/7 的分工：Step 6 的产出是捕获与显示器枚举，鼠标三个方法属于 Step 7 的
 * 输入层；但 `ScreenBackend` 在架构 §5 里是**一个**接口，把鼠标拆到另一个类会让
 * `Platform::screen` 指向谁变得含糊，所以这里一次把六个方法实现完，Step 7 只补键盘
 * （`InputSink`）。文件也按此合并：`monitors.cpp`/`dpi.cpp` 的内容并入本实现的 .cpp，
 * 避免为几行内部函数额外引入一个不在产出清单里的私有头文件。
 *
 * 本头文件刻意**不包含 `<windows.h>`**：坐标换算是纯整数逻辑
 * （`clamp_to_virtual_desktop`、`normalize_absolute`），不依赖任何 Win32 状态，
 * tests/unit/win32_coords_test.cpp 因此在没有桌面、没有用户会话的机器上也能测；
 * 系统调用全部落在 win32_screen.cpp 里。
 *
 * 错误约定（架构 §8）：所有 Win32 失败都翻译成 `Result` 错误，不抛异常、不崩溃。
 * - 捕获失败（锁屏/安全桌面/GDI 失败/虚拟桌面为空）→ `CaptureFailed`；
 * - 输入被 UIPI 或桌面隔离拦截 → `InputBlocked`；
 * - 参数非法（空区域、count 不是 1/2、滚动量溢出）→ `InvalidArgument`。
 *
 * 坐标约定：对外一律**逻辑像素**（与 core/geometry.h 的 Rect/Point 完全一致，负坐标
 * 表示虚拟桌面左上角）；内部在捕获与绝对定位时才换成物理像素/归一化值。
 */
#pragma once

#include <vector>

#include "core/geometry.h"
#include "core/image.h"
#include "core/result.h"
#include "platform/backend.h"

namespace visipilot::platform::win32
{

/**
 * @brief 让当前进程进入 per-monitor DPI aware（V2）模式；进程内只执行一次。
 *
 * 实现顺序（每一步都可能因为系统太旧或已被外部设置而失败，全部失败也不算异常）：
 * 1. `user32!SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)`（Win10 1703+）；
 * 2. 回退 `user32!SetProcessDPIAware()`（Vista+，即系统级 DPI aware）；
 * 3. 若两者都失败但进程已经是 DPI aware（manifest 或宿主机提前设置），视为成功。
 *
 * 两个入口都通过 `GetProcAddress` 动态解析：直接 import 会让二进制在缺少该导出
 * （Win7 没有 V2 版本）的机器上加载失败，而这里要的是"旧系统降级而不是崩溃"。
 *
 * 为什么返回 bool 而不是 void：调用方（诊断/日志、未来的 `visipilot doctor`）需要知道
 * 进程到底有没有拿到 per-monitor 语义——拿不到时捕获仍是物理像素，但窗口坐标可能
 * 被系统虚拟化。函数本身不抛异常，失败也不改变进程状态。
 *
 * @return 进程最终至少是 system-aware 时返回 true；三步全部失败返回 false。
 */
[[nodiscard]] bool ensure_dpi_awareness() noexcept;

/**
 * @brief `SendInput` 绝对坐标字段的取值：0..65535，覆盖整个虚拟桌面。
 *
 * 单独定义成一个值类型，而不是直接塞进 `MOUSEINPUT`，是为了让换算可以脱离
 * `<windows.h>` 单测（`normalize_absolute` 返回它）。
 */
struct NormalizedPoint
{
  int x = 0; ///< 0..65535，0 对应虚拟桌面最左列。
  int y = 0; ///< 0..65535，0 对应虚拟桌面最上行。

  constexpr bool operator==(const NormalizedPoint&) const = default;
};

/**
 * @brief 把请求区域裁到虚拟桌面内。
 *
 * 语义（与 geometry.h 的半开区间一致）：
 * - `area` 为空（w <= 0 或 h <= 0）→ `InvalidArgument`；
 * - `virtual_rect` 为空 → `CaptureFailed`（没有可捕获的屏幕面积）；
 * - 交集为空（区域完全在外，或只与边界相切）→ `CaptureFailed`；
 * - 否则返回交集：左上角可能落在负坐标（副屏在左侧/上方时），宽高为正。
 *
 * 为什么把"完全在外"和"空参数"分开：前者是调用方给了桌面外的区域（例如窗口已被
 * 移到不存在的显示器上），后者是调用方自己写错了参数；脚本层对两者的提示不同，
 * 混成一个错误码会让"请求区域无效"这类诊断信息丢失。
 *
 * @param area         请求捕获的区域（逻辑像素，可为负、可越界）。
 * @param virtual_rect 虚拟桌面矩形（逻辑像素，原点可为负）。
 * @return 裁剪后的区域；无法裁剪出非空区域时返回错误。
 */
[[nodiscard]] Result<Rect> clamp_to_virtual_desktop(const Rect& area, const Rect& virtual_rect);

/**
 * @brief 把逻辑坐标映射成 Win32 绝对坐标（0..65535，跨虚拟桌面）。
 *
 * 映射公式：`round((x - left) * 65535 / (width - 1))`。减 1 是因为 Win32 把
 * 65535 解释为"最后一列/最后一行"，用 `width` 做分母会让最右列永远取不到 65535。
 * 点落在虚拟桌面外时钳到边界（不报错）：`SendInput` 自己也会钳，但先钳一次能让
 * 结果确定、可测，不会随系统版本变化。
 *
 * 边界：虚拟桌面宽或高 <= 1 时该轴返回 0（分母为 0）；整个矩形为空时返回 {0, 0}。
 * 内部用 64 位中转，避免 `x * 65535` 在 32 位溢出。
 *
 * @param point        逻辑坐标（可为负、可在虚拟桌面外）。
 * @param virtual_rect 虚拟桌面矩形。
 * @return 归一化坐标，两轴都在 0..65535。
 */
[[nodiscard]] NormalizedPoint normalize_absolute(Point point, const Rect& virtual_rect);

/**
 * @brief Windows `ScreenBackend` 实现：直接操作当前会话的真实桌面。
 *
 * 无状态、可默认构造（构造不做任何 Win32 调用，因此测试可以先构造再决定是否
 * 需要真实桌面）。线程约定与接口一致：只由 AutomationActor 串行调用。
 *
 * 注意 `monitors()` 与 `cursor_position()` 没有错误通道（接口如此），失败时分别返回
 * 空列表与 `{0, 0}`；其余方法都返回 `Result`。
 */
class Win32ScreenBackend final : public ScreenBackend
{
public:
  Win32ScreenBackend() = default;
  Win32ScreenBackend(const Win32ScreenBackend&) = delete;
  Win32ScreenBackend& operator=(const Win32ScreenBackend&) = delete;
  ~Win32ScreenBackend() override = default;

  /**
   * @brief 枚举显示器：`EnumDisplayMonitors` + `GetMonitorInfoW` + 逐屏 DPI。
   *
   * `bounds` 为虚拟桌面坐标（副屏可为负），`primary` 取 `MONITORINFOF_PRIMARY`，
   * `name` 取 `szDevice`（形如 `\\.\DISPLAY1`），`dpi` 取
   * `shcore!GetDpiForMonitor(MDT_EFFECTIVE_DPI)`，动态加载失败（Win7）回退 96。
   *
   * 任一项 `GetMonitorInfoW` 失败或枚举回调失败时返回**空列表**：宁可让调用方看到
   * "没有显示器"，也不返回一张缺了几块屏的列表（会导致后续区域判断悄悄算错）。
   */
  [[nodiscard]] std::vector<MonitorInfo> monitors() const override;

  /**
   * @brief 捕获一块区域（先按虚拟桌面裁剪，再 GDI BitBlt）。
   *
   * 实现要点：
   * - 先 `ensure_dpi_awareness()`，保证坐标是物理像素；
   * - `GetDC(nullptr)` → `CreateCompatibleDC` → `CreateCompatibleBitmap`，全部 RAII；
   * - `BitBlt(SRCCOPY | CAPTUREBLT)`，源坐标 = 区域左上角的虚拟桌面坐标（屏幕 DC
   *   的原点在主屏左上角，负坐标对左侧/上方副屏是合法的，不要再减去虚拟桌面原点）；
   * - `GetDIBits` 取 32bpp 自上而下（负 biHeight）的 BGRA，交给 `Image::from_bgra`；
   * - DPI 取区域所在显示器（`MonitorFromRect` + `GetDpiForMonitor`）。
   *
   * @param area 请求区域（逻辑像素；越界部分被裁剪，完全在外返回 `CaptureFailed`）。
   * @return 成功时是 `CV_8UC4`（BGRA）图像；失败时 `InvalidArgument`/`CaptureFailed`。
   */
  Result<Image> capture(const Rect& area) override;

  /**
   * @brief 当前光标位置。
   *
   * `GetCursorPos` 失败（如调用线程在另一个桌面）时返回 `{0, 0}`：接口没有错误
   * 通道，而这里返回一个"合法但不真实"的坐标比抛异常更符合平台层的约定。
   */
  [[nodiscard]] bool native_pixel_coordinates() const noexcept override { return true; }
  [[nodiscard]] Point cursor_position() const override;

  /**
   * @brief 移动光标（`SetCursorPos`）。
   *
   * 坐标超出虚拟桌面时由系统钳到最近的屏幕，不算失败（与 Win32 语义一致）。
   * @return 成功为空；被 UIPI/桌面隔离拦截返回 `InputBlocked`。
   */
  Result<void> move_to(Point point) override;

  /**
   * @brief 在 `point` 处按下鼠标键（`SendInput` 绝对坐标 + down，不抬起）。
   *
   * 绝对移动与按下放在同一次 `SendInput` 里，所以按下时目标点已经就位；调用方负责
   * 在 `mouse_down` / `mouse_up` 之间保持所需时长。
   *
   * @param point        目标逻辑坐标。
   * @param mouse_button 左/右/中键。
   * @return 成功为空；`SendInput` 插入事件数不符（UIPI 拦截）返回 `InputBlocked`。
   */
  Result<void> mouse_down(Point point, MouseButton mouse_button) override;

  /**
   * @brief 抬起鼠标键（`SendInput` up）。
   *
   * 只发一条 up：按下时已经把光标放到目标点，抬起不再移动（避免双击时多一次移动）。
   *
   * @param point        目标逻辑坐标（保留给接口与日志，不参与注入）。
   * @param mouse_button 要抬起的键。
   * @return 成功为空；`SendInput` 插入事件数不符返回 `InputBlocked`。
   */
  Result<void> mouse_up(Point point, MouseButton mouse_button) override;

  /**
   * @brief 在 `point` 处点击（`SendInput` 绝对坐标 + 按键事件）。
   *
   * 直接复用 `mouse_down`/`mouse_up`：`count` 次 down/up 对（`count == 2` 即双击，
   * 位置与时间由系统判定）；校验 `count` 为 1 或 2，其余返回 `InvalidArgument`。
   *
   * @param point        目标逻辑坐标。
   * @param mouse_button 左/右/中键。
   * @param count        1 = 单击、2 = 双击；其余取值返回 `InvalidArgument`。
   * @return 成功为空；`SendInput` 插入事件数不符（UIPI 拦截）返回 `InputBlocked`。
   */
  Result<void> button(Point point, MouseButton mouse_button, int count) override;

  /**
   * @brief 在 `point` 处滚动滚轮（`SendInput` + `MOUSEEVENTF_WHEEL`）。
   *
   * 先把光标移到目标点（滚轮消息带屏幕坐标，部分程序据此决定滚动目标），再发滚轮
   * 事件。`delta` 的单位是**格**，内部乘 `WHEEL_DELTA`（120）；`delta == 0` 是
   * 无操作，直接成功（不移动光标）。
   *
   * @param point 目标逻辑坐标。
   * @param delta 滚动格数；正数向上/远离用户（与 Win32 符号约定一致）。
   * @return 成功为空；`delta` 换算后超出 `LONG` 返回 `InvalidArgument`；
   *         `SendInput` 失败返回 `InputBlocked`。
   */
  Result<void> scroll(Point point, int delta) override;
};

} // namespace visipilot::platform::win32
