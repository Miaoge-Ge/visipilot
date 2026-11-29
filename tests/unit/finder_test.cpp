/**
 * @file  finder_test.cpp
 * @brief Step 9 Finder 测试：精确匹配、阈值、多尺度、DPI、findAll、失败/中止与边界模板。
 *
 * 全部用合成图像（std::mt19937 固定种子的噪声图块 + 平滑渐变背景），不依赖外部 PNG：
 * - 噪声图块保证只有一个位置能过阈值（自相关近似 0），失败用例不会偶发命中；
 * - 背景是平滑灰度渐变，既不会和随机纹理伪相关，也不会让 CCOEFF 的窗口方差为 0。
 *
 * 分数断言留了余量（只卡"过/不过"与上下界），因为 CCOEFF_NORMED 的具体数值取决于
 * 重采样实现；坐标断言在需要的地方允许 ±2 px（多尺度/DPI 会经过一次重采样）。
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include "core/finder.h"
#include "core/image.h"
#include "core/match.h"
#include "core/pattern.h"

namespace
{

using visipilot::ErrorCode;
using visipilot::Finder;
using visipilot::Image;
using visipilot::Match;
using visipilot::MatchAlgorithm;
using visipilot::Offset;
using visipilot::Pattern;
using visipilot::Rect;

/// 生成确定性伪随机 BGR 图块；固定种子保证跨平台/跨运行一致。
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

/// 叠加确定性高斯噪声并整体提亮：CCOEFF 对亮度不敏感，靠噪声把分数压到 0.7–0.95。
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

Image make_image(const cv::Mat& mat, int dpi = visipilot::kDefaultDpi)
{
  return Image::from_bgr(mat, dpi);
}

Pattern make_pattern(const cv::Mat& tile, double similarity = visipilot::kDefaultSimilarity,
                     int dpi = visipilot::kDefaultDpi)
{
  return Pattern{make_image(tile, dpi), similarity};
}

/// 断言结果是错误且错误码匹配（可选地断言 detail）。
void require_error(const visipilot::Result<std::vector<Match>>& result, ErrorCode code,
                   std::string_view detail = {})
{
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code == code);
  if (!detail.empty())
  {
    CHECK(result.error().detail == detail);
  }
}

} // namespace

TEST_CASE("Finder: exact tile is found at exact coordinates", "[finder]")
{
  const cv::Mat tile = make_tile(40, 30, 0x1001U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 60, 45);

  Finder finder(make_image(canvas));
  const auto result = finder.find(make_pattern(tile));

  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 1);
  const Match& match = result.value().front();
  CHECK(match.rect == Rect{60, 45, 40, 30});
  CHECK(match.score > 0.99);

  // find_all 在同一张图上应给出同一个命中。
  const auto all = finder.find_all(make_pattern(tile));
  REQUIRE(all.has_value());
  REQUIRE(all.value().size() == 1);
  CHECK(all.value().front().rect == Rect{60, 45, 40, 30});

  // v1 的 target_offset 只保存、不消费：Match.rect 仍是模板矩形（Step 11 才加 target()）。
  Pattern offset_pattern{make_image(tile), visipilot::kDefaultSimilarity, Offset{5, 7}};
  CHECK(offset_pattern.target_offset == Offset{5, 7});
  const auto offset_result = finder.find(offset_pattern);
  REQUIRE(offset_result.has_value());
  REQUIRE(offset_result.value().size() == 1);
  CHECK(offset_result.value().front().rect == Rect{60, 45, 40, 30});
}

TEST_CASE("Finder: similarity threshold accepts 0.7 and rejects 0.95", "[finder]")
{
  const cv::Mat tile = make_tile(40, 30, 0x2002U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 60, 45);

  // 图块本身干净；只有 Pattern 被噪声+提亮扰动，分数按 CCOEFF 的相关系数下降。
  const cv::Mat perturbed = add_noise(tile, 50.0, 12, 0x2202U);

  Finder finder(make_image(canvas));
  const auto relaxed = finder.find(Pattern{make_image(perturbed), 0.7});
  REQUIRE(relaxed.has_value());
  REQUIRE(relaxed.value().size() == 1);
  CHECK(relaxed.value().front().rect == Rect{60, 45, 40, 30});
  CHECK(relaxed.value().front().score > 0.7);
  // 关键前提：扰动确实把分数压到了 0.95 以下，否则下面的"不过"就没有意义。
  CHECK(relaxed.value().front().score < 0.95);

  const auto strict = finder.find(Pattern{make_image(perturbed), 0.95});
  require_error(strict, ErrorCode::NotFound);
}

TEST_CASE("Finder: exact flag and similarity 0.99 use the SQDIFF path", "[finder]")
{
  const cv::Mat tile = make_tile(36, 24, 0x3003U);
  cv::Mat canvas = make_background(180, 140);
  place(canvas, tile, 70, 55);

  Finder finder(make_image(canvas));

  Pattern flagged = make_pattern(tile, 0.7);
  flagged.exact = true;
  const auto by_flag = finder.find(flagged);
  REQUIRE(by_flag.has_value());
  REQUIRE(by_flag.value().size() == 1);
  CHECK(by_flag.value().front().rect == Rect{70, 55, 36, 24});
  CHECK(by_flag.value().front().score > 0.99);

  // similarity >= 0.99 自动等价于 exact（上游 isExact）。
  const auto by_similarity = finder.find(make_pattern(tile, 0.99));
  REQUIRE(by_similarity.has_value());
  REQUIRE(by_similarity.value().size() == 1);
  CHECK(by_similarity.value().front().rect == Rect{70, 55, 36, 24});
  CHECK(by_similarity.value().front().score > 0.99);
}

TEST_CASE("Finder: multi-scale coarse search finds a 2x tile", "[finder]")
{
  // min(32, 24) / 12 = 2.0：这个尺寸让 resize_factor 恰好等于真实的 2× 放大倍数。
  const cv::Mat tile = make_tile(32, 24, 0x4004U);
  cv::Mat block;
  cv::resize(tile, block, cv::Size(), 2.0, 2.0, cv::INTER_LINEAR);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, block, 80, 50);

  Finder finder(make_image(canvas));
  const auto result = finder.find(make_pattern(tile));

  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 1);
  const Match& match = result.value().front();
  // Match 的尺寸是"实际参与匹配的模板尺寸"，即放大后的 64x48。
  CHECK(match.rect.w == block.cols);
  CHECK(match.rect.h == block.rows);
  CHECK(std::abs(match.rect.x - 80) <= 2);
  CHECK(std::abs(match.rect.y - 50) <= 2);
  CHECK(match.score > 0.9);
}

TEST_CASE("Finder: findAll ignores the multi-scale path", "[finder]")
{
  const cv::Mat tile = make_tile(32, 24, 0x5005U);
  cv::Mat block;
  cv::resize(tile, block, cv::Size(), 2.0, 2.0, cv::INTER_LINEAR);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, block, 80, 50);

  Finder finder(make_image(canvas));
  const auto result = finder.find_all(make_pattern(tile));

  // 多尺度只服务单目标 find（上游同）；findAll 只看原尺度，因此一个都找不到。
  REQUIRE(result.has_value());
  CHECK(result.value().empty());
}

TEST_CASE("Finder: DPI ratio upscales the template", "[finder]")
{
  const cv::Mat tile = make_tile(40, 30, 0x6006U);
  cv::Mat block;
  cv::resize(tile, block, cv::Size(), 2.0, 2.0, cv::INTER_LINEAR);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, block, 60, 40);

  // 模板 96 dpi，源图 192 dpi：ratio = 2，模板应放大到 80x60 再匹配。
  Finder finder(make_image(canvas, 192));
  const auto result = finder.find(make_pattern(tile, visipilot::kDefaultSimilarity, 96));

  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 1);
  const Match& match = result.value().front();
  CHECK(match.rect == Rect{60, 40, 80, 60});
  CHECK(match.score > 0.95);
}

TEST_CASE("Finder: DPI ratio downscales the template", "[finder]")
{
  const cv::Mat tile = make_tile(40, 30, 0x7007U);
  cv::Mat block;
  cv::resize(tile, block, cv::Size(), 0.5, 0.5, cv::INTER_AREA);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, block, 70, 45);

  // 模板 192 dpi，源图 96 dpi：ratio = 0.5，模板应缩到 20x15。
  Finder finder(make_image(canvas, 96));
  const auto result = finder.find(make_pattern(tile, visipilot::kDefaultSimilarity, 192));

  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 1);
  const Match& match = result.value().front();
  CHECK(std::abs(match.rect.x - 70) <= 2);
  CHECK(std::abs(match.rect.y - 45) <= 2);
  CHECK(match.rect.w == 20);
  CHECK(match.rect.h == 15);
  CHECK(match.score > 0.9);
}

TEST_CASE("Finder: wrong DPI metadata falls back to raw template pixels", "[finder]")
{
  const cv::Mat tile = make_tile(40, 30, 0x7107U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 60, 40);

  // Source is a 120-dpi capture; the template was saved without pHYs data and
  // is therefore reported as 96 dpi even though its pixels are already screen
  // pixels. DPI scaling would resize it to 50x38 and miss; the raw fallback
  // must find the untouched 40x30 block.
  Finder finder(make_image(canvas, 120));
  const auto result = finder.find(make_pattern(tile, visipilot::kDefaultSimilarity, 96));

  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 1);
  const Match& match = result.value().front();
  CHECK(match.rect == Rect{60, 40, 40, 30});
  CHECK(match.score > 0.95);
}

TEST_CASE("Finder: findAll returns three matches in descending score", "[finder]")
{
  const cv::Mat tile = make_tile(40, 30, 0x8008U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 10, 20);
  place(canvas, tile, 120, 20);
  place(canvas, tile, 50, 100);

  Finder finder(make_image(canvas));
  const auto result = finder.find_all(make_pattern(tile));

  REQUIRE(result.has_value());
  const std::vector<Match>& matches = result.value();
  REQUIRE(matches.size() == 3);
  for (std::size_t index = 1; index < matches.size(); ++index)
  {
    CHECK(matches[index - 1].score >= matches[index].score);
  }
  for (std::size_t first = 0; first < matches.size(); ++first)
  {
    CHECK(matches[first].score > 0.99);
    CHECK(matches[first].rect.w == 40);
    CHECK(matches[first].rect.h == 30);
    for (std::size_t second = first + 1; second < matches.size(); ++second)
    {
      CHECK(matches[first].rect.intersect(matches[second].rect).empty());
    }
  }
}

TEST_CASE("Finder: missing target is NotFound for find and empty for find_all", "[finder]")
{
  cv::Mat canvas = make_background(200, 150);
  const cv::Mat pattern_tile = make_tile(40, 30, 0x9009U);

  Finder finder(make_image(canvas));
  const auto result = finder.find(make_pattern(pattern_tile));
  require_error(result, ErrorCode::NotFound);

  const auto all = finder.find_all(make_pattern(pattern_tile));
  REQUIRE(all.has_value());
  CHECK(all.value().empty());
}

TEST_CASE("Finder: template larger than the source is NotFound", "[finder]")
{
  cv::Mat canvas = make_background(50, 40);
  const cv::Mat pattern_tile = make_tile(60, 50, 0xA00AU);

  Finder finder(make_image(canvas));
  require_error(finder.find(make_pattern(pattern_tile)), ErrorCode::NotFound);
  require_error(finder.find_all(make_pattern(pattern_tile)), ErrorCode::NotFound);
}

TEST_CASE("Finder: empty source, empty template and bad similarity are InvalidArgument", "[finder]")
{
  cv::Mat canvas = make_background(120, 90);
  const cv::Mat tile = make_tile(20, 15, 0xB00BU);

  Finder empty_source{Image{}};
  require_error(empty_source.find(make_pattern(tile)), ErrorCode::InvalidArgument);

  Finder finder(make_image(canvas));
  require_error(finder.find(Pattern{}), ErrorCode::InvalidArgument);

  const auto too_high = finder.find(make_pattern(tile, 1.5));
  require_error(too_high, ErrorCode::InvalidArgument);
  const auto too_low = finder.find(make_pattern(tile, -0.5));
  require_error(too_low, ErrorCode::InvalidArgument);
}

TEST_CASE("Finder: stop flag aborts immediately with Timeout/aborted", "[finder]")
{
  cv::Mat canvas = make_background(200, 150);
  const cv::Mat tile = make_tile(30, 20, 0xC00CU);
  place(canvas, tile, 20, 20);

  Finder finder(make_image(canvas));
  finder.set_stop_flag([] { return true; });

  require_error(finder.find(make_pattern(tile)), ErrorCode::Timeout, "aborted");
  require_error(finder.find_all(make_pattern(tile)), ErrorCode::Timeout, "aborted");
}

TEST_CASE("Finder: stop flag is checked on every findAll iteration", "[finder]")
{
  const cv::Mat tile = make_tile(40, 30, 0xD00DU);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 10, 20);
  place(canvas, tile, 120, 20);
  place(canvas, tile, 50, 100);

  Finder finder(make_image(canvas));
  int calls = 0;
  finder.set_stop_flag(
      [&calls]
      {
        ++calls;
        return calls > 2;
      });

  // 首次检查与第一次峰值迭代通过，第二次迭代前被叫停。
  require_error(finder.find_all(make_pattern(tile)), ErrorCode::Timeout, "aborted");
}

TEST_CASE("Finder: 1x1 template matches its exact pixel", "[finder]")
{
  cv::Mat canvas = make_background(60, 40);
  canvas.at<cv::Vec3b>(9, 17) = cv::Vec3b(255, 0, 0);

  cv::Mat pixel(1, 1, CV_8UC3, cv::Scalar(255, 0, 0));
  Finder finder(make_image(canvas));
  const auto result = finder.find(make_pattern(pixel));

  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 1);
  CHECK(result.value().front().rect == Rect{17, 9, 1, 1});
  CHECK(result.value().front().score > 0.99);
}

TEST_CASE("Finder: pure black and pure white templates use SQDIFF", "[finder]")
{
  cv::Mat canvas(150, 200, CV_8UC3, cv::Scalar(128, 128, 128));
  cv::Mat black_square(20, 30, CV_8UC3, cv::Scalar(0, 0, 0));
  cv::Mat white_square(20, 30, CV_8UC3, cv::Scalar(255, 255, 255));
  place(canvas, black_square, 50, 40);
  place(canvas, white_square, 120, 90);

  Finder finder(make_image(canvas));

  const auto black = finder.find(make_pattern(black_square, 0.9));
  REQUIRE(black.has_value());
  REQUIRE(black.value().size() == 1);
  CHECK(black.value().front().rect == Rect{50, 40, 30, 20});
  CHECK(black.value().front().score > 0.99);

  const auto white = finder.find(make_pattern(white_square, 0.9));
  REQUIRE(white.has_value());
  REQUIRE(white.value().size() == 1);
  CHECK(white.value().front().rect == Rect{120, 90, 30, 20});
  CHECK(white.value().front().score > 0.99);
}

TEST_CASE("Finder: template at all four corners", "[finder]")
{
  const cv::Mat tile = make_tile(20, 20, 0xE00EU);
  const int width = 160;
  const int height = 120;
  const std::vector<cv::Point> corners{cv::Point{0, 0}, cv::Point{width - tile.cols, 0},
                                       cv::Point{0, height - tile.rows},
                                       cv::Point{width - tile.cols, height - tile.rows}};

  for (const cv::Point& corner : corners)
  {
    INFO("corner " << corner.x << "," << corner.y);
    cv::Mat canvas = make_background(width, height);
    place(canvas, tile, corner.x, corner.y);

    Finder finder(make_image(canvas));
    const auto result = finder.find(make_pattern(tile));
    REQUIRE(result.has_value());
    REQUIRE(result.value().size() == 1);
    CHECK(result.value().front().rect == Rect{corner.x, corner.y, tile.cols, tile.rows});
  }

  // 右下角的 find_all 让峰值抑制的右/下边界 clamp 也被覆盖。
  cv::Mat canvas = make_background(width, height);
  place(canvas, tile, width - tile.cols, height - tile.rows);
  Finder finder(make_image(canvas));
  const auto all = finder.find_all(make_pattern(tile));
  REQUIRE(all.has_value());
  REQUIRE(all.value().size() == 1);
  CHECK(all.value().front().rect ==
        Rect{width - tile.cols, height - tile.rows, tile.cols, tile.rows});
}

TEST_CASE("Finder: multi-scale levels that cannot fit the source are skipped", "[finder]")
{
  // 模板 40x30 => resize_factor 2.5；源图 60x50 缩到 1/2.5 后只有 24x20，装不下模板。
  // level 0.4 的尺度是 1.0，按约定跳过，因此整条多尺度路径以 NotFound 收场。
  cv::Mat canvas = make_background(60, 50);
  const cv::Mat tile = make_tile(40, 30, 0xF00FU);

  Finder finder(make_image(canvas));
  require_error(finder.find(make_pattern(tile)), ErrorCode::NotFound);
}

TEST_CASE("Finder: multi-scale gives NotFound when the fine search misses", "[finder]")
{
  // 2× 图块上叠加噪声：降采样粗搜能把噪声平均掉（分数仍过粗搜阈值），
  // 但全分辨率的精搜过不了 0.7 —— 级联必须以 NotFound 结束，不能返回半成品。
  const cv::Mat tile = make_tile(32, 24, 0x1101U);
  cv::Mat block;
  cv::resize(tile, block, cv::Size(), 2.0, 2.0, cv::INTER_LINEAR);
  const cv::Mat noisy_block = add_noise(block, 90.0, 0, 0x1102U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, noisy_block, 80, 50);

  Finder finder(make_image(canvas));
  require_error(finder.find(make_pattern(tile)), ErrorCode::NotFound);
}

TEST_CASE("Finder: BGRA source and template drop the alpha channel", "[finder]")
{
  const cv::Mat tile = make_tile(32, 24, 0x1201U);
  cv::Mat canvas = make_background(180, 130);
  place(canvas, tile, 50, 40);

  // v1 不做掩码：BGRA 的 alpha 不参与匹配，两边都按 BGR 处理。
  cv::Mat canvas_bgra;
  cv::Mat tile_bgra;
  cv::cvtColor(canvas, canvas_bgra, cv::COLOR_BGR2BGRA);
  cv::cvtColor(tile, tile_bgra, cv::COLOR_BGR2BGRA);

  Finder finder{Image::from_bgra(canvas_bgra)};
  const auto result = finder.find(Pattern{Image::from_bgra(tile_bgra)});

  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 1);
  CHECK(result.value().front().rect == Rect{50, 40, 32, 24});
  CHECK(result.value().front().score > 0.99);
}

TEST_CASE("Finder: stop flag is checked at every scale boundary", "[finder]")
{
  // 模板 40x30 => resize_factor 2.5，主尺度未命中后会进入多尺度循环；
  // 停止谓词在第 2 次调用（即第一个尺度边界）返回 true。
  cv::Mat canvas = make_background(200, 150);
  const cv::Mat tile = make_tile(40, 30, 0x1301U);

  Finder finder(make_image(canvas));
  int calls = 0;
  finder.set_stop_flag(
      [&calls]
      {
        ++calls;
        return calls > 1;
      });

  require_error(finder.find(make_pattern(tile)), ErrorCode::Timeout, "aborted");
}

TEST_CASE("Finder: find_all with similarity 0 and no signal terminates", "[finder]")
{
  // 常值源图让分数图全为 0（CCOEFF 的 0 分母被净化成 0）。similarity 允许取 0，
  // 此时 `score < similarity` 不成立，必须靠 `score <= 0` 收尾，否则原地死循环。
  cv::Mat canvas(80, 100, CV_8UC3, cv::Scalar(64, 64, 64));
  const cv::Mat tile = make_tile(20, 15, 0x1401U);

  Finder finder(make_image(canvas));
  const auto result = finder.find_all(make_pattern(tile, 0.0));

  REQUIRE(result.has_value());
  CHECK(result.value().empty());
}

TEST_CASE("Finder: find_all ranks the stronger match first", "[finder]")
{
  // 扫描顺序靠前的图块被扰动（分数较低），靠后的完全一致（分数最高）：
  // 结果必须按分数降序，而不是按扫描顺序。
  const cv::Mat tile = make_tile(40, 30, 0x1501U);
  const cv::Mat perturbed = add_noise(tile, 50.0, 12, 0x1502U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, perturbed, 10, 10);
  place(canvas, tile, 130, 90);

  Finder finder(make_image(canvas));
  const auto result = finder.find_all(make_pattern(tile, 0.7));

  REQUIRE(result.has_value());
  const std::vector<Match>& matches = result.value();
  REQUIRE(matches.size() == 2);
  CHECK(matches[0].rect == Rect{130, 90, 40, 30});
  CHECK(matches[0].score > matches[1].score);
  CHECK(matches[1].score > 0.7);
}

TEST_CASE("Finder: multi-scale skips a level when only the height does not fit", "[finder]")
{
  // 64x40 源图 + 32x24 模板：resize_factor 2.0，粗搜源图 32x20 —— 宽度刚好装下，
  // 高度差 4 像素，该尺度作废；0.4 级别的尺度是 0.8，按约定跳过。
  cv::Mat canvas = make_background(64, 40);
  const cv::Mat tile = make_tile(32, 24, 0x1601U);

  Finder finder(make_image(canvas));
  require_error(finder.find(make_pattern(tile)), ErrorCode::NotFound);
}

TEST_CASE("Finder: a one-pixel template scaled below one pixel stays 1x1", "[finder]")
{
  cv::Mat canvas = make_background(60, 40);
  canvas.at<cv::Vec3b>(9, 17) = cv::Vec3b(255, 0, 0);
  cv::Mat pixel(1, 1, CV_8UC3, cv::Scalar(255, 0, 0));

  // 模板 384 dpi、源图 96 dpi：ratio 0.25，四舍五入会得到 0 像素，必须兜底到 1。
  Finder finder(make_image(canvas, 96));
  const auto result = finder.find(make_pattern(pixel, visipilot::kDefaultSimilarity, 384));

  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 1);
  CHECK(result.value().front().rect == Rect{17, 9, 1, 1});
}

// ------------------------------------------------------------------ 匹配算法

TEST_CASE("MatchAlgorithm: names and parsing are stable and case-insensitive",
          "[finder][algorithm]")
{
  CHECK(visipilot::to_string(MatchAlgorithm::automatic) == "auto");
  CHECK(visipilot::to_string(MatchAlgorithm::sqdiff_normed) == "sqdiff");
  CHECK(visipilot::to_string(MatchAlgorithm::ccorr_normed) == "ccorr");
  CHECK(visipilot::to_string(MatchAlgorithm::ccoeff_normed) == "ccoeff");
  CHECK(visipilot::k_all_match_algorithms.size() == 7);

  const std::vector<std::pair<std::string_view, MatchAlgorithm>> cases{
      {"auto", MatchAlgorithm::automatic},
      {"AUTO", MatchAlgorithm::automatic},
      {"Automatic", MatchAlgorithm::automatic},
      {"sqdiff", MatchAlgorithm::sqdiff_normed},
      {"SQDIFF_NORMED", MatchAlgorithm::sqdiff_normed},
      {"ccorr", MatchAlgorithm::ccorr_normed},
      {"Ccorr_Normed", MatchAlgorithm::ccorr_normed},
      {"ccoeff", MatchAlgorithm::ccoeff_normed},
      {"CCOEFF_NORMED", MatchAlgorithm::ccoeff_normed},
  };
  for (const auto& [text, expected] : cases)
  {
    INFO("text " << std::string{text});
    const std::optional<MatchAlgorithm> parsed = visipilot::from_string(text);
    REQUIRE(parsed.has_value());
    CHECK(*parsed == expected);
    // 规范名必须能再解析回同一个值。
    CHECK(visipilot::from_string(visipilot::to_string(expected)) == expected);
  }

  for (const std::string_view bad : {"", "bogus", "sqdiff_norm", "tm_ccoeff", "ccoeff-normed"})
  {
    INFO("text " << std::string{bad});
    CHECK_FALSE(visipilot::from_string(bad).has_value());
  }
}

TEST_CASE("Pattern: algorithm defaults to automatic and with_algorithm is chainable",
          "[finder][algorithm]")
{
  const cv::Mat tile = make_tile(20, 15, 0x1701U);
  Pattern pattern = make_pattern(tile);
  CHECK(pattern.algorithm == MatchAlgorithm::automatic);
  CHECK_FALSE(pattern.exact_match());

  Pattern& chained = pattern.with_algorithm(MatchAlgorithm::ccoeff_normed);
  CHECK(&chained == &pattern);
  CHECK(pattern.algorithm == MatchAlgorithm::ccoeff_normed);

  // 既有构造参数顺序不受新字段影响。
  Pattern with_offset{make_image(tile), 0.8, Offset{5, 7}};
  CHECK(with_offset.similarity == 0.8);
  CHECK(with_offset.target_offset == Offset{5, 7});
  CHECK(with_offset.algorithm == MatchAlgorithm::automatic);
}

TEST_CASE("Finder: every algorithm finds the same synthetic tile", "[finder][algorithm]")
{
  const cv::Mat tile = make_tile(40, 30, 0x1702U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 60, 45);

  Finder finder(make_image(canvas));
  for (const MatchAlgorithm algorithm : visipilot::k_all_match_algorithms)
  {
    INFO("algorithm " << std::string{visipilot::to_string(algorithm)});
    Pattern pattern = make_pattern(tile, 0.7);
    pattern.algorithm = algorithm;
    const auto result = finder.find(pattern);
    REQUIRE(result.has_value());
    REQUIRE(result.value().size() == 1);
    // SQDIFF 的 1 - value 折算以及 CCORR/CCOEFF 原始分数都必须 >= 0.9。
    CHECK(result.value().front().score >= 0.9);
    CHECK(result.value().front().rect == Rect{60, 45, 40, 30});
  }

  // 普通纹理模板上 automatic 的选择就是 CCOEFF：显式 ccoeff 必须给出逐位相同的结果，
  // 证明新增算法字段没有改变默认行为。
  const auto automatic = finder.find(make_pattern(tile, 0.7));
  const auto explicit_ccoeff =
      finder.find(make_pattern(tile, 0.7).with_algorithm(MatchAlgorithm::ccoeff_normed));
  REQUIRE(automatic.has_value());
  REQUIRE(explicit_ccoeff.has_value());
  CHECK(automatic.value() == explicit_ccoeff.value());
}

TEST_CASE("Finder: explicit sqdiff keeps the pure-black template inversion", "[finder][algorithm]")
{
  cv::Mat canvas(150, 200, CV_8UC3, cv::Scalar(128, 128, 128));
  const cv::Mat black_square(20, 30, CV_8UC3, cv::Scalar(0, 0, 0));
  place(canvas, black_square, 50, 40);

  Finder finder(make_image(canvas));
  Pattern pattern = make_pattern(black_square, 0.9);
  pattern.algorithm = MatchAlgorithm::sqdiff_normed;

  const auto result = finder.find(pattern);
  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 1);
  CHECK(result.value().front().rect == Rect{50, 40, 30, 20});
  CHECK(result.value().front().score > 0.99);
}

TEST_CASE("Finder: explicit algorithms flow through the multi-scale path", "[finder][algorithm]")
{
  // 32x24 模板 => resize_factor 2.0；源图里放的是它的 2× 放大块。
  const cv::Mat tile = make_tile(32, 24, 0x1703U);
  cv::Mat block;
  cv::resize(tile, block, cv::Size(), 2.0, 2.0, cv::INTER_LINEAR);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, block, 80, 50);

  Finder finder(make_image(canvas));
  for (const MatchAlgorithm algorithm :
       {MatchAlgorithm::sqdiff_normed, MatchAlgorithm::ccorr_normed, MatchAlgorithm::ccoeff_normed})
  {
    INFO("algorithm " << std::string{visipilot::to_string(algorithm)});
    // 0.95 而不是 0.7：CCORR_NORMED 在平滑背景上的主尺度分数可能到 0.86，会先
    // 形成一个假命中而根本进不到多尺度；0.95 保证主尺度落空、粗搜+精搜必须给出
    // 真正的 2× 命中。这同时验证了显式算法不是只在单尺度路径生效。
    Pattern pattern = make_pattern(tile, 0.95);
    pattern.algorithm = algorithm;
    const auto result = finder.find(pattern);
    REQUIRE(result.has_value());
    REQUIRE(result.value().size() == 1);
    const Match& match = result.value().front();
    CHECK(match.rect.w == block.cols);
    CHECK(match.rect.h == block.rows);
    CHECK(std::abs(match.rect.x - 80) <= 2);
    CHECK(std::abs(match.rect.y - 50) <= 2);
    CHECK(match.score > 0.9);
  }
}

TEST_CASE("Finder: findAll uses the explicit algorithm", "[finder][algorithm]")
{
  const cv::Mat tile = make_tile(40, 30, 0x1704U);
  cv::Mat canvas = make_background(200, 150);
  place(canvas, tile, 10, 20);
  place(canvas, tile, 120, 20);
  place(canvas, tile, 50, 100);

  Finder finder(make_image(canvas));
  Pattern pattern = make_pattern(tile, 0.9);
  pattern.algorithm = MatchAlgorithm::ccoeff_normed;

  const auto result = finder.find_all(pattern);
  REQUIRE(result.has_value());
  REQUIRE(result.value().size() == 3);
  for (const Match& match : result.value())
  {
    CHECK(match.score > 0.9);
    CHECK(match.rect.w == 40);
    CHECK(match.rect.h == 30);
  }

  // 同一张图、同一算法下 automatic 的 findAll 结果必须完全一致。
  const auto automatic = finder.find_all(make_pattern(tile, 0.9));
  REQUIRE(automatic.has_value());
  CHECK(automatic.value() == result.value());
}

TEST_CASE("Finder: an unknown algorithm enum value is InvalidArgument", "[finder][algorithm]")
{
  const cv::Mat tile = make_tile(30, 20, 0x1705U);
  cv::Mat canvas = make_background(160, 120);
  place(canvas, tile, 40, 30);

  Finder finder(make_image(canvas));
  Pattern pattern = make_pattern(tile);
  pattern.algorithm = static_cast<MatchAlgorithm>(99);

  // 非法枚举既不能走多尺度，也不能回退到 automatic/CCOEFF。
  require_error(finder.find(pattern), ErrorCode::InvalidArgument);
  require_error(finder.find_all(pattern), ErrorCode::InvalidArgument);
}

TEST_CASE("Finder: chroma distinguishes button states and edge tolerates reversed contrast", "[finder][algorithm]")
{
  cv::Mat red(30, 40, CV_8UC3, cv::Scalar(34, 34, 34));
  cv::rectangle(red, {6, 5, 20, 12}, cv::Scalar(30, 40, 220), cv::FILLED);
  cv::Mat blue = red.clone();
  cv::rectangle(blue, {6, 5, 20, 12}, cv::Scalar(220, 40, 30), cv::FILLED);
  auto canvas = make_background(180, 100);
  place(canvas, blue, 10, 8);
  place(canvas, red, 110, 48);
  Finder colored(make_image(canvas));
  auto match = colored.find(make_pattern(red, 0.90).with_algorithm(MatchAlgorithm::chroma));
  REQUIRE(match);
  CHECK(match.value().front().rect == Rect{110, 48, 40, 30});

  cv::Mat reversed;
  cv::bitwise_not(red, reversed);
  cv::Mat dark(100, 180, CV_8UC3, cv::Scalar(221, 221, 221));
  cv::circle(dark, {30, 30}, 9, cv::Scalar(50, 50, 50), cv::FILLED);
  place(dark, reversed, 110, 48);
  Finder contours(make_image(dark));
  match = contours.find(make_pattern(red, 0.90).with_algorithm(MatchAlgorithm::edge));
  REQUIRE(match);
  CHECK(match.value().front().rect == Rect{110, 48, 40, 30});
}

TEST_CASE("Match target follows the editor's signed centre-relative offset", "[finder][target]")
{
  const Match match{Rect{-100, 12, 41, 18}, 0.9};
  CHECK(match.target() == visipilot::Point{-80, 21});
  CHECK(match.target({4, -7}) == visipilot::Point{-76, 14});
}
