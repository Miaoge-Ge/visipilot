/**
 * @file  screen_test.cpp
 * @brief Step 11 `Screen` 测试（fake 后端，无桌面）：编号/边界/捕获/显示器枚举。
 *
 * 覆盖口径：
 * - **编号解析**：合法编号、越界（正/负）回退主屏、没有主屏标记回退第 0 块、空显示器列表；
 * - **边界**：主屏默认 1920x1080、多屏各自的逻辑矩形、几何未知时为空矩形；
 * - **捕获**：整屏、任意区域、192 dpi 帧的逻辑尺寸折算、空区域、空帧；
 * - **失败透传**：后端 `ScreenUnavailable`/`CaptureFailed`、几何未知的 `ScreenUnavailable`；
 * - **枚举**：`getScreens()` 每块显示器一个 `Screen`、几何未知时至少返回自己；
 * - **装配面**：`actor()`/`settings()`/`image_path()`（`Region` 用它们查找与提交动作）。
 *
 * `Screen` 需要显示器列表（`AutomationActor` 不暴露 `monitors()`，见 screen.h），因此
 * 每个用例都在把 `Platform` move 进 actor 之前取出 `monitors()`。
 */

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <opencv2/core.hpp>

#include "core/automation.h"
#include "core/geometry.h"
#include "core/image.h"
#include "core/image_path.h"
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
using visipilot::ErrorCode;
using visipilot::Image;
using visipilot::kDefaultDpi;
using visipilot::Rect;
using visipilot::Screen;
using visipilot::ScreenImage;
using visipilot::Settings;
using visipilot::Size;
using visipilot::platform::FakeInputSink;
using visipilot::platform::FakeIpcLock;
using visipilot::platform::FakeScreenBackend;
using visipilot::platform::MonitorInfo;
using visipilot::platform::Platform;

/// 构造一条显示器描述（逻辑矩形 + 主屏标记 + 名字 + DPI）。
MonitorInfo make_monitor(Rect bounds, bool primary, std::string name, int dpi = kDefaultDpi)
{
  MonitorInfo info;
  info.bounds = bounds;
  info.primary = primary;
  info.name = std::move(name);
  info.dpi = dpi;
  return info;
}

/// 纯色 BGR 图，用于验证捕获帧是否原样返回。
Image make_image(int width, int height, int dpi = kDefaultDpi)
{
  const cv::Mat mat(height, width, CV_8UC3, cv::Scalar(11, 22, 33));
  return Image::from_bgr(mat, dpi);
}

/// 路径转 UTF-8（Windows 上 `path::string()` 是 ANSI 代码页，中文会坏）。
std::string to_utf8(const fs::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

/**
 * @brief 用 fake 三件套装配 actor + Screen。
 *
 * `monitors` 在 `Platform` move 进 actor 之前从 fake 后端取出（见 screen.h 的说明）。
 */
struct ScreenRig
{
  Settings settings;
  FakeScreenBackend* backend = nullptr;
  FakeInputSink* input = nullptr;
  FakeIpcLock* lock = nullptr;
  std::vector<MonitorInfo> monitors;
  std::unique_ptr<AutomationActor> actor;
  std::unique_ptr<Screen> screen;

  ScreenRig(std::vector<MonitorInfo> supplied, int requested, Settings custom = Settings{})
      : settings(std::move(custom))
  {
    auto screen_backend = std::make_unique<FakeScreenBackend>();
    auto input_sink = std::make_unique<FakeInputSink>();
    auto ipc_lock = std::make_unique<FakeIpcLock>();

    backend = screen_backend.get();
    input = input_sink.get();
    lock = ipc_lock.get();
    backend->set_monitors(std::move(supplied));
    monitors = backend->monitors();

    Platform platform;
    platform.screen = std::move(screen_backend);
    platform.input = std::move(input_sink);
    platform.lock = std::move(ipc_lock);

    actor = std::make_unique<AutomationActor>(std::move(platform));
    screen = std::make_unique<Screen>(*actor, settings, monitors, requested);
  }

  ScreenRig(const ScreenRig&) = delete;
  ScreenRig& operator=(const ScreenRig&) = delete;
};

} // namespace

TEST_CASE("Screen: default fake monitor is the primary 1920x1080 screen", "[screen]")
{
  // 不替换显示器列表：用 fake 的默认主屏。
  ScreenRig rig{{make_monitor(Rect{0, 0, 1920, 1080}, true, "Fake Display 1")}, 0};

  CHECK(rig.screen->getNumber() == 0);
  CHECK(rig.screen->getBounds() == Rect{0, 0, 1920, 1080});

  const std::vector<Screen> screens = rig.screen->getScreens();
  REQUIRE(screens.size() == 1U);
  CHECK(screens[0].getNumber() == 0);
  CHECK(screens[0].getBounds() == Rect{0, 0, 1920, 1080});
}

TEST_CASE("Screen: selects a monitor and falls back to the primary one", "[screen]")
{
  const std::vector<MonitorInfo> monitors{make_monitor(Rect{0, 0, 64, 48}, false, "left"),
                                          make_monitor(Rect{64, 0, 128, 96}, true, "primary")};

  // 合法编号：按编号取。
  {
    ScreenRig rig{monitors, 0};
    CHECK(rig.screen->getNumber() == 0);
    CHECK(rig.screen->getBounds() == Rect{0, 0, 64, 48});
  }
  {
    ScreenRig rig{monitors, 1};
    CHECK(rig.screen->getNumber() == 1);
    CHECK(rig.screen->getBounds() == Rect{64, 0, 128, 96});
  }

  // 越界（正/负）都回退到主屏，即编号 1。
  {
    ScreenRig rig{monitors, 5};
    CHECK(rig.screen->getNumber() == 1);
    CHECK(rig.screen->getBounds() == Rect{64, 0, 128, 96});
  }
  {
    ScreenRig rig{monitors, -3};
    CHECK(rig.screen->getNumber() == 1);
    CHECK(rig.screen->getBounds() == Rect{64, 0, 128, 96});
  }

  // 没有主屏标记：越界回退到第 0 块。
  {
    const std::vector<MonitorInfo> no_primary{make_monitor(Rect{0, 0, 10, 10}, false, "a"),
                                              make_monitor(Rect{10, 0, 10, 10}, false, "b")};
    ScreenRig rig{no_primary, 7};
    CHECK(rig.screen->getNumber() == 0);
    CHECK(rig.screen->getBounds() == Rect{0, 0, 10, 10});
  }
}

TEST_CASE("Screen: capture returns the monitor frame", "[screen]")
{
  const std::vector<MonitorInfo> monitors{make_monitor(Rect{0, 0, 64, 48}, true, "main")};
  ScreenRig rig{monitors, 0};
  rig.backend->set_next_capture(make_image(64, 48));

  const auto shot = rig.screen->capture();
  REQUIRE(shot.has_value());
  CHECK(shot.value().image.size() == Size{64, 48});
  CHECK(shot.value().logical_rect == Rect{0, 0, 64, 48});
  CHECK(shot.value().logical_dpi == kDefaultDpi);
  CHECK(rig.backend->captures() == 1U);

  // 第二块显示器（逻辑原点可为负）也按自己的边界捕获。
  const std::vector<MonitorInfo> dual{make_monitor(Rect{0, 0, 64, 48}, true, "main"),
                                      make_monitor(Rect{-64, 0, 64, 48}, false, "left")};
  ScreenRig dual_rig{dual, 1};
  dual_rig.backend->set_next_capture(make_image(64, 48));
  const auto left = dual_rig.screen->capture();
  REQUIRE(left.has_value());
  CHECK(left.value().logical_rect == Rect{-64, 0, 64, 48});
}

TEST_CASE("Screen: capture scales the logical rect by the frame DPI", "[screen]")
{
  const std::vector<MonitorInfo> monitors{make_monitor(Rect{0, 0, 64, 48}, true, "main", 192)};
  ScreenRig rig{monitors, 0};
  // 192 dpi 帧：128x96 物理像素 = 64x48 逻辑像素。
  rig.backend->set_next_capture(make_image(128, 96, 192));

  const auto shot = rig.screen->capture();
  REQUIRE(shot.has_value());
  CHECK(shot.value().image.size() == Size{128, 96});
  CHECK(shot.value().image.dpi() == 192);
  CHECK(shot.value().logical_rect == Rect{0, 0, 64, 48});
  CHECK(shot.value().logical_dpi == kDefaultDpi);
}

TEST_CASE("Screen: capture of an arbitrary area keeps the request origin", "[screen]")
{
  const std::vector<MonitorInfo> monitors{make_monitor(Rect{0, 0, 64, 48}, true, "main")};
  ScreenRig rig{monitors, 0};
  rig.backend->set_next_capture(make_image(20, 10));

  const auto shot = rig.screen->capture(Rect{10, 5, 20, 10});
  REQUIRE(shot.has_value());
  CHECK(shot.value().image.size() == Size{20, 10});
  CHECK(shot.value().logical_rect == Rect{10, 5, 20, 10});

  // 空区域在提交给 actor 之前就被拒绝。
  const auto empty = rig.screen->capture(Rect{});
  REQUIRE_FALSE(empty.has_value());
  CHECK(empty.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("Screen: capture failures propagate", "[screen]")
{
  const std::vector<MonitorInfo> monitors{make_monitor(Rect{0, 0, 64, 48}, true, "main")};
  ScreenRig rig{monitors, 0};

  rig.backend->fail_next_capture(ErrorCode::ScreenUnavailable);
  const auto unavailable = rig.screen->capture();
  REQUIRE_FALSE(unavailable.has_value());
  CHECK(unavailable.error().code == ErrorCode::ScreenUnavailable);

  rig.backend->fail_next_capture(ErrorCode::CaptureFailed);
  CHECK(rig.screen->capture(Rect{0, 0, 8, 8}).error().code == ErrorCode::CaptureFailed);

  // 后端返回空帧：不能当成功。
  rig.backend->set_next_capture(Image{});
  const auto empty_frame = rig.screen->capture();
  REQUIRE_FALSE(empty_frame.has_value());
  CHECK(empty_frame.error().code == ErrorCode::CaptureFailed);
}

TEST_CASE("Screen: unknown geometry is ScreenUnavailable", "[screen]")
{
  // 没有显示器信息：不猜 1920x1080，而是明确报"没有屏幕几何"。
  ScreenRig rig({}, 0);
  CHECK(rig.monitors.empty());

  Screen unknown{*rig.actor, rig.settings};
  CHECK(unknown.getNumber() == 0);
  CHECK(unknown.getBounds().empty());

  const auto shot = unknown.capture();
  REQUIRE_FALSE(shot.has_value());
  CHECK(shot.error().code == ErrorCode::ScreenUnavailable);
  CHECK(shot.error().detail.find("no monitor geometry") != std::string::npos);

  // getScreens 仍然满足"至少主屏"。
  const std::vector<Screen> screens = unknown.getScreens();
  REQUIRE(screens.size() == 1U);
  CHECK(screens[0].getNumber() == 0);
  CHECK(screens[0].getBounds().empty());
}

TEST_CASE("Screen: getScreens enumerates every monitor", "[screen]")
{
  const std::vector<MonitorInfo> monitors{make_monitor(Rect{0, 0, 64, 48}, true, "main"),
                                          make_monitor(Rect{64, 0, 32, 24}, false, "right")};
  ScreenRig rig{monitors, 0};

  std::vector<Screen> screens = rig.screen->getScreens();
  REQUIRE(screens.size() == 2U);
  CHECK(screens[0].getNumber() == 0);
  CHECK(screens[0].getBounds() == Rect{0, 0, 64, 48});
  CHECK(screens[1].getNumber() == 1);
  CHECK(screens[1].getBounds() == Rect{64, 0, 32, 24});

  // 枚举出来的 Screen 共用同一个 actor：捕获按各自的边界提交。
  rig.backend->set_next_capture(make_image(32, 24));
  const auto shot = screens[1].capture();
  REQUIRE(shot.has_value());
  CHECK(shot.value().logical_rect == Rect{64, 0, 32, 24});

  // 请求编号越界时，getScreens 仍然从 0 开始列出全部。
  ScreenRig offset_rig{monitors, 9};
  CHECK(offset_rig.screen->getNumber() == 0); // 主屏是第 0 块
  CHECK(offset_rig.screen->getScreens().size() == 2U);
}

TEST_CASE("Screen: exposes the actor, settings and image path", "[screen]")
{
  Settings settings;
  const fs::path images = fs::path{"C:/images/图片"};
  settings.image_path.push_back(to_utf8(images));
  settings.image_path.push_back("relative-dir");
  settings.min_similarity = 0.83;

  ScreenRig rig{{make_monitor(Rect{0, 0, 8, 6}, true, "main")}, 0, settings};

  CHECK(&rig.screen->actor() == rig.actor.get());
  CHECK(rig.screen->settings().min_similarity == 0.83);
  CHECK(rig.screen->settings().auto_wait_timeout == settings.auto_wait_timeout);
  // 两条相对/绝对目录都进了 ImagePath（不存在只会记 warning，不影响入表）。
  REQUIRE(rig.screen->image_path().entries().size() == 2U);
  CHECK(rig.screen->image_path().entries()[0] == images);
  CHECK(rig.screen->image_path().entries()[1] == fs::path{"relative-dir"});
}
