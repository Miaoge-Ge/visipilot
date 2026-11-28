/**
 * @file  image.cpp
 * @brief Image 的解码、裁剪与 PNG 导出。
 */

#include "core/image.h"

#include <string>
#include <utility>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "core/file_io.h"
#include "core/png_dpi.h"

namespace visipilot
{
namespace
{

/// 把 path 转成 OpenCV 与诊断信息用的窄字符串（UTF-8 字节）。
std::string to_utf8(const std::filesystem::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

} // namespace

Result<Image> Image::from_file(const std::filesystem::path& path)
{
  const std::string encoded_path = to_utf8(path);

  // 先按字节读盘（Windows 下用宽字符 API），再交给 OpenCV 解码：`cv::imread`
  // 的窄路径在 MinGW 下按 ANSI 代码页解释，中文路径会直接读不到。
  const Result<std::vector<std::uint8_t>> bytes = read_file_bytes(path);
  if (!bytes.has_value())
  {
    return Error{ErrorCode::ImageDecodeFailed,
                 "cannot read image '" + encoded_path + "': " + bytes.error().detail};
  }
  if (bytes.value().empty())
  {
    // cv::imdecode 对空 buffer 会触发 CV_Assert 抛出；空文件是可预期的解码失败。
    return Error{ErrorCode::ImageDecodeFailed, "empty image file: " + encoded_path};
  }

  cv::Mat raw = cv::imdecode(bytes.value(), cv::IMREAD_UNCHANGED);
  if (raw.empty())
  {
    return Error{ErrorCode::ImageDecodeFailed, "cannot decode image: " + encoded_path};
  }

  // PNG 的 IMREAD_UNCHANGED 保留原始位深。16 位样本按 x / 257 线性映射到 8 位：
  // 257 * 255 == 65535，所以 0 -> 0、65535 -> 255，整段动态范围不丢失；直接取高字节
  // 会让中间调整体偏暗。四舍五入由 convertTo 的 saturate_cast 完成。
  cv::Mat mat;
  if (raw.depth() == CV_16U)
  {
    raw.convertTo(mat, CV_MAKETYPE(CV_8U, raw.channels()), 1.0 / 257.0);
  }
  else
  {
    mat = raw;
  }

  // 统一为 BGR/BGRA：单通道（灰度 PNG/JPEG）展开成三通道；8UC3/8UC4 原样保留。
  // 其他通道布局（PAM 的灰度+alpha 两通道等）不在 Image 的契约内，明确失败，
  // 而不是让 8UC2 混进后续的 Finder。
  switch (mat.channels())
  {
  case 1:
    cv::cvtColor(mat, mat, cv::COLOR_GRAY2BGR);
    break;
  case 3:
  case 4:
    break;
  default:
    return Error{ErrorCode::ImageDecodeFailed, "unsupported channel count " +
                                                   std::to_string(mat.channels()) + ": " +
                                                   encoded_path};
  }

  Image image;
  image.mat_ = std::move(mat);
  image.source_path_ = path;
  // 复用已经读入的字节流解析 pHYs，避免为了 DPI 再打开一次文件。
  image.dpi_ = png::read_dpi(bytes.value()).value_or(kDefaultDpi);
  return image;
}

Image Image::from_bgr(cv::Mat mat, int dpi)
{
  if (mat.empty() || mat.type() != CV_8UC3)
  {
    return Image{};
  }
  Image image;
  image.mat_ = mat.clone();
  image.dpi_ = dpi > 0 ? dpi : kDefaultDpi;
  return image;
}

Image Image::from_bgra(cv::Mat mat, int dpi)
{
  if (mat.empty() || mat.type() != CV_8UC4)
  {
    return Image{};
  }
  Image image;
  image.mat_ = mat.clone();
  image.dpi_ = dpi > 0 ? dpi : kDefaultDpi;
  return image;
}

Result<void> Image::to_png(const std::filesystem::path& path) const
{
  if (mat_.empty())
  {
    return Error{ErrorCode::InvalidArgument, "cannot write an empty image to PNG"};
  }
  return png::write_with_dpi(path, mat_, dpi_);
}

Image Image::crop(Rect rect) const
{
  // 空结果的语义见 image.h：返回空 Image（保留 DPI 与来源路径），不返回错误。
  Image result;
  result.dpi_ = dpi_;
  result.source_path_ = source_path_;
  if (mat_.empty())
  {
    return result;
  }

  const Rect bounds{0, 0, mat_.cols, mat_.rows};
  const Rect roi = bounds.intersect(rect);
  if (roi.empty())
  {
    return result;
  }

  // ROI 视图：共享像素缓冲，拷贝廉价（文档见 image.h）。
  result.mat_ = mat_(cv::Rect{roi.x, roi.y, roi.w, roi.h});
  return result;
}

bool Image::empty() const noexcept
{
  return mat_.empty();
}

Size Image::size() const noexcept
{
  return Size{mat_.cols, mat_.rows};
}

int Image::dpi() const noexcept
{
  return dpi_;
}

const cv::Mat& Image::mat() const noexcept
{
  return mat_;
}

const std::filesystem::path& Image::source_path() const noexcept
{
  return source_path_;
}

} // namespace visipilot
