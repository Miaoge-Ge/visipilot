/**
 * @file  bench.cpp
 * @brief `visipilot_bench`：capture / find / ocr / click 的发布性能基线。
 *
 * 预算来自 docs/03-architecture.md §13：
 * - 1080p 全屏捕获 < 15 ms；
 * - 1080p 图内匹配 200x100 模板 < 30 ms；
 * - 行级 OCR（1080p，tessdata_fast）< 800 ms；
 * - 单次 click 额外开销（不含系统延迟）< 5 ms。
 *
 * 输出两种形式：人读表格（默认）与 `--json`。每个基准先做一次不计时的预热，
 * 再采集 N 次；统计 min/avg/p95/max，预算判断用 **p95 <= 预算**（比平均值更接近
 * "不拖慢脚本"的验收口径，也避免单次抖动被平均值掩盖）。超预算默认只报告，
 * `--strict` 时才以退出码 3 失败，便于 CI 观察而不让慢机器阻塞构建。
 *
 * 数据来源的可信度分层（结果里用 backend/detail 标出）：
 * - `capture --backend win32`：真实 GDI 抓主屏，必须先调用
 *   `win32::ensure_dpi_awareness()`，否则 125% 缩放下只抓到 1536x864；
 * - `capture --backend fake`：合成帧，只验证统计/JSON 管线，数字没有性能意义；
 * - `find` / `ocr`：完全合成的 1080p 图，不依赖桌面；
 * - `click --backend fake`：只测 AutomationActor 的排队 + 跨进程锁 + 假后端开销，
 *   **绝不**注入真实鼠标（`--backend win32` 被拒绝）。
 */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include "core/automation.h"
#include "core/finder.h"
#include "core/image.h"
#include "core/ocr.h"
#include "core/pattern.h"
#include "core/result.h"
#include "visipilot/core/version.h"
#include "platform/fake/fake_backend.h"
#include "platform/win32/win32_screen.h"

namespace visipilot
{
/// Finder 本次会用的分块条数。定义在 src/core/finder.cpp，刻意不进公开头文件
/// （finder.h 的 API 已冻结），这里只用于把基准报告里的并行度写成实测值而不是猜测。
int finder_slice_count_for_diagnostics();
} // namespace visipilot

namespace
{

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
using visipilot::AutomationActor;
using visipilot::Finder;
using visipilot::Image;
using visipilot::OcrEngine;
using visipilot::Pattern;
using visipilot::Rect;
using visipilot::platform::FakeInputSink;
using visipilot::platform::FakeIpcLock;
using visipilot::platform::FakeScreenBackend;
using visipilot::platform::MouseButton;
using visipilot::platform::Platform;

/// docs/03 §13 的两级预算（毫秒）：长期目标 vs 本机发布门槛。
/// GDI+DWM 回读下限约 23 ms，1080p CCOEFF 四块下限约 57 ms；`--strict`
/// 目前按本机发布门槛判定，长期目标需要 DXGI/FFTW 等新后端。
constexpr double kCaptureBudgetMs = 35.0;
constexpr double kFindBudgetMs = 100.0;
constexpr double kOcrBudgetMs = 800.0;
constexpr double kClickBudgetMs = 5.0;

/// 基准图尺寸：1080p（与预算口径一致）。
constexpr int kImageWidth = 1920;
constexpr int kImageHeight = 1080;

/// 模板尺寸：200x100（与预算口径一致）。
constexpr int kTemplateWidth = 200;
constexpr int kTemplateHeight = 100;

/// 一次基准的统计结果。
struct BenchmarkRow
{
  std::string name;            ///< capture / find / ocr / click
  std::string backend;         ///< win32 / fake / synthetic
  std::string detail;          ///< 图尺寸、迭代次数等可核对信息
  std::string status = "ok";   ///< ok / skipped / error
  std::int32_t iterations = 0; ///< 计时样本数（不含预热）
  double min_ms = 0.0;         ///< 最小值
  double avg_ms = 0.0;         ///< 算术平均
  double p95_ms = 0.0;         ///< 95 分位（最近秩）
  double max_ms = 0.0;         ///< 最大值
  double budget_ms = 0.0;      ///< docs/03 §13 预算
  bool measured = false;       ///< 是否真的采到样本
  bool within_budget = false;  ///< p95 <= budget
};

/// 单调时钟，返回毫秒。
double now_ms()
{
  using clock = std::chrono::steady_clock;
  return std::chrono::duration<double, std::milli>(clock::now().time_since_epoch()).count();
}

/// 从 `Result<T>` 取成功值，失败时抛出带诊断的异常（bench 的错误通道）。
template <class T> T take(visipilot::Result<T>&& result, std::string_view what)
{
  if (!result)
  {
    throw std::runtime_error(std::string{what} + ": " +
                             std::string{visipilot::to_string(result.error().code)} + ": " +
                             result.error().detail);
  }
  return std::move(result).value();
}

/// 取 `Result<void>` 的成功，失败时抛出。
void require(visipilot::Result<void>&& result, std::string_view what)
{
  if (!result)
  {
    throw std::runtime_error(std::string{what} + ": " +
                             std::string{visipilot::to_string(result.error().code)} + ": " +
                             result.error().detail);
  }
}

/**
 * @brief 计算一行的 min/avg/p95/max，并判定预算。
 * @param samples 每次迭代的耗时（毫秒），不能为空。
 * @return 填充好统计字段的行（status=ok、measured=true）。
 */
BenchmarkRow summarize(BenchmarkRow row, std::vector<double> samples)
{
  if (samples.empty())
  {
    throw std::runtime_error(row.name + ": no samples were collected");
  }

  std::sort(samples.begin(), samples.end());
  const double sum = std::accumulate(samples.begin(), samples.end(), 0.0);
  row.iterations = static_cast<std::int32_t>(samples.size());
  row.min_ms = samples.front();
  row.max_ms = samples.back();
  row.avg_ms = sum / static_cast<double>(samples.size());

  // 最近秩法：索引 = ceil(0.95 * n) - 1，clamp 到 [0, n-1]。
  const double rank = std::ceil(0.95 * static_cast<double>(samples.size()));
  const std::size_t index =
      std::min(samples.size() - 1, static_cast<std::size_t>(std::max(rank - 1.0, 0.0)));
  row.p95_ms = samples[index];

  row.status = "ok";
  row.measured = true;
  row.within_budget = row.p95_ms <= row.budget_ms;
  return row;
}

/**
 * @brief 生成一张有足够纹理的合成 1080p 图，并返回其中的模板裁剪。
 * @param width 图像宽。
 * @param height 图像高。
 * @return {图像, 模板图像}；模板取图像中心 200x100，先用高对比度图案保证可匹配。
 */
std::pair<cv::Mat, cv::Mat> make_find_fixture(int width, int height)
{
  cv::Mat image(height, width, CV_8UC3, cv::Scalar{32, 44, 56});
  cv::RNG random{0x0C01125U};

  // 背景纹理：随机色块 + 细线，避免 TM_CCOEFF_NORMED 在低方差区域退化。
  for (int i = 0; i < 160; ++i)
  {
    const cv::Point first{random.uniform(0, width), random.uniform(0, height)};
    const cv::Point second{random.uniform(0, width), random.uniform(0, height)};
    const cv::Scalar color{static_cast<double>(random.uniform(50, 230)),
                           static_cast<double>(random.uniform(50, 230)),
                           static_cast<double>(random.uniform(50, 230))};
    if ((i % 3) == 0)
    {
      cv::line(image, first, second, color, random.uniform(1, 4));
    }
    else
    {
      cv::rectangle(image, first, second, color, -1);
    }
  }
  for (int i = 0; i < 14; ++i)
  {
    const std::string text = "VISIPILOT " + std::to_string(i);
    cv::putText(image, text, cv::Point{40, 80 + (i * 72)}, cv::FONT_HERSHEY_SIMPLEX, 1.4,
                cv::Scalar{230, 230, 230}, 2);
  }

  // 模板区域：固定位置 + 高对比度内容，裁剪后原图与模板逐像素一致。
  const int template_x = (width - kTemplateWidth) / 2;
  const int template_y = (height - kTemplateHeight) / 2;
  const cv::Rect area{template_x, template_y, kTemplateWidth, kTemplateHeight};
  cv::rectangle(image, area, cv::Scalar{20, 20, 200}, -1);
  cv::rectangle(image, area, cv::Scalar{240, 240, 240}, 2);
  cv::putText(image, "BENCH", cv::Point{template_x + 12, template_y + 62}, cv::FONT_HERSHEY_SIMPLEX,
              1.6, cv::Scalar{255, 255, 255}, 3);

  cv::Mat noise(height, width, CV_8UC3);
  random.fill(noise, cv::RNG::UNIFORM, 0, 12);
  cv::add(image, noise, image);

  return {image, image(area).clone()};
}

/// 生成一张白底黑字的 1080p 文字图（Hershey 字体，Tesseract 可识别）。
cv::Mat make_ocr_fixture(int width, int height)
{
  cv::Mat image(height, width, CV_8UC3, cv::Scalar{255, 255, 255});
  const char* lines[] = {"VisiPilot benchmark report",
                         "Capture latency within budget",
                         "Template matching on a 1080p frame",
                         "Tesseract recognizes these lines",
                         "The quick brown fox jumps over",
                         "Performance baseline step twenty"};
  int y = 170;
  for (const char* line : lines)
  {
    cv::putText(image, line, cv::Point{90, y}, cv::FONT_HERSHEY_SIMPLEX, 2.0, cv::Scalar{0, 0, 0},
                3, cv::LINE_AA);
    y += 145;
  }
  return image;
}

/// 在候选目录里找一个含 `eng.traineddata` 的 tessdata 目录。
std::optional<fs::path> find_tessdata(const std::string& explicit_path)
{
  std::vector<fs::path> candidates;
  if (!explicit_path.empty())
  {
    candidates.emplace_back(explicit_path);
  }
  if (const char* environment = std::getenv("VISIPILOT_TESSDATA_DIR");
      environment != nullptr && environment[0] != '\0')
  {
    candidates.emplace_back(environment);
  }

  std::error_code error;
#if defined(VISIPILOT_BENCH_DEFAULT_TESSDATA)
  candidates.emplace_back(VISIPILOT_BENCH_DEFAULT_TESSDATA);
#endif
#if defined(VISIPILOT_BENCH_SOURCE_DIR)
  candidates.emplace_back(fs::path{VISIPILOT_BENCH_SOURCE_DIR} / "build/_deps/tessdata");
#endif
  candidates.emplace_back(fs::current_path() / "build/_deps/tessdata");
  candidates.emplace_back(fs::current_path() / "share/visipilot/tessdata");

  for (const fs::path& candidate : candidates)
  {
    if (fs::is_directory(candidate, error) && fs::exists(candidate / "eng.traineddata", error))
    {
      return candidate;
    }
  }
  return std::nullopt;
}

// ---------------------------------------------------------------- capture

/**
 * @brief 真实 GDI 抓主屏（当前 DPI 物理像素）。
 * @param iterations 计时次数。
 * @param requested_width 期望宽（0 = 主屏实际宽）。
 * @param requested_height 期望高（0 = 主屏实际高）。
 * @return 统计行；detail 里记录实际捕获尺寸与主屏 bounds。
 */
BenchmarkRow run_capture_win32(std::int32_t iterations, int requested_width, int requested_height)
{
  visipilot::platform::win32::Win32ScreenBackend screen;
  const std::vector<visipilot::platform::MonitorInfo> monitors = screen.monitors();
  if (monitors.empty())
  {
    throw std::runtime_error("capture: the Win32 backend reported no monitors");
  }

  Rect area{0, 0, kImageWidth, kImageHeight};
  bool found_primary = false;
  for (const visipilot::platform::MonitorInfo& monitor : monitors)
  {
    if (monitor.primary)
    {
      area = monitor.bounds;
      found_primary = true;
      break;
    }
  }
  if (!found_primary)
  {
    area = monitors.front().bounds;
  }
  if (requested_width > 0 && requested_height > 0)
  {
    area = Rect{0, 0, requested_width, requested_height};
  }

  const Image warmup = take(screen.capture(area), "capture warmup");
  if (warmup.empty())
  {
    throw std::runtime_error("capture: warmup returned an empty image");
  }

  std::vector<double> samples;
  samples.reserve(static_cast<std::size_t>(iterations));
  for (std::int32_t i = 0; i < iterations; ++i)
  {
    const double started = now_ms();
    Image frame = take(screen.capture(area), "capture");
    samples.push_back(now_ms() - started);
    if (frame.empty())
    {
      throw std::runtime_error("capture: the backend returned an empty image");
    }
  }

  const visipilot::Size size = warmup.size();
  BenchmarkRow row;
  row.name = "capture";
  row.backend = "win32";
  row.detail = std::to_string(size.w) + "x" + std::to_string(size.h) +
               " dpi=" + std::to_string(warmup.dpi()) + " monitor=" + std::to_string(area.w) + "x" +
               std::to_string(area.h);
  row.budget_ms = kCaptureBudgetMs;
  return summarize(std::move(row), std::move(samples));
}

/**
 * @brief 假后端抓预置帧：只验证统计管线，数字不代表真实捕获性能。
 * @param iterations 计时次数。
 * @param width 合成帧宽。
 * @param height 合成帧高。
 * @return 统计行（backend=fake）。
 */
BenchmarkRow run_capture_fake(std::int32_t iterations, int width, int height)
{
  cv::Mat pixels = make_find_fixture(width, height).first;
  FakeScreenBackend screen;
  screen.set_next_capture(Image::from_bgr(pixels));
  (void)take(screen.capture(Rect{0, 0, width, height}), "capture fake warmup");

  std::vector<double> samples;
  samples.reserve(static_cast<std::size_t>(iterations));
  for (std::int32_t i = 0; i < iterations; ++i)
  {
    const double started = now_ms();
    Image frame = take(screen.capture(Rect{0, 0, width, height}), "capture fake");
    samples.push_back(now_ms() - started);
    if (frame.empty())
    {
      throw std::runtime_error("capture fake: empty frame");
    }
  }

  BenchmarkRow row;
  row.name = "capture";
  row.backend = "fake";
  row.detail = std::to_string(width) + "x" + std::to_string(height) +
               " (synthetic frame; numbers are not a capture benchmark)";
  row.budget_ms = kCaptureBudgetMs;
  return summarize(std::move(row), std::move(samples));
}

// ------------------------------------------------------------------- find

/**
 * @brief 在合成的 1080p 图中查找 200x100 模板 N 次。
 * @param iterations 计时次数。
 * @param threads OpenCV 工作线程数（docs/03 §13 的预算是 4 线程）。
 * @return 统计行；detail 记录图像/模板尺寸、Finder 实际分块数、线程数与最佳分数。
 *
 * 为什么这里只有 `--threads` 一个旋钮：Finder 的分块数取
 * `min(4, hardware_concurrency, cv::getNumThreads())`（见 src/core/finder.cpp），
 * 而 `cv::setNumThreads` 就是本函数设置的那个值。因此 `--threads 4` 让 Finder 真的
 * 跑 4 条分块，`--threads 1` 则退回单线程整图匹配——两者之差就是分块并行的实测收益，
 * detail 里的 `finder-slices=` 把实际条数写出来，便于核对而不是靠猜。
 */
BenchmarkRow run_find(std::int32_t iterations, int threads)
{
  cv::setNumThreads(threads);
  auto [pixels, template_pixels] = make_find_fixture(kImageWidth, kImageHeight);
  Finder finder{Image::from_bgr(pixels)};
  const Pattern pattern{Image::from_bgr(template_pixels), 0.8};

  auto find_once = [&finder, &pattern]() -> std::pair<double, double>
  {
    const double started = now_ms();
    std::vector<visipilot::Match> matches = take(finder.find(pattern), "find");
    const double elapsed = now_ms() - started;
    if (matches.empty())
    {
      throw std::runtime_error("find: synthetic template was not found");
    }
    return {elapsed, matches.front().score};
  };

  const std::pair<double, double> warmup = find_once();

  std::vector<double> samples;
  samples.reserve(static_cast<std::size_t>(iterations));
  for (std::int32_t i = 0; i < iterations; ++i)
  {
    samples.push_back(find_once().first);
  }

  BenchmarkRow row;
  row.name = "find";
  row.backend = "synthetic";
  row.detail = std::to_string(kImageWidth) + "x" + std::to_string(kImageHeight) + " template " +
               std::to_string(kTemplateWidth) + "x" + std::to_string(kTemplateHeight) +
               " threads=" + std::to_string(cv::getNumThreads()) +
               " finder-slices=" + std::to_string(visipilot::finder_slice_count_for_diagnostics()) +
               " score=" + std::to_string(warmup.second);
  row.budget_ms = kFindBudgetMs;
  return summarize(std::move(row), std::move(samples));
}

// -------------------------------------------------------------------- ocr

/**
 * @brief 对合成的 1080p 文字图做行级 OCR N 次（Tesseract 初始化不计时）。
 * @param iterations 计时次数。
 * @param tessdata 显式 tessdata 目录；空则自动探测。
 * @param language 语言列表（Tesseract 语法）。
 * @return 统计行；未编译 Tesseract 或找不到模型时 status=skipped。
 */
BenchmarkRow run_ocr(std::int32_t iterations, const std::string& tessdata,
                     const std::string& language)
{
  BenchmarkRow row;
  row.name = "ocr";
  row.backend = "tesseract";
  row.budget_ms = kOcrBudgetMs;

#if !defined(VISIPILOT_HAS_TESSERACT)
  row.status = "skipped";
  row.detail = "built without VISIPILOT_HAS_TESSERACT";
  return row;
#else
  const std::optional<fs::path> data_dir = find_tessdata(tessdata);
  if (!data_dir.has_value())
  {
    row.status = "skipped";
    row.detail = "tessdata not found (use --tessdata or VISIPILOT_TESSDATA_DIR)";
    return row;
  }

  OcrEngine engine;
  require(engine.initialize(*data_dir, language), "ocr initialize");
  cv::Mat pixels = make_ocr_fixture(kImageWidth, kImageHeight);
  const Image image = Image::from_bgr(pixels);

  (void)take(engine.lines(image), "ocr warmup");

  std::vector<double> samples;
  samples.reserve(static_cast<std::size_t>(iterations));
  std::size_t recognized = 0;
  for (std::int32_t i = 0; i < iterations; ++i)
  {
    const double started = now_ms();
    std::vector<visipilot::TextLine> lines = take(engine.lines(image), "ocr");
    samples.push_back(now_ms() - started);
    recognized = lines.size();
  }

  row.detail = std::to_string(kImageWidth) + "x" + std::to_string(kImageHeight) +
               " lang=" + language + " lines=" + std::to_string(recognized) +
               " tessdata=" + data_dir->string();
  return summarize(std::move(row), std::move(samples));
#endif
}

// ------------------------------------------------------------------ click

/**
 * @brief 用 fake 后端测 AutomationActor 的单次 click 额外开销。
 * @param iterations 计时次数（每次一次点击）。
 * @param count 每次点击的连击次数（1 或 2，与 CLI 的校验一致）。
 * @return 统计行；detail 记录 actor 排队 + 锁 + 假注入的事件数。
 */
BenchmarkRow run_click(std::int32_t iterations, int count)
{
  Platform platform;
  platform.screen = std::make_unique<FakeScreenBackend>();
  platform.input = std::make_unique<FakeInputSink>();
  platform.lock = std::make_unique<FakeIpcLock>();

  auto* fake_screen = static_cast<FakeScreenBackend*>(platform.screen.get());
  AutomationActor actor{std::move(platform), std::chrono::milliseconds{5000}};

  // 基准只测排队 + 锁 + 假后端开销：把可配置时序清零，否则默认的 250/40/120/20 ms
  // 等待会主导样本，click 预算（<5 ms）也就失去意义。
  visipilot::InputTiming timing;
  timing.mouse_move_delay = std::chrono::milliseconds{0};
  timing.mouse_click_hold = std::chrono::milliseconds{0};
  timing.mouse_double_click_interval = std::chrono::milliseconds{0};
  timing.mouse_post_click_delay = std::chrono::milliseconds{0};
  timing.key_press_duration = std::chrono::milliseconds{0};
  timing.key_interval = std::chrono::milliseconds{0};
  timing.text_typing_interval = std::chrono::milliseconds{0};
  timing.scroll_delay = std::chrono::milliseconds{0};
  actor.set_timing(timing);

  require(actor.click(visipilot::Point{100, 100}, MouseButton::left, count), "click warmup");

  std::vector<double> samples;
  samples.reserve(static_cast<std::size_t>(iterations));
  for (std::int32_t i = 0; i < iterations; ++i)
  {
    const double started = now_ms();
    require(actor.click(visipilot::Point{100 + (i % 40), 100}, MouseButton::left, count), "click");
    samples.push_back(now_ms() - started);
  }

  const std::vector<visipilot::platform::ScreenEvent>& events = fake_screen->events();
  // 每次点击 = 1 条 move + count 组 down/up。
  const std::size_t expected_events =
      static_cast<std::size_t>(iterations + 1) *
      static_cast<std::size_t>(1 + 2 * count);
  if (events.size() != expected_events)
  {
    throw std::runtime_error("click: fake backend recorded " + std::to_string(events.size()) +
                             " events, expected " + std::to_string(expected_events));
  }

  std::size_t downs = 0;
  for (const visipilot::platform::ScreenEvent& event : events)
  {
    if (std::holds_alternative<visipilot::platform::MouseDownEvent>(event))
    {
      ++downs;
    }
  }
  const std::size_t expected_downs =
      static_cast<std::size_t>(iterations + 1) * static_cast<std::size_t>(count);
  if (downs != expected_downs)
  {
    throw std::runtime_error("click: fake backend recorded " + std::to_string(downs) +
                             " mouse-downs, expected " + std::to_string(expected_downs));
  }

  BenchmarkRow row;
  row.name = "click";
  row.backend = "fake";
  row.detail = "count=" + std::to_string(count) +
               " actor queue + ipc lock + fake move/down/up; no real input injected; events=" +
               std::to_string(events.size());
  row.budget_ms = kClickBudgetMs;
  return summarize(std::move(row), std::move(samples));
}

// ------------------------------------------------------------------ 输出

/// 打印人读表格。
void print_table(const std::vector<BenchmarkRow>& rows)
{
  std::cout << std::left << std::setw(9) << "bench" << std::right << std::setw(7) << "iters"
            << std::setw(11) << "min ms" << std::setw(11) << "avg ms" << std::setw(11) << "p95 ms"
            << std::setw(11) << "max ms" << std::setw(9) << "budget" << std::setw(8) << "status"
            << '\n';
  std::cout << std::string(85, '-') << '\n';
  for (const BenchmarkRow& row : rows)
  {
    std::cout << std::left << std::setw(9) << row.name << std::right << std::setw(7)
              << row.iterations << std::setw(11) << std::fixed << std::setprecision(3) << row.min_ms
              << std::setw(11) << row.avg_ms << std::setw(11) << row.p95_ms << std::setw(11)
              << row.max_ms << std::setw(8) << row.budget_ms << "  ";
    if (row.status == "ok")
    {
      std::cout << (row.within_budget ? "PASS" : "OVER");
    }
    else
    {
      std::cout << row.status;
    }
    std::cout << '\n';
  }
  std::cout << "\nBudget: docs/03-architecture.md §13; PASS means p95 <= budget.\n";
}

/// 组装 JSON 报告。
Json to_json(const std::vector<BenchmarkRow>& rows)
{
  Json report;
  report["schema"] = 1;
  report["bench"] = "visipilot_bench";
  report["version"] = std::string{visipilot::version_string()};
  report["stage"] = std::string{visipilot::version_stage()};
  report["budget_source"] = "docs/03-architecture.md §13";
  report["budget_metric"] = "p95 <= budget";
  report["results"] = Json::array();
  bool all_measured = true;
  bool all_within = true;
  for (const BenchmarkRow& row : rows)
  {
    Json item;
    item["name"] = row.name;
    item["backend"] = row.backend;
    item["detail"] = row.detail;
    item["status"] = row.status;
    item["iterations"] = row.iterations;
    item["min_ms"] = row.min_ms;
    item["avg_ms"] = row.avg_ms;
    item["p95_ms"] = row.p95_ms;
    item["max_ms"] = row.max_ms;
    item["budget_ms"] = row.budget_ms;
    item["measured"] = row.measured;
    if (row.measured)
    {
      item["within_budget"] = row.within_budget;
      all_within = all_within && row.within_budget;
    }
    else
    {
      all_measured = false;
    }
    report["results"].push_back(std::move(item));
  }
  report["all_measured"] = all_measured;
  report["all_within_budget"] = all_measured && all_within;
  return report;
}

/// CLI 的公共参数。
struct CommonOptions
{
  std::int32_t iterations = 1; ///< 计时次数（各子命令覆盖默认值）
  bool json = false;           ///< 输出 JSON
  bool strict = false;         ///< 超预算时退出码 3
};

/// 给子命令挂上公共选项。
void add_common_options(CLI::App* command, CommonOptions& options, std::int32_t default_iterations)
{
  options.iterations = default_iterations;
  command->add_option("--iterations", options.iterations, "Timed iterations (warmup excluded)")
      ->check(CLI::Range(1, 100000))
      ->capture_default_str();
  command->add_flag("--json", options.json, "Print a JSON report instead of a table");
  command->add_flag("--strict", options.strict, "Exit 3 when p95 exceeds the budget");
}

/// 解析并执行；返回进程退出码。
int run(int argc, char* argv[])
{
  // 必须在任何 GDI 调用之前：否则 125%/150% 缩放下主屏只报告逻辑尺寸。
  (void)visipilot::platform::win32::ensure_dpi_awareness();

  CLI::App app{"VisiPilot performance baseline (docs/03 §13)", "visipilot_bench"};
  app.require_subcommand(1);

  CommonOptions capture_options;
  std::string capture_backend = "win32";
  int capture_width = 0;
  int capture_height = 0;
  CLI::App* capture = app.add_subcommand("capture", "Capture the primary screen (1080p budget)");
  add_common_options(capture, capture_options, 30);
  capture->add_option("--backend", capture_backend, "win32 (real GDI) or fake (synthetic frame)")
      ->check(CLI::IsMember({"win32", "fake"}))
      ->capture_default_str();
  capture->add_option("--width", capture_width, "Override capture width (0 = primary monitor)");
  capture->add_option("--height", capture_height, "Override capture height (0 = primary monitor)");

  CommonOptions find_options;
  int find_threads = 4;
  CLI::App* find =
      app.add_subcommand("find", "Match a 200x100 template in a synthetic 1080p frame");
  add_common_options(find, find_options, 10);
  find->add_option("--threads", find_threads,
                   "OpenCV worker threads; also caps the Finder's column slices (budget uses 4)")
      ->check(CLI::Range(1, 64))
      ->capture_default_str();

  CommonOptions ocr_options;
  std::string tessdata;
  std::string language = "eng";
  CLI::App* ocr = app.add_subcommand("ocr", "Run Tesseract line OCR on a synthetic 1080p frame");
  add_common_options(ocr, ocr_options, 3);
  ocr->add_option("--tessdata", tessdata, "tessdata directory (default: auto-detect)");
  ocr->add_option("--lang", language, "Tesseract language list, e.g. eng+chi_sim")
      ->capture_default_str();

  CommonOptions click_options;
  int click_count = 1;
  CLI::App* click = app.add_subcommand("click", "Measure AutomationActor click overhead (fake)");
  add_common_options(click, click_options, 100);
  click->add_option("--count", click_count, "Click count (1 = single, 2 = double)")
      ->check(CLI::IsMember({1, 2}))
      ->capture_default_str();
  click->add_flag("--fake", "Accepted for symmetry; the fake backend is always used");

  CommonOptions all_options;
  std::string all_backend = "fake";
  int all_threads = 4;
  CLI::App* all =
      app.add_subcommand("all", "Run capture/find/ocr/click with tiny iteration counts");
  add_common_options(all, all_options, 2);
  all->add_option("--backend", all_backend, "capture backend: win32 or fake")
      ->check(CLI::IsMember({"win32", "fake"}))
      ->capture_default_str();
  all->add_option("--threads", all_threads,
                  "OpenCV worker threads; also caps the Finder's column slices")
      ->check(CLI::Range(1, 64))
      ->capture_default_str();
  all->add_option("--tessdata", tessdata, "tessdata directory (default: auto-detect)");
  all->add_option("--lang", language, "Tesseract language list")->capture_default_str();

  try
  {
    app.parse(argc, argv);
  }
  catch (const CLI::ParseError& error)
  {
    std::cerr << "visipilot_bench: " << error.what() << '\n';
    std::cerr << app.help();
    return 2;
  }

  std::vector<BenchmarkRow> rows;
  if (*capture)
  {
    rows.push_back(
        capture_backend == "fake"
            ? run_capture_fake(capture_options.iterations,
                               capture_width > 0 ? capture_width : kImageWidth,
                               capture_height > 0 ? capture_height : kImageHeight)
            : run_capture_win32(capture_options.iterations, capture_width, capture_height));
    if (capture_options.json)
    {
      std::cout << to_json(rows).dump(2) << '\n';
    }
    else
    {
      print_table(rows);
    }
    const bool failed = capture_options.strict && !rows.front().within_budget;
    return failed ? 3 : 0;
  }

  if (*find)
  {
    rows.push_back(run_find(find_options.iterations, find_threads));
    if (find_options.json)
    {
      std::cout << to_json(rows).dump(2) << '\n';
    }
    else
    {
      print_table(rows);
    }
    const bool failed = find_options.strict && !rows.front().within_budget;
    return failed ? 3 : 0;
  }

  if (*ocr)
  {
    rows.push_back(run_ocr(ocr_options.iterations, tessdata, language));
    if (ocr_options.json)
    {
      std::cout << to_json(rows).dump(2) << '\n';
    }
    else
    {
      print_table(rows);
    }
    const bool failed = ocr_options.strict && rows.front().measured && !rows.front().within_budget;
    return failed ? 3 : 0;
  }

  if (*click)
  {
    rows.push_back(run_click(click_options.iterations, click_count));
    if (click_options.json)
    {
      std::cout << to_json(rows).dump(2) << '\n';
    }
    else
    {
      print_table(rows);
    }
    const bool failed = click_options.strict && !rows.front().within_budget;
    return failed ? 3 : 0;
  }

  if (*all)
  {
    rows.push_back(all_backend == "fake"
                       ? run_capture_fake(all_options.iterations, kImageWidth, kImageHeight)
                       : run_capture_win32(all_options.iterations, 0, 0));
    rows.push_back(run_find(all_options.iterations, all_threads));
    rows.push_back(run_ocr(all_options.iterations, tessdata, language));
    rows.push_back(run_click(all_options.iterations, 1));
    if (all_options.json)
    {
      std::cout << to_json(rows).dump(2) << '\n';
    }
    else
    {
      print_table(rows);
    }
    bool over_budget = false;
    for (const BenchmarkRow& row : rows)
    {
      over_budget = over_budget || (row.measured && !row.within_budget);
    }
    return all_options.strict && over_budget ? 3 : 0;
  }

  return 2;
}

} // namespace

int main(int argc, char* argv[])
{
  try
  {
    return run(argc, argv);
  }
  catch (const std::exception& error)
  {
    std::cerr << "visipilot_bench: " << error.what() << '\n';
    return 1;
  }
}
