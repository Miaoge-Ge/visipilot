/**
 * @file  finder.h
 * @brief 模板匹配：在只读的源图上按上游 Finder 级联查找 Pattern。
 *
 * 级联（docs/01-upstream.md §4.1，v1 无掩码）：
 * 1. 模板按 DPI 比例缩放：`ratio = 源图 DPI / 模板 DPI`，ratio != 1 时重采样模板；
 * 2. `pattern.algorithm == automatic`（默认）时完全保持既有选择：常值模板
 *    （纯黑/纯白/纯色）走 TM_SQDIFF_NORMED；纯黑先把源图与模板一起 bitwise_not；
 *    其余按 exact（`pattern.exact` 或 similarity >= 0.99）选择 TM_SQDIFF_NORMED
 *    （结果取 `1 - result`）或 TM_CCOEFF_NORMED；
 * 3. 显式算法（sqdiff/ccorr/ccoeff）直接使用对应的 `cv::TemplateMatchModes`，
 *    优先于 exact/纯色改道，不做静默回退；
 * 4. `find` 在主尺度未命中、且模板够大（`resize_factor = max(1, min(w,h)/12) > 1.5`）
 *    时做多尺度粗搜（对源图缩放）+ 原图局部窗口精搜，两步都沿用同一算法；
 * 5. `find_all` 反复取 minMaxLoc 峰值，命中后按 0.8 × 模板尺寸清空邻域。
 *
 * 结果语义：
 * - `find` 返回 0 或 1 个最佳 Match；没有达到阈值的命中返回 `Error{NotFound}`。
 * - `find_all` 返回全部命中（按分数降序）；没有命中返回空 vector，不算错误。
 * - 中止：每次尺度边界、每次 findAll 迭代检查停止标志，为 true 时返回
 *   `Error{Timeout, "aborted"}`（不新增错误码，见 docs/07 Step 9）。
 *
 * 线程模型：Finder 持有源图的一份只读拷贝（`cv::Mat` 按引用计数共享像素，拷贝廉价）
 * 与停止标志；`find`/`find_all` 不修改任何成员，同一个 Finder 可以被多个线程同时查询。
 * `set_stop_flag` 只应在开始查询前调用，与查询并发调用属于数据竞争。
 */
#pragma once

#include <functional>
#include <vector>

#include "core/image.h"
#include "core/match.h"
#include "core/pattern.h"
#include "core/result.h"

namespace visipilot
{

/**
 * @brief 在固定源图上查找模板。
 *
 * 构造时拷贝源图（共享像素），因此 Finder 的生命周期不依赖调用方传入的 Image——
 * 传临时对象也不会悬垂。源图为空时构造仍成功，查询时返回 `InvalidArgument`。
 */
class Finder
{
public:
  /**
   * @brief 绑定源图。
   * @param source 被搜索的图像；可空（查询时报 InvalidArgument）。
   */
  explicit Finder(const Image& source);

  /**
   * @brief 查找最佳命中（0 或 1 个）。
   * @param pattern 模板与阈值。
   * @return 命中时返回恰含一个元素的 vector；未命中返回 `Error{NotFound}`；
   *         空源图/空模板/阈值越界/非法算法枚举返回 `InvalidArgument`；模板大于源图
   *         返回 `NotFound`；停止标志为 true 返回 `Error{Timeout, "aborted"}`。
   */
  Result<std::vector<Match>> find(const Pattern& pattern);

  /**
   * @brief 查找全部命中（按分数降序）。
   *
   * 不做多尺度粗搜（上游同：多尺度只服务单目标 find）；DPI 缩放仍然生效。
   *
   * @param pattern 模板与阈值。
   * @return 全部命中；没有命中返回空 vector（不报错）。其余错误同上，但不包含 NotFound。
   */
  Result<std::vector<Match>> find_all(const Pattern& pattern);

  /**
   * @brief 设置中止谓词。
   *
   * 谓词在每次尺度边界、每次 findAll 峰值迭代前被调用；返回 true 时查询以
   * `Error{Timeout, "aborted"}` 提前结束。传空 function 等价于"从不中止"。
   *
   * @param stop_flag 停止谓词，须可从查询线程调用（通常读一个 atomic 标志）。
   */
  void set_stop_flag(std::function<bool()> stop_flag);

private:
  /// @brief 调用停止谓词；未设置时视为 false。
  [[nodiscard]] bool stop_requested() const;

  /**
   * @brief find / find_all 的共同实现。
   * @param pattern 模板。
   * @param find_all true 时走 findAll 峰值循环，false 时走单目标级联。
   * @return 命中列表或错误。
   */
  Result<std::vector<Match>> run(const Pattern& pattern, bool find_all);

  Image source_;
  std::function<bool()> stop_flag_;
};

} // namespace visipilot
