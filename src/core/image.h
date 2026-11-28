/**
 * @file  image.h
 * @brief 图像容器：`cv::Mat`（BGR/BGRA，8 位）+ PNG DPI + 来源路径。
 *
 * 为什么不是裸 `cv::Mat`：上游 SikuliX 的 Pattern/Region 都依赖图像自带的 DPI
 * 元数据做缩放匹配（docs/07-implementation-plan.md Step 9），路径则用于错误信息与
 * 审计。把这两项和像素放在一个值类型里，调用方就不会在传递过程中把 DPI 弄丢。
 *
 * 不变量：
 * - `mat_` 要么为空，要么是 `CV_8UC3`（BGR）或 `CV_8UC4`（BGRA）；
 * - `dpi_` 恒为正（默认 96；未知 DPI 按 96 处理，与上游一致）；
 * - `source_path_` 只记录 `from_file()` 的来源，内存图像为空。
 *
 * 拷贝语义：`Image` 的拷贝是廉价的——`cv::Mat` 按引用计数共享像素，`crop()` 返回的
 * 是 ROI 视图（共享像素缓冲），因此不要把 `mat()` 的像素当作独立副本去修改（它返回
 * const 引用，本类也不提供可变访问）。
 *
 * 本文件不依赖 settings / log：Image 只负责像素与 DPI，不读配置、不打日志。
 */
#pragma once

#include <filesystem>

#include <opencv2/core.hpp>

#include "core/geometry.h"
#include "core/result.h"

namespace visipilot
{

/// 未知 DPI 的默认值：96（与上游"未知按 96"一致）。
inline constexpr int kDefaultDpi = 96;

/**
 * @brief 一张图像：像素 + DPI + 来源路径。
 */
class Image
{
public:
  /// @brief 构造空图像（mat 为空、dpi=96、无来源路径）。
  Image() = default;

  Image(const Image&) = default;
  Image(Image&&) noexcept = default;
  Image& operator=(const Image&) = default;
  Image& operator=(Image&&) noexcept = default;
  ~Image() = default;

  /**
   * @brief 从文件解码图像（`cv::imread(..., IMREAD_UNCHANGED)`）。
   *
   * 归一化规则：
   * - 单通道（灰度）转 BGR；
   * - 16 位样本按 `x / 257` 线性映射到 8 位（见 image.cpp 注释）；
   * - DPI 取自 PNG 的 `pHYs`，缺失时用 kDefaultDpi=96；
   * - 其他通道布局（如灰度+alpha 的 `CV_8UC2`）明确失败，不让非法类型进入后续 Finder。
   *
   * @param path 图像文件路径（PNG/JPEG/BMP 等 OpenCV 支持的格式）。
   * @return 成功时返回 Image；文件不存在、解码失败或布局不支持时返回
   *         `ErrorCode::ImageDecodeFailed`。
   */
  static Result<Image> from_file(const std::filesystem::path& path);

  /**
   * @brief 用 BGR（`CV_8UC3`）像素构造图像，深拷贝。
   *
   * @param mat     源像素；必须非空且为 `CV_8UC3`，否则返回空 Image。
   * @param dpi     图像 DPI；<= 0 时回退到 kDefaultDpi。
   * @return 新图像；类型不符时返回空 Image（调用方用 empty() 判断，不抛异常）。
   */
  static Image from_bgr(cv::Mat mat, int dpi = kDefaultDpi);

  /**
   * @brief 用 BGRA（`CV_8UC4`）像素构造图像，深拷贝。
   * @param mat     源像素；必须非空且为 `CV_8UC4`，否则返回空 Image。
   * @param dpi     图像 DPI；<= 0 时回退到 kDefaultDpi。
   * @return 新图像；类型不符时返回空 Image。
   */
  static Image from_bgra(cv::Mat mat, int dpi = kDefaultDpi);

  /**
   * @brief 导出为 PNG，并写入 `pHYs`（单位：米）记录 `dpi()`。
   *
   * 编码交给 OpenCV，`pHYs` 由 core/png_dpi.h 手工插入在 IHDR 之后。
   *
   * @param path 目标文件路径（父目录必须已存在）。
   * @return 成功返回空 Result；空图像或 DPI 非法返回 `InvalidArgument`，
   *         编码失败返回 `ImageDecodeFailed`，写文件失败返回 `PermissionDenied`。
   */
  Result<void> to_png(const std::filesystem::path& path) const;

  /**
   * @brief 裁剪到与 `rect` 的有效交集。
   *
   * 越界部分被裁掉（例如 10x10 图、rect={5,5,10,10} 得到 5x5）；结果为空时返回
   * 空 Image，而不是错误——裁剪是派生视图操作，"区域内没有像素"不是失败，调用方
   * 用 empty() 分支即可，避免把空 Rect 与真正的解码/IO 错误混在一个错误通道里。
   *
   * 源码像素不被复制：结果是 `mat_` 的 ROI 视图（与源共享缓冲），DPI 与来源路径保留。
   *
   * @param rect 目标区域（可越界、可为负坐标、可空）。
   * @return 裁剪结果；无交集时 empty() 为 true。
   */
  Image crop(Rect rect) const;

  /// @brief 是否没有像素（空图像或裁剪到空区域）。
  [[nodiscard]] bool empty() const noexcept;

  /// @brief 像素尺寸；空图像返回 {0, 0}。
  [[nodiscard]] Size size() const noexcept;

  /// @brief 图像 DPI（未知时为 96，恒为正）。
  [[nodiscard]] int dpi() const noexcept;

  /// @brief 像素，BGR 或 BGRA；空图像时为空 Mat。
  [[nodiscard]] const cv::Mat& mat() const noexcept;

  /// @brief 来源文件路径；内存图像（from_bgr/from_bgra/crop 后的仍然保留来源）为空。
  [[nodiscard]] const std::filesystem::path& source_path() const noexcept;

private:
  cv::Mat mat_;
  int dpi_ = kDefaultDpi;
  std::filesystem::path source_path_;
};

} // namespace visipilot
