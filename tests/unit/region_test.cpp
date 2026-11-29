/**
 * @file  region_test.cpp
 * @brief Step 11 `Region` + `.sikuli`（`Project`/`resolve_image`）测试，全部走 fake 后端。
 *
 * 覆盖口径（docs/07-implementation-plan.md Step 11、docs/06-testing.md §12 Tier 2）：
 * - **几何/关系/邻接**：16 + 6 + 5 个方法逐个断言返回值（含负数、空区域、边界相接）；
 * - **截图**：成功帧/逻辑矩形、缓存命中、懒捕获、`getLastScreenImage()` 的空缓存错误、
 *   后端失败（`CaptureFailed`/`ScreenUnavailable`）、空区域与空帧；
 * - **查找**：命中坐标 = 区域原点 + 帧内像素（含 192 dpi 帧的 0.5 倍换算）、`NotFound`、
 *   模板非法、`Settings::min_similarity` 生效、`findAll` 多命中/空结果、
 *   `exists` 从不失败（捕获失败、文件名解析失败都返回 nullopt）；
 * - **等待**：立即命中、超时（短 `auto_wait_timeout`）、显式超时/扫描节奏退化、
 *   中止立即返回、`waitVanish` 的"本来就不在"、一直存在、捕获失败重试；
 * - **动作**：点击坐标 = 区域中心/命中中心、双击/右键/悬停、`type`/`paste` 先点后输、
 *   动作失败透传（跨进程锁失败）、`dragDrop`/`keyDown`/`keyUp` 的"未实现"错误、
 *   `getColor` 的 BGR/BGRA、`highlight` 空操作；
 * - **`.sikuli`**：脚本目录优先于 `ImagePath`、`Settings::ImagePath` 兜底、中文文件名、
 *   `Project::open`/`name`/`resolve`/`image` 与解码失败。
 *
 * 全部图像都是合成图（噪声图块 + 平滑渐变背景），不依赖外部 PNG；临时文件放在构建根的
 * `test-tmp` 下（ctest 的工作目录是 `<build>/tests`），析构时清理。
 */

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include <process.h>

#include <catch2/catch_test_macros.hpp>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include "core/automation.h"
#include "core/geometry.h"
#include "core/image.h"
#include "core/image_path.h"
#include "core/match.h"
#include "core/pattern.h"
#include "core/project.h"
#include "core/region.h"
#include "core/result.h"
#include "core/screen.h"
#include "core/screen_image.h"
#include "core/settings.h"
#include "platform/backend.h"
#include "platform/fake/fake_backend.h"

namespace
{

namespace fs = std::filesystem;

using visipilot::AutomationActor;
using visipilot::Color;
using visipilot::ErrorCode;
using visipilot::Image;
using visipilot::ImagePath;
using visipilot::kDefaultDpi;
using visipilot::Match;
using visipilot::Pattern;
using visipilot::Point;
using visipilot::Project;
using visipilot::Rect;
using visipilot::Region;
using visipilot::Screen;
using visipilot::ScreenImage;
using visipilot::Settings;
using visipilot::Size;
using visipilot::platform::ButtonEvent;
using visipilot::platform::FakeInputSink;
using visipilot::platform::FakeIpcLock;
using visipilot::platform::FakeScreenBackend;
using visipilot::platform::InputEvent;
using visipilot::platform::KeyCombo;
using visipilot::platform::MonitorInfo;
using visipilot::platform::MouseButton;
using visipilot::platform::MouseDownEvent;
using visipilot::platform::MouseUpEvent;
using visipilot::platform::MoveEvent;
using visipilot::platform::Platform;
using visipilot::platform::ScreenEvent;
using visipilot::platform::TextEvent;

// ------------------------------------------------------------------ 测试基础设施

/// 从当前目录向上找含 CMakeCache.txt 的构建根（ctest 的工作目录是 <build>/tests）。
fs::path find_build_root()
{
  std::error_code error;
  fs::path directory = fs::current_path(error);
  if (error)
  {
    return {};
  }
  while (!directory.empty())
  {
    if (fs::exists(directory / "CMakeCache.txt", error))
    {
      return directory;
    }
    const fs::path parent = directory.parent_path();
    if (parent == directory)
    {
      break;
    }
    directory = parent;
  }
  return fs::current_path(error);
}

/// 所有测试共用的临时根目录：<build>/test-tmp。
const fs::path& temp_root()
{
  static const fs::path root = []
  {
    const fs::path path = find_build_root() / "test-tmp";
    std::error_code error;
    fs::create_directories(path, error);
    return path;
  }();
  return root;
}

/// 每个用例一个唯一子目录，析构时静默清理。
class TempDir
{
public:
  explicit TempDir(std::string_view name = "region")
  {
    static std::atomic<int> counter{0};
    const int index = counter.fetch_add(1);
    path_ = temp_root() /
            (std::string{name} + "-" + std::to_string(::_getpid()) + "-" + std::to_string(index));
    std::error_code error;
    fs::remove_all(path_, error);
    fs::create_directories(path_, error);
  }

  ~TempDir()
  {
    std::error_code error;
    fs::remove_all(path_, error);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  [[nodiscard]] const fs::path& path() const noexcept
  {
    return path_;
  }

private:
  fs::path path_;
};

/// 路径转 UTF-8（Windows 上 `path::string()` 是 ANSI 代码页，中文会坏）。
std::string to_utf8(const fs::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

/// 生成确定性伪随机 BGR 图块；固定种子保证跨运行一致。
cv::Mat make_tile(int width, int height, std::uint32_t seed)
{
  cv::Mat tile(height, width, CV_8UC3);
  std::mt19937 engine(seed);
  std::uniform_int_distribution<int> distribution(0, 255);
  for (int y = 0; y < height; ++y)
  {
    for (int x = 0; x < width; ++x)
    {
      tile.at<cv::Vec3b>(y, x) = cv::Vec3b(static_cast<unsigned char>(distribution(engine)),
                                           static_cast<unsigned char>(distribution(engine)),
                                           static_cast<unsigned char>(distribution(engine)));
    }
  }
  return tile;
}

/// 平滑灰度渐变背景（70..140），避免纯色窗口让 CCOEFF 归一化退化。
cv::Mat make_background(int width, int height)
{
  cv::Mat background(height, width, CV_8UC3);
  for (int y = 0; y < height; ++y)
  {
    for (int x = 0; x < width; ++x)
    {
      const auto shade = static_cast<unsigned char>(70 + (x * 40 / std::max(1, width)) +
                                                    (y * 30 / std::max(1, height)));
      background.at<cv::Vec3b>(y, x) = cv::Vec3b(shade, shade, shade);
    }
  }
  return background;
}

/// 把图块贴到画布指定位置（左上角）。
void place(cv::Mat& canvas, const cv::Mat& tile, int x, int y)
{
  tile.copyTo(canvas(cv::Rect(x, y, tile.cols, tile.rows)));
}

/// 叠加确定性高斯噪声并提亮：把 CCOEFF 分数压到 0.7–0.95（用于阈值用例）。
cv::Mat add_noise(const cv::Mat& source, double sigma, int brightness, std::uint32_t seed)
{
  cv::Mat base;
  source.convertTo(base, CV_32FC3, 1.0, static_cast<double>(brightness));
  std::mt19937 engine(seed);
  std::normal_distribution<float> distribution(0.0F, static_cast<float>(sigma));
  for (int y = 0; y < base.rows; ++y)
  {
    for (int x = 0; x < base.cols; ++x)
    {
      cv::Vec3f& pixel = base.at<cv::Vec3f>(y, x);
      pixel[0] += distribution(engine);
      pixel[1] += distribution(engine);
      pixel[2] += distribution(engine);
    }
  }
  cv::Mat noisy;
  base.convertTo(noisy, CV_8UC3); // saturate_cast：越界被截断而不是回绕
  return noisy;
}

Image make_image(const cv::Mat& mat, int dpi = kDefaultDpi)
{
  return Image::from_bgr(mat, dpi);
}

/// 写一张 PNG（测试用的 `.sikuli` 夹具）。
void write_png(const fs::path& path, const Image& image)
{
  const visipilot::Result<void> written = image.to_png(path);
  REQUIRE(written.has_value());
}

/**
 * @brief 用 fake 三件套装配 actor + Screen，并保留观察指针。
 *
 * `Screen` 需要显示器列表（`AutomationActor` 不暴露 `monitors()`，见 screen.h），因此
 * 在 `Platform` 被 move 进 actor 之前先把 `monitors()` 取出来。
 *
 * 默认使用全零输入时序：这些用例验证的是 Region 的坐标/查找语义，不是毫秒等待；
 * 真实时序由 tests/unit/automation_test.cpp 的专题用例覆盖。
 */
Settings fast_settings()
{
  Settings settings;
  settings.mouse_move_delay_ms = 0;
  settings.mouse_click_hold_ms = 0;
  settings.mouse_double_click_interval_ms = 0;
  settings.mouse_post_click_delay_ms = 0;
  settings.key_press_duration_ms = 0;
  settings.key_interval_ms = 0;
  settings.text_typing_interval_ms = 0;
  settings.scroll_delay_ms = 0;
  return settings;
}

struct FakeRig
{
  Settings settings;
  FakeScreenBackend* backend = nullptr;
  FakeInputSink* input = nullptr;
  FakeIpcLock* lock = nullptr;
  std::vector<MonitorInfo> monitors;
  std::unique_ptr<AutomationActor> actor;
  std::unique_ptr<Screen> screen;

  explicit FakeRig(Settings custom = fast_settings()) : settings(std::move(custom))
  {
    auto screen_backend = std::make_unique<FakeScreenBackend>();
    auto input_sink = std::make_unique<FakeInputSink>();
    auto ipc_lock = std::make_unique<FakeIpcLock>();

    backend = screen_backend.get();
    input = input_sink.get();
    lock = ipc_lock.get();
    monitors = backend->monitors();

    Platform platform;
    platform.screen = std::move(screen_backend);
    platform.input = std::move(input_sink);
    platform.lock = std::move(ipc_lock);

    actor = std::make_unique<AutomationActor>(std::move(platform));
    screen = std::make_unique<Screen>(*actor, settings, monitors);
  }

  FakeRig(const FakeRig&) = delete;
  FakeRig& operator=(const FakeRig&) = delete;

  [[nodiscard]] Region region(Rect rect) const
  {
    return Region{*screen, rect};
  }

  [[nodiscard]] Region region(Rect rect, fs::path base_dir) const
  {
    return Region{*screen, rect, std::move(base_dir)};
  }

  /// 放一张"下一次捕获"的画面。
  void stage(const cv::Mat& canvas, int dpi = kDefaultDpi)
  {
    backend->set_next_capture(make_image(canvas, dpi));
  }
};

// ------------------------------------------------------------------ 几何与状态

TEST_CASE("Region: geometry accessors and setters", "[region]")
{
  FakeRig rig;
  Region region = rig.region(Rect{100, 200, 300, 400});

  CHECK(region.x() == 100);
  CHECK(region.y() == 200);
  CHECK(region.w() == 300);
  CHECK(region.h() == 400);
  CHECK(region.getRect() == Rect{100, 200, 300, 400});
  CHECK(region.getLocation() == Point{100, 200});
  CHECK(region.getCenter() == Point{250, 400});

  region.setRect(Rect{10, 20, 30, 40});
  CHECK(region.getRect() == Rect{10, 20, 30, 40});

  region.setX(11);
  region.setY(21);
  region.setW(31);
  region.setH(41);
  CHECK(region.getRect() == Rect{11, 21, 31, 41});

  region.setLocation(Point{5, 6});
  CHECK(region.getRect() == Rect{5, 6, 31, 41});
  CHECK(region.getLocation() == Point{5, 6});

  // setCenter 与 getCenter 互为逆运算（31/2 = 15、41/2 = 20，整数除法向下取整）。
  region.setCenter(Point{100, 100});
  CHECK(region.getRect() == Rect{85, 80, 31, 41});
  CHECK(region.getCenter() == Point{100, 100});
}

TEST_CASE("Region: grow, union, intersection, contains and offset", "[region]")
{
  FakeRig rig;
  const Region base = rig.region(Rect{100, 100, 50, 40});

  // grow(int)：每边加减，中心不变。
  CHECK(base.grow(10).getRect() == Rect{90, 90, 70, 60});
  CHECK(base.grow(10).getCenter() == base.getCenter());
  // 收缩过度 → 宽高截断为 0（空区域）。
  CHECK(base.grow(-100).getRect().empty());

  // grow(int, int)：水平/垂直分别加减，宽高同样截断到不小于 0。
  CHECK(base.grow(5, 2).getRect() == Rect{95, 98, 60, 44});
  CHECK(base.grow(-100, -100).getRect().empty());

  const Region apart = rig.region(Rect{200, 160, 10, 10});
  const Region overlapping = rig.region(Rect{120, 130, 50, 40});

  CHECK(base.union_with(apart).getRect() == Rect{100, 100, 110, 70});
  CHECK(base.union_with(overlapping).getRect() == Rect{100, 100, 70, 70});
  CHECK(base.intersection(apart).getRect().empty());
  CHECK(base.intersection(overlapping).getRect() == Rect{120, 130, 30, 10});

  // 半开区间：右/下边界不含。
  CHECK(base.contains(Point{100, 100}));
  CHECK(base.contains(Point{149, 139}));
  CHECK_FALSE(base.contains(Point{150, 100}));
  CHECK_FALSE(base.contains(Point{100, 140}));

  CHECK(base.contains(rig.region(Rect{110, 110, 2, 2})));
  CHECK(base.contains(base));
  CHECK_FALSE(base.contains(apart));

  CHECK(base.offset(5, -5).getRect() == Rect{105, 95, 50, 40});
  CHECK(base.offset(Point{-5, 5}).getRect() == Rect{95, 105, 50, 40});
}

TEST_CASE("Region: adjacency helpers", "[region]")
{
  FakeRig rig;
  const Region base = rig.region(Rect{100, 100, 50, 40});

  CHECK(base.above(7).getRect() == Rect{100, 53, 50, 40});
  CHECK(base.below(7).getRect() == Rect{100, 147, 50, 40});
  CHECK(base.left(7).getRect() == Rect{43, 100, 50, 40});
  CHECK(base.right(7).getRect() == Rect{157, 100, 50, 40});
  // 间隔 0：两条边正好相接，交集为空。
  CHECK(base.above(0).getRect().intersect(base.getRect()).empty());

  // nearby 等价于以同一中心扩张。
  CHECK(base.nearby(10).getRect() == base.grow(10).getRect());
}

// ------------------------------------------------------------------ 截图

TEST_CASE("Region: capture returns the frame and caches it", "[region]")
{
  FakeRig rig;
  rig.stage(make_background(40, 30));

  Region region = rig.region(Rect{100, 60, 40, 30});
  const auto shot = region.capture();

  REQUIRE(shot.has_value());
  CHECK(shot.value().logical_rect == Rect{100, 60, 40, 30});
  CHECK(shot.value().logical_dpi == kDefaultDpi);
  CHECK(shot.value().image.size() == Size{40, 30});
  CHECK(shot.value().image.dpi() == kDefaultDpi);
  CHECK(rig.backend->captures() == 1U);

  const auto last = region.getLastScreenImage();
  REQUIRE(last.has_value());
  CHECK(last.value().logical_rect == Rect{100, 60, 40, 30});

  // getImage 命中缓存：不再抓第二帧。
  const auto image = region.getImage();
  REQUIRE(image.has_value());
  CHECK(image.value().size() == Size{40, 30});
  CHECK(rig.backend->captures() == 1U);
}

TEST_CASE("Region: capture propagates backend failures", "[region]")
{
  FakeRig rig;
  Region region = rig.region(Rect{0, 0, 10, 10});

  rig.backend->fail_next_capture(ErrorCode::CaptureFailed);
  const auto failed = region.capture();
  REQUIRE_FALSE(failed.has_value());
  CHECK(failed.error().code == ErrorCode::CaptureFailed);
  // 失败的捕获不写缓存。
  CHECK_FALSE(region.getLastScreenImage().has_value());

  rig.backend->fail_next_capture(ErrorCode::ScreenUnavailable);
  CHECK(region.capture().error().code == ErrorCode::ScreenUnavailable);

  // 空区域由 Screen::capture(Rect) 拦下。
  Region empty = rig.region(Rect{});
  CHECK(empty.capture().error().code == ErrorCode::InvalidArgument);

  // 后端返回空帧（没有像素）不能当成功。
  rig.backend->set_next_capture(Image{});
  CHECK(Region{*rig.screen, Rect{0, 0, 8, 8}}.capture().error().code == ErrorCode::CaptureFailed);

  // getImage 的懒捕获失败也要报错（不能返回空图）。
  rig.backend->fail_next_capture(ErrorCode::CaptureFailed);
  const auto lazy = rig.region(Rect{0, 0, 8, 8}).getImage();
  REQUIRE_FALSE(lazy.has_value());
  CHECK(lazy.error().code == ErrorCode::CaptureFailed);
}

TEST_CASE("Region: getImage captures lazily and getLastScreenImage needs a capture", "[region]")
{
  FakeRig rig;
  Region region = rig.region(Rect{0, 0, 20, 10});

  const auto before = region.getLastScreenImage();
  REQUIRE_FALSE(before.has_value());
  CHECK(before.error().code == ErrorCode::NotInitialized);

  rig.stage(make_background(20, 10));
  const auto image = region.getImage();
  REQUIRE(image.has_value());
  CHECK(image.value().size() == Size{20, 10});
  CHECK(rig.backend->captures() == 1U);
  CHECK(region.getLastScreenImage().has_value());
}

// ------------------------------------------------------------------ 查找

TEST_CASE("Region: find maps the match back to logical coordinates", "[region]")
{
  FakeRig rig;
  const cv::Mat tile = make_tile(24, 16, 0x1101U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 37, 52);
  rig.stage(canvas);

  Region region = rig.region(Rect{100, 60, 200, 150});
  const auto match = region.find(Pattern{make_image(tile)});

  REQUIRE(match.has_value());
  CHECK(match.value().rect == Rect{100 + 37, 60 + 52, 24, 16});
  CHECK(match.value().score > 0.99);
  // 查找过程中的捕获也进缓存。
  CHECK(region.getLastScreenImage().has_value());
}

TEST_CASE("Region: find scales physical pixels by the frame DPI", "[region]")
{
  FakeRig rig;
  // 模板 20x16 @96 dpi；屏幕帧 192 dpi，因此元素在帧里是 40x32 物理像素。
  const cv::Mat tile = make_tile(20, 16, 0x2202U);
  cv::Mat block;
  cv::resize(tile, block, cv::Size(), 2.0, 2.0, cv::INTER_LINEAR);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, block, 60, 40);
  rig.stage(canvas, 192);

  Region region = rig.region(Rect{100, 60, 200, 150});
  const auto match = region.find(Pattern{make_image(tile)});

  REQUIRE(match.has_value());
  // 帧内命中 (60,40,40,32) → 逻辑 (100+30, 60+20, 20, 16)。
  CHECK(match.value().rect == Rect{130, 80, 20, 16});
  CHECK(match.value().score > 0.95);
}

TEST_CASE("Region: native desktop match and click stay in monitor pixels at fractional DPI", "[region][input]")
{
  for (const int dpi : {120, 144, 192})
  {
    FakeRig rig;
    rig.backend->use_native_pixels();
    rig.monitors.front().bounds = Rect{-300, -200, 500, 400};
    rig.monitors.front().dpi = dpi;
    rig.screen = std::make_unique<Screen>(*rig.actor, rig.settings, rig.monitors);
    const auto tile = make_tile(20, 16, 0x2411U);
    auto canvas = make_background(100, 80);
    place(canvas, tile, 35, 20);
    rig.stage(canvas, dpi);
    auto region = rig.region(Rect{-310, -210, 110, 90});
    auto found = region.find(Pattern{make_image(tile, dpi)});
    REQUIRE(found);
    CHECK(found.value().rect == Rect{-265, -180, 20, 16});
    const auto point = found.value().target({8,-8});
    const int offset = 8 * dpi / 96;
    CHECK(point == Point{-255 + offset, -172 - offset});
    REQUIRE(rig.actor->click(point, MouseButton::left, 1));
    CHECK(std::get<MoveEvent>(rig.backend->events().front()) == MoveEvent{point});
  }
}

TEST_CASE("Region: find reports NotFound, capture failure and template errors", "[region]")
{
  FakeRig rig;
  Region region = rig.region(Rect{0, 0, 120, 90});

  // 画面里没有目标。
  rig.stage(make_background(120, 90));
  const cv::Mat absent = make_tile(20, 16, 0x3303U);
  CHECK(region.find(Pattern{make_image(absent)}).error().code == ErrorCode::NotFound);

  // 捕获失败原样透传。
  rig.backend->fail_next_capture(ErrorCode::ScreenUnavailable);
  CHECK(region.find(Pattern{make_image(absent)}).error().code == ErrorCode::ScreenUnavailable);

  // 空模板：Finder 报 InvalidArgument。
  rig.stage(make_background(120, 90));
  CHECK(region.find(Pattern{}).error().code == ErrorCode::InvalidArgument);

  // 文件名解析不到 → NotFound。
  CHECK(region.find("does-not-exist.png").error().code == ErrorCode::NotFound);
}

TEST_CASE("Region: find(image) uses Settings::min_similarity", "[region]")
{
  // 与 finder_test 的阈值用例同参数：干净图块在画布上、被噪声扰动的图当模板，
  // CCOEFF 分数落在 0.7–0.95 之间，正好把两个阈值分开。
  const cv::Mat tile = make_tile(40, 30, 0x2002U);
  const cv::Mat perturbed = add_noise(tile, 50.0, 12, 0x2202U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 60, 45);

  // 默认阈值 0.7：命中。
  {
    FakeRig rig;
    rig.stage(canvas);
    Region region = rig.region(Rect{0, 0, 200, 150});
    const auto match = region.find(make_image(perturbed));
    REQUIRE(match.has_value());
    CHECK(match.value().rect == Rect{60, 45, 40, 30});
    CHECK(match.value().score > 0.7);
    CHECK(match.value().score < 0.95);

    // Image 重载同样作用于 findAll。
    const auto all = region.findAll(make_image(perturbed));
    REQUIRE(all.has_value());
    REQUIRE(all.value().size() == 1U);
    CHECK(all.value().front().rect == Rect{60, 45, 40, 30});
  }

  // 阈值 0.95：同一个画面、同一个模板 → 找不到。
  {
    Settings settings;
    settings.min_similarity = 0.95;
    FakeRig rig{settings};
    rig.stage(canvas);
    Region region = rig.region(Rect{0, 0, 200, 150});
    CHECK(region.find(make_image(perturbed)).error().code == ErrorCode::NotFound);
    // 显式给 Pattern::similarity 时以 Pattern 为准。
    CHECK(region.find(Pattern{make_image(perturbed), 0.7}).has_value());
  }
}

TEST_CASE("Region: findAll returns every match mapped to logical coordinates", "[region]")
{
  FakeRig rig;
  const cv::Mat tile = make_tile(40, 30, 0x5505U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 10, 20);
  place(canvas, tile, 120, 20);
  place(canvas, tile, 50, 100);
  rig.stage(canvas);

  Region region = rig.region(Rect{100, 60, 200, 150});
  const auto matches = region.findAll(Pattern{make_image(tile)});

  REQUIRE(matches.has_value());
  REQUIRE(matches.value().size() == 3U);
  // 分数完全相同，因此不依赖返回顺序：三个逻辑坐标都必须在结果里。
  const std::vector<Rect> expected{Rect{110, 80, 40, 30}, Rect{220, 80, 40, 30},
                                   Rect{150, 160, 40, 30}};
  for (const Rect& rect : expected)
  {
    const bool found = std::any_of(matches.value().begin(), matches.value().end(),
                                   [&rect](const Match& match) { return match.rect == rect; });
    CHECK(found);
  }
  for (const Match& match : matches.value())
  {
    CHECK(match.score > 0.99);
    CHECK(match.rect.w == 40);
    CHECK(match.rect.h == 30);
  }
}

TEST_CASE("Region: findAll returns an empty vector for a missing target", "[region]")
{
  FakeRig rig;
  const cv::Mat absent = make_tile(40, 30, 0x6606U);
  rig.stage(make_background(200, 150));

  Region region = rig.region(Rect{0, 0, 200, 150});
  const auto none = region.findAll(Pattern{make_image(absent)});
  REQUIRE(none.has_value());
  CHECK(none.value().empty());

  // 捕获失败仍然是错误（空结果只表示"没有命中"）。
  rig.backend->fail_next_capture(ErrorCode::CaptureFailed);
  CHECK(region.findAll(Pattern{make_image(absent)}).error().code == ErrorCode::CaptureFailed);
}

TEST_CASE("Region: exists never fails", "[region]")
{
  FakeRig rig;
  const cv::Mat tile = make_tile(24, 16, 0x7707U);
  cv::Mat canvas = make_background(120, 90);
  place(canvas, tile, 12, 34);
  rig.stage(canvas);

  Region region = rig.region(Rect{50, 50, 120, 90});
  const auto hit = region.exists(Pattern{make_image(tile)});
  REQUIRE(hit.has_value());
  CHECK(hit->rect == Rect{62, 84, 24, 16});

  // 未命中 → nullopt。
  rig.stage(make_background(120, 90));
  CHECK_FALSE(region.exists(Pattern{make_image(tile)}).has_value());

  // 捕获失败 → 也是 nullopt（exists 不抛错，要区分原因用 find）。
  rig.backend->fail_next_capture(ErrorCode::CaptureFailed);
  CHECK_FALSE(region.exists(Pattern{make_image(tile)}).has_value());

  // 文件名解析失败 → nullopt。
  CHECK_FALSE(region.exists("missing.png").has_value());

  // Image 重载（阈值取 Settings::min_similarity）。
  rig.stage(canvas);
  CHECK(region.exists(make_image(tile)).has_value());
}

// ------------------------------------------------------------------ 等待

TEST_CASE("Region: wait hits immediately", "[region]")
{
  FakeRig rig;
  const cv::Mat tile = make_tile(20, 16, 0x8808U);
  cv::Mat canvas = make_background(100, 80);
  place(canvas, tile, 10, 12);
  rig.stage(canvas);

  Region region = rig.region(Rect{0, 0, 100, 80});
  const auto match = region.wait(Pattern{make_image(tile)});
  REQUIRE(match.has_value());
  CHECK(match.value().rect == Rect{10, 12, 20, 16});
  CHECK(rig.backend->captures() == 1U);
}

TEST_CASE("Region: wait times out", "[region]")
{
  Settings settings;
  settings.auto_wait_timeout = 0.05;
  settings.wait_scan_rate = 1000.0; // 1 ms 一轮，50 ms 内能扫很多轮
  FakeRig rig{settings};

  Region region = rig.region(Rect{0, 0, 80, 60});
  rig.stage(make_background(80, 60));
  const cv::Mat absent = make_tile(20, 16, 0x9909U);

  const auto timed_out = region.wait(Pattern{make_image(absent)});
  REQUIRE_FALSE(timed_out.has_value());
  CHECK(timed_out.error().code == ErrorCode::Timeout);
  CHECK(timed_out.error().detail.find("timed out after") != std::string::npos);
  CHECK(timed_out.error().detail.find("NotFound") != std::string::npos);
  // 确实重试了，而不是只扫一次。
  CHECK(rig.backend->captures() >= 2U);
}

TEST_CASE("Region: wait stops on abort", "[region]")
{
  Settings settings;
  settings.auto_wait_timeout = 30.0; // 没有中止的话这个用例会挂很久
  FakeRig rig{settings};
  rig.stage(make_background(80, 60));

  Region region = rig.region(Rect{0, 0, 80, 60});
  const cv::Mat absent = make_tile(20, 16, 0xAA0AU);

  rig.actor->request_abort();

  const auto aborted = region.wait(Pattern{make_image(absent)});
  REQUIRE_FALSE(aborted.has_value());
  CHECK(aborted.error().code == ErrorCode::Timeout);
  CHECK(aborted.error().detail == "aborted");

  // 中止后 find 也立即返回 aborted（不重试）。
  const auto find_aborted = region.find(Pattern{make_image(absent)});
  REQUIRE_FALSE(find_aborted.has_value());
  CHECK(find_aborted.error().code == ErrorCode::Timeout);
  CHECK(find_aborted.error().detail == "aborted");
}

TEST_CASE("Region: wait honours explicit timeout and degenerate scan rates", "[region]")
{
  const cv::Mat absent = make_tile(20, 16, 0xBB0BU);

  // 负超时 = 只扫描一次。
  {
    Settings settings;
    settings.wait_scan_rate = 0.0; // 非法速率 → 1 ms 兜底
    FakeRig rig{settings};
    rig.stage(make_background(80, 60));
    Region region = rig.region(Rect{0, 0, 80, 60});
    const auto timed_out = region.wait(Pattern{make_image(absent)}, -1.0);
    REQUIRE_FALSE(timed_out.has_value());
    CHECK(timed_out.error().code == ErrorCode::Timeout);
  }

  // 速率极高（1000/5000 = 0.2 ms → 1 ms 兜底）也必须有界退出。
  {
    Settings settings;
    settings.wait_scan_rate = 5000.0;
    FakeRig rig{settings};
    rig.stage(make_background(80, 60));
    Region region = rig.region(Rect{0, 0, 80, 60});
    const auto timed_out = region.wait(Pattern{make_image(absent)}, 0.02);
    REQUIRE_FALSE(timed_out.has_value());
    CHECK(timed_out.error().code == ErrorCode::Timeout);
  }

  // auto_wait_timeout = 0：单次扫描。
  {
    Settings settings;
    settings.auto_wait_timeout = 0.0;
    FakeRig rig{settings};
    rig.stage(make_background(80, 60));
    Region region = rig.region(Rect{0, 0, 80, 60});
    const auto timed_out = region.wait(Pattern{make_image(absent)});
    REQUIRE_FALSE(timed_out.has_value());
    CHECK(timed_out.error().code == ErrorCode::Timeout);
  }

  // 捕获失败不是"目标不存在"，但也不立刻放弃：超时错误里带上最后一次失败原因。
  {
    Settings settings;
    settings.wait_scan_rate = 1000.0;
    FakeRig rig{settings};
    Region region = rig.region(Rect{0, 0, 80, 60});
    // 不 stage 画面 → 每次 capture 都是 CaptureFailed。
    const auto timed_out = region.wait(Pattern{make_image(absent)}, 0.02);
    REQUIRE_FALSE(timed_out.has_value());
    CHECK(timed_out.error().code == ErrorCode::Timeout);
    CHECK(timed_out.error().detail.find("CaptureFailed") != std::string::npos);
  }
}

TEST_CASE("Region: wait accepts Image and file name overloads", "[region]")
{
  TempDir temp;
  const fs::path script_dir = temp.path() / "wait.sikuli";
  fs::create_directories(script_dir);

  const cv::Mat tile = make_tile(20, 16, 0xCC0CU);
  write_png(script_dir / "target.png", make_image(tile));
  cv::Mat canvas = make_background(100, 80);
  place(canvas, tile, 20, 20);

  FakeRig rig;
  rig.stage(canvas);
  Region region = rig.region(Rect{0, 0, 100, 80}, script_dir);

  const auto by_image = region.wait(make_image(tile));
  REQUIRE(by_image.has_value());
  CHECK(by_image.value().rect == Rect{20, 20, 20, 16});

  const auto by_name = region.wait("target.png");
  REQUIRE(by_name.has_value());
  CHECK(by_name.value().rect == Rect{20, 20, 20, 16});

  // 解析不到的名字不会进入等待循环，立刻报 NotFound。
  CHECK(region.wait("missing.png").error().code == ErrorCode::NotFound);
}

TEST_CASE("Region: waitVanish returns as soon as the target is absent", "[region]")
{
  FakeRig rig;
  rig.stage(make_background(100, 80));
  Region region = rig.region(Rect{0, 0, 100, 80});
  const cv::Mat absent = make_tile(20, 16, 0xDD0DU);

  // 第一次扫描就 NotFound：没有东西需要消失，立即成功。
  CHECK(region.waitVanish(Pattern{make_image(absent)}).has_value());
  CHECK(region.waitVanish(make_image(absent)).has_value());
  CHECK(rig.backend->captures() == 2U);
}

TEST_CASE("Region: waitVanish times out while the target stays visible", "[region]")
{
  Settings settings;
  settings.auto_wait_timeout = 0.05;
  settings.wait_scan_rate = 1000.0;
  FakeRig rig{settings};

  const cv::Mat tile = make_tile(20, 16, 0xEE0EU);
  cv::Mat canvas = make_background(100, 80);
  place(canvas, tile, 10, 10);
  rig.stage(canvas);

  Region region = rig.region(Rect{0, 0, 100, 80});
  const auto timed_out = region.waitVanish(Pattern{make_image(tile)});
  REQUIRE_FALSE(timed_out.has_value());
  CHECK(timed_out.error().code == ErrorCode::Timeout);
  CHECK(timed_out.error().detail.find("waitVanish timed out") != std::string::npos);
}

TEST_CASE("Region: waitVanish retries capture failures and stops on abort", "[region]")
{
  const cv::Mat absent = make_tile(20, 16, 0xFF0FU);

  // 捕获一直失败：不算"消失"，重试到超时。
  {
    Settings settings;
    settings.wait_scan_rate = 1000.0;
    FakeRig rig{settings};
    Region region = rig.region(Rect{0, 0, 80, 60});
    // 不 stage 画面 → fake 每次 capture 都返回 CaptureFailed。
    const auto timed_out = region.waitVanish(Pattern{make_image(absent)}, 0.03);
    REQUIRE_FALSE(timed_out.has_value());
    CHECK(timed_out.error().code == ErrorCode::Timeout);
    CHECK(timed_out.error().detail.find("CaptureFailed") != std::string::npos);
    CHECK(rig.backend->captures() >= 2U);
  }

  // 中止立即返回，不进入等待循环。
  {
    Settings settings;
    settings.auto_wait_timeout = 30.0;
    FakeRig rig{settings};
    Region region = rig.region(Rect{0, 0, 80, 60});
    rig.actor->request_abort();
    const auto aborted = region.waitVanish(Pattern{make_image(absent)});
    REQUIRE_FALSE(aborted.has_value());
    CHECK(aborted.error().code == ErrorCode::Timeout);
    CHECK(aborted.error().detail == "aborted");
  }
}

TEST_CASE("Region: waitVanish accepts file name overloads", "[region]")
{
  TempDir temp;
  const fs::path script_dir = temp.path() / "vanish.sikuli";
  fs::create_directories(script_dir);

  const cv::Mat tile = make_tile(20, 16, 0x1234U);
  write_png(script_dir / "gone.png", make_image(tile));

  FakeRig rig;
  rig.stage(make_background(80, 60)); // 画面里没有 gone.png
  Region region = rig.region(Rect{0, 0, 80, 60}, script_dir);

  CHECK(region.waitVanish("gone.png").has_value());
  // 解析不到的名字同样立刻报 NotFound（而不是等超时）。
  CHECK(region.waitVanish("missing.png").error().code == ErrorCode::NotFound);
}

// ------------------------------------------------------------------ 动作

TEST_CASE("Region: click family targets the region centre or the match centre", "[region]")
{
  FakeRig rig;
  Region region = rig.region(Rect{100, 200, 40, 20}); // 中心 (120, 210)
  const Match match{Rect{300, 400, 10, 10}, 0.9};     // 中心 (305, 405)

  REQUIRE(region.click().has_value());
  REQUIRE(region.doubleClick().has_value());
  REQUIRE(region.rightClick().has_value());
  REQUIRE(region.hover().has_value());
  REQUIRE(region.click(match).has_value());
  REQUIRE(region.doubleClick(match).has_value());
  REQUIRE(region.rightClick(match).has_value());
  REQUIRE(region.hover(match).has_value());

  const std::vector<ScreenEvent>& events = rig.backend->events();
  // 每次点击 = move + down/up（双击两组）；hover = move。
  REQUIRE(events.size() == 24U);

  std::size_t index = 0;
  const auto check_move = [&events, &index](Point at)
  {
    REQUIRE(index < events.size());
    CHECK(std::holds_alternative<MoveEvent>(events[index]));
    CHECK(std::get<MoveEvent>(events[index]) == MoveEvent{at});
    ++index;
  };
  const auto check_pair = [&events, &index](Point at, MouseButton button)
  {
    REQUIRE(index + 1 < events.size());
    CHECK(std::holds_alternative<MouseDownEvent>(events[index]));
    CHECK(std::get<MouseDownEvent>(events[index]) == MouseDownEvent{at, button});
    ++index;
    CHECK(std::holds_alternative<MouseUpEvent>(events[index]));
    CHECK(std::get<MouseUpEvent>(events[index]) == MouseUpEvent{at, button});
    ++index;
  };
  const auto check_click = [&check_move, &check_pair](Point at, MouseButton button)
  {
    check_move(at);
    check_pair(at, button);
  };

  const Point first{120, 210};
  check_click(first, MouseButton::left);           // click()
  check_move(first);                               // doubleClick() 移动一次
  check_pair(first, MouseButton::left);            // 第一组
  check_pair(first, MouseButton::left);            // 第二组
  check_click(first, MouseButton::right);          // rightClick()
  check_move(first);                               // hover()

  const Point second{305, 405};
  check_click(second, MouseButton::left);          // click(match)
  check_move(second);                              // doubleClick(match)
  check_pair(second, MouseButton::left);
  check_pair(second, MouseButton::left);
  check_click(second, MouseButton::right);         // rightClick(match)
  check_move(second);                              // hover(match)
  CHECK(index == events.size());
}

TEST_CASE("Region: type and paste click first and then type", "[region]")
{
  FakeRig rig;
  Region region = rig.region(Rect{10, 20, 30, 40}); // 中心 (25, 40)
  const Match match{Rect{100, 200, 8, 8}, 0.8};     // 中心 (104, 204)

  REQUIRE(region.type("中文🙂").has_value());
  REQUIRE(region.type(match, "abc").has_value());
  REQUIRE(region.paste("paste").has_value());

  const std::vector<ScreenEvent>& clicks = rig.backend->events();
  REQUIRE(clicks.size() == 9U);
  CHECK(std::get<MoveEvent>(clicks[0]) == MoveEvent{Point{25, 40}});
  CHECK(std::get<MouseDownEvent>(clicks[1]) ==
        MouseDownEvent{Point{25, 40}, MouseButton::left});
  CHECK(std::get<MouseUpEvent>(clicks[2]) == MouseUpEvent{Point{25, 40}, MouseButton::left});
  CHECK(std::get<MoveEvent>(clicks[3]) == MoveEvent{Point{104, 204}});
  CHECK(std::get<MouseDownEvent>(clicks[4]) ==
        MouseDownEvent{Point{104, 204}, MouseButton::left});
  CHECK(std::get<MouseUpEvent>(clicks[5]) == MouseUpEvent{Point{104, 204}, MouseButton::left});
  CHECK(std::get<MoveEvent>(clicks[6]) == MoveEvent{Point{25, 40}});
  CHECK(std::get<MouseDownEvent>(clicks[7]) ==
        MouseDownEvent{Point{25, 40}, MouseButton::left});
  CHECK(std::get<MouseUpEvent>(clicks[8]) == MouseUpEvent{Point{25, 40}, MouseButton::left});

  // type_text 按 UTF-8 码点逐字符调用 text()（中文/emoji 各一段）。
  const std::vector<InputEvent>& typed = rig.input->events();
  REQUIRE(typed.size() == 7U);
  const std::vector<std::string> expected = {"中", "文", "🙂", "a", "b", "c",
                                             "paste"};
  for (std::size_t index = 0; index < expected.size(); ++index)
  {
    REQUIRE(std::holds_alternative<TextEvent>(typed[index]));
    CHECK(std::get<TextEvent>(typed[index]) == TextEvent{expected[index]});
  }
}

TEST_CASE("Region: action failures propagate", "[region]")
{
  FakeRig rig;
  Region region = rig.region(Rect{0, 0, 10, 10});

  // 跨进程锁失败：命令不执行，错误原样返回（Step 8 的契约）。
  rig.lock->fail_next_lock(ErrorCode::PermissionDenied);
  const auto click_failed = region.click();
  REQUIRE_FALSE(click_failed.has_value());
  CHECK(click_failed.error().code == ErrorCode::PermissionDenied);
  CHECK(rig.backend->events().empty());

  rig.lock->fail_next_lock(ErrorCode::InputBlocked);
  CHECK(region.hover().error().code == ErrorCode::InputBlocked);

  // type 的点击失败时不能继续输入（不留半截动作）。
  rig.lock->fail_next_lock(ErrorCode::PermissionDenied);
  const auto type_failed = region.type("abc");
  REQUIRE_FALSE(type_failed.has_value());
  CHECK(type_failed.error().code == ErrorCode::PermissionDenied);
  CHECK(rig.input->events().empty());

  // paste 同样先点击：点击失败就不输入。
  rig.lock->fail_next_lock(ErrorCode::PermissionDenied);
  CHECK(region.paste("abc").error().code == ErrorCode::PermissionDenied);
  CHECK(rig.input->events().empty());

  // 命中重载同样透传。
  const Match match{Rect{0, 0, 4, 4}, 0.9};
  rig.lock->fail_next_lock(ErrorCode::PermissionDenied);
  CHECK(region.type(match, "abc").error().code == ErrorCode::PermissionDenied);
  rig.lock->fail_next_lock(ErrorCode::InputBlocked);
  CHECK(region.doubleClick(match).error().code == ErrorCode::InputBlocked);
}

TEST_CASE("Region: dragDrop drives the pointer, keyDown/keyUp are deferred", "[region]")
{
  FakeRig rig;
  Region from = rig.region(Rect{0, 0, 10, 10});
  Region to = rig.region(Rect{50, 50, 10, 10});
  const Match match{Rect{0, 0, 4, 4}, 0.9};

  const auto drag_regions = from.dragDrop(from, to);
  REQUIRE(drag_regions.has_value());

  const auto drag_matches = from.dragDrop(match, match);
  REQUIRE(drag_matches.has_value());

  const std::vector<ScreenEvent>& events = rig.backend->events();
  REQUIRE(events.size() == 8U);
  const auto check_move = [&events](std::size_t index, Point at)
  {
    CHECK(std::holds_alternative<MoveEvent>(events[index]));
    CHECK(std::get<MoveEvent>(events[index]) == MoveEvent{at});
  };
  const auto check_down = [&events](std::size_t index, Point at)
  {
    CHECK(std::holds_alternative<MouseDownEvent>(events[index]));
    CHECK(std::get<MouseDownEvent>(events[index]) == MouseDownEvent{at, MouseButton::left});
  };
  const auto check_up = [&events](std::size_t index, Point at)
  {
    CHECK(std::holds_alternative<MouseUpEvent>(events[index]));
    CHECK(std::get<MouseUpEvent>(events[index]) == MouseUpEvent{at, MouseButton::left});
  };
  check_move(0, Point{5, 5});
  check_down(1, Point{5, 5});
  check_move(2, Point{55, 55});
  check_up(3, Point{55, 55});
  check_move(4, Point{2, 2});
  check_down(5, Point{2, 2});
  check_move(6, Point{2, 2});
  check_up(7, Point{2, 2});

  const auto down = from.keyDown(KeyCombo{{"Ctrl"}});
  REQUIRE_FALSE(down.has_value());
  CHECK(down.error().code == ErrorCode::NotInitialized);
  CHECK(down.error().detail.find("keyDown") != std::string::npos);

  const auto up = from.keyUp(KeyCombo{{"Ctrl"}});
  REQUIRE_FALSE(up.has_value());
  CHECK(up.error().code == ErrorCode::NotInitialized);
  CHECK(up.error().detail.find("keyUp") != std::string::npos);
}

TEST_CASE("Region: getColor reads the captured pixel", "[region]")
{
  FakeRig rig;
  Region region = rig.region(Rect{50, 60, 4, 4}); // 中心 (52, 62)

  const cv::Mat bgr(1, 1, CV_8UC3, cv::Scalar(10, 20, 30)); // B=10, G=20, R=30
  rig.backend->set_next_capture(Image::from_bgr(bgr));
  const auto color = region.getColor();
  REQUIRE(color.has_value());
  CHECK(color.value() == Color{10, 20, 30});
  // 逐通道不等：覆盖 Color 的合成 operator== 的三条短路分支（B/G/R 各一次）。
  CHECK(color.value() != Color{0, 0, 0});
  CHECK(color.value() != Color{10, 0, 0});
  CHECK(color.value() != Color{10, 20, 0});

  // BGRA：alpha 丢弃，BGR 顺序不变。
  cv::Mat bgra(1, 1, CV_8UC4);
  bgra.at<cv::Vec4b>(0, 0) = cv::Vec4b{7, 8, 9, 255};
  rig.backend->set_next_capture(Image::from_bgra(bgra));
  const auto bgra_color = region.getColor();
  REQUIRE(bgra_color.has_value());
  CHECK(bgra_color.value() == Color{7, 8, 9});

  rig.backend->fail_next_capture(ErrorCode::CaptureFailed);
  CHECK(region.getColor().error().code == ErrorCode::CaptureFailed);
}

TEST_CASE("Region: highlight is a no-op before step 19", "[region]")
{
  FakeRig rig;
  Region region = rig.region(Rect{0, 0, 10, 10});

  region.highlight();
  region.highlight(2);
  CHECK(rig.backend->events().empty());
  CHECK(rig.input->events().empty());
  CHECK(rig.backend->captures() == 0U);
}

// ------------------------------------------------------------------ .sikuli 与图片解析

TEST_CASE("Region: file name lookup prefers the .sikuli directory", "[region]")
{
  TempDir temp;
  const fs::path script_dir = temp.path() / "脚本.sikuli"; // 中文目录
  const fs::path images = temp.path() / "共享图片";
  fs::create_directories(script_dir);
  fs::create_directories(images);

  const cv::Mat tile = make_tile(20, 16, 0x2345U);
  const cv::Mat decoy = make_tile(20, 16, 0x3456U);
  write_png(script_dir / "按钮.png", make_image(tile));
  write_png(images / "按钮.png", make_image(decoy)); // 同名诱饵

  cv::Mat canvas = make_background(120, 90);
  place(canvas, tile, 15, 25);

  Settings settings;
  settings.image_path.push_back(to_utf8(images));
  FakeRig rig{settings};
  rig.stage(canvas);

  Region region = rig.region(Rect{0, 0, 120, 90}, script_dir);
  const auto match = region.find("按钮.png");
  REQUIRE(match.has_value());
  // 命中的是脚本目录里的图（诱饵图与画布无关，不会命中在 (15, 25)）。
  CHECK(match.value().rect == Rect{15, 25, 20, 16});

  // 派生区域保留 base_dir。
  const auto derived = region.offset(5, 5).find("按钮.png");
  REQUIRE(derived.has_value());
  CHECK(derived.value().rect == Rect{20, 30, 20, 16});

  // 缺失的名字、空名字都报 NotFound。
  CHECK(region.find("missing.png").error().code == ErrorCode::NotFound);
  CHECK(region.find("").error().code == ErrorCode::NotFound);
  CHECK(region.findAll("missing.png").error().code == ErrorCode::NotFound);
  // exists 的成功与失败分支（失败在 exists 里被折成 nullopt）。
  CHECK(region.exists("按钮.png").has_value());
}

TEST_CASE("Region: file name lookup falls back to Settings::image_path", "[region]")
{
  TempDir temp;
  const fs::path images = temp.path() / "图片路径";
  fs::create_directories(images);

  const cv::Mat tile = make_tile(20, 16, 0x4567U);
  write_png(images / "shared.png", make_image(tile));

  cv::Mat canvas = make_background(120, 90);
  place(canvas, tile, 40, 30);

  Settings settings;
  settings.image_path.push_back(to_utf8(images));
  FakeRig rig{settings};
  rig.stage(canvas);

  // 没有脚本目录：走 ImagePath。
  Region region = rig.region(Rect{0, 0, 120, 90});
  const auto match = region.find("shared.png");
  REQUIRE(match.has_value());
  CHECK(match.value().rect == Rect{40, 30, 20, 16});

  const auto all = region.findAll("shared.png");
  REQUIRE(all.has_value());
  CHECK(all.value().size() == 1U);

  // 解码失败透传成 ImageDecodeFailed。
  const fs::path broken = images / "broken.png";
  {
    std::ofstream output(broken, std::ios::binary);
    output << "this is not a png";
  }
  CHECK(region.find("broken.png").error().code == ErrorCode::ImageDecodeFailed);
}

TEST_CASE("Project: name, script_dir and open validation", "[project]")
{
  const Project named{fs::path{"C:/work/demo.sikuli"}};
  CHECK(named.name() == "demo");
  CHECK(named.script_dir() == fs::path{"C:/work/demo.sikuli"});
  CHECK(named.image_path().entries().empty());
  CHECK(named.resolve("a.png") == std::nullopt);

  // 空路径：name 为空串，不崩。
  const Project unnamed{fs::path{}};
  CHECK(unnamed.name().empty());
  CHECK(unnamed.script_dir().empty());

  TempDir temp;
  const fs::path directory = temp.path() / "real.sikuli";
  fs::create_directories(directory);
  const auto opened = Project::open(directory);
  REQUIRE(opened.has_value());
  CHECK(opened.value().name() == "real");
  CHECK(opened.value().script_dir() == directory);

  // 空路径 / 指向普通文件：明确报错，而不是悄悄当成空项目。
  CHECK(Project::open(fs::path{}).error().code == ErrorCode::InvalidArgument);
  const fs::path plain_file = temp.path() / "not-a-dir";
  {
    std::ofstream output(plain_file);
    output << "x";
  }
  CHECK(Project::open(plain_file).error().code == ErrorCode::NotFound);
  CHECK(Project::open(temp.path() / "missing.sikuli").error().code == ErrorCode::NotFound);
}

TEST_CASE("Project: native and legacy script entry resolution", "[project]")
{
  TempDir temp;
  const auto bundle = temp.path() / "demo.case.VPT";
  REQUIRE(fs::create_directory(bundle));
  const auto named = bundle / "demo.case.py";
  const auto fallback = bundle / "main.py";
  std::ofstream(fallback) << "pass\n";
  REQUIRE(visipilot::resolve_script_entry(bundle).value() == fallback);
  std::ofstream(named) << "pass\n";
  CHECK(visipilot::resolve_script_entry(bundle / "").value() == named);
  CHECK(visipilot::resolve_script_entry(fallback).value() == fallback);

  const auto legacy = temp.path() / "compat.sikuli";
  REQUIRE(fs::create_directory(legacy));
  std::ofstream(legacy / "main.py") << "pass\n";
  CHECK_FALSE(visipilot::resolve_script_entry(legacy).has_value());
  std::ofstream(legacy / "compat.py") << "pass\n";
  CHECK_FALSE(visipilot::resolve_script_entry(legacy).has_value());
  std::ofstream(bundle / "visipilot.json") << R"({"entry":"main.py"})";
  CHECK(visipilot::resolve_script_entry(bundle).value() == fallback);
  CHECK_FALSE(visipilot::resolve_script_entry(temp.path()).has_value());
}

TEST_CASE("Project: resolve prefers the script directory over ImagePath", "[project]")
{
  TempDir temp;
  const fs::path script_dir = temp.path() / "order.sikuli";
  const fs::path images = temp.path() / "images";
  fs::create_directories(script_dir);
  fs::create_directories(images);

  const cv::Mat tile = make_tile(16, 12, 0x5678U);
  write_png(script_dir / "both.png", make_image(tile));
  write_png(images / "both.png", make_image(make_tile(16, 12, 0x6789U)));
  write_png(images / "only-images.png", make_image(tile));

  ImagePath path;
  path.add(images);
  const Project project{script_dir, path};

  const auto both = project.resolve("both.png");
  REQUIRE(both.has_value());
  CHECK(both->parent_path() == script_dir);

  const auto fallback = project.resolve("only-images.png");
  REQUIRE(fallback.has_value());
  CHECK(fallback->parent_path() == images);

  CHECK(project.resolve("missing.png") == std::nullopt);
  CHECK(project.resolve("") == std::nullopt);
  // `..` 逃逸被 ImagePath 拒绝。
  CHECK(project.resolve("../escape.png") == std::nullopt);
}

TEST_CASE("Project: image decodes PNGs including Chinese names", "[project]")
{
  TempDir temp;
  const fs::path script_dir = temp.path() / "解码.sikuli";
  fs::create_directories(script_dir);

  const cv::Mat tile = make_tile(16, 12, 0x789AU);
  const fs::path png = script_dir / "中文 图片.png"; // 中文 + 空格
  write_png(png, make_image(tile));

  const Project project{script_dir};
  const auto image = project.image("中文 图片.png");
  REQUIRE(image.has_value());
  CHECK(image.value().size() == Size{16, 12});
  CHECK(image.value().dpi() == kDefaultDpi);

  CHECK(project.image("missing.png").error().code == ErrorCode::NotFound);

  // 自由函数与 Project 的返回一致。
  const auto direct = visipilot::resolve_image(script_dir, "中文 图片.png", project.image_path());
  REQUIRE(direct.has_value());
  CHECK(direct.value().size() == Size{16, 12});

  const auto absent = visipilot::resolve_image(script_dir, "missing.png", project.image_path());
  REQUIRE_FALSE(absent.has_value());
  CHECK(absent.error().code == ErrorCode::NotFound);
}

} // namespace
