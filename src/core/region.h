/**
 * @file  region.h
 * @brief 脚本可见的 `Region`：一块矩形屏幕区域上的截图、查找与动作（v1 子集）。
 *
 * 范围契约见 docs/02-scope.md §4：v1 只实现那 48 个方法（本文件逐条对应），多余的历史
 * API 不写。坐标一律是**逻辑像素**，与 core/geometry.h 完全一致（左上原点、半开区间、
 * 允许负值，多显示器虚拟桌面左上角可为负）。
 *
 * ## 捕获帧与坐标换算
 *
 * `capture()` 拿到的是**物理像素**帧：`ScreenImage::image.dpi()` 可能不是逻辑基准 96。
 * `Finder` 的 `Match::rect` 也是物理像素坐标，因此 `find` 返回前要做两步换算：
 * 1. 按 `logical_dpi / image.dpi()` 缩放到逻辑像素；
 * 2. 平移到区域左上角（`ScreenImage::logical_rect` 的起点）。
 *
 * 这样 `region.click(match)` 点到的就是屏幕上的同一块区域，脚本层不需要知道 DPI。
 *
 * ## 与上游 SikuliX 的偏离（本步有意为之，均在报告中说明）
 *
 * - **`Match` 不是 `Region` 的子类**：`Match` 保持 Step 9 的 `{Rect rect; double score;}`
 *   值类型（`src/core/match.h` 的类型定义被冻结）。上游脚本里的 `match.click()` 由
 *   `Region::click(const Match&)` / `type(const Match&, ...)` 这类重载承接；"Match 能自己
 *   点自己"的写法留给 Step 13 的 Python 兼容层包装，核心层不引入继承层次
 *   （架构 §5："Region 与 Screen 是值语义外观，不做继承"）。
 * - **`union(Region)` 改名 `union_with(Region)`**：`union` 是 C++ 关键字，不能作成员名；
 *   语义与上游一致。
 * - **`Location` 用 `Point` 表达**：上游 `Location(dx, dy)` 在 C++ 侧就是 geometry.h 的
 *   `Point`，Python 层再包出同名类。
 * - **`findText`/`readText` 不在本版本**：本版本不内置文本识别（扩展位见
 *   `core/ocr_provider.h`）。这里**不声明占位方法**，避免留下"永远返回
 *   NotInitialized"的死接口；接入文本识别时再补声明与实现。
 * - **`dragDrop`/`keyDown`/`keyUp` 暂缓**：`AutomationActor`（Step 8）只暴露
 *   `capture`/`move_to`/`click`/`scroll`/`type_text`/`key`，没有"按下/抬起"原语；而架构
 *   §6 规定 Region 不得绕过 actor 直接调 `ScreenBackend`/`InputSink`。因此三者保留签名、
 *   返回 `NotInitialized` + 说明缺口的 detail，待 actor 增补原语后接线。
 *
 * ## 缓存
 *
 * 最近一次成功的捕获（`capture()` 或 `find`/`findAll`/`wait` 内部的捕获）会存进 Region，
 * `getImage()`/`getLastScreenImage()` 复用它。`find` 本身每次都重新捕获：屏幕可能已经
 * 变了，用上一次的截图做下一次查找会在"等待目标消失"这类场景里永远看不到变化。
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

#include "core/geometry.h"
#include "core/image.h"
#include "core/match.h"
#include "core/pattern.h"
#include "core/result.h"
#include "core/screen_image.h"
#include "platform/backend.h"

namespace visipilot
{

class Screen;
struct ClickOptions;

/**
 * @brief 一个像素颜色。
 *
 * 分量顺序是 **BGR**，与 OpenCV 的 `cv::Vec3b` 一致；alpha 在 v1 被丢弃（上游也只暴露
 * RGB）。`r`/`g`/`b` 的命名是给脚本看的，所以不叫 `channels`。
 */
struct Color
{
  std::uint8_t b{};
  std::uint8_t g{};
  std::uint8_t r{};

  constexpr bool operator==(const Color&) const = default;
};

/**
 * @brief 一块矩形屏幕区域：截图、查找、点击/输入的作用域。
 *
 * 对象本身很轻（一个 `Rect` + `Screen` 指针 + 可选基目录），可以按值传递、按值返回；
 * 它**不拥有**屏幕资源。所有动作都通过 `Screen` 转交 `AutomationActor` 提交，因此
 * 天然满足"同一进程内动作串行 + 跨进程锁"的约束（架构 §6）。
 *
 * 拷贝赋值为删除：内部持有 `Screen&`，赋值没有合理语义（与"值语义外观"一致——要改
 * 区域用 `setRect` 系列，或者用会返回新 Region 的 `grow`/`offset`/`above` 等）。
 */
class Region
{
public:
  /**
   * @brief 构造区域。
   *
   * @param screen  所属屏幕（必须比本 Region 活得久；通常由测试/CLI 持有）。
   * @param rect    区域矩形（逻辑像素，可空——空区域的 `capture` 会返回 InvalidArgument）。
   * @param base_dir 图片基目录（`.sikuli` 脚本目录）。`find(文件名)` 会**先**在这里找，
   *                 再查 `Screen` 的 `ImagePath`，最后查当前工作目录；空表示跳过这一步。
   */
  Region(Screen& screen, Rect rect, std::filesystem::path base_dir = {});

  Region(const Region&) = default;
  Region(Region&&) noexcept = default;
  Region& operator=(const Region&) = delete;
  Region& operator=(Region&&) noexcept = delete;
  ~Region() = default;

  // ---------------------------------------------------------------- 几何与状态（16）

  /// @brief 区域左上角 x（逻辑像素）。
  [[nodiscard]] int x() const noexcept;

  /// @brief 区域左上角 y（逻辑像素）。
  [[nodiscard]] int y() const noexcept;

  /// @brief 区域宽度（逻辑像素，可能 <= 0 表示空）。
  [[nodiscard]] int w() const noexcept;

  /// @brief 区域高度（逻辑像素，可能 <= 0 表示空）。
  [[nodiscard]] int h() const noexcept;

  /// @brief 完整矩形（引用，反映当前值；不要保存它的引用）。
  [[nodiscard]] const Rect& getRect() const noexcept;

  /// @brief 整体替换矩形。
  void setRect(Rect rect);

  /// @brief 只改左上角 x（宽度不变）。
  void setX(int x);

  /// @brief 只改左上角 y（高度不变）。
  void setY(int y);

  /// @brief 只改宽度（左上角不变；允许 0/负数表示空区域）。
  void setW(int w);

  /// @brief 只改高度（左上角不变）。
  void setH(int h);

  /// @brief 左上角坐标（上游的 `getLocation()`；`Location` 在 C++ 侧就是 `Point`）。
  [[nodiscard]] Point getLocation() const noexcept;

  /// @brief 移动左上角到 `location`（宽高不变）。
  void setLocation(Point location);

  /// @brief 几何中心（整数除法向下取整，奇数尺寸时略偏左上）。
  [[nodiscard]] Point getCenter() const noexcept;

  /// @brief 平移矩形，使中心落在 `center`（宽高不变）。
  void setCenter(Point center);

  /**
   * @brief 向四周扩张/收缩 `amount` 像素，返回新 Region。
   * @param amount 每一边的增量；负数收缩，收缩过度时宽/高被截断为 0。
   * @return 新区域（与 `Rect::inflate` 同语义，中心不变）。
   */
  [[nodiscard]] Region grow(int amount) const;

  /**
   * @brief 水平与垂直方向分别扩张/收缩，返回新 Region。
   * @param width  左右各加 `width`（负数收缩）。
   * @param height 上下各加 `height`（负数收缩）。
   * @return 新区域；宽/高被截断到不小于 0。
   */
  [[nodiscard]] Region grow(int width, int height) const;

  // ---------------------------------------------------------------- 关系运算（6）

  /**
   * @brief 并集（最小包围盒），返回新 Region。
   *
   * 上游名为 `union(Region)`；`union` 是 C++ 关键字，故加 `_with` 后缀（与
   * `Rect::union_with` 一致）。
   */
  [[nodiscard]] Region union_with(const Region& other) const;

  /// @brief 交集，返回新 Region；不相交时为规范空区域（`Rect{}`）。
  [[nodiscard]] Region intersection(const Region& other) const;

  /// @brief 是否包含某个像素（半开区间：右边/下边不含）。
  [[nodiscard]] bool contains(Point point) const noexcept;

  /// @brief 是否完整包含另一个区域（边界重合算包含）。
  [[nodiscard]] bool contains(const Region& other) const noexcept;

  /// @brief 平移 `(dx, dy)`，返回新 Region。
  [[nodiscard]] Region offset(int dx, int dy) const;

  /// @brief 按 `delta` 平移（等价于 `offset(delta.x, delta.y)`）。
  [[nodiscard]] Region offset(Point delta) const;

  // ---------------------------------------------------------------- 邻接（5）

  /**
   * @brief 本区域正上方、同尺寸的区域，与本区域间隔 `distance` 像素。
   * @param distance 间隔（0 表示两条边相接）。
   * @return 新区域：`y = y - h - distance`，宽高不变。
   */
  [[nodiscard]] Region above(int distance) const;

  /// @brief 正下方、同尺寸、间隔 `distance` 像素的区域。
  [[nodiscard]] Region below(int distance) const;

  /// @brief 正左方、同尺寸、间隔 `distance` 像素的区域。
  [[nodiscard]] Region left(int distance) const;

  /// @brief 正右方、同尺寸、间隔 `distance` 像素的区域。
  [[nodiscard]] Region right(int distance) const;

  /**
   * @brief 以同一中心扩张 `range` 像素的区域（等价于 `grow(range)`）。
   *
   * 上游 `nearby` 的语义就是"中心不变、范围向外扩"，与 `grow(int)` 同一实现。
   */
  [[nodiscard]] Region nearby(int range) const;

  // ---------------------------------------------------------------- 截图（3）

  /**
   * @brief 重新捕获本区域，并把结果写入缓存。
   *
   * 捕获走 `Screen::capture(Rect)`（即 `AutomationActor`），因此会串行化并持跨进程锁。
   *
   * @return 成功时返回帧 + 逻辑矩形；区域为空返回 `InvalidArgument`，后端失败
   *         （`CaptureFailed`/`ScreenUnavailable`）、actor 超时/中止原样透传。
   */
  Result<ScreenImage> capture();

  /**
   * @brief 最近一次捕获的图像（`ScreenImage::image`）。
   *
   * 从未捕获过时先捕获一次（脚本里 `region.getImage()` 总能拿到像素），因此捕获失败会
   * 以错误返回，而不是返回空图。
   */
  Result<Image> getImage();

  /**
   * @brief 最近一次捕获的完整结果（帧 + 逻辑矩形 + 逻辑 DPI），**只读缓存**。
   *
   * 与 `getImage()` 的区别：这里不会触发新的捕获。尚未捕获过时返回
   * `NotInitialized`（detail 明确说明"还没有捕获"），避免"读一下 last 竟然截了屏"。
   */
  [[nodiscard]] Result<ScreenImage> getLastScreenImage() const;

  // ---------------------------------------------------------------- 查找（6，findText 见文件头）

  /**
   * @brief 单次查找：捕获本区域 → `Finder::find` → 把命中矩形换算成逻辑坐标。
   *
   * 相似度取 `pattern.similarity`（默认 0.7）；不重试、不等待，未命中返回 `NotFound`。
   * 需要带超时的反复扫描请用 `wait`。
   *
   * @param pattern 模板（空图/阈值越界由 Finder 报 `InvalidArgument`）。
   * @return 命中（恰好一个）或错误：捕获失败透传、模板非法 `InvalidArgument`、未命中
   *         `NotFound`、中止 `Timeout` + detail "aborted"。
   */
  [[nodiscard]] Result<Match> find(const Pattern& pattern);

  /// @brief 单次查找，阈值取 `Settings::min_similarity`。
  [[nodiscard]] Result<Match> find(const Image& image);

  /**
   * @brief 单次查找，按文件名解析模板。
   *
   * 解析顺序：Region 的 `base_dir`（`.sikuli` 脚本目录）→ `Screen` 的 `ImagePath` 列表
   * → 当前工作目录（实现复用 `ImagePath::resolve`，见 `core/project.h`）。文件名是
   * UTF-8，可含子目录，也可以直接是绝对路径。
   *
   * @param image_name 图片文件名（UTF-8）。
   * @return 命中或错误；解析不到文件是 `NotFound`，解码失败是 `ImageDecodeFailed`。
   */
  [[nodiscard]] Result<Match> find(std::string_view image_name);

  /**
   * @brief 单次查找全部命中（按分数降序）。
   *
   * 与 `find` 的区别：不报"未命中"——没有命中返回空 vector。模板比区域大、空模板等仍
   * 由 Finder 返回 `NotFound`/`InvalidArgument`（与 Finder 的契约一致）。
   */
  [[nodiscard]] Result<std::vector<Match>> findAll(const Pattern& pattern);

  /// @brief 单次查找全部命中，阈值取 `Settings::min_similarity`。
  [[nodiscard]] Result<std::vector<Match>> findAll(const Image& image);

  /// @brief 单次查找全部命中，按文件名解析模板（顺序同 `find(std::string_view)`）。
  [[nodiscard]] Result<std::vector<Match>> findAll(std::string_view image_name);

  /**
   * @brief 目标是否存在（脚本语义：**从不失败**）。
   *
   * 单次查找；未命中返回 `std::nullopt`。为了保持"exists 不抛错"的上游语义，捕获失败、
   * 中止、文件名解析失败等错误也一律折算成 `std::nullopt`——需要区分失败原因请用
   * `find`。这样脚本可以写 `if region.exists("ok.png"):`，不必包一层异常处理。
   */
  [[nodiscard]] std::optional<Match> exists(const Pattern& pattern);

  /// @brief 同上，阈值取 `Settings::min_similarity`。
  [[nodiscard]] std::optional<Match> exists(const Image& image);

  /// @brief 同上，按文件名解析模板。
  [[nodiscard]] std::optional<Match> exists(std::string_view image_name);

  /**
   * @brief 反复扫描直到命中，超时返回 `Timeout`。
   *
   * 扫描节奏取 `Settings::wait_scan_rate`（每秒扫描次数；<= 0 或过小时按 1 ms），总时长
   * 取 `Settings::auto_wait_timeout`（秒）。每轮都重新捕获，因此目标出现在后续帧里也能
   * 命中。中止（actor 返回 `Timeout` + detail "aborted"）立即返回，不重试。
   *
   * @param pattern 模板。
   * @return 命中；或超时（detail 含 "timed out after ..." 与最后一次失败原因）。
   */
  [[nodiscard]] Result<Match> wait(const Pattern& pattern);

  /// @brief 同上，显式指定超时秒数（<= 0 表示只扫描一次）。
  [[nodiscard]] Result<Match> wait(const Pattern& pattern, double timeout_seconds);

  /// @brief 同上，阈值取 `Settings::min_similarity`，超时取 `Settings::auto_wait_timeout`。
  [[nodiscard]] Result<Match> wait(const Image& image);

  /// @brief 同上，按文件名解析模板。
  [[nodiscard]] Result<Match> wait(std::string_view image_name);

  /**
   * @brief 反复扫描直到目标**消失**。
   *
   * 与上游一致：如果第一次扫描就没找到，立即成功返回（没有东西需要消失）。等待期间
   * 捕获失败不算"消失"，会继续重试直到超时。
   *
   * @param pattern 模板。
   * @return 目标消失（`NotFound`）时成功；一直存在则超时 `Timeout`。
   */
  [[nodiscard]] Result<void> waitVanish(const Pattern& pattern);

  /// @brief 同上，显式指定超时秒数。
  [[nodiscard]] Result<void> waitVanish(const Pattern& pattern, double timeout_seconds);

  /// @brief 同上，阈值取 `Settings::min_similarity`。
  [[nodiscard]] Result<void> waitVanish(const Image& image);

  /// @brief 同上，按文件名解析模板。
  [[nodiscard]] Result<void> waitVanish(std::string_view image_name);

  // ---------------------------------------------------------------- 动作（10）

  /// @brief 在区域中心单击左键。
  Result<void> click();

  /// @brief 在命中矩形的中心单击左键（`match.click()` 的承接者）。
  Result<void> click(const Match& target);

  /// @brief 带单次覆盖参数的点击（见 `ClickOptions`）。
  Result<void> click(const Match& target, const ClickOptions& options);

  /// @brief 在区域中心双击左键。
  Result<void> doubleClick();

  /// @brief 在命中矩形的中心双击左键。
  Result<void> doubleClick(const Match& target);

  /// @brief 带单次覆盖参数的双击。
  Result<void> doubleClick(const Match& target, const ClickOptions& options);

  /// @brief 在区域中心单击右键。
  Result<void> rightClick();

  /// @brief 在命中矩形的中心单击右键。
  Result<void> rightClick(const Match& target);

  /// @brief 带单次覆盖参数的右键点击。
  Result<void> rightClick(const Match& target, const ClickOptions& options);

  /// @brief 把光标移到区域中心（不按键）。
  Result<void> hover();

  /// @brief 把光标移到命中矩形的中心（不按键）。
  Result<void> hover(const Match& target);

  /**
   * @brief 从 `from` 拖到 `to`（**本步未实现**，见文件头）。
   *
   * `AutomationActor` 没有鼠标按下/抬起原语，Region 又不能绕过 actor 直接调后端，因此
   * 这里返回 `NotInitialized` + 说明缺口的 detail，而不是做一个"只点两下"的假拖拽。
   */
  Result<void> dragDrop(const Region& from, const Region& to);

  /// @brief 同上，以两个命中矩形的中心作为起点/终点。
  Result<void> dragDrop(const Match& from, const Match& to);

  /**
   * @brief 先单击区域中心，再输入 UTF-8 文本（上游 `Region.type` 的语义）。
   *
   * 点击失败时不会输入任何字符（不做"半截动作"）。
   */
  Result<void> type(std::string_view utf8);

  /// @brief 先单击命中矩形中心，再输入文本。
  Result<void> type(const Match& where, std::string_view utf8);

  /**
   * @brief 先单击区域中心，再输入文本。
   *
   * v1 没有剪贴板后端（`InputSink` 只有 Unicode 文本注入），因此 `paste` 与 `type` 等价；
   * 真正的剪贴板粘贴在 Step 19 随平台层补，脚本层签名不变。
   */
  Result<void> paste(std::string_view utf8);

  /**
   * @brief 按下组合键（**本步未实现**，见文件头）。
   * @param combo 组合键（提交时拷贝）。
   * @return 固定为 `NotInitialized` + 说明缺口的 detail。
   */
  Result<void> keyDown(const platform::KeyCombo& combo);

  /// @brief 抬起组合键（**本步未实现**，见文件头）。
  Result<void> keyUp(const platform::KeyCombo& combo);

  /**
   * @brief 读取区域中心的像素颜色。
   *
   * 实现只捕获 1x1 区域（真实后端就是中心那一个像素），再把帧的 (0,0) 像素解成 `Color`；
   * 假后端忽略 `capture(area)` 的请求区域，测试里读到的是暂存画面的左上像素。
   *
   * @return 颜色；捕获失败原样透传（`CaptureFailed` 等）。
   */
  Result<Color> getColor();

  // ---------------------------------------------------------------- 高亮（2）

  /**
   * @brief 高亮本区域 `seconds` 秒。
   *
   * Step 19 才引入高亮浮层（`docs/07-implementation-plan.md`），本步是**空操作**：
   * 保留方法是为了脚本与 Python 绑定层的调用点现在就能编译。`Settings::highlight` 关闭
   * 时上游也不画，但既然还没实现，这里对两种设置都不做事。
   */
  void highlight(int seconds);

  /// @brief 高亮本区域，时长取默认值（同样为空操作，见 `highlight(int)`）。
  void highlight();

private:
  /**
   * @brief `find` 的单次实现（捕获 + Finder + 坐标换算）。
   * @param pattern 模板。
   * @return 命中或错误。
   */
  [[nodiscard]] Result<Match> find_once(const Pattern& pattern);

  /**
   * @brief `findAll` 的单次实现。
   * @param pattern 模板。
   * @return 全部命中（可为空）或错误。
   */
  [[nodiscard]] Result<std::vector<Match>> find_all_once(const Pattern& pattern);

  /**
   * @brief `wait` 的共同实现。
   * @param pattern 模板。
   * @param timeout_seconds 超时秒数（<= 0 表示只扫描一次）。
   * @return 命中或错误。
   */
  [[nodiscard]] Result<Match> wait_until_found(const Pattern& pattern, double timeout_seconds);

  /**
   * @brief `waitVanish` 的共同实现。
   * @param pattern 模板。
   * @param timeout_seconds 超时秒数（<= 0 表示只扫描一次）。
   * @return 目标消失时成功，否则超时错误。
   */
  [[nodiscard]] Result<void> wait_until_vanished(const Pattern& pattern, double timeout_seconds);

  /**
   * @brief 把图片文件名解析成 Pattern（阈值取 `Settings::min_similarity`）。
   * @param image_name 文件名（UTF-8）。
   * @return 模板或解析/解码错误。
   */
  [[nodiscard]] Result<Pattern> load_pattern(std::string_view image_name) const;

  Screen* screen_;
  Rect rect_{};
  std::filesystem::path base_dir_;
  std::optional<ScreenImage> last_screen_image_;
};

} // namespace visipilot
