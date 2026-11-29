/**
 * @file  pattern.h
 * @brief 待查找的模板：图像 + 相似度阈值 + 目标偏移 + exact 开关 + 匹配算法。
 *
 * 为什么是"数据 + 校验"而不是"会自己查找的对象"：Pattern 在脚本 API 里是可复用的
 * 值（同一张模板被不同 Region/Finder 反复使用），它不该持有屏幕或 Finder 状态。
 * 因此这里只提供构造与 `validate()`，真正的校验错误由 Finder 统一上报（错误通道
 * 必须集中在 `Result<T>` 上，调用方不用为"模板坏了"写第二套异常处理）。
 *
 * 四个语义字段：
 * - `similarity`：接受阈值，必须落在 [0, 1]；默认 0.7（与上游 Settings.MinSimilarity 一致）。
 * - `exact`：强制走 TM_SQDIFF_NORMED 的精确路径。上游 `Pattern.exact()` 内部把
 *   similarity 设成 0.99，本层的 `exact` 是显式开关，两者取"或"——
 *   `similarity >= 0.99` 自动算 exact，显式置位也立刻生效（见 `exact_match()`）。
 * - `target_offset`：命中后相对矩形左上角的目标点偏移。v1 只保存不使用，
 *   Step 11 的 Region/Pattern 层再消费它（docs/02-scope.md §5）。
 * - `algorithm`：匹配算法。`automatic`（默认）保持 v1 的 exact/纯色级联；显式算法
 *   直接映射到对应的 `cv::TemplateMatchModes`，**优先于** `exact` 的方法选择，且不会
 *   因为模板是纯色/纯黑就改道（显式 sqdiff 对纯黑仍会反相以避免 0 分母，但方法不变；
 *   `exact` 仍关闭多尺度，见 Finder 的说明）。
 *
 * 本文件是 header-only：校验逻辑很小，单独一个 .cpp 只会增加链接面。
 */
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "core/geometry.h"
#include "core/image.h"
#include "core/result.h"

namespace visipilot
{

/// 默认相似度阈值（上游 Settings.MinSimilarity 的默认值）。
inline constexpr double kDefaultSimilarity = 0.7;

/// 达到该相似度即视为"精确匹配"（上游 `isExact()`：similarity >= 0.99）。
inline constexpr double kExactSimilarity = 0.99;

/**
 * @brief 模板匹配算法（与 OpenCV 的 `cv::TemplateMatchModes` 一一对应）。
 *
 * `automatic` 是默认值，行为与改造前完全一致：exact 走 TM_SQDIFF_NORMED，纯色模板
 * 走 TM_SQDIFF_NORMED（纯黑反相），其余走 TM_CCOEFF_NORMED。显式算法则只使用指定的
 * 模式，不再根据 exact/纯色属性改道——需要新算法时在这里加枚举值，并在
 * `to_string`/`from_string`（本文件）与 Finder 的 `plan_for`（finder.cpp）各加一条。
 */
enum class MatchAlgorithm
{
  gray,
  edge,
  chroma,
  automatic,     ///< 按 exact/纯色自动选择（默认，与 v1 一致）
  sqdiff_normed, ///< cv::TM_SQDIFF_NORMED，分数折算成 1 - value
  ccorr_normed,  ///< cv::TM_CCORR_NORMED（普通相关，对亮度敏感）
  ccoeff_normed, ///< cv::TM_CCOEFF_NORMED（去均值相关，对亮度不敏感）
};

/// @brief 全部算法（顺序与枚举声明一致；矩阵测试可遍历它，新增算法时同步这里）。
inline constexpr std::array<MatchAlgorithm, 7> k_all_match_algorithms{
    MatchAlgorithm::automatic, MatchAlgorithm::sqdiff_normed, MatchAlgorithm::ccorr_normed,
    MatchAlgorithm::ccoeff_normed, MatchAlgorithm::gray, MatchAlgorithm::edge, MatchAlgorithm::chroma};

/**
 * @brief 枚举值是否在合法范围内（防止越界 cast 静默进入匹配路径）。
 * @param algorithm 待检查的算法。
 * @return 属于 `k_all_match_algorithms` 时返回 true。
 */
[[nodiscard]] inline constexpr bool is_valid_algorithm(MatchAlgorithm algorithm) noexcept
{
  for (const MatchAlgorithm candidate : k_all_match_algorithms)
  {
    if (candidate == algorithm)
    {
      return true;
    }
  }
  return false;
}

/// @brief ASCII 大小写不敏感比较（不分配内存，`from_string` 可在 noexcept 下使用）。
[[nodiscard]] inline bool ascii_equals_ignore_case(std::string_view left,
                                                   std::string_view right) noexcept
{
  if (left.size() != right.size())
  {
    return false;
  }
  for (std::size_t index = 0; index < left.size(); ++index)
  {
    char first = left[index];
    char second = right[index];
    if (first >= 'A' && first <= 'Z')
    {
      first = static_cast<char>(first - 'A' + 'a');
    }
    if (second >= 'A' && second <= 'Z')
    {
      second = static_cast<char>(second - 'A' + 'a');
    }
    if (first != second)
    {
      return false;
    }
  }
  return true;
}

/**
 * @brief 算法到稳定短名的映射（CLI 帮助、JSON 与日志使用）。
 * @param algorithm 算法。
 * @return "auto"/"sqdiff"/"ccorr"/"ccoeff"；非法枚举值返回 "unknown"。
 */
[[nodiscard]] inline std::string_view to_string(MatchAlgorithm algorithm) noexcept
{
  switch (algorithm)
  {
  case MatchAlgorithm::gray: return "gray";
  case MatchAlgorithm::edge: return "edge";
  case MatchAlgorithm::chroma: return "chroma";
  case MatchAlgorithm::automatic:
    return "auto";
  case MatchAlgorithm::sqdiff_normed:
    return "sqdiff";
  case MatchAlgorithm::ccorr_normed:
    return "ccorr";
  case MatchAlgorithm::ccoeff_normed:
    return "ccoeff";
  }
  return "unknown";
}

/**
 * @brief 字符串转算法：大小写不敏感，接受 auto/automatic、sqdiff、ccorr、ccoeff
 *        以及它们带 `_normed` 后缀的形式（如 "CCOEFF_NORMED"）。
 * @param text 输入文本。
 * @return 解析成功返回算法；无法识别返回 `std::nullopt`。调用方必须把它转成
 *         `InvalidArgument`，**不要**静默回退到 automatic。
 */
[[nodiscard]] inline std::optional<MatchAlgorithm> from_string(std::string_view text) noexcept
{
  for (const auto feature : {MatchAlgorithm::gray, MatchAlgorithm::edge, MatchAlgorithm::chroma})
  {
    if (ascii_equals_ignore_case(text, to_string(feature))) return feature;
  }
  if (ascii_equals_ignore_case(text, "auto") || ascii_equals_ignore_case(text, "automatic"))
  {
    return MatchAlgorithm::automatic;
  }
  if (ascii_equals_ignore_case(text, "sqdiff") || ascii_equals_ignore_case(text, "sqdiff_normed"))
  {
    return MatchAlgorithm::sqdiff_normed;
  }
  if (ascii_equals_ignore_case(text, "ccorr") || ascii_equals_ignore_case(text, "ccorr_normed"))
  {
    return MatchAlgorithm::ccorr_normed;
  }
  if (ascii_equals_ignore_case(text, "ccoeff") || ascii_equals_ignore_case(text, "ccoeff_normed"))
  {
    return MatchAlgorithm::ccoeff_normed;
  }
  return std::nullopt;
}

/**
 * @brief 模板：一张图 + 查找参数。
 */
class Pattern
{
public:
  /// @brief 构造空模板（image 为空、similarity = 0.7）；Finder 会以 InvalidArgument 拒绝。
  Pattern() = default;

  /**
   * @brief 用模板图像构造。
   * @param image 模板像素（BGR/BGRA、DPI 随图像携带）。
   * @param similarity 接受阈值，默认 0.7。
   */
  explicit Pattern(Image image, double similarity = kDefaultSimilarity)
      : image(std::move(image)), similarity(similarity)
  {
  }

  /**
   * @brief 用模板图像、阈值与目标偏移构造。
   * @param image 模板像素。
   * @param similarity 接受阈值。
   * @param target_offset 命中后的目标点偏移（v1 只保存）。
   */
  Pattern(Image image, double similarity, Offset target_offset)
      : image(std::move(image)), similarity(similarity), target_offset(target_offset)
  {
  }

  /**
   * @brief 校验模板是否可用于查找。
   *
   * 刻意不校验模板尺寸（由 Finder 对照源图判断）与 target_offset（v1 不使用）：
   * 只拦"空图"、"阈值越界"与"非法算法枚举"这三个会让 Finder 无法给出有意义结果
   * 的情况。NaN 也会被第二项拦下——`similarity >= 0.0 && similarity <= 1.0` 对 NaN
   * 为 false。
   *
   * @return 合法时返回空 Result；空图、阈值越界或未知算法返回 `InvalidArgument`
   *         （带具体数值）。
   */
  [[nodiscard]] Result<void> validate() const
  {
    if (image.empty())
    {
      return Error{ErrorCode::InvalidArgument, "pattern image is empty"};
    }
    if (!(similarity >= 0.0 && similarity <= 1.0))
    {
      return Error{ErrorCode::InvalidArgument,
                   "pattern similarity " + std::to_string(similarity) + " is outside [0, 1]"};
    }
    if (!is_valid_algorithm(algorithm))
    {
      return Error{ErrorCode::InvalidArgument,
                   "unknown match algorithm " + std::to_string(static_cast<int>(algorithm))};
    }
    return {};
  }

  /**
   * @brief 是否要求精确匹配。
   *
   * `automatic` 下这个标志决定 TM_SQDIFF_NORMED；显式算法下它只用于关闭多尺度
   * （方法由 `algorithm` 决定，见 Finder 的说明）。
   *
   * @return `exact` 为 true 或 similarity >= 0.99 时返回 true。
   */
  [[nodiscard]] bool exact_match() const noexcept
  {
    return exact || similarity >= kExactSimilarity;
  }

  /**
   * @brief 设置匹配算法并返回自身，便于链式构造。
   *
   * @code
   * Pattern pattern = make_pattern(tile).with_algorithm(MatchAlgorithm::ccoeff_normed);
   * @endcode
   *
   * @param value 算法。
   * @return `*this` 的引用（调用方须保证原对象仍然存活）。
   */
  Pattern& with_algorithm(MatchAlgorithm value) noexcept
  {
    algorithm = value;
    return *this;
  }

  /// @brief 模板像素（含 DPI 与来源路径）。
  Image image;

  /// @brief 接受阈值，必须落在 [0, 1]；默认 0.7。
  double similarity = kDefaultSimilarity;

  /// @brief 命中后的目标点偏移（v1 只保存，Step 11 消费）。
  Offset target_offset{};

  /// @brief 是否强制精确匹配（等价于把 similarity 提到 0.99）。
  bool exact = false;

  /// @brief 匹配算法；默认 automatic，保持 v1 的完全相同的选择逻辑。
  ///
  /// 放在字段末尾：既有构造函数的参数顺序与聚合语义都不变，老代码无需改动。
  MatchAlgorithm algorithm = MatchAlgorithm::automatic;
};

} // namespace visipilot
