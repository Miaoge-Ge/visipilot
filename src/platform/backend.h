/**
 * @file  backend.h
 * @brief 平台抽象：屏幕捕获、输入注入、跨进程互斥。
 *
 * 与 docs/03-architecture.md §5 的接口草案对齐。Step 5 只落地契约与假后端
 * （platform/fake/fake_backend.h）；Windows 实现分两步到位——捕获在 Step 6
 * （platform/win32/capture.cpp），输入在 Step 7（platform/win32/input.cpp）。
 * 工厂在 platform/factory.h。
 *
 * 为什么拆成三个接口而不是一个大类：屏幕、输入、互斥的生命周期与调用约束不同
 * （互斥由 AutomationActor 在复合操作外围持有，捕获/输入由 actor 串行调用），
 * 拆开之后 Step 8 可以只替换或包装需要的那一个，测试也能只注入关心的那一半。
 *
 * 所有实现必须遵守的约定：
 * - **预期失败不抛异常**：一律 `Result<T>` + `ErrorCode`（架构 §8）。异常只用于
 *   `FindFailed` 这种"脚本可见的查找失败"，不属于平台层；
 * - **坐标是逻辑像素**，与 core/geometry.h 的 Rect/Point 完全一致（左上原点、半开区间、
 *   负坐标表示副屏/虚拟桌面左上角）。物理像素与 DPI 的换算由调用方在 Step 6/9 处理，
 *   平台层不偷偷换算；
 * - **线程安全**：架构 §6 规定只有 AutomationActor 线程调用这些方法（热键线程除外，
 *   它不碰本层），因此接口本身不加锁、实现可假设串行调用。互斥由 IpcLock 单独表达；
 * - 接口析构必须是 virtual（`Platform` 通过基类指针持有），拷贝一律禁用——这些对象
 *   持有系统资源，复制语义没有意义。
 */
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/geometry.h"
#include "core/image.h"
#include "core/result.h"

namespace visipilot::platform
{

/**
 * @brief 一块显示器的信息。
 *
 * `bounds` 是逻辑坐标（与 Rect 相同的半开区间语义），可以是负值（虚拟桌面左上角）。
 * `dpi` 在 v1 只做记录、不参与坐标换算（逐屏 DPI 见 Step 22）；`primary` 标记
 * `GetSystemMetrics(SM_CXSCREEN)` 所代表的主屏；`name` 是实现的设备名（GDI 下形如
 * `\\.\DISPLAY1`），仅用于日志与错误信息，不做本地化。
 */
struct MonitorInfo
{
  Rect bounds{};
  int dpi = kDefaultDpi;
  bool primary = false;
  std::string name;

  bool operator==(const MonitorInfo&) const = default;
};

/// 鼠标键。v1 只有三键；侧键/滚轮倾斜不在 v1 范围（范围 §2）。
enum class MouseButton
{
  left,
  right,
  middle,
};

/**
 * @brief 组合键的**数据**表示，例如 `{"Ctrl", "Shift", "Esc"}`。
 *
 * Step 5 只定义形状、不做解析与规范化：字符串到 VK/扫描码的映射、大小写与别名
 * （`Control`/`Ctrl`、`Esc`/`Escape`）在 Step 7 的 vk_table 里统一决定。这样平台层
 * 先冻结"按键以组合键形式传递"这一点，Step 7 可以自由选择键表来源（data/keys.csv）。
 */
struct KeyCombo
{
  std::vector<std::string> parts;

  bool operator==(const KeyCombo&) const = default;
};

/**
 * @brief 屏幕与鼠标后端：枚举显示器、捕获、鼠标动作。
 */
class ScreenBackend
{
public:
  ScreenBackend() = default;
  ScreenBackend(const ScreenBackend&) = delete;
  ScreenBackend& operator=(const ScreenBackend&) = delete;
  virtual ~ScreenBackend() = default;

  /**
   * @brief 枚举显示器。
   * @return 每块显示器的逻辑矩形、DPI 与主屏标记；顺序由实现决定（不保证主屏在前）。
   */
  [[nodiscard]] virtual std::vector<MonitorInfo> monitors() const = 0;

  /**
   * @brief 捕获一块区域。
   * @param area 逻辑坐标区域（可为负、可跨屏、可超出虚拟桌面，越界部分由实现裁剪）。
   * @return 成功时返回物理像素帧（BGR/BGRA，`dpi()` 为捕获时的 DPI）；锁屏/安全桌面/
   *         GDI 失败返回 `CaptureFailed`，无可用屏幕返回 `ScreenUnavailable`。
   */
  virtual Result<Image> capture(const Rect& area) = 0;

  /// @brief 当前光标位置（逻辑坐标）。
  [[nodiscard]] virtual bool native_pixel_coordinates() const noexcept { return false; }

  [[nodiscard]] virtual Point cursor_position() const = 0;

  /// @brief 把光标移动到 `point`。
  virtual Result<void> move_to(Point point) = 0;

  /**
   * @brief 在 `point` 处按下鼠标键（不抬起）。
   *
   * 与 `button()` 的关系：`button()` 是"完整点击"的复合原语（按下 + 抬起，双击发两组），
   * `mouse_down`/`mouse_up` 则把按下与抬起拆开，供调用方在两者之间插入保持时长
   * （`AutomationActor::click` 用 `InputTiming::mouse_click_hold` 驱动）。实现把
   * "移动 + 按下"放在一次注入里，因此按下时目标点已经就位；`mouse_up` 不移动光标。
   *
   * @param point        目标逻辑坐标。
   * @param mouse_button 左/右/中键。
   * @return 成功为空；被 UIPI 拦截返回 `InputBlocked`。
   */
  virtual Result<void> mouse_down(Point point, MouseButton mouse_button) = 0;

  /**
   * @brief 抬起鼠标键（不移动光标）。
   * @param point        目标逻辑坐标（实现可用于日志/校验；真实后端抬起时不再移动）。
   * @param mouse_button 要抬起的键。
   * @return 成功为空；被 UIPI 拦截返回 `InputBlocked`。
   */
  virtual Result<void> mouse_up(Point point, MouseButton mouse_button) = 0;

  /**
   * @brief 在 `point` 处按键（完整点击）。
   * @param point        目标逻辑坐标。
   * @param mouse_button 键。
   * @param count        连击次数；1 = 单击，2 = 双击。0 或负数由实现拒绝（`InvalidArgument`）。
   * @return 成功为空；被 UIPI 拦截返回 `InputBlocked`。
   *
   * 行为与拆分原语一致：实现可以让 `button()` 复用 `mouse_down`/`mouse_up`
   * （Win32 就是这样做的），假后端则仍然只记录一条 `ButtonEvent` 以保持既有测试语义。
   */
  virtual Result<void> button(Point point, MouseButton mouse_button, int count) = 0;

  /**
   * @brief 在 `point` 处滚动滚轮。
   * @param point 目标逻辑坐标。
   * @param delta 滚动格数；正数向上/远离用户（与 Win32 `WHEEL_DELTA` 单位一致）。
   * @return 成功为空；被 UIPI 拦截返回 `InputBlocked`。
   */
  virtual Result<void> scroll(Point point, int delta) = 0;
};

/**
 * @brief 键盘与文本输入后端。
 *
 * 文本与按键分开（架构 §11）：`text()` 按 Unicode 码元逐字输入，不依赖输入法与键盘
 * 布局；`key()` 走 VK + 扫描码，用于组合键。`key_down`/`key_up` 暴露按下/抬起，
 * 供"长按修饰键"等场景使用；不配对的按下由调用方负责，接口不跟踪状态。
 */
class InputSink
{
public:
  InputSink() = default;
  InputSink(const InputSink&) = delete;
  InputSink& operator=(const InputSink&) = delete;
  virtual ~InputSink() = default;

  /**
   * @brief 输入一段 UTF-8 文本。
   * @param utf8 文本；实现按 UTF-16 码元（含代理对）逐个发送，中文/emoji 不依赖输入法。
   * @return 成功为空；被 UIPI 拦截返回 `InputBlocked`。
   */
  virtual Result<void> text(std::string_view utf8) = 0;
  virtual Result<void> paste(std::string_view utf8) = 0;

  /// @brief 按下并抬起整个组合键（修饰键先按下、最后抬起）。
  virtual Result<void> key(const KeyCombo& combo) = 0;

  /// @brief 只按下组合键（不抬起）。
  virtual Result<void> key_down(const KeyCombo& combo) = 0;

  /// @brief 只抬起组合键。
  virtual Result<void> key_up(const KeyCombo& combo) = 0;
};

/**
 * @brief 跨进程互斥锁（架构 §6：命名互斥体 `Local\VisiPilotScreen`）。
 *
 * 用途：把"捕获 + 定位 + 动作"这样的复合操作包住，避免 IDE/CLI/Python 多进程
 * 交叠点击。实现的创建时机由实现决定（Win32 用 `CreateMutexW`，Step 8），接口只要求
 * `lock()`/`unlock()` 成对。同一实例的重入语义由实现决定（Win32 互斥体对同线程递归
 * 计数），因此调用方应使用 ScopedIpcLock 而不是手工配对。
 */
class IpcLock
{
public:
  IpcLock() = default;
  IpcLock(const IpcLock&) = delete;
  IpcLock& operator=(const IpcLock&) = delete;
  virtual ~IpcLock() = default;

  /**
   * @brief 获取锁（阻塞直到获得）。
   * @return 成功为空；创建/打开互斥体失败返回 `PermissionDenied`，等待失败返回
   *         `NotInitialized`（实现自选具体码，但必须可诊断）。
   */
  virtual Result<void> lock() = 0;

  /// @brief 释放锁。
  virtual Result<void> unlock() = 0;
};

/**
 * @brief IpcLock 的 RAII 包装：构造时 lock()，析构时 unlock()。
 *
 * 为什么 lock()/unlock() 返回 `Result<void>` 而不是 void：Win32 的互斥体创建与等待
 * 都可能失败（权限、已放弃的锁），而自动化命令必须能把"没拿到跨进程锁"作为
 * `Result` 错误上报给脚本，而不是静默继续点击。代价是析构函数无法传播 unlock 的
 * 失败——这与所有 RAII 锁实现一致，错误只能记录在 `status()` 里（lock 阶段）或在
 * 实现内部记日志（unlock 阶段）。
 *
 * 用法：
 * @code
 * ScopedIpcLock guard{*platform.lock};
 * if (!guard.locked())
 * {
 *   return guard.status();  // 例如 PermissionDenied
 * }
 * // ... 捕获 + 定位 + 点击 ...
 * @endcode
 */
class ScopedIpcLock
{
public:
  /**
   * @brief 构造即加锁。
   * @param lock 目标锁；调用方保证其生命周期长于本对象（actor 持有 Platform）。
   */
  explicit ScopedIpcLock(IpcLock& lock) : lock_(&lock), status_(lock.lock())
  {
  }

  ScopedIpcLock(const ScopedIpcLock&) = delete;
  ScopedIpcLock& operator=(const ScopedIpcLock&) = delete;
  ScopedIpcLock(ScopedIpcLock&&) = delete;
  ScopedIpcLock& operator=(ScopedIpcLock&&) = delete;

  /// @brief 释放锁；仅当构造时 lock() 成功才调用 unlock()。
  ~ScopedIpcLock()
  {
    if (status_.has_value())
    {
      (void)lock_->unlock();
    }
  }

  /// @brief 构造时是否成功拿到锁。
  [[nodiscard]] bool locked() const noexcept
  {
    return status_.has_value();
  }

  /// @brief lock() 的结果；供失败时取出错误码上报。
  [[nodiscard]] const Result<void>& status() const noexcept
  {
    return status_;
  }

private:
  IpcLock* lock_;
  Result<void> status_;
};

/**
 * @brief 一组平台对象：由工厂一次性组装，调用方独占持有。
 *
 * 三个成员都可能为空（工厂失败时整体返回 Error，不会给出半成品）；正常构造的
 * Platform 保证三项非空。
 */
struct Platform
{
  std::unique_ptr<ScreenBackend> screen;
  std::unique_ptr<InputSink> input;
  std::unique_ptr<IpcLock> lock;
};

} // namespace visipilot::platform
