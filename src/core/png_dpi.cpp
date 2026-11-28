/**
 * @file  png_dpi.cpp
 * @brief PNG `pHYs` chunk 的查找与插入，含 256 项查表 CRC32。
 */

#include "core/png_dpi.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <opencv2/imgcodecs.hpp>

#include "core/file_io.h"

namespace visipilot::png
{
namespace
{

/// PNG 文件签名：89 50 4E 47 0D 0A 1A 0A。
constexpr std::array<std::uint8_t, 8> kSignature{0x89U, 0x50U, 0x4EU, 0x47U,
                                                 0x0DU, 0x0AU, 0x1AU, 0x0AU};

/// chunk 固定开销：4 字节长度 + 4 字节类型 + 4 字节 CRC。
constexpr std::size_t kChunkOverhead = 12;

/// IHDR 的数据长度固定为 13（宽、高、位深、颜色类型、压缩、过滤、隔行）。
constexpr std::size_t kIhdrDataSize = 13;

/// pHYs 的数据长度固定为 9（ppu_x、ppu_y、unit）。
constexpr std::size_t kPhysDataSize = 9;

/// 签名 + IHDR chunk 之后就是 pHYs 的插入点（8 + 12 + 13 = 33）。
constexpr std::size_t kIhdrEnd = kSignature.size() + kChunkOverhead + kIhdrDataSize;

/// pHYs 的 unit=1 表示"像素/米"。
constexpr std::uint8_t kUnitMetre = 1U;

/// 1 英寸 = 0.0254 米。
constexpr double kMetresPerInch = 0.0254;

/// DPI 上限：再大 ppu 会溢出 uint32，而且现实中没有意义。
constexpr int kMaxDpi = 1'000'000;

/// chunk 类型 "pHYs"。
constexpr std::array<std::uint8_t, 4> kPhysType{'p', 'H', 'Y', 's'};

/// 大端读取 4 字节无符号整数（PNG 全部使用网络字节序）。
constexpr std::uint32_t read_be32(const std::uint8_t* bytes)
{
  return (static_cast<std::uint32_t>(bytes[0]) << 24) |
         (static_cast<std::uint32_t>(bytes[1]) << 16) |
         (static_cast<std::uint32_t>(bytes[2]) << 8) | static_cast<std::uint32_t>(bytes[3]);
}

/// 以大端追加 4 字节无符号整数。
void append_be32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
  out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFU));
  out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFU));
  out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFU));
  out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
}

/// 是否以 8 字节 PNG 签名开头。
bool has_signature(std::span<const std::uint8_t> bytes)
{
  return bytes.size() >= kSignature.size() &&
         std::equal(kSignature.begin(), kSignature.end(), bytes.begin());
}

/// 读取 offset 处的 4 字节 chunk 类型。
std::string_view chunk_type(std::span<const std::uint8_t> bytes, std::size_t offset)
{
  return std::string_view(reinterpret_cast<const char*>(bytes.data() + offset + 4), 4);
}

/**
 * @brief 生成 PNG 使用的 CRC32 查表（多项式 0xEDB88320，反射式）。
 * @return 256 项查表。
 */
constexpr std::array<std::uint32_t, 256> make_crc_table()
{
  std::array<std::uint32_t, 256> table{};
  for (std::uint32_t index = 0; index < 256U; ++index)
  {
    std::uint32_t value = index;
    for (int bit = 0; bit < 8; ++bit)
    {
      value = (value & 1U) != 0U ? 0xEDB88320U ^ (value >> 1) : value >> 1;
    }
    table[index] = value;
  }
  return table;
}

constexpr auto kCrcTable = make_crc_table();

/**
 * @brief 计算 PNG chunk 的 CRC32（覆盖 chunk 类型 + 数据，不含长度字段）。
 * @param bytes 待校验字节。
 * @return 校验值。
 */
std::uint32_t crc32(std::span<const std::uint8_t> bytes)
{
  std::uint32_t crc = 0xFFFFFFFFU;
  for (const std::uint8_t byte : bytes)
  {
    crc = kCrcTable[(crc ^ byte) & 0xFFU] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFFU;
}

} // namespace

std::optional<int> read_dpi(std::span<const std::uint8_t> png)
{
  if (!has_signature(png))
  {
    return std::nullopt;
  }

  bool ihdr_seen = false;
  std::size_t offset = kSignature.size();
  while (png.size() - offset >= kChunkOverhead)
  {
    const std::uint32_t length = read_be32(png.data() + offset);
    // 用 64 位算尾部：length 是攻击者可控的 32 位数，32 位加法会回绕从而绕过边界检查。
    const std::uint64_t chunk_end = static_cast<std::uint64_t>(offset) + kChunkOverhead + length;
    if (chunk_end > png.size())
    {
      // 截断的 chunk：声明长度超出文件剩余字节。
      return std::nullopt;
    }

    const std::string_view type = chunk_type(png, offset);
    const std::uint8_t* data = png.data() + offset + 8;
    if (type == "IHDR")
    {
      if (length != kIhdrDataSize)
      {
        return std::nullopt;
      }
      ihdr_seen = true;
    }
    else if (type == "pHYs")
    {
      // pHYs 必须在 IHDR 之后；否则文件结构非法。
      if (!ihdr_seen)
      {
        return std::nullopt;
      }
      if (length != kPhysDataSize)
      {
        return std::nullopt;
      }
      // 多个 pHYs：PNG 规范只允许一个。非法文件里不猜哪个"对"，取第一个出现的，
      // 与"第一个 chunk 生效"的直觉一致。
      if (data[8] != kUnitMetre)
      {
        // unit=0 表示"未知单位"（按无 DPI 处理）；其他值为非法，同样忽略。
        return std::nullopt;
      }
      const std::uint32_t pixels_per_metre_x = read_be32(data);
      if (pixels_per_metre_x == 0U)
      {
        return std::nullopt;
      }
      const int dpi =
          static_cast<int>(std::llround(static_cast<double>(pixels_per_metre_x) * kMetresPerInch));
      if (dpi <= 0)
      {
        // ppu 小到 1..39 时换算结果四舍五入为 0，不构成有意义的 DPI。
        return std::nullopt;
      }
      return dpi;
    }
    else if (type == "IEND")
    {
      // 图像结束仍未见到 pHYs。
      return std::nullopt;
    }

    offset = static_cast<std::size_t>(chunk_end);
  }

  // 文件在 IEND 之前就结束了，且没有遇到 pHYs。
  return std::nullopt;
}

std::optional<int> read_dpi(const std::filesystem::path& path)
{
  // 与写入共用宽字符读盘：std::ifstream(path) 在 MinGW 下会按 ANSI 代码页解释
  // 中文路径，导致存在 pHYs 的文件被当成"读不到"。
  const Result<std::vector<std::uint8_t>> bytes = read_file_bytes(path);
  if (!bytes.has_value())
  {
    return std::nullopt;
  }
  return read_dpi(bytes.value());
}

namespace detail
{

Result<std::vector<std::uint8_t>> insert_phys_chunk(std::vector<std::uint8_t> png, int dpi)
{
  if (dpi <= 0 || dpi > kMaxDpi)
  {
    return Error{ErrorCode::InvalidArgument, "DPI out of range: " + std::to_string(dpi)};
  }
  if (!has_signature(png) || png.size() < kIhdrEnd)
  {
    return Error{ErrorCode::ImageDecodeFailed, "not a PNG byte stream"};
  }
  if (read_be32(png.data() + 8) != kIhdrDataSize || chunk_type(png, 8) != "IHDR")
  {
    return Error{ErrorCode::ImageDecodeFailed, "PNG does not start with a 13-byte IHDR chunk"};
  }

  const std::uint32_t pixels_per_metre =
      static_cast<std::uint32_t>(std::llround(static_cast<double>(dpi) / kMetresPerInch));

  std::vector<std::uint8_t> chunk;
  chunk.reserve(kChunkOverhead + kPhysDataSize);
  append_be32(chunk, static_cast<std::uint32_t>(kPhysDataSize));
  chunk.insert(chunk.end(), kPhysType.begin(), kPhysType.end());
  append_be32(chunk, pixels_per_metre);
  append_be32(chunk, pixels_per_metre);
  chunk.push_back(kUnitMetre);
  const std::uint32_t checksum =
      crc32(std::span<const std::uint8_t>(chunk.data() + 4, kPhysDataSize + 4));
  append_be32(chunk, checksum);

  png.insert(png.begin() + static_cast<std::ptrdiff_t>(kIhdrEnd), chunk.begin(), chunk.end());
  return png;
}

} // namespace detail

Result<void> write_with_dpi(const std::filesystem::path& path, const cv::Mat& image, int dpi)
{
  if (image.empty())
  {
    return Error{ErrorCode::InvalidArgument, "cannot encode an empty image"};
  }
  std::vector<std::uint8_t> encoded;
  try
  {
    // ".png" 编码器在 OpenCV 4.12 中始终存在；找不到编码器会抛 cv::Exception，
    // 编码失败（如通道数非法）也走异常。返回值只在理论上可能为 false，这里不单独
    // 分支处理：buffer 为空时 insert_phys_chunk 的签名校验会给出同样的
    // ImageDecodeFailed，错误码不受影响。
    cv::imencode(".png", image, encoded);
  }
  catch (const cv::Exception& exception)
  {
    return Error{ErrorCode::ImageDecodeFailed,
                 std::string("OpenCV PNG encode failed: ") + exception.what()};
  }

  // DPI 合法性由 insert_phys_chunk 统一校验（单一来源）；越界会在这里返回
  // InvalidArgument，不会产生任何输出文件。
  VISIPILOT_TRY(auto png, detail::insert_phys_chunk(std::move(encoded), dpi));

  // 写盘走 file_io：Windows 下是 CreateFileW/WriteFile，中文路径由宽字符 API 处理。
  return write_file_bytes(path, png);
}

} // namespace visipilot::png
