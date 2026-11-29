/**
 * @file  cli_app.cpp
 * @brief Step 12 CLI：CLI11 子命令 + 文件源/实时两条执行路径。
 *
 * 设计要点：
 * - **两条路径**：`find`/`click` 带 `--source` 时只读文件（`Image::from_file` +
 *   `Finder`），完全不创建平台对象，因此可在无桌面的 CI 里跑；不带 `--source` 时走
 *   实时路径（`create_platform()` → `monitors()` → `AutomationActor` → `Screen` →
 *   `Region`），与 Step 17 IDE 的装配顺序一致。
 * - **退出码**：0 成功；1 未找到/超时/运行失败；2 用法/参数/IO。文件源读不到或
 *   解码失败属于 IO，按 2 处理；实时捕获失败按 1 处理。
 * - **输出**：文本模式固定为 `match x y w h score`、`click x y`、`type x y`、
 *   `scroll x y delta`；`--json` 用 nlohmann 序列化，字段顺序通过
 *   `ordered_json` 固定，便于脚本解析。
 * - **输入时序**：`click`/`type`/`scroll` 共享八个 `--*-ms` 选项（0–5000，缺省沿用
 *   Settings 的默认值）；`click` 覆盖鼠标四段时序，`type` 额外覆盖按键/逐字符，
 *   `scroll` 覆盖滚动前等待。非法值在 CLI11 解析阶段就退出 2。
 * - **`--backend`**：隐藏选项，只把值写进 `VISIPILOT_BACKEND` 后交给
 *   `platform::create_platform()`；工厂仍是唯一决定实现的地方。
 *
 * 与 docs/07 Step 12 的偏离：`capture` 的 JSON 使用 `capture` 对象（含 path/rect/dpi），
 * `click` 额外给出 `target` 与 `injected`；`run` 的占位失败码用 CLI 自己的
 * `NotAvailable`，因为核心 `ErrorCode` 没有"未来步骤"这一项。详细清单见 Step 12 报告。
 */

#include "cli/cli_app.h"
#include "cli/python_process.h"

#include <algorithm>
#include <process.h>
#include <windows.h>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>
#ifdef VISIPILOT_HAS_OPENCV
#include <opencv2/core.hpp>
#endif

#include "core/automation.h"
#include "core/errors.h"
#include "core/examples.h"
#include "core/finder.h"
#include "core/geometry.h"
#include "core/image.h"
#include "core/match.h"
#include "core/pattern.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_template.h"
#include "core/region.h"
#include "core/result.h"
#include "core/screen.h"
#include "core/screen_image.h"
#include "core/settings.h"
#include "visipilot/core/version.h"
#include "platform/backend.h"
#include "platform/factory.h"
#include "platform/fake/fake_backend.h"

namespace visipilot::cli
{
namespace
{

namespace fs = std::filesystem;

using Json = nlohmann::ordered_json;
using platform::MouseButton;

/// 成功退出码。
constexpr int kExitSuccess = 0;

/// 未找到 / 运行期失败。
constexpr int kExitFailure = 1;

/// 用法 / 参数 / IO。
constexpr int kExitUsage = 2;

/// 默认等待秒数（`visipilot wait --timeout`）。
constexpr double kDefaultWaitTimeout = 5.0;

// ------------------------------------------------------------------ 参数与路径

/**
 * @brief 参数列表里是否出现某个开关（用于 CLI11 解析失败前判断 `--json`）。
 * @param arguments 不含程序名的参数。
 * @param flag      要查找的开关文本。
 */
bool has_flag(const std::vector<std::string>& arguments, std::string_view flag)
{
  const auto end = std::find(arguments.begin(), arguments.end(), "--");
  return std::any_of(arguments.begin(), end, [flag](const std::string& argument)
                     { return std::string_view{argument} == flag; });
}

/**
 * @brief 版本横幅：`visipilot 0.1.0 (step 12)`。
 */
std::string version_banner()
{
  return "visipilot " + std::string{version_string()} + " (" + std::string{version_stage()} + ")";
}

/**
 * @brief 把 CLI11 给的 UTF-8 文本转成 `std::filesystem::path`。
 *
 * Windows 上直接 `path{std::string}` 会按 ANSI 代码页解释，中文路径会坏；这里统一
 * 经 `std::u8string` 构造，走宽字符 API。
 */
fs::path path_from_utf8(std::string_view text)
{
  const auto* begin = reinterpret_cast<const char8_t*>(text.data());
  return fs::path{std::u8string{begin, begin + text.size()}};
}

/**
 * @brief `std::filesystem::path` 转 UTF-8（JSON 与文本输出共用）。
 */
std::string path_to_utf8(const fs::path& path)
{
  const std::u8string text = path.u8string();
  return std::string{reinterpret_cast<const char*>(text.data()), text.size()};
}

/**
 * @brief 解析 `x,y,w,h`；要求四个整数、三个逗号、正宽高、无尾随字符。
 * @param text 输入文本。
 * @param rect 成功时写入解析结果。
 * @return 解析成功返回 true。
 */
bool parse_region(std::string_view text, Rect& rect)
{
  std::istringstream stream{std::string{text}};
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
  char first = 0;
  char second = 0;
  char third = 0;
  if (!(stream >> x >> first >> y >> second >> w >> third >> h))
  {
    return false;
  }
  if (first != ',' || second != ',' || third != ',')
  {
    return false;
  }
  std::string trailing;
  if (stream >> trailing)
  {
    return false;
  }
  if (w <= 0 || h <= 0 || x > std::numeric_limits<int>::max() - w ||
      y > std::numeric_limits<int>::max() - h)
  {
    return false;
  }
  rect = Rect{x, y, w, h};
  return true;
}

/**
 * @brief `--image` / `--source` 的 CLI11 校验器：按 UTF-8 路径检查普通文件。
 *
 * 不用 `CLI::ExistingFile`：它内部用 `stat()` 处理窄字符串，Windows 上无法正确打开
 * 中文路径。这里转成 `fs::path` 后再查，平台差异留在核心的路径类型里。
 */
CLI::Validator existing_file_validator()
{
  return CLI::Validator{[](std::string& value) -> std::string
                        {
                          std::error_code error;
                          const fs::path path = path_from_utf8(value);
                          if (!fs::exists(path, error))
                          {
                            return "file does not exist: " + value;
                          }
                          if (!fs::is_regular_file(path, error))
                          {
                            return "path is not a regular file: " + value;
                          }
                          return {};
                        },
                        "FILE"};
}

/**
 * @brief `--algorithm` 的 CLI11 校验器：与核心的 `from_string` 共用同一套拼写。
 *
 * 接受 auto/automatic、sqdiff、ccorr、ccoeff 及带 `_normed` 后缀的形式（大小写不敏感）。
 * 非法值在这里就变成 CLI11 的 ValidationError，最终以退出码 2 收场（--json 时输出
 * `InvalidArgument` 的 JSON），不会走到 Finder 的静默回退。
 */
CLI::Validator algorithm_validator()
{
  return CLI::Validator{[](std::string& value) -> std::string
                        {
                          if (!from_string(value).has_value())
                          {
                            return "invalid algorithm '" + value +
                                   "' (expected sqdiff, ccorr, ccoeff, gray, edge or chroma)";
                          }
                          return {};
                        },
                        "ALGORITHM"};
}

/**
 * @brief 解析可选的 `--region` 文本。
 * @param text 空串表示未指定。
 * @return 空 optional 表示未指定；非法文本返回 `InvalidArgument`。
 */
Result<std::optional<Rect>> parse_region_option(const std::string& text)
{
  if (text.empty())
  {
    return std::optional<Rect>{};
  }
  Rect rect{};
  if (!parse_region(text, rect))
  {
    return Error{ErrorCode::InvalidArgument, "invalid --region '" + text + "' (expected x,y,w,h with positive dimensions and 32-bit bounds)"};
  }
  return std::optional<Rect>{rect};
}

// ------------------------------------------------------------------ 输出辅助

/// 分数输出保留 4 位小数，避免文本输出随平台浮点格式变化。
std::string format_score(double score)
{
  std::ostringstream text;
  text << std::fixed << std::setprecision(4) << score;
  return text.str();
}

/// JSON 里的分数同样收敛到 4 位，保证跨运行稳定。
double rounded_score(double score)
{
  return std::round(score * 10000.0) / 10000.0;
}

/// 构造 `{"x":..,"y":..,"w":..,"h":..,"score":..}`。
Json match_json(const Match& match)
{
  Json value = Json::object();
  value["x"] = match.rect.x;
  value["y"] = match.rect.y;
  value["w"] = match.rect.w;
  value["h"] = match.rect.h;
  value["score"] = rounded_score(match.score);
  return value;
}

/// 构造固定失败对象 `{"ok":false,"error":{"code":..,"detail":..}}`。
Json error_body(std::string_view code, std::string_view detail)
{
  Json payload = Json::object();
  payload["code"] = std::string{code};
  payload["detail"] = std::string{detail};
  Json body = Json::object();
  body["ok"] = false;
  body["error"] = std::move(payload);
  return body;
}

/**
 * @brief 错误码到退出码的映射（docs/03-architecture.md §8）。
 * @param code 核心错误码。
 * @return 0 不会出现；参数/IO 类返回 2，其余运行期失败返回 1。
 */
int exit_code_for(ErrorCode code)
{
  switch (code)
  {
  case ErrorCode::InvalidArgument:
  case ErrorCode::TemplateInvalid:
  case ErrorCode::ImageDecodeFailed:
  case ErrorCode::PermissionDenied:
    return kExitUsage;
  default:
    return kExitFailure;
  }
}

/**
 * @brief 输出失败：JSON 写 `out`，文本诊断写 `err`。
 * @return 对应退出码。
 */
int report_error(const Error& error, bool json, std::ostream& out, std::ostream& err)
{
  if (json)
  {
    out << error_body(to_string(error.code), error.detail)
               .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)
        << '\n';
  }
  else
  {
    err << "visipilot: " << to_string(error.code) << ": " << error.detail << '\n';
  }
  return exit_code_for(error.code);
}

/// 用法/参数错误的快捷入口。
int report_usage_error(std::string detail, bool json, std::ostream& out, std::ostream& err)
{
  return report_error(Error{ErrorCode::InvalidArgument, std::move(detail)}, json, out, err);
}

bool g_timings = false;

double elapsed_ms(std::chrono::steady_clock::time_point start)
{
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
      .count();
}

void append_timing(Json& body, double milliseconds)
{
  if (g_timings && milliseconds >= 0.0)
  {
    body["timings"] = Json{{"total_ms", milliseconds}};
  }
}

/// 成功查找结果：文本 `match x y w h score`，JSON 见文件头。
void print_match(const Match& match, bool json, std::ostream& out, double milliseconds = -1.0)
{
  if (json)
  {
    Json body = Json::object();
    body["ok"] = true;
    body["match"] = match_json(match);
    append_timing(body, milliseconds);
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    return;
  }
  out << "match " << match.rect.x << ' ' << match.rect.y << ' ' << match.rect.w << ' '
      << match.rect.h << ' ' << format_score(match.score);
  if (g_timings && milliseconds >= 0.0)
  {
    out << " time " << std::fixed << std::setprecision(1) << milliseconds << "ms";
  }
  out << '\n';
}

/// 点击成功结果：文本只打印目标中心；JSON 带 match + target + injected。
void print_click(const Match& match, Point target, bool injected, bool json, std::ostream& out,
                 double milliseconds = -1.0)
{
  if (json)
  {
    Json target_json = Json::object();
    target_json["x"] = target.x;
    target_json["y"] = target.y;
    Json body = Json::object();
    body["ok"] = true;
    body["match"] = match_json(match);
    body["target"] = std::move(target_json);
    body["injected"] = injected;
    append_timing(body, milliseconds);
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    return;
  }
  out << "click " << target.x << ' ' << target.y;
  if (g_timings && milliseconds >= 0.0)
  {
    out << " time " << std::fixed << std::setprecision(1) << milliseconds << "ms";
  }
  out << '\n';
}

/// 输入成功结果：文本打印目标中心；JSON 带 match + target + injected + text。
void print_type(const Match& match, Point target, const std::string& text, bool json,
                std::ostream& out)
{
  if (json)
  {
    Json target_json = Json::object();
    target_json["x"] = target.x;
    target_json["y"] = target.y;
    Json body = Json::object();
    body["ok"] = true;
    body["match"] = match_json(match);
    body["target"] = std::move(target_json);
    body["injected"] = true;
    body["text"] = text;
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    return;
  }
  out << "type " << target.x << ' ' << target.y << '\n';
}

/// 滚动成功结果：文本打印目标中心与格数；JSON 带 match + target + delta。
void print_scroll(const Match& match, Point target, int delta, bool json, std::ostream& out)
{
  if (json)
  {
    Json target_json = Json::object();
    target_json["x"] = target.x;
    target_json["y"] = target.y;
    Json body = Json::object();
    body["ok"] = true;
    body["match"] = match_json(match);
    body["target"] = std::move(target_json);
    body["injected"] = true;
    body["delta"] = delta;
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    return;
  }
  out << "scroll " << target.x << ' ' << target.y << ' ' << delta << '\n';
}

/// 截图成功结果：文本打印路径/尺寸/DPI，JSON 带完整逻辑矩形。
void print_capture(const fs::path& path, const ScreenImage& captured, bool json, std::ostream& out)
{
  const std::string text_path = path_to_utf8(path);
  if (json)
  {
    Json capture = Json::object();
    capture["path"] = text_path;
    capture["x"] = captured.logical_rect.x;
    capture["y"] = captured.logical_rect.y;
    capture["w"] = captured.logical_rect.w;
    capture["h"] = captured.logical_rect.h;
    capture["dpi"] = captured.image.dpi();
    Json body = Json::object();
    body["ok"] = true;
    body["capture"] = std::move(capture);
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    return;
  }
  out << "captured " << text_path << ' ' << captured.size().w << 'x' << captured.size().h
      << " dpi=" << captured.image.dpi() << '\n';
}

// ------------------------------------------------------------------ 查找与平台装配

/// 八个毫秒级时序参数；-1 表示"未指定，沿用 Settings 默认值"。
struct TimingOptions
{
  int mouse_move_delay_ms = -1;
  int mouse_click_hold_ms = -1;
  int mouse_double_click_interval_ms = -1;
  int mouse_post_click_delay_ms = -1;
  int key_press_duration_ms = -1;
  int key_interval_ms = -1;
  int text_typing_interval_ms = -1;
  int scroll_delay_ms = -1;
};

/**
 * @brief 把命令行给的时序覆盖到 Settings；未指定（-1）的字段保持不变。
 * @param settings 目标设置。
 * @param options  命令行时序参数。
 */
void apply_timing_options(Settings& settings, const TimingOptions& options)
{
  const auto apply = [](int value, int& field)
  {
    if (value >= 0)
    {
      field = value;
    }
  };
  apply(options.mouse_move_delay_ms, settings.mouse_move_delay_ms);
  apply(options.mouse_click_hold_ms, settings.mouse_click_hold_ms);
  apply(options.mouse_double_click_interval_ms, settings.mouse_double_click_interval_ms);
  apply(options.mouse_post_click_delay_ms, settings.mouse_post_click_delay_ms);
  apply(options.key_press_duration_ms, settings.key_press_duration_ms);
  apply(options.key_interval_ms, settings.key_interval_ms);
  apply(options.text_typing_interval_ms, settings.text_typing_interval_ms);
  apply(options.scroll_delay_ms, settings.scroll_delay_ms);
}

/**
 * @brief 给一个子命令挂上八个时序选项（`--help` 会连同说明一起列出）。
 *
 * 取值统一由 CLI11 的 `Range(0, 5000)` 校验：非法值在解析阶段就是 ValidationError，
 * 最终退出码 2，绝不会带着越界时长进入自动化线程。
 *
 * @param command 子命令。
 * @param options 参数落点。
 */
void add_timing_options(CLI::App* command, TimingOptions& options)
{
  command
      ->add_option("--move-delay-ms", options.mouse_move_delay_ms,
                   "Wait before moving the mouse, in ms (0-5000)")
      ->check(CLI::Range(0, 5000));
  command
      ->add_option("--click-hold-ms", options.mouse_click_hold_ms,
                   "Time between mouse down and up, in ms (0-5000)")
      ->check(CLI::Range(0, 5000));
  command
      ->add_option("--double-click-ms", options.mouse_double_click_interval_ms,
                   "Interval between the two presses of a double click, in ms (0-5000)")
      ->check(CLI::Range(0, 5000));
  command
      ->add_option("--post-click-ms", options.mouse_post_click_delay_ms,
                   "Wait after a click, in ms (0-5000)")
      ->check(CLI::Range(0, 5000));
  command
      ->add_option("--key-press-ms", options.key_press_duration_ms,
                   "Time between key down and key up, in ms (0-5000)")
      ->check(CLI::Range(0, 5000));
  command
      ->add_option("--key-interval-ms", options.key_interval_ms,
                   "Interval between consecutive keys, in ms (0-5000)")
      ->check(CLI::Range(0, 5000));
  command
      ->add_option("--text-interval-ms", options.text_typing_interval_ms,
                   "Interval between typed characters, in ms (0-5000)")
      ->check(CLI::Range(0, 5000));
  command
      ->add_option("--scroll-delay-ms", options.scroll_delay_ms,
                   "Wait before scrolling, in ms (0-5000)")
      ->check(CLI::Range(0, 5000));
}

/// 用 `Settings::min_similarity` 携带 CLI 阈值，并应用命令行时序覆盖。
Settings make_settings(double similarity, const TimingOptions& timing)
{
  Settings settings;
  settings.min_similarity = similarity;
  apply_timing_options(settings, timing);
  return settings;
}

/**
 * @brief 读模板文件并构造 Pattern；空图按 TemplateInvalid 处理。
 * @param image_path 模板文件路径。
 * @param similarity 接受阈值。
 * @param algorithm  `--algorithm` 文本；CLI11 已校验，这里仍防御性解析一次，
 *                   非法值报 `InvalidArgument` 而不是回退到 automatic。
 */
Result<Pattern> load_pattern(const std::string& image_path, double similarity,
                             const std::string& algorithm)
{
  const std::optional<MatchAlgorithm> parsed = from_string(algorithm);
  if (!parsed.has_value())
  {
    return Error{ErrorCode::InvalidArgument,
                 "invalid algorithm '" + algorithm + "' (expected sqdiff, ccorr, ccoeff, gray, edge or chroma)"};
  }
  Result<Image> image = Image::from_file(path_from_utf8(image_path));
  if (!image)
  {
    return image.error();
  }
  Pattern pattern{std::move(image).value(), similarity};
  pattern.algorithm = *parsed;
  return pattern;
}

/**
 * @brief 在固定源图上查找模板；可选区域先裁剪，命中坐标再平移回源图坐标。
 * @param source  源图。
 * @param pattern 模板。
 * @param region  搜索区域（源图像素坐标）；空表示整图。
 * @return 命中或错误；区域与源图无交集返回 `InvalidArgument`。
 */
Result<Match> find_in_image(const Image& source, const Pattern& pattern,
                            const std::optional<Rect>& region)
{
  const Rect full{0, 0, source.size().w, source.size().h};
  const Rect search_rect = region.has_value() ? region->intersect(full) : full;
  if (search_rect.empty())
  {
    return Error{ErrorCode::InvalidArgument, "search region does not intersect the source image"};
  }

  const Image search = source.crop(search_rect);
  Finder finder{search};
  Result<std::vector<Match>> found = finder.find(pattern);
  if (!found)
  {
    return found.error();
  }

  Match match = found.value().front();
  match.rect.x += search_rect.x;
  match.rect.y += search_rect.y;
  return match;
}

/**
 * @brief 实时路径的宿主对象：actor 必须比 Screen 活得久，因此把两者放在同一个对象里。
 *
 * `AutomationActor` 不可拷贝/移动，`Screen` 持有它的引用；用 `unique_ptr<LiveDesktop>`
 * 把"先取 monitors、再把 Platform move 进 actor"的装配顺序封装一次。
 */
struct LiveDesktop
{
  AutomationActor actor;
  Screen screen;

  LiveDesktop(platform::Platform platform, Settings settings,
              std::vector<platform::MonitorInfo> monitors)
      : actor(std::move(platform), command_timeout_for(input_timing_from(settings))),
        screen(actor, std::move(settings), std::move(monitors))
  {
  }
};

/// 创建实时桌面；失败时原样返回工厂错误（`VISIPILOT_BACKEND` 非法等）。
///
/// `fake_capture` 是隐藏的测试注入点：只有 fake 后端接受它，把一张文件画面放进
/// `FakeScreenBackend`，让 CLI 的实时成功路径（find/click/wait/capture）能在无桌面
/// 环境里被测试。真实后端传非空值直接报 `InvalidArgument`，不会静默忽略。
Result<std::unique_ptr<LiveDesktop>> create_live_desktop(const Settings& settings,
                                                         const std::string& fake_capture)
{
  Result<platform::Platform> platform = platform::create_platform();
  if (!platform)
  {
    return platform.error();
  }

  if (!fake_capture.empty())
  {
    auto* fake = dynamic_cast<platform::FakeScreenBackend*>(platform.value().screen.get());
    if (fake == nullptr)
    {
      return Error{ErrorCode::InvalidArgument,
                   "--fake-capture requires the fake backend (--backend fake)"};
    }
    Result<Image> image = Image::from_file(path_from_utf8(fake_capture));
    if (!image)
    {
      return image.error();
    }
    fake->set_next_capture(std::move(image).value());
  }

  std::vector<platform::MonitorInfo> monitors = platform.value().screen->monitors();
  return std::make_unique<LiveDesktop>(std::move(platform).value(), settings, std::move(monitors));
}

/// `--button` 文本转平台枚举；CLI11 已校验取值。
MouseButton to_mouse_button(const std::string& value)
{
  if (value == "right")
  {
    return MouseButton::right;
  }
  if (value == "middle")
  {
    return MouseButton::middle;
  }
  return MouseButton::left;
}

/**
 * @brief 在命中中心点击。
 *
 * 左键单击/双击与右键单击优先走 Region 的公开方法（Step 11 契约的一部分）；右键双击、
 * 中键没有对应 Region 方法，走 actor 的通用 `click(point, button, count)`，坐标仍是
 * 逻辑像素，跨进程锁仍由 actor 持有。
 */
Result<void> perform_click(Screen& screen, Region& region, const Match& match, MouseButton button,
                           int count)
{
  switch (button)
  {
  case MouseButton::left:
    if (count == 2)
    {
      return region.doubleClick(match);
    }
    return region.click(match);
  case MouseButton::right:
    if (count == 1)
    {
      return region.rightClick(match);
    }
    break;
  case MouseButton::middle:
    break;
  }
  return screen.actor().click(match.rect.center(), button, count);
}

// ------------------------------------------------------------------ 子命令参数

/// `find` 的参数。
struct FindOptions
{
  bool compare = false;
  bool exact = false;
  std::string image;
  std::string source;
  std::string region;
  std::string algorithm = "auto";
  double similarity = kDefaultSimilarity;
  int retries = 0;
  int retry_interval_ms = 100;
  bool json = false;
};

/// `run` 的参数：通过当前 Python 解释器执行 visipilot.runner。
struct RunOptions
{
  std::string script;
  std::vector<std::string> args;
  std::string python;
  std::string log_file;
  bool json = false;
};

/// @brief `click` 的参数。
struct ClickOptions
{
  std::string image;
  std::string source;
  std::string region;
  std::string button = "left";
  std::string algorithm = "auto";
  double similarity = kDefaultSimilarity;
  int count = 1;
  int retries = 0;
  int retry_interval_ms = 100;
  TimingOptions timing;
  bool dry_run = false;
  bool json = false;
};

/// `type` 的参数。
struct TypeOptions
{
  std::string image;
  std::string region;
  std::string algorithm = "auto";
  std::string text;
  double similarity = kDefaultSimilarity;
  TimingOptions timing;
  bool json = false;
};

/// `scroll` 的参数。
struct ScrollOptions
{
  std::string image;
  std::string region;
  std::string algorithm = "auto";
  double similarity = kDefaultSimilarity;
  int delta = 1;
  TimingOptions timing;
  bool json = false;
};

/// `wait` 的参数。
struct WaitOptions
{
  std::string image;
  std::string region;
  std::string algorithm = "auto";
  double similarity = kDefaultSimilarity;
  double timeout = kDefaultWaitTimeout;
  bool json = false;
};

/// `capture` 的参数。
struct CaptureOptions
{
  std::string out;
  std::string region;
  bool json = false;
};

// ------------------------------------------------------------------ 子命令实现

int command_find(const FindOptions& options, bool json, const std::string& fake_capture,
                 std::ostream& out, std::ostream& err)
{
  const auto started = std::chrono::steady_clock::now();
  Result<std::optional<Rect>> region = parse_region_option(options.region);
  if (!region)
  {
    return report_error(region.error(), json, out, err);
  }

  Result<Pattern> pattern = load_pattern(options.image, options.similarity, options.algorithm);
  if (!pattern)
  {
    return report_error(pattern.error(), json, out, err);
  }
  pattern.value().exact = options.exact;

  if (options.compare)
  {
    if (options.source.empty()) return report_usage_error("--compare requires --source", json, out, err);
    auto frame = Image::from_file(path_from_utf8(options.source));
    if (!frame) return report_error(frame.error(), json, out, err);
    Json results = Json::array();
    for (const auto method : k_all_match_algorithms)
    {
      if (method == MatchAlgorithm::automatic) continue;
      pattern.value().algorithm = method;
      const auto begin = std::chrono::steady_clock::now();
      const auto match = find_in_image(frame.value(), pattern.value(), region.value());
      Json row{{"algorithm", std::string(to_string(method))}, {"elapsed_ms", elapsed_ms(begin)},
               {"found", match.has_value()}};
      if (match)
      {
        row["score"] = match.value().score;
        row["x"] = match.value().rect.x;
        row["y"] = match.value().rect.y;
      }
      else row["detail"] = match.error().detail;
      if (!json) out << row.dump() << '\n';
      results.push_back(std::move(row));
    }
    if (json) out << Json{{"ok", true}, {"results", std::move(results)}}.dump() << '\n';
    return kExitSuccess;
  }
  Result<Match> match = [&]() -> Result<Match>
  {
    if (!options.source.empty())
    {
      Result<Image> source = Image::from_file(path_from_utf8(options.source));
      if (!source)
      {
        return source.error();
      }
      return find_in_image(source.value(), pattern.value(), region.value());
    }

    Result<std::unique_ptr<LiveDesktop>> live =
        create_live_desktop(make_settings(options.similarity, TimingOptions{}), fake_capture);
    if (!live)
    {
      return live.error();
    }
    Screen& screen = live.value()->screen;
    const Rect bounds = region.value().value_or(screen.getBounds());
    Region search_region{screen, bounds};
    Result<Match> found = search_region.find(pattern.value());
    for (int attempt = 0; !found && attempt < options.retries; ++attempt)
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(options.retry_interval_ms));
      found = search_region.find(pattern.value());
    }
    return found;
  }();

  if (!match)
  {
    return report_error(match.error(), json, out, err);
  }
  print_match(match.value(), json, out, elapsed_ms(started));
  return kExitSuccess;
}

int command_click(const ClickOptions& options, bool json, const std::string& fake_capture,
                  std::ostream& out, std::ostream& err)
{
  const auto started = std::chrono::steady_clock::now();
  Result<std::optional<Rect>> region = parse_region_option(options.region);
  if (!region)
  {
    return report_error(region.error(), json, out, err);
  }

  Result<Pattern> pattern = load_pattern(options.image, options.similarity, options.algorithm);
  if (!pattern)
  {
    return report_error(pattern.error(), json, out, err);
  }

  const MouseButton button = to_mouse_button(options.button);

  if (!options.source.empty())
  {
    Result<Image> source = Image::from_file(path_from_utf8(options.source));
    if (!source)
    {
      return report_error(source.error(), json, out, err);
    }
    Result<Match> match = find_in_image(source.value(), pattern.value(), region.value());
    if (!match)
    {
      return report_error(match.error(), json, out, err);
    }
    // 文件源没有可注入的桌面：只回显目标中心，供预览/测试使用。
    print_click(match.value(), match.value().rect.center(), false, json, out,
                elapsed_ms(started));
    return kExitSuccess;
  }

  Result<std::unique_ptr<LiveDesktop>> live =
      create_live_desktop(make_settings(options.similarity, options.timing), fake_capture);
  if (!live)
  {
    return report_error(live.error(), json, out, err);
  }
  Screen& screen = live.value()->screen;
  const Rect bounds = region.value().value_or(screen.getBounds());

  Region search_region{screen, bounds};
  Result<Match> match = search_region.find(pattern.value());
  for (int attempt = 0; !match && attempt < options.retries; ++attempt)
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(options.retry_interval_ms));
    match = search_region.find(pattern.value());
  }
  if (!match)
  {
    return report_error(match.error(), json, out, err);
  }

  if (options.dry_run)
  {
    print_click(match.value(), match.value().rect.center(), false, json, out,
                elapsed_ms(started));
    return kExitSuccess;
  }
  Result<void> clicked = perform_click(screen, search_region, match.value(), button, options.count);
  if (!clicked)
  {
    return report_error(clicked.error(), json, out, err);
  }
  print_click(match.value(), match.value().rect.center(), true, json, out, elapsed_ms(started));
  return kExitSuccess;
}

int command_type(const TypeOptions& options, bool json, const std::string& fake_capture,
                 std::ostream& out, std::ostream& err)
{
  Result<std::optional<Rect>> region = parse_region_option(options.region);
  if (!region)
  {
    return report_error(region.error(), json, out, err);
  }

  Result<Pattern> pattern = load_pattern(options.image, options.similarity, options.algorithm);
  if (!pattern)
  {
    return report_error(pattern.error(), json, out, err);
  }

  Result<std::unique_ptr<LiveDesktop>> live =
      create_live_desktop(make_settings(options.similarity, options.timing), fake_capture);
  if (!live)
  {
    return report_error(live.error(), json, out, err);
  }
  Screen& screen = live.value()->screen;
  const Rect bounds = region.value().value_or(screen.getBounds());

  Region search_region{screen, bounds};
  Result<Match> match = search_region.find(pattern.value());
  if (!match)
  {
    return report_error(match.error(), json, out, err);
  }

  // Region::type 先按点击时序单击命中中心，再逐字符输入（时序由 actor 注入）。
  Result<void> typed = search_region.type(match.value(), options.text);
  if (!typed)
  {
    return report_error(typed.error(), json, out, err);
  }
  print_type(match.value(), match.value().rect.center(), options.text, json, out);
  return kExitSuccess;
}

int command_scroll(const ScrollOptions& options, bool json, const std::string& fake_capture,
                   std::ostream& out, std::ostream& err)
{
  Result<std::optional<Rect>> region = parse_region_option(options.region);
  if (!region)
  {
    return report_error(region.error(), json, out, err);
  }

  Result<Pattern> pattern = load_pattern(options.image, options.similarity, options.algorithm);
  if (!pattern)
  {
    return report_error(pattern.error(), json, out, err);
  }

  Result<std::unique_ptr<LiveDesktop>> live =
      create_live_desktop(make_settings(options.similarity, options.timing), fake_capture);
  if (!live)
  {
    return report_error(live.error(), json, out, err);
  }
  Screen& screen = live.value()->screen;
  const Rect bounds = region.value().value_or(screen.getBounds());

  Region search_region{screen, bounds};
  Result<Match> match = search_region.find(pattern.value());
  if (!match)
  {
    return report_error(match.error(), json, out, err);
  }

  const Point target = match.value().rect.center();
  Result<void> scrolled = screen.actor().scroll(target, options.delta);
  if (!scrolled)
  {
    return report_error(scrolled.error(), json, out, err);
  }
  print_scroll(match.value(), target, options.delta, json, out);
  return kExitSuccess;
}

int command_wait(const WaitOptions& options, bool json, const std::string& fake_capture,
                 std::ostream& out, std::ostream& err)
{
  Result<std::optional<Rect>> region = parse_region_option(options.region);
  if (!region)
  {
    return report_error(region.error(), json, out, err);
  }

  Result<Pattern> pattern = load_pattern(options.image, options.similarity, options.algorithm);
  if (!pattern)
  {
    return report_error(pattern.error(), json, out, err);
  }

  Result<std::unique_ptr<LiveDesktop>> live =
      create_live_desktop(make_settings(options.similarity, TimingOptions{}), fake_capture);
  if (!live)
  {
    return report_error(live.error(), json, out, err);
  }
  Screen& screen = live.value()->screen;
  const Rect bounds = region.value().value_or(screen.getBounds());

  Region search_region{screen, bounds};
  Result<Match> match = search_region.wait(pattern.value(), options.timeout);
  if (!match)
  {
    return report_error(match.error(), json, out, err);
  }
  print_match(match.value(), json, out);
  return kExitSuccess;
}

int command_capture(const CaptureOptions& options, bool json, const std::string& fake_capture,
                    std::ostream& out, std::ostream& err)
{
  Result<std::optional<Rect>> region = parse_region_option(options.region);
  if (!region)
  {
    return report_error(region.error(), json, out, err);
  }

  Result<std::unique_ptr<LiveDesktop>> live = create_live_desktop(Settings{}, fake_capture);
  if (!live)
  {
    return report_error(live.error(), json, out, err);
  }
  Screen& screen = live.value()->screen;
  const Rect bounds = region.value().value_or(screen.getBounds());

  Result<ScreenImage> captured = screen.capture(bounds);
  if (!captured)
  {
    return report_error(captured.error(), json, out, err);
  }

  const fs::path output_path = path_from_utf8(options.out);
  const fs::path parent = output_path.parent_path();
  if (!parent.empty())
  {
    std::error_code error;
    fs::create_directories(parent, error);
    if (error)
    {
      return report_error(Error{ErrorCode::PermissionDenied, "cannot create output directory '" +
                                                                 path_to_utf8(parent) +
                                                                 "': " + error.message()},
                          json, out, err);
    }
  }

  Result<void> saved = captured.value().image.to_png(output_path);
  if (!saved)
  {
    return report_error(saved.error(), json, out, err);
  }
  print_capture(output_path, captured.value(), json, out);
  return kExitSuccess;
}

std::wstring python_executable(const std::string& option)
{
  if (!option.empty()) return path_from_utf8(option).wstring();
  const auto* configured = _wgetenv(L"VISIPILOT_PYTHON_EXE");
  return configured && *configured ? configured : L"python";
}

// Resolve installed and build-tree layouts against this executable, independent
// of the terminal's working directory. Honour the launcher's explicit override.
fs::path python_package_root(const fs::path& required)
{
  std::vector<fs::path> candidates;
  if (const auto* configured = _wgetenv(L"VISIPILOT_PYTHON_DIR"); configured && *configured)
    candidates.emplace_back(configured);
  std::wstring file(32768, L'\0');
  const auto size = GetModuleFileNameW(nullptr, file.data(), static_cast<DWORD>(file.size()));
  if (size && size < file.size())
  {
    file.resize(size);
    const auto parent = fs::path(file).parent_path().parent_path();
    candidates.insert(candidates.end(), {parent, parent / "py", parent / "src" / "py"});
  }
  for (const auto& candidate : candidates)
  {
    std::error_code error;
    if (fs::is_regular_file(candidate / "visipilot" / required, error))
      return fs::absolute(candidate);
  }
  return {};
}

int command_run(const RunOptions& options, bool json, std::ostream& out, std::ostream& err)
{
  const auto entry = resolve_script_entry(path_from_utf8(options.script));
  if (!entry) return report_error(entry.error(), json, out, err);
  const auto script = fs::absolute(entry.value());
  const auto root = python_package_root("runner.py");
  std::vector<std::wstring> args{L"-X", L"utf8"};
  if (root.empty()) args.insert(args.end(), {L"-m", L"visipilot.runner"});
  else
    args.insert(args.end(), {L"-P", L"-c", L"import runpy,sys;sys.path.insert(0,sys.argv.pop(1));"
                            L"runpy.run_module('visipilot.runner',run_name='__main__',alter_sys=True)",
                            root.wstring()});
  if (!options.log_file.empty())
    args.insert(args.end(), {L"--log-file", fs::absolute(path_from_utf8(options.log_file)).wstring()});
  args.emplace_back(L"--");
  args.push_back(script.wstring());
  for (const auto& argument : options.args) args.push_back(path_from_utf8(argument).wstring());
  const auto child = launch_python(python_executable(options.python), args, json);
  if (!child.error.empty())
    return report_error(Error{ErrorCode::ScriptError, child.error}, json, out, err);
  if (json)
  {
    const Json body{{"ok", child.exit_code == 0}, {"exit_code", child.exit_code},
                    {"script", path_to_utf8(script)}, {"output", child.output},
                    {"output_truncated", child.truncated}};
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
  }
  return child.exit_code;
}

int command_check(const std::string& project, const std::string& python, bool json,
                  std::ostream& out, std::ostream& err)
{
  const auto root = python_package_root("assets.py");
  if (root.empty())
    return report_error(Error{ErrorCode::ScriptError, "cannot locate visipilot/assets.py"}, json, out, err);
  std::vector<std::wstring> args{L"-X", L"utf8", (root / "visipilot" / "assets.py").wstring(),
                                 fs::absolute(path_from_utf8(project)).wstring()};
  if (json) args.emplace_back(L"--json");
  const auto child = launch_python(python_executable(python), args, true);
  if (!child.error.empty())
    return report_error(Error{ErrorCode::ScriptError, child.error}, json, out, err);
  if (child.truncated)
    return report_error(Error{ErrorCode::ScriptError, "project diagnostics exceed the 8 MiB output limit"}, json, out, err);
  if (json && !Json::parse(child.output, nullptr, false).is_object())
    return report_error(Error{ErrorCode::ScriptError, "invalid checker response: " + child.output}, true, out, err);
  out << child.output;
  return child.exit_code;
}

int command_templates(bool json, std::ostream& out)
{
  if (json)
  {
    Json body = Json::object();
    body["ok"] = true;
    body["templates"] = Json::array();
    for (const ProjectTemplate& item : project_templates())
    {
      body["templates"].push_back(
          Json{{"id", item.id}, {"title", item.title}, {"description", item.description}});
    }
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    return kExitSuccess;
  }
  for (const ProjectTemplate& item : project_templates())
  {
    out << item.id << '\t' << item.title << '\t' << item.description << '\n';
  }
  return kExitSuccess;
}

struct InitOptions
{
  std::string directory;
  std::string name;
  std::string project_template = "blank";
  bool json = false;
};

int command_init(const InitOptions& options, bool json, std::ostream& out, std::ostream& err)
{
  const auto directory = path_from_utf8(options.directory);
  const auto name = options.name.empty() ? default_project_name(directory) : options.name;
  Result<void> created = create_project(directory, name, options.project_template);
  if (!created)
  {
    return report_error(created.error(), json, out, err);
  }
  if (json)
  {
    Json body = Json::object();
    body["ok"] = true;
    body["directory"] = options.directory;
    body["name"] = name;
    body["template"] = options.project_template;
    body["entry"] = path_to_utf8(directory / "main.py");
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
  }
  else
  {
    out << "created " << path_to_utf8(directory / "main.py") << '\n';
  }
  return kExitSuccess;
}

struct ExamplesOptions
{
  std::string copy_dir;
  std::string show;
  bool json = false;
};

int command_examples(const ExamplesOptions& options, bool json, std::ostream& out,
                     std::ostream& err)
{
  if (!options.show.empty())
  {
    const auto source = example_source(options.show);
    if (source.empty())
    {
      return report_usage_error("unknown example '" + options.show + "'; use 'visipilot examples' to list IDs", json, out, err);
    }
    if (json)
    {
      out << Json{{"ok", true}, {"id", options.show}, {"source", source}}.dump() << '\n';
    }
    else
    {
      out << source;
    }
    return kExitSuccess;
  }
  if (options.copy_dir.empty())
  {
    if (json)
    {
      Json body = Json::object();
      body["ok"] = true;
      body["examples"] = Json::array();
      for (const ExampleScript& item : example_scripts())
      {
        body["examples"].push_back(Json{{"id", item.id},
                                        {"title", item.title},
                                        {"description", item.description},
                                        {"file", item.filename}});
      }
      out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
      return kExitSuccess;
    }
    for (const ExampleScript& item : example_scripts())
    {
      out << item.id << '\t' << item.filename << '\t' << item.title << '\n';
    }
    return kExitSuccess;
  }

  Result<std::vector<fs::path>> written = write_all_examples(path_from_utf8(options.copy_dir));
  if (!written)
  {
    return report_error(written.error(), json, out, err);
  }
  if (json)
  {
    Json body = Json::object();
    body["ok"] = true;
    body["directory"] = options.copy_dir;
    body["files"] = Json::array();
    for (const fs::path& path : written.value())
    {
      body["files"].push_back(path_to_utf8(path));
    }
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
  }
  else
  {
    for (const fs::path& path : written.value())
    {
      out << path_to_utf8(path) << '\n';
    }
  }
  return kExitSuccess;
}

int command_doctor(bool json, std::ostream& out)
{
  const char* settings_env = std::getenv("VISIPILOT_SETTINGS");
  const std::string settings =
      settings_env != nullptr && *settings_env != '\0' ? settings_env : "settings.json";
  const char* arch =
#if defined(_WIN64)
      "x64";
#else
      "x86";
#endif

  if (json)
  {
    Json body = Json::object();
    body["ok"] = true;
    body["version"] = std::string{version_string()};
    body["stage"] = std::string{version_stage()};
    body["platform"] = std::string{"windows-"} + arch;
    body["app_data"] = path_to_utf8(app_data_dir());
    body["logs"] = path_to_utf8(log_dir());
    body["python"] = path_to_utf8(python_dir());
    body["settings"] = settings;
    body["ocr"] = "not-built";
    body["plugins"] = path_to_utf8(app_data_dir() / "plugins");
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    return kExitSuccess;
  }

  out << version_banner() << '\n'
      << "platform: windows-" << arch << '\n'
      << "app_data: " << path_to_utf8(app_data_dir()) << '\n'
      << "logs: " << path_to_utf8(log_dir()) << '\n'
      << "python: " << path_to_utf8(python_dir()) << '\n'
      << "settings: " << settings << '\n'
      << "ocr: not built (provider extension seam)\n"
      << "plugins: " << path_to_utf8(app_data_dir() / "plugins") << '\n';
  return kExitSuccess;
}

int command_version(bool json, std::ostream& out)
{
  if (json)
  {
    Json body = Json::object();
    body["ok"] = true;
    body["version"] = std::string{version_string()};
    body["stage"] = std::string{version_stage()};
    out << body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    return kExitSuccess;
  }
  out << version_banner() << '\n';
  return kExitSuccess;
}

// ------------------------------------------------------------------ 解析入口

/// 用 `VISIPILOT_BACKEND` 把 CLI11 的隐藏 `--backend` 转成工厂读取的环境变量。
void set_backend_environment(const std::string& backend)
{
#if defined(_WIN32)
  _putenv_s("VISIPILOT_BACKEND", backend.c_str());
#else
  setenv("VISIPILOT_BACKEND", backend.c_str(), 1);
#endif
}

/**
 * @brief 找到实际被解析的最深子命令（`find --help` 应打印 find 的帮助）。
 */
const CLI::App* deepest_parsed_subcommand(const CLI::App& app)
{
  const CLI::App* current = &app;
  for (;;)
  {
    const CLI::App* next = nullptr;
    for (const CLI::App* candidate :
         current->get_subcommands([](const CLI::App* sub) { return sub->count() > 0; }))
    {
      next = candidate;
    }
    if (next == nullptr)
    {
      return current;
    }
    current = next;
  }
}

/**
 * @brief 构建 CLI11 应用并执行一个子命令。
 */
int run_cli_impl(const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err)
{
  const bool json_requested = has_flag(arguments, "--json");
  const bool wants_version = has_flag(arguments, "--version") || has_flag(arguments, "-v");
  const bool wants_help = has_flag(arguments, "--help") || has_flag(arguments, "-h");
  if (wants_version && wants_help)
  {
    return report_usage_error("too many arguments (--version and --help are mutually exclusive)",
                              json_requested, out, err);
  }

  CLI::App app{"VisiPilot visual automation CLI", "visipilot"};
  app.set_help_flag("-h,--help", "Print this help and exit");
  app.set_version_flag("-v,--version", version_banner(), "Print version and exit");
  app.fallthrough(true);
  app.require_subcommand(0, 1);

  bool root_json = false;
  bool timings = false;
  int threads = 0;
  std::string backend;
  std::string fake_capture;
  app.add_flag("--json", root_json, "Output machine-readable JSON");
  app.add_flag("--timings", timings, "Include elapsed time in find/click output");
  app.add_option("--threads", threads, "OpenCV worker threads (0 keeps the default)")
      ->group("")
      ->check(CLI::Range(0, 256))
      ->capture_default_str();
  app.add_option("--backend", backend, "Platform backend (fake or win32)")
      ->group("")
      ->check(CLI::IsMember(std::vector<std::string>{"fake", "win32"}));
  app.add_option("--fake-capture", fake_capture, "Stage a fake backend frame (testing)")
      ->group("")
      ->check(existing_file_validator());

  bool version_json = false;
  CLI::App* version = app.add_subcommand("version", "Print version and exit");
  version->add_flag("--json", version_json, "Output JSON");
  bool doctor_json = false;
  CLI::App* doctor = app.add_subcommand("doctor", "Print environment and capability diagnostics");
  doctor->add_flag("--json", doctor_json, "Output JSON");

  FindOptions find_options;
  CLI::App* find = app.add_subcommand("find", "Find a pattern on the screen or in an image");
  find->add_option("--image", find_options.image, "Target template image")
      ->required()
      ->check(existing_file_validator());
  find->add_flag("--compare", find_options.compare, "Compare the six algorithms on a saved --source image");
  find->add_flag("--exact", find_options.exact, "Use exact pattern matching");
  find->add_option("--source", find_options.source, "Search this image instead of the screen")
      ->check(existing_file_validator());
  find->add_option("--similarity", find_options.similarity, "Minimum similarity (0..1)")
      ->check(CLI::Range(0.0, 1.0))
      ->capture_default_str();
  find->add_option("--algorithm", find_options.algorithm,
                   "Template matching algorithm (sqdiff, ccorr, ccoeff, gray, edge, chroma)")
      ->check(algorithm_validator())
      ->capture_default_str();
  find->add_option("--region", find_options.region, "Search region x,y,w,h");
  find->add_option("--retries", find_options.retries,
                   "Retry a failed live find this many times (0-100)")
      ->check(CLI::Range(0, 100))
      ->capture_default_str();
  find->add_option("--retry-interval-ms", find_options.retry_interval_ms,
                   "Delay between find retries in ms")
      ->check(CLI::Range(0, 5000))
      ->capture_default_str();
  find->add_flag("--json", find_options.json, "Output JSON");

  ClickOptions click_options;
  CLI::App* click = app.add_subcommand("click", "Find a pattern and click its center");
  click->add_option("--image", click_options.image, "Target template image")
      ->required()
      ->check(existing_file_validator());
  click->add_option("--source", click_options.source, "Preview against this image (no injection)")
      ->check(existing_file_validator());
  click->add_option("--similarity", click_options.similarity, "Minimum similarity (0..1)")
      ->check(CLI::Range(0.0, 1.0))
      ->capture_default_str();
  click
      ->add_option("--algorithm", click_options.algorithm,
                   "Template matching algorithm (sqdiff, ccorr, ccoeff, gray, edge, chroma)")
      ->check(algorithm_validator())
      ->capture_default_str();
  click->add_option("--region", click_options.region, "Search region x,y,w,h");
  click->add_option("--button", click_options.button, "Mouse button (left, right, middle)")
      ->check(CLI::IsMember(std::vector<std::string>{"left", "right", "middle"}))
      ->capture_default_str();
  click->add_option("--count", click_options.count, "Click count (1 or 2)")
      ->check(CLI::IsMember(std::vector<int>{1, 2}))
      ->capture_default_str();
  click->add_flag("--dry-run", click_options.dry_run,
                  "Find and report the target without injecting a click");
  click->add_option("--retries", click_options.retries,
                    "Retry a failed live find this many times (0-100)")
      ->check(CLI::Range(0, 100))
      ->capture_default_str();
  click->add_option("--retry-interval-ms", click_options.retry_interval_ms,
                    "Delay between find retries in ms")
      ->check(CLI::Range(0, 5000))
      ->capture_default_str();
  add_timing_options(click, click_options.timing);
  click->add_flag("--json", click_options.json, "Output JSON");

  TypeOptions type_options;
  CLI::App* type_command =
      app.add_subcommand("type", "Find a pattern, click its center and type text");
  type_command->add_option("--image", type_options.image, "Target template image")
      ->required()
      ->check(existing_file_validator());
  type_command->add_option("--text", type_options.text, "UTF-8 text to type")->required();
  type_command->add_option("--similarity", type_options.similarity, "Minimum similarity (0..1)")
      ->check(CLI::Range(0.0, 1.0))
      ->capture_default_str();
  type_command
      ->add_option("--algorithm", type_options.algorithm,
                   "Template matching algorithm (sqdiff, ccorr, ccoeff, gray, edge, chroma)")
      ->check(algorithm_validator())
      ->capture_default_str();
  type_command->add_option("--region", type_options.region, "Search region x,y,w,h");
  add_timing_options(type_command, type_options.timing);
  type_command->add_flag("--json", type_options.json, "Output JSON");

  ScrollOptions scroll_options;
  CLI::App* scroll =
      app.add_subcommand("scroll", "Find a pattern and scroll the wheel over its center");
  scroll->add_option("--image", scroll_options.image, "Target template image")
      ->required()
      ->check(existing_file_validator());
  scroll->add_option("--delta", scroll_options.delta,
                     "Scroll clicks; positive scrolls up/away from the user")
      ->check(CLI::Range(-1000, 1000))
      ->capture_default_str();
  scroll->add_option("--similarity", scroll_options.similarity, "Minimum similarity (0..1)")
      ->check(CLI::Range(0.0, 1.0))
      ->capture_default_str();
  scroll
      ->add_option("--algorithm", scroll_options.algorithm,
                   "Template matching algorithm (sqdiff, ccorr, ccoeff, gray, edge, chroma)")
      ->check(algorithm_validator())
      ->capture_default_str();
  scroll->add_option("--region", scroll_options.region, "Search region x,y,w,h");
  add_timing_options(scroll, scroll_options.timing);
  scroll->add_flag("--json", scroll_options.json, "Output JSON");

  WaitOptions wait_options;
  CLI::App* wait = app.add_subcommand("wait", "Wait until a pattern appears on the screen");
  wait->add_option("--image", wait_options.image, "Target template image")
      ->required()
      ->check(existing_file_validator());
  wait->add_option("--timeout", wait_options.timeout, "Timeout in seconds")
      ->check(CLI::Range(0.0, 3600.0))
      ->capture_default_str();
  wait->add_option("--similarity", wait_options.similarity, "Minimum similarity (0..1)")
      ->check(CLI::Range(0.0, 1.0))
      ->capture_default_str();
  wait->add_option("--algorithm", wait_options.algorithm,
                   "Template matching algorithm (sqdiff, ccorr, ccoeff, gray, edge, chroma)")
      ->check(algorithm_validator())
      ->capture_default_str();
  wait->add_option("--region", wait_options.region, "Search region x,y,w,h");
  wait->add_flag("--json", wait_options.json, "Output JSON");

  CaptureOptions capture_options;
  CLI::App* capture = app.add_subcommand("capture", "Capture the screen or a region to PNG");
  capture->add_option("--out", capture_options.out, "Output PNG path")->required();
  capture->add_option("--region", capture_options.region, "Capture region x,y,w,h");
  capture->add_flag("--json", capture_options.json, "Output JSON");

  std::string check_project;
  std::string check_python;
  bool check_json = false;
  CLI::App* check = app.add_subcommand("check", "Inspect saved Python and image assets without running the project");
  check->add_option("--python", check_python, "Python executable (default: VISIPILOT_PYTHON_EXE or python)");
  check->add_option("project", check_project, ".vpt project directory")->required();
  check->add_flag("--json", check_json, "Print structured diagnostics");
  RunOptions run_options;
  CLI::App* run = app.add_subcommand("run", "Run a Python script through visipilot.runner");
  run->add_option("script", run_options.script, "Python script or native .vpt project directory")->required();
  run->add_option("args", run_options.args, "Arguments passed to the script");
  run->add_option("--python", run_options.python,
                  "Python executable (default: VISIPILOT_PYTHON_EXE or python)");
  run->add_option("--log-file", run_options.log_file, "Runner log path");
  run->add_flag("--json", run_options.json, "Capture output and print a JSON result");

  bool templates_json = false;
  CLI::App* templates = app.add_subcommand("templates", "List project templates");
  templates->add_flag("--json", templates_json, "Output JSON");

  InitOptions init_options;
  CLI::App* init = app.add_subcommand("init", "Create a project from a template");
  init->add_option("directory", init_options.directory,
                   "Exact target directory (e.g. Demo.vpt); no suffix is appended")->required();
  init->add_option("--name", init_options.name, "Display name only (default: directory name)");
  init->add_option("--template", init_options.project_template,
                   "Template id (blank, login, capture)");
  init->add_flag("--json", init_options.json, "Output JSON");

  ExamplesOptions examples_options;
  CLI::App* examples = app.add_subcommand("examples", "List or copy built-in example scripts");
  auto* show_example = examples->add_option("--show", examples_options.show, "Print the Python source for one example ID");
  examples->add_option("--copy", examples_options.copy_dir,
                       "Copy all examples into this directory")->excludes(show_example);
  examples->add_flag("--json", examples_options.json, "Output JSON");

  if (arguments.empty())
  {
    out << app.help();
    return kExitSuccess;
  }

  try
  {
    std::vector<std::string> full;
    full.reserve(arguments.size() + 1U);
    full.emplace_back("visipilot");
    full.insert(full.end(), arguments.begin(), arguments.end());
    std::vector<char*> argv;
    argv.reserve(full.size());
    for (std::string& argument : full)
    {
      argv.push_back(argument.data());
    }
    app.parse(static_cast<int>(argv.size()), argv.data());
  }
  catch (const CLI::CallForHelp&)
  {
    out << deepest_parsed_subcommand(app)->help();
    return kExitSuccess;
  }
  catch (const CLI::CallForVersion&)
  {
    return command_version(json_requested, out);
  }
  catch (const CLI::ParseError& error)
  {
    const std::string detail = CLI::FailureMessage::simple(&app, error);
    if (json_requested)
    {
      out << error_body("InvalidArgument", detail)
                 .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)
          << '\n';
    }
    else
    {
      if (detail.find("not expected") != std::string::npos)
      {
        err << "visipilot: unknown argument: " << detail << '\n';
      }
      else
      {
        err << "visipilot: invalid usage: " << detail << '\n';
      }
      err << "Try 'visipilot --help' for usage.\n";
    }
    return kExitUsage;
  }

  if (!backend.empty())
  {
    set_backend_environment(backend);
  }

  const bool json = root_json;
  g_timings = timings;
#ifdef VISIPILOT_HAS_OPENCV
  if (threads > 0)
  {
    cv::setNumThreads(threads);
  }
#endif
  // No require_subcommand(1): with it CLI11 reports "a subcommand is required"
  // before unknown options, which hides the more useful ExtrasError. Handle the
  // "only global flags" case here instead.
  if (!*version && !*find && !*click && !*type_command && !*scroll && !*wait && !*capture &&
      !*check && !*run && !*doctor && !*templates && !*init && !*examples)
  {
    return report_usage_error("no subcommand given", json, out, err);
  }

  if (*version)
  {
    return command_version(json || version_json, out);
  }
  if (*check)
  {
    return command_check(check_project, check_python, json || check_json, out, err);
  }
  if (*doctor)
  {
    return command_doctor(json || doctor_json, out);
  }
  if (*templates)
  {
    return command_templates(json || templates_json, out);
  }
  if (*examples)
  {
    return command_examples(examples_options, json || examples_options.json, out, err);
  }
  if (*init)
  {
    return command_init(init_options, json || init_options.json, out, err);
  }
  if (*find)
  {
    return command_find(find_options, json || find_options.json, fake_capture, out, err);
  }
  if (*click)
  {
    return command_click(click_options, json || click_options.json, fake_capture, out, err);
  }
  if (*type_command)
  {
    return command_type(type_options, json || type_options.json, fake_capture, out, err);
  }
  if (*scroll)
  {
    return command_scroll(scroll_options, json || scroll_options.json, fake_capture, out, err);
  }
  if (*wait)
  {
    return command_wait(wait_options, json || wait_options.json, fake_capture, out, err);
  }
  if (*capture)
  {
    return command_capture(capture_options, json || capture_options.json, fake_capture, out, err);
  }
  if (*run)
  {
    return command_run(run_options, json || run_options.json, out, err);
  }

  // 所有子命令已在上方分派；保留明确的诊断而不是静默成功（防御未来新增子命令时漏接）。
  return report_usage_error("no subcommand given", json, out, err);
}

} // namespace

int run_cli(int argc, char** argv)
{
  std::vector<std::string> arguments;
#if defined(_WIN32)
  try
  {
    std::vector<std::string> full = CLI::detail::compute_win32_argv();
    if (!full.empty())
    {
      arguments.assign(std::make_move_iterator(full.begin() + 1),
                       std::make_move_iterator(full.end()));
    }
  }
  catch (const std::exception&)
  {
    arguments.clear();
    for (int index = 1; index < argc; ++index)
    {
      arguments.emplace_back(argv[index]);
    }
  }
#else
  for (int index = 1; index < argc; ++index)
  {
    arguments.emplace_back(argv[index]);
  }
#endif
  return run_cli_impl(arguments, std::cout, std::cerr);
}

int run_cli(const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err)
{
  return run_cli_impl(arguments, out, err);
}

} // namespace visipilot::cli
