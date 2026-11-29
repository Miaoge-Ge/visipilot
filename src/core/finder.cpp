/**
 * @file  finder.cpp
 * @brief Finder 的级联实现：DPI 缩放 → 匹配方法选择 → 多尺度粗搜/精搜 → findAll 峰值抑制。
 *
 * 匹配方法的选择（这是本文件最容易踩坑的地方，先写清楚）：
 *
 * - `Pattern::algorithm == automatic`（默认）：完全保持改造前的级联，方法选择见
 *   `automatic_plan`：
 *   - 普通模板：`TM_CCOEFF_NORMED`。它对整体亮度/对比度不敏感，正是上游默认路径。
 *   - exact（`pattern.exact` 或 similarity >= 0.99）：`TM_SQDIFF_NORMED`，再用
 *     `1 - result` 折成"越大越像"（上游 `Core.subtract(ones, result, result)`）。
 *   - **纯色模板**：必须改用 `TM_SQDIFF_NORMED`。`TM_CCOEFF_NORMED` 会先减均值，
 *     常值模板的方差为 0，归一化分母是 0，OpenCV 只能给出退化结果（全 1 或 NaN）；
 *     纯黑/纯白这类"用颜色定位"的模板在脚本里很常见（例如找一块空白输入框），
 *     不能靠碰运气。
 * - 显式算法（sqdiff_normed / ccorr_normed / ccoeff_normed）：直接使用对应的
 *   `cv::TemplateMatchModes`，优先级高于 exact 与纯色改道，**绝不静默回退**。显式
 *   sqdiff 的纯黑模板仍会反相（只是数值处理，方法没变，理由见下）；显式 ccorr/ccoeff
 *   遇到纯色模板时按 OpenCV 的定义运行，结果不做人工修正。
 * - **纯黑模板**：`TM_SQDIFF_NORMED` 的分母是 `sqrt(sum(T²) · sum(I²))`，模板全 0
 *   时分母也是 0，所以按上游做法把源图与模板**一起** `bitwise_not`（黑→白、白→黑），
 *   分母恢复非零，匹配语义不变（两边同时反相，差异度量不变）。纯白模板不需要这一
 *   步：它的 sum(T²) 非零，分母正常。
 *
 * 数值净化：SQDIFF 的 0 分母会产生 ±inf，纯色/masked 路径也可能给出 NaN 或
 * |score| > 1.0001 的越界值；`minMaxLoc` 遇到 NaN 会给出错误位置，因此统一在求极值
 * 之前 `patchNaNs` + 把越界值清零 + 把分数 clamp 到 [0, 1]（上游只对 masked 结果做，
 * v1 无掩码但对所有结果做，成本可忽略）。
 *
 * 多尺度（仅 find、非 exact、非 findAll 且 resize_factor > 1.5）：
 * `resize_factor = max(1, min(w, h) / 12)`，按 `{1.0, 0.4}` 得到候选尺度
 * `scale = resize_factor × level`。粗搜把**源图**缩小 `1/scale`（模板保持原尺寸），
 * 命中说明目标在源图里约是模板的 `scale` 倍大；随后在原图的局部窗口
 * （`margin = int(resize_factor) + 1`）里用**放大 scale 倍的模板**精搜，得到像素级坐标
 * 与真实尺寸。粗搜阈值取 `similarity - 0.15`（上游 downSimDiff），给降采样带来的
 * 分数损失留余量；粗搜全部落空即 NotFound（上游同：粗搜失败不再回退全图重扫）。
 * `scale <= 1` 的级别直接跳过：把源图放大去找更小的目标不在 v1 的成本预算内。
 *
 * 并行分块（Step 21）：
 * `matchTemplate` 的结果图在 (x, y) 只依赖源图窗口 `[x, x+cols) × [y, y+rows)`，归一化
 * 分母（CCOEFF/SQDIFF 的局部统计量）同样是这个窗口的函数，因此可以按**结果列**把源图
 * 切成 N 条、每块多带 `template.cols - 1` 列重叠，各自 `matchTemplate` + 数值净化后
 * 按列拼回一张完整结果图。拼接结果与整图调用在数学上是同一个算式，下游的 minMaxLoc、
 * findAll 峰值抑制、排序和停止谓词调用次数都完全不变——所以这里不做"每块各跑一次
 * findAll 再合并"（那会改变抑制顺序、去重规则与中止语义，语义风险高得多）。
 * 分块数见 `slice_count()`；只有结果图够大时才分块（`kMinParallelResultPixels`），
 * 小图与多尺度精搜窗口仍走单线程，因此既有单测覆盖的是与改造前逐位相同的路径。
 * 分块本身用 `cv::parallel_for_` 跑（理由见 `match_scores_parallel` 的注释）。
 */

#include "core/finder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

namespace visipilot
{
namespace
{

/// 多尺度只在缩放因子大于该值时启用（上游 resizeMinFactor）。
constexpr double kResizeMinFactor = 1.5;

/// resize_factor = max(1, min(w, h) / 12)（上游 resizeMinDownSample）。
constexpr double kResizeMinDownSample = 12.0;

/// 粗搜的接受分数 = similarity - 该余量（上游 downSimDiff）。
constexpr double kDownSimilarityDelta = 0.15;

/// 多尺度粗搜的缩放级别（上游 resizeLevels）。
constexpr std::array<double, 2> kResizeLevels{1.0, 0.4};

/// 纯色判定：各通道标准差之和小于该值即视为常值模板（上游 minThreshhold）。
constexpr double kPlainStdDevLimit = 1e-5;

/// 分数净化边界：±1.0001 之外视为数值噪声（上游 doFindMatch 的 compare 边界）。
constexpr double kScoreLimit = 1.0001;

/// findAll 峰值抑制半径 = 0.8 × 模板尺寸（上游 FindResult2.next 的 margin）。
constexpr double kPurgeMarginFactor = 0.8;

/// 分块并行的条数上限：预算口径是 4 线程，实测超过 4 条不再有额外收益。
constexpr int kMaxSlices = 4;

/// 每条分块至少要产出这么多列结果，否则线程创建 + DFT 固定开销会盖过并行收益。
constexpr int kMinSliceColumns = 32;

/// 触发分块的最小结果图规模（像素数）：小图/局部窗口不分块。
///
/// 阈值的作用是保住"小图走单线程"这条与改造前逐位相同的路径：单测里的图大多是
/// 200×150 量级（结果图约 2 万像素），findAll 与多尺度精搜的窗口更小。
constexpr std::size_t kMinParallelResultPixels = 128U * 1024U;

/**
 * @brief 模板的形态属性。
 *
 * `plain` 决定是否绕开 CCOEFF（见文件头）；`resize_factor` 决定多尺度是否启用；
 * 两者都只依赖模板本身，与源图无关。
 */
struct TemplateTraits
{
  /// @brief 三个通道都是常值（方差为 0）。
  bool plain = false;

  /// @brief 常值且均值为 0（纯黑）。
  bool black = false;

  /// @brief 多尺度缩放因子：max(1, min(w, h) / 12)。
  double resize_factor = 1.0;
};

/**
 * @brief 一次匹配的算法选择。
 */
struct MatchPlan
{
  /// @brief OpenCV 的 matchTemplate 方法。
  int method = cv::TM_CCOEFF_NORMED;

  /// @brief 匹配前是否把源图与模板一起 bitwise_not（仅纯黑模板需要）。
  bool invert = false;

  /// @brief 是否把结果折算成 `1 - result`（TM_SQDIFF_NORMED 才有）。
  bool difference = false;
};

/// @brief 去掉 alpha：v1 不做掩码，BGRA 与 BGR 走同一套匹配（Step 22 再按 alpha 建掩码）。
cv::Mat to_bgr(const cv::Mat& mat)
{
  if (mat.channels() == 4)
  {
    cv::Mat bgr;
    cv::cvtColor(mat, bgr, cv::COLOR_BGRA2BGR);
    return bgr;
  }
  return mat;
}

// Extract once per image before matching or partitioning the score map.
cv::Mat feature_image(const cv::Mat& bgr, MatchAlgorithm algorithm)
{
  if (algorithm == MatchAlgorithm::chroma)
  {
    cv::Mat lab;
    cv::cvtColor(bgr, lab, cv::COLOR_BGR2Lab);
    std::vector<cv::Mat> channels;
    cv::split(lab, channels);
    // Keep a* and b*, removing the lightness component.
    cv::Mat chroma;
    cv::merge(std::vector<cv::Mat>{channels[1], channels[2]}, chroma);
    return chroma;
  }
  if (algorithm != MatchAlgorithm::gray && algorithm != MatchAlgorithm::edge) return bgr;
  cv::Mat gray;
  cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
  if (algorithm == MatchAlgorithm::gray) return gray;
  cv::Mat dx, dy, magnitude;
  cv::Sobel(gray, dx, CV_32F, 1, 0);
  cv::Sobel(gray, dy, CV_32F, 0, 1);
  cv::magnitude(dx, dy, magnitude);
  return magnitude;
}

/// @brief 计算模板的纯色/黑色属性与多尺度因子。
TemplateTraits describe_template(const cv::Mat& templ)
{
  TemplateTraits traits;

  // 上游用 meanStdDev 之后把各通道的标准差、均值分别求和：单通道比较会把
  // "三通道各自常值但不同值"的彩色纯色模板漏判，求和则能覆盖。
  cv::Scalar mean;
  cv::Scalar stddev;
  cv::meanStdDev(templ, mean, stddev);
  double stddev_sum = 0.0;
  double mean_sum = 0.0;
  for (int channel = 0; channel < 4; ++channel)
  {
    stddev_sum += stddev[channel];
    mean_sum += mean[channel];
  }
  traits.plain = stddev_sum < kPlainStdDevLimit;
  traits.black = traits.plain && mean_sum < kPlainStdDevLimit;
  traits.resize_factor =
      std::max(1.0, static_cast<double>(std::min(templ.cols, templ.rows)) / kResizeMinDownSample);
  return traits;
}

/// @brief `automatic` 的方法选择：按 exact / 纯色属性（理由见文件头）。
MatchPlan automatic_plan(bool exact, const TemplateTraits& traits)
{
  if (traits.plain)
  {
    // 纯色（含纯黑/纯白）走 SQDIFF；纯黑额外反相，避免 SQDIFF 的 0 分母。
    return MatchPlan{cv::TM_SQDIFF_NORMED, traits.black, true};
  }
  if (exact)
  {
    return MatchPlan{cv::TM_SQDIFF_NORMED, false, true};
  }
  return MatchPlan{cv::TM_CCOEFF_NORMED, false, false};
}

/**
 * @brief 按 `Pattern::algorithm` 选择匹配方法。
 *
 * automatic 走 `automatic_plan`（与改造前逐位相同）；显式算法直接映射到 OpenCV
 * 模式，不查看 exact/纯色属性，也不会回退到别的模式。显式 sqdiff 对纯黑模板仍反相：
 * 那是为了避免 SQDIFF 的 0 分母，方法本身没有改变（见文件头）。
 *
 * @param pattern 模板（读取 algorithm 与 exact）。
 * @param traits  模板形态属性。
 * @return 匹配计划；非法枚举值（越界 cast）返回 `InvalidArgument`。
 */
Result<MatchPlan> plan_for(const Pattern& pattern, const TemplateTraits& traits)
{
  switch (pattern.algorithm)
  {
  case MatchAlgorithm::gray:
    return automatic_plan(false, traits);
  case MatchAlgorithm::edge:
    if (traits.plain) return Error{ErrorCode::InvalidArgument, "template has no usable edges"};
    return MatchPlan{cv::TM_CCORR_NORMED, false, false};
  case MatchAlgorithm::chroma:
    return MatchPlan{cv::TM_SQDIFF, false, true};
  case MatchAlgorithm::automatic:
    return automatic_plan(pattern.exact_match(), traits);
  case MatchAlgorithm::sqdiff_normed:
    return MatchPlan{cv::TM_SQDIFF_NORMED, traits.black, true};
  case MatchAlgorithm::ccorr_normed:
    return MatchPlan{cv::TM_CCORR_NORMED, false, false};
  case MatchAlgorithm::ccoeff_normed:
    return MatchPlan{cv::TM_CCOEFF_NORMED, false, false};
  }
  return Error{ErrorCode::InvalidArgument,
               "unknown match algorithm " + std::to_string(static_cast<int>(pattern.algorithm)) +
                   " (expected automatic, sqdiff_normed, ccorr_normed or ccoeff_normed)"};
}

/// @brief 把 |value| > kScoreLimit 的格子清零（±inf/溢出值对 minMaxLoc 是毒药）。
void clear_out_of_range(cv::Mat& scores)
{
  cv::Mat outside;
  cv::compare(scores, kScoreLimit, outside, cv::CMP_GT);
  scores.setTo(0.0, outside);
  cv::compare(scores, -kScoreLimit, outside, cv::CMP_LT);
  scores.setTo(0.0, outside);
}

/// @brief 把分数收敛到 [0, 1]，保持"越大越像"的契约。
void clamp_unit(cv::Mat& scores)
{
  cv::Mat outside;
  cv::compare(scores, 0.0, outside, cv::CMP_LT);
  scores.setTo(0.0, outside);
  cv::compare(scores, 1.0, outside, cv::CMP_GT);
  scores.setTo(1.0, outside);
}

/**
 * @brief 在源图上跑一次 matchTemplate，返回归一化后的分数图（越大越像）。
 *
 * 调用方保证 `templ` 不大于 `image`、两者同为 BGR。
 */
cv::Mat match_scores(const cv::Mat& image, const cv::Mat& templ, const MatchPlan& plan)
{
  cv::Mat raw;
  if (plan.invert)
  {
    // 源图与模板同时反相：差异度量不变，但纯黑模板的分母不再为 0。
    cv::Mat inverted_image;
    cv::Mat inverted_template;
    cv::bitwise_not(image, inverted_image);
    cv::bitwise_not(templ, inverted_template);
    cv::matchTemplate(inverted_image, inverted_template, raw, plan.method);
  }
  else
  {
    cv::matchTemplate(image, templ, raw, plan.method);
  }

  if (plan.method == cv::TM_SQDIFF)
  {
    // Convert squared Lab chroma errors to a bounded mean-distance score.
    raw *= 1.0 / static_cast<double>(templ.total());
    cv::max(raw, 0.0, raw);
    cv::sqrt(raw, raw);
    raw = 1.0 - raw / 128.0;
    clamp_unit(raw);
    return raw;
  }
  cv::Mat scores;
  if (plan.difference)
  {
    // 先取反再净化：raw 里的 ±inf 取反后仍是 ±inf，会被 clear_out_of_range 清成 0；
    // 若先净化再取反，inf 会被清成 0，1 - 0 反而变成满分，制造假命中。
    cv::Mat ones = cv::Mat::ones(raw.size(), CV_32F);
    cv::subtract(ones, raw, scores);
  }
  else
  {
    scores = raw;
  }

  // CCOEFF 在常值窗口（纯色背景）上会给出 NaN：清零后这些位置永远不可能过阈值，
  // 但 minMaxLoc 仍能安全地找到真实峰值。
  cv::patchNaNs(scores, 0.0);
  clear_out_of_range(scores);
  clamp_unit(scores);
  return scores;
}

/**
 * @brief 本次调用使用的分块条数：`min(kMaxSlices, hardware_concurrency, cv::getNumThreads())`。
 *
 * 为什么借用 `cv::getNumThreads()` 而不是新增参数：公开头文件（finder.h）的 API 已冻结，
 * 不给 Finder 加线程数入口；而 `visipilot_bench --threads N` 正是用 `cv::setNumThreads(N)`
 * 表达"这台机器允许 N 个线程"，所以它天然就是 Finder 的并行度旋钮。这样 `--threads 1`
 * 会退化成与改造前逐位相同的单线程整图匹配，方便做 A/B 与回归对照；不设置时 OpenCV
 * 返回核数，实际上限由 `kMaxSlices` 决定。
 */
int slice_count()
{
  int slices = kMaxSlices;

  const unsigned int hardware = std::thread::hardware_concurrency();
  if (hardware > 0)
  {
    slices = std::min(slices, static_cast<int>(hardware));
  }

  const int opencv_threads = cv::getNumThreads();
  if (opencv_threads > 0)
  {
    slices = std::min(slices, opencv_threads);
  }

  return std::max(1, slices);
}

/**
 * @brief `match_scores` 的分块并行版本：结果与整图调用逐元素等价。
 *
 * @param image 源图（BGR，不小于模板）。
 * @param templ 模板（BGR）。
 * @param plan  匹配方法（见 `plan_for`）。
 * @return 与 `match_scores(image, templ, plan)` 尺寸/类型/数值一致的分数图。
 *
 * 切法：把**结果列** `[0, result_cols)` 切成 N 段，第 i 段的结果列是 `[c0, c1)`，
 * 对应的源图列是 `[c0, c1 + templ.cols - 1)`——重叠的 `templ.cols - 1` 列正是每个
 * 结果列需要的模板宽度减一。源图切片是 ROI 视图（不拷贝像素），每块内部的
 * `match_scores` 与该块单独匹配时完全相同，因此拼回来的图就是整图匹配的结果。
 *
 * 为什么用 `cv::parallel_for_` 而不是每次 `std::thread`：
 * - 线程来自 OpenCV 已有的线程池，没有每次调用的建/销线程开销；
 * - 分块内部还会调用 `matchTemplate`（其实现自己也会 `parallel_for_`）。OpenCV 用一个
 *   **进程级**的"嵌套并行"标志保证同一时刻只有一层并行区域真正展开，所以分块里的
 *   内层并行会退化成本线程顺序执行——正好避免 N 条分块 × M 个内层线程的线程轰炸。
 *   实测（1080p / 200×100 CCOEFF，16 核）：整图单线程 230 ms；4 条分块 63–93 ms，
 *   p95 ≈ 82 ms；而 4 条分块各自再放开 4 个 OpenCV 线程时反而从 85 ms 涨到 93 ms。
 *
 * 异常：分块体抛出的异常由 OpenCV 的 `parallel_for_` 捕获并在区域结束后原样重抛，
 * 调用方看到的行为与单线程版本一致。
 */
class SliceMatchBody : public cv::ParallelLoopBody
{
public:
  SliceMatchBody(const cv::Mat& image, const cv::Mat& templ, const MatchPlan& plan, cv::Mat& scores)
      : image_(image), templ_(templ), plan_(plan), scores_(scores)
  {
  }

  void operator()(const cv::Range& range) const override
  {
    // range 是结果列区间；区间宽度可以大于 1（并行后端合并分条时），此时这里退化成
    // 一次更宽的分块匹配——结果仍然正确，只是并行度变低。
    const int first = range.start;
    const int last = range.end;
    const cv::Mat slice = image_(cv::Rect(first, 0, (last - first) + templ_.cols - 1, image_.rows));
    const cv::Mat part = match_scores(slice, templ_, plan_);
    part.copyTo(scores_(cv::Rect(first, 0, last - first, scores_.rows)));
  }

private:
  const cv::Mat& image_;
  const cv::Mat& templ_;
  const MatchPlan& plan_;
  cv::Mat& scores_;
};

cv::Mat match_scores_parallel(const cv::Mat& image, const cv::Mat& templ, const MatchPlan& plan)
{
  const int result_cols = image.cols - templ.cols + 1;
  const int result_rows = image.rows - templ.rows + 1;
  if (result_cols <= 0 || result_rows <= 0)
  {
    // 调用方保证模板不大于源图；这里只兜底，让 OpenCV 自己报出同样的错误。
    return match_scores(image, templ, plan);
  }

  const int slices = std::min(slice_count(), result_cols / kMinSliceColumns);
  const std::size_t result_pixels =
      static_cast<std::size_t>(result_cols) * static_cast<std::size_t>(result_rows);
  // 分块数不到 2，或结果图太小（多尺度精搜窗口、单测里的小图）：走单线程整图路径，
  // 与改造前的实现逐位相同。
  if (slices <= 1 || result_pixels < kMinParallelResultPixels)
  {
    return match_scores(image, templ, plan);
  }

  cv::Mat scores(result_rows, result_cols, CV_32F);
  // nstripes = 分块数：OpenCV 把 [0, result_cols) 均分成 N 条，每条一个 SliceMatchBody
  // 调用。每个分条只写自己那些列，因此并发写同一张 scores 不存在数据竞争。
  cv::parallel_for_(cv::Range(0, result_cols), SliceMatchBody{image, templ, plan, scores},
                    static_cast<double>(slices));
  return scores;
}

/**
 * @brief 按 DPI 比例缩放模板：`ratio = 源图 DPI / 模板 DPI`。
 *
 * 物理像素与 DPI 成正比：96 dpi 的 40×30 模板在 192 dpi 的源图上应占 80×60 像素。
 * 坐标不用回算——matchTemplate 的结果本来就落在源图像素坐标里，缩放后的模板尺寸
 * 才是 Match.rect 的宽高。
 *
 * 用 INTER_LINEAR 与上游 Mode 2 一致；比例非整数时（例如 144/96），显式算尺寸并至少
 * 保留 1 像素，避免 1×1 模板被缩成 0。
 */
cv::Mat prepare_template(const Image& source, const Pattern& pattern)
{
  // Image 的不变量保证 dpi() 恒为正（未知按 96），这里不再重复判空/判负。
  cv::Mat templ = to_bgr(pattern.image.mat());
  const int source_dpi = source.dpi();
  const int template_dpi = pattern.image.dpi();
  if (source_dpi == template_dpi)
  {
    return templ;
  }

  const double ratio = static_cast<double>(source_dpi) / static_cast<double>(template_dpi);
  const int width = std::max(1, static_cast<int>(std::lround(templ.cols * ratio)));
  const int height = std::max(1, static_cast<int>(std::lround(templ.rows * ratio)));
  cv::Mat scaled;
  cv::resize(templ, scaled, cv::Size(width, height), 0.0, 0.0, cv::INTER_LINEAR);
  return scaled;
}

/// @brief 尺寸的日志/错误文本，形如 "40x30"。
std::string format_size(const cv::Mat& mat)
{
  return std::to_string(mat.cols) + "x" + std::to_string(mat.rows);
}

/**
 * @brief 多尺度粗搜 + 局部精搜。
 *
 * @return 命中时返回 Match；所有尺度都没有过阈值返回 nullopt；
 *         停止谓词为 true 返回 `Error{Timeout, "aborted"}`。
 */
Result<std::optional<Match>> find_at_scales(const cv::Mat& source, const cv::Mat& templ,
                                            const TemplateTraits& traits, const MatchPlan& plan,
                                            double similarity, const std::function<bool()>& stop)
{
  const int margin = static_cast<int>(traits.resize_factor) + 1;
  for (const double level : kResizeLevels)
  {
    if (stop())
    {
      return Error{ErrorCode::Timeout, "aborted"};
    }

    const double scale = traits.resize_factor * level;
    if (scale <= 1.0)
    {
      // 目标比模板还小：需要放大源图整张去找，v1 不做（成本与收益不成比例）。
      continue;
    }

    // 粗搜：源图缩到 1/scale，模板保持原尺寸。命中说明目标约是模板的 scale 倍大。
    const double inverse = 1.0 / scale;
    cv::Mat coarse_source;
    cv::resize(source, coarse_source, cv::Size(), inverse, inverse, cv::INTER_AREA);
    if (templ.cols > coarse_source.cols || templ.rows > coarse_source.rows)
    {
      // 模板比缩放后的源图还大：这个尺度不可能有解（也可能说明源图太小）。
      continue;
    }
    // 粗搜同样分块：缩放后的源图仍可能很大（1080p 的 1/2 也有 96 万像素）。
    const cv::Mat coarse_scores = match_scores_parallel(coarse_source, templ, plan);
    cv::Point coarse_location;
    double coarse_score = 0.0;
    cv::minMaxLoc(coarse_scores, nullptr, &coarse_score, nullptr, &coarse_location);
    if (coarse_score < similarity - kDownSimilarityDelta)
    {
      continue;
    }

    // 精搜：把模板放大 scale 倍，在原图以粗搜峰值（乘回比例）为中心的窗口里找。
    cv::Mat scaled_template;
    cv::resize(templ, scaled_template, cv::Size(), scale, scale, cv::INTER_LINEAR);
    const int peak_x = static_cast<int>(std::lround(coarse_location.x * scale));
    const int peak_y = static_cast<int>(std::lround(coarse_location.y * scale));
    const int window_x = std::max(0, peak_x - margin);
    const int window_y = std::max(0, peak_y - margin);
    const int window_w = std::min(scaled_template.cols + 2 * margin, source.cols - window_x);
    const int window_h = std::min(scaled_template.rows + 2 * margin, source.rows - window_y);
    if (window_w < scaled_template.cols || window_h < scaled_template.rows)
    {
      // 窗口被源图边界裁到放不下模板（粗搜峰值贴边）：这个尺度作废。
      continue;
    }

    const cv::Rect window{window_x, window_y, window_w, window_h};
    // 精搜窗口只有模板 + 2×margin 大：分块收益为负，match_scores_parallel 会按
    // kMinParallelResultPixels 自动退回单线程，这里仍走同一个入口以保持路径唯一。
    const cv::Mat window_scores = match_scores_parallel(source(window), scaled_template, plan);
    cv::Point location;
    double score = 0.0;
    cv::minMaxLoc(window_scores, nullptr, &score, nullptr, &location);
    if (score < similarity)
    {
      continue;
    }
    return std::optional<Match>{Match{Rect{window_x + location.x, window_y + location.y,
                                           scaled_template.cols, scaled_template.rows},
                                      score}};
  }

  return std::optional<Match>{};
}

/**
 * @brief 用一张已经准备好的模板跑单次查找（直接匹配 + 可选多尺度）。
 *
 * @return 命中时返回 Match；未命中返回 nullopt；停止/参数错误返回 Error。
 */
Result<std::optional<Match>> locate_single(const cv::Mat& source, const cv::Mat& templ,
                                           const Pattern& pattern,
                                           const std::function<bool()>& stop)
{
  const TemplateTraits traits = describe_template(templ);
  Result<MatchPlan> plan = plan_for(pattern, traits);
  if (!plan.has_value())
  {
    return plan.error();
  }
  const MatchPlan& selected = plan.value();
  const cv::Mat scores = match_scores_parallel(source, templ, selected);

  cv::Point location;
  double score = 0.0;
  cv::minMaxLoc(scores, nullptr, &score, nullptr, &location);
  if (score >= pattern.similarity)
  {
    return std::optional<Match>{Match{Rect{location.x, location.y, templ.cols, templ.rows}, score}};
  }

  if (!pattern.exact_match() && traits.resize_factor > kResizeMinFactor)
  {
    return find_at_scales(source, templ, traits, selected, pattern.similarity, stop);
  }
  return std::optional<Match>{};
}

/**
 * @brief findAll 的峰值循环：每次取最高峰，命中后清空其 0.8×模板 邻域。
 *
 * 清空范围与上游一致：以峰值为中心、`±0.8 × 模板尺寸` 的矩形（clamp 到结果图内）。
 * 半径至少取 1，保证每次循环至少清掉峰值本身——1×1 模板下 `int(0.8)` 是 0，
 * 不兜底就会原地打转。
 *
 * @return 命中列表（分数降序）；停止谓词为 true 返回 `Error{Timeout, "aborted"}`。
 */
Result<std::vector<Match>> collect_matches(cv::Mat scores, const cv::Mat& templ, double similarity,
                                           const std::function<bool()>& stop)
{
  std::vector<Match> matches;
  const int margin_x = std::max(1, static_cast<int>(templ.cols * kPurgeMarginFactor));
  const int margin_y = std::max(1, static_cast<int>(templ.rows * kPurgeMarginFactor));

  while (true)
  {
    if (stop())
    {
      return Error{ErrorCode::Timeout, "aborted"};
    }

    cv::Point location;
    double score = 0.0;
    cv::minMaxLoc(scores, nullptr, &score, nullptr, &location);
    // score <= 0 直接停：归一化分数为 0 等于"完全不像"，继续循环只会在纯色区域
    // 无限产出假命中（similarity 允许为 0，不兜底就是死循环）。
    if (score < similarity || score <= 0.0)
    {
      break;
    }

    matches.push_back(Match{Rect{location.x, location.y, templ.cols, templ.rows}, score});

    const int left = std::max(0, location.x - margin_x);
    const int top = std::max(0, location.y - margin_y);
    const int right = std::min(scores.cols, location.x + margin_x);
    const int bottom = std::min(scores.rows, location.y + margin_y);
    // 半径至少为 1，且峰值一定落在 [0, cols) × [0, rows) 内，所以这个矩形恒非空。
    scores(cv::Rect{left, top, right - left, bottom - top}).setTo(0.0);
  }

  // 分数降序；同分时按 y、x 排序，保证结果与检测顺序无关（可复现）。
  std::stable_sort(matches.begin(), matches.end(),
                   [](const Match& first, const Match& second)
                   {
                     if (first.score != second.score)
                     {
                       return first.score > second.score;
                     }
                     if (first.rect.y != second.rect.y)
                     {
                       return first.rect.y < second.rect.y;
                     }
                     return first.rect.x < second.rect.x;
                   });
  return matches;
}

} // namespace

/**
 * @brief 诊断探针：本次调用会用的分块条数（供 `visipilot_bench` 报告实测并行度）。
 *
 * 公开头文件（finder.h）的 API 已冻结，所以这里刻意不写进头文件；`src/bench/bench.cpp`
 * 自己写一份 extern 声明。语义上它只是 `slice_count()` 的只读视图，不改变任何匹配行为。
 */
int finder_slice_count_for_diagnostics()
{
  return slice_count();
}

Finder::Finder(const Image& source) : source_(source)
{
}

void Finder::set_stop_flag(std::function<bool()> stop_flag)
{
  stop_flag_ = std::move(stop_flag);
}

bool Finder::stop_requested() const
{
  return stop_flag_ && stop_flag_();
}

Result<std::vector<Match>> Finder::find(const Pattern& pattern)
{
  return run(pattern, false);
}

Result<std::vector<Match>> Finder::find_all(const Pattern& pattern)
{
  return run(pattern, true);
}

Result<std::vector<Match>> Finder::run(const Pattern& pattern, bool find_all)
{
  const Result<void> validation = pattern.validate();
  if (!validation.has_value())
  {
    return validation.error();
  }
  if (source_.empty())
  {
    return Error{ErrorCode::InvalidArgument, "source image is empty"};
  }
  if (stop_requested())
  {
    return Error{ErrorCode::Timeout, "aborted"};
  }

  const cv::Mat source = feature_image(to_bgr(source_.mat()), pattern.algorithm);
  const cv::Mat raw_bgr = to_bgr(pattern.image.mat());
  const cv::Mat dpi_template = feature_image(prepare_template(source_, pattern), pattern.algorithm);
  const cv::Mat raw_template = raw_bgr.size() == dpi_template.size() ? dpi_template : feature_image(raw_bgr, pattern.algorithm);
  if (dpi_template.cols > source.cols || dpi_template.rows > source.rows)
  {
    return Error{ErrorCode::NotFound, "pattern " + format_size(dpi_template) +
                                          " is larger than source " + format_size(source)};
  }

  const auto stop = [this] { return stop_requested(); };

  if (find_all)
  {
    Result<MatchPlan> dpi_plan = plan_for(pattern, describe_template(dpi_template));
    if (!dpi_plan.has_value())
    {
      return dpi_plan.error();
    }
    Result<std::vector<Match>> matches =
        collect_matches(match_scores_parallel(source, dpi_template, dpi_plan.value()), dpi_template,
                        pattern.similarity, stop);
    if (!matches.has_value() || !matches.value().empty() || raw_template.cols == dpi_template.cols)
    {
      return matches;
    }
    if (raw_template.cols > source.cols || raw_template.rows > source.rows)
    {
      return matches;
    }
    // A PNG without correct pHYs metadata (or a screenshot saved by a tool that
    // omits it) is already in screen pixels; retry with the untouched template
    // instead of returning an empty list.
    Result<MatchPlan> raw_plan = plan_for(pattern, describe_template(raw_template));
    if (!raw_plan.has_value())
    {
      return raw_plan.error();
    }
    return collect_matches(match_scores_parallel(source, raw_template, raw_plan.value()),
                           raw_template, pattern.similarity, stop);
  }

  Result<std::optional<Match>> located = locate_single(source, dpi_template, pattern, stop);
  if (!located.has_value())
  {
    return located.error();
  }
  if (located.value().has_value())
  {
    return std::vector<Match>{*located.value()};
  }

  if (raw_template.cols != dpi_template.cols || raw_template.rows != dpi_template.rows)
  {
    if (raw_template.cols > source.cols || raw_template.rows > source.rows)
    {
      return Error{ErrorCode::NotFound,
                   "no match above similarity " + std::to_string(pattern.similarity)};
    }
    located = locate_single(source, raw_template, pattern, stop);
    if (!located.has_value())
    {
      return located.error();
    }
    if (located.value().has_value())
    {
      return std::vector<Match>{*located.value()};
    }
  }

  return Error{ErrorCode::NotFound,
               "no match above similarity " + std::to_string(pattern.similarity)};
}

} // namespace visipilot
