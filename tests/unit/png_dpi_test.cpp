/**
 * @file  png_dpi_test.cpp
 * @brief Step 4 PNG/DPI 测试：pHYs 读写、CRC、坏签名/截断/越界/缺 IHDR/多 chunk/unit=0。
 *
 * 手工解析与 CRC 都用测试自己的独立实现（逐位 CRC），不复用生产代码的查表，避免
 * "用同一个 bug 验证自己"。临时文件放在构建根的 test-tmp 下。
 */

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <process.h>

#include <catch2/catch_test_macros.hpp>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include "core/file_io.h"
#include "core/png_dpi.h"
#include "core/result.h"

namespace
{

namespace fs = std::filesystem;

using visipilot::ErrorCode;

constexpr std::array<std::uint8_t, 8> kSignature{0x89U, 0x50U, 0x4EU, 0x47U,
                                                 0x0DU, 0x0AU, 0x1AU, 0x0AU};

const std::span<const std::uint8_t> kEmptyData{};

fs::path find_build_root()
{
  std::error_code error;
  fs::path directory = fs::current_path(error);
  if (error)
  {
    return {};
  }
  while (!directory.empty())
  {
    if (fs::exists(directory / "CMakeCache.txt", error))
    {
      return directory;
    }
    const fs::path parent = directory.parent_path();
    if (parent == directory)
    {
      break;
    }
    directory = parent;
  }
  return fs::current_path(error);
}

const fs::path& temp_root()
{
  static const fs::path root = []
  {
    const fs::path path = find_build_root() / "test-tmp";
    std::error_code error;
    fs::create_directories(path, error);
    return path;
  }();
  return root;
}

class TempDir
{
public:
  explicit TempDir(std::string_view name)
  {
    static std::atomic<int> counter{0};
    const int index = counter.fetch_add(1);
    path_ = temp_root() /
            (std::string(name) + "-" + std::to_string(::_getpid()) + "-" + std::to_string(index));
    std::error_code error;
    fs::remove_all(path_, error);
    fs::create_directories(path_, error);
  }

  ~TempDir()
  {
    std::error_code error;
    fs::remove_all(path_, error);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  [[nodiscard]] const fs::path& path() const noexcept
  {
    return path_;
  }

private:
  fs::path path_;
};

void append_be32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
  out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFU));
  out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFU));
  out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFU));
  out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
}

std::uint32_t read_be32(const std::uint8_t* bytes)
{
  return (static_cast<std::uint32_t>(bytes[0]) << 24) |
         (static_cast<std::uint32_t>(bytes[1]) << 16) |
         (static_cast<std::uint32_t>(bytes[2]) << 8) | static_cast<std::uint32_t>(bytes[3]);
}

/// 追加一个 chunk；默认 CRC=0，只有 read_dpi 用例使用（它不校验 CRC），
/// write 用例的真实 CRC 由被测代码生成，再由测试的逐位实现校验。
void append_chunk(std::vector<std::uint8_t>& png, std::string_view type,
                  std::span<const std::uint8_t> data, std::uint32_t crc = 0U)
{
  append_be32(png, static_cast<std::uint32_t>(data.size()));
  png.insert(png.end(), type.begin(), type.end());
  png.insert(png.end(), data.begin(), data.end());
  append_be32(png, crc);
}

/// 签名 + 一个合法的 1x1 真彩色 IHDR。
std::vector<std::uint8_t> png_with_ihdr()
{
  std::vector<std::uint8_t> png(kSignature.begin(), kSignature.end());
  const std::array<std::uint8_t, 13> ihdr{0U, 0U, 0U, 1U, 0U, 0U, 0U, 1U, 8U, 2U, 0U, 0U, 0U};
  append_chunk(png, "IHDR", ihdr);
  return png;
}

std::array<std::uint8_t, 9> phys_payload(std::uint32_t pixels_per_metre, std::uint8_t unit = 1U)
{
  std::array<std::uint8_t, 9> data{};
  data[0] = static_cast<std::uint8_t>((pixels_per_metre >> 24) & 0xFFU);
  data[1] = static_cast<std::uint8_t>((pixels_per_metre >> 16) & 0xFFU);
  data[2] = static_cast<std::uint8_t>((pixels_per_metre >> 8) & 0xFFU);
  data[3] = static_cast<std::uint8_t>(pixels_per_metre & 0xFFU);
  data[4] = data[0];
  data[5] = data[1];
  data[6] = data[2];
  data[7] = data[3];
  data[8] = unit;
  return data;
}

std::vector<std::uint8_t> make_png_with_phys(std::uint32_t pixels_per_metre, std::uint8_t unit = 1U)
{
  std::vector<std::uint8_t> png = png_with_ihdr();
  const std::array<std::uint8_t, 9> payload = phys_payload(pixels_per_metre, unit);
  append_chunk(png, "pHYs", payload);
  append_chunk(png, "IEND", kEmptyData);
  return png;
}

std::vector<std::uint8_t> read_bytes(const fs::path& file)
{
  std::ifstream input(file, std::ios::binary);
  const std::string data{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
  const auto* begin = reinterpret_cast<const std::uint8_t*>(data.data());
  return std::vector<std::uint8_t>(begin, begin + data.size());
}

void write_text_file(const fs::path& file, std::string_view content)
{
  std::ofstream output(file, std::ios::binary | std::ios::trunc);
  output.write(content.data(), static_cast<std::streamsize>(content.size()));
}

struct Chunk
{
  std::string type;
  std::vector<std::uint8_t> data;
  std::uint32_t crc = 0;
};

std::vector<Chunk> parse_chunks(std::span<const std::uint8_t> png)
{
  std::vector<Chunk> chunks;
  std::size_t offset = kSignature.size();
  while (png.size() - offset >= 12)
  {
    const std::uint32_t length = read_be32(png.data() + offset);
    const std::uint64_t end = static_cast<std::uint64_t>(offset) + 12 + length;
    if (end > png.size())
    {
      break;
    }
    Chunk chunk;
    chunk.type.assign(reinterpret_cast<const char*>(png.data() + offset + 4), 4);
    chunk.data.assign(png.begin() + static_cast<std::ptrdiff_t>(offset + 8),
                      png.begin() + static_cast<std::ptrdiff_t>(offset + 8 + length));
    chunk.crc = read_be32(png.data() + offset + 8 + length);
    chunks.push_back(std::move(chunk));
    offset = static_cast<std::size_t>(end);
  }
  return chunks;
}

/// 独立 CRC32 实现：逐位计算，不使用生产代码的 256 项查表。
std::uint32_t reference_crc32(std::string_view type, std::span<const std::uint8_t> data)
{
  std::uint32_t crc = 0xFFFFFFFFU;
  const auto feed = [&crc](std::uint8_t byte)
  {
    crc ^= static_cast<std::uint32_t>(byte);
    for (int bit = 0; bit < 8; ++bit)
    {
      crc = (crc & 1U) != 0U ? (crc >> 1) ^ 0xEDB88320U : crc >> 1;
    }
  };
  for (const char character : type)
  {
    feed(static_cast<std::uint8_t>(character));
  }
  for (const std::uint8_t byte : data)
  {
    feed(byte);
  }
  return crc ^ 0xFFFFFFFFU;
}

cv::Mat make_bgr(int width = 4, int height = 3)
{
  cv::Mat mat(height, width, CV_8UC3);
  for (int y = 0; y < height; ++y)
  {
    for (int x = 0; x < width; ++x)
    {
      mat.at<cv::Vec3b>(y, x) =
          cv::Vec3b{static_cast<uchar>(10 + x * 7 + y * 5), static_cast<uchar>(20 + x * 3 + y * 11),
                    static_cast<uchar>(30 + x * 2 + y * 13)};
    }
  }
  return mat;
}

std::vector<std::uint8_t> encode_png(const cv::Mat& mat)
{
  std::vector<std::uint8_t> buffer;
  REQUIRE(cv::imencode(".png", mat, buffer));
  return buffer;
}

} // namespace

TEST_CASE("png: DPI round-trips through pHYs for 96, 144 and 192", "[core][png]")
{
  TempDir directory("png-roundtrip");
  const cv::Mat pixels = make_bgr();

  struct Case
  {
    int dpi;
    std::uint32_t pixels_per_metre;
    std::uint32_t chunk_crc;
  };

  // CRC 由 Python zlib 独立计算（struct.pack('>IIB', ppu, ppu, 1) + b'pHYs'），
  // 用它同时校验生产实现的查表与测试的逐位实现。
  const std::array<Case, 3> cases{
      {{96, 3780U, 0x952B0E1BU}, {144, 5669U, 0x495224F0U}, {192, 7559U, 0x8FE5F165U}}};

  for (const Case& item : cases)
  {
    CAPTURE(item.dpi);
    const fs::path file = directory.path() / ("dpi-" + std::to_string(item.dpi) + ".png");
    REQUIRE(visipilot::png::write_with_dpi(file, pixels, item.dpi).has_value());

    const std::optional<int> written = visipilot::png::read_dpi(file);
    REQUIRE(written.has_value());
    REQUIRE(written.value() == item.dpi);

    const std::vector<std::uint8_t> bytes = read_bytes(file);
    const std::optional<int> from_bytes = visipilot::png::read_dpi(bytes);
    REQUIRE(from_bytes.has_value());
    REQUIRE(from_bytes.value() == item.dpi);

    const std::vector<Chunk> chunks = parse_chunks(bytes);
    REQUIRE(chunks.size() >= 3U);
    REQUIRE(chunks[0].type == "IHDR");
    REQUIRE(chunks[1].type == "pHYs");
    REQUIRE(chunks[1].data.size() == 9U);
    REQUIRE(read_be32(chunks[1].data.data()) == item.pixels_per_metre);
    REQUIRE(read_be32(chunks[1].data.data() + 4) == item.pixels_per_metre);
    REQUIRE(chunks[1].data[8] == 1U);
    REQUIRE(chunks[1].crc == item.chunk_crc);
    REQUIRE(chunks[1].crc == reference_crc32(chunks[1].type, chunks[1].data));

    // 插入 pHYs 后文件仍可被 OpenCV 完整解码，像素不变。
    const cv::Mat decoded = cv::imread(file.string(), cv::IMREAD_UNCHANGED);
    REQUIRE_FALSE(decoded.empty());
    REQUIRE(decoded.cols == pixels.cols);
    REQUIRE(decoded.rows == pixels.rows);
    REQUIRE(cv::norm(decoded, pixels, cv::NORM_INF) == 0.0);
  }
}

TEST_CASE("png: writes and reads DPI under a Chinese directory and file name", "[core][png]")
{
  TempDir directory("png-unicode");
  const fs::path folder = directory.path() / fs::path(L"图片 目录");
  fs::create_directories(folder);
  const fs::path file = folder / fs::path(L"截图 测试.png");

  const cv::Mat pixels = make_bgr();
  REQUIRE(visipilot::png::write_with_dpi(file, pixels, 144).has_value());
  REQUIRE(fs::is_regular_file(file));

  const std::optional<int> dpi = visipilot::png::read_dpi(file);
  REQUIRE(dpi.has_value());
  REQUIRE(dpi.value() == 144);

  // 用宽字符读盘后解析 chunk，避免 cv::imread / ifstream 的窄路径再次踩到代码页问题。
  const auto bytes = visipilot::read_file_bytes(file);
  REQUIRE(bytes.has_value());
  const std::vector<Chunk> chunks = parse_chunks(bytes.value());
  REQUIRE(chunks.size() >= 3U);
  REQUIRE(chunks[0].type == "IHDR");
  REQUIRE(chunks[1].type == "pHYs");
  REQUIRE(chunks[1].crc == reference_crc32(chunks[1].type, chunks[1].data));
}

TEST_CASE("png: read_dpi returns nullopt when pHYs is absent", "[core][png]")
{
  TempDir directory("png-no-phys");
  const fs::path file = directory.path() / "plain.png";
  REQUIRE(cv::imwrite(file.string(), make_bgr()));

  REQUIRE_FALSE(visipilot::png::read_dpi(file).has_value());
  const std::vector<std::uint8_t> bytes = read_bytes(file);
  REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
}

TEST_CASE("png: read_dpi rejects broken signatures and unreadable files", "[core][png]")
{
  TempDir directory("png-bad-signature");

  SECTION("empty input")
  {
    REQUIRE_FALSE(visipilot::png::read_dpi(std::span<const std::uint8_t>{}).has_value());
  }

  SECTION("too short to hold the signature")
  {
    const std::vector<std::uint8_t> bytes{0x89U, 0x50U, 0x4EU, 0x47U};
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("plain text")
  {
    const std::string text = "this is definitely not a PNG";
    const std::vector<std::uint8_t> bytes(text.begin(), text.end());
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("valid PNG with the first signature byte flipped")
  {
    std::vector<std::uint8_t> bytes = encode_png(make_bgr());
    REQUIRE_FALSE(bytes.empty());
    bytes[0] = 0x00U;
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("missing file, text file and directory")
  {
    REQUIRE_FALSE(visipilot::png::read_dpi(directory.path() / "does-not-exist.png").has_value());

    const fs::path text_file = directory.path() / "note.txt";
    write_text_file(text_file, "not a png");
    REQUIRE_FALSE(visipilot::png::read_dpi(text_file).has_value());

    REQUIRE_FALSE(visipilot::png::read_dpi(directory.path()).has_value());
  }
}

TEST_CASE("png: read_dpi treats truncated or overlong chunks as no DPI", "[core][png]")
{
  SECTION("cut in the middle of the chunk header")
  {
    std::vector<std::uint8_t> bytes = png_with_ihdr();
    append_be32(bytes, 9U);
    const std::string type = "pHYs";
    bytes.insert(bytes.end(), type.begin(), type.end());
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("declared length runs past the end of the data")
  {
    std::vector<std::uint8_t> bytes = png_with_ihdr();
    append_be32(bytes, 9U);
    const std::string type = "pHYs";
    bytes.insert(bytes.end(), type.begin(), type.end());
    for (int index = 0; index < 4; ++index)
    {
      bytes.push_back(static_cast<std::uint8_t>(index));
    }
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("32-bit length would overflow a 32-bit end offset")
  {
    std::vector<std::uint8_t> bytes = png_with_ihdr();
    append_be32(bytes, 0xFFFFFFFFU);
    const std::string type = "pHYs";
    bytes.insert(bytes.end(), type.begin(), type.end());
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("missing CRC bytes")
  {
    std::vector<std::uint8_t> bytes = png_with_ihdr();
    const std::array<std::uint8_t, 9> payload = phys_payload(3780U);
    append_be32(bytes, static_cast<std::uint32_t>(payload.size()));
    const std::string type = "pHYs";
    bytes.insert(bytes.end(), type.begin(), type.end());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    bytes.push_back(0U);
    bytes.push_back(0U);
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }
}

TEST_CASE("png: read_dpi requires IHDR first and a well-formed pHYs", "[core][png]")
{
  SECTION("pHYs before IHDR")
  {
    std::vector<std::uint8_t> bytes(kSignature.begin(), kSignature.end());
    const std::array<std::uint8_t, 9> payload = phys_payload(3780U);
    append_chunk(bytes, "pHYs", payload);
    append_chunk(bytes, "IEND", kEmptyData);
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("IEND before any pHYs")
  {
    std::vector<std::uint8_t> bytes(kSignature.begin(), kSignature.end());
    append_chunk(bytes, "IEND", kEmptyData);
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("IHDR with the wrong data length")
  {
    std::vector<std::uint8_t> bytes(kSignature.begin(), kSignature.end());
    const std::array<std::uint8_t, 12> broken_ihdr{};
    append_chunk(bytes, "IHDR", broken_ihdr);
    const std::array<std::uint8_t, 9> payload = phys_payload(3780U);
    append_chunk(bytes, "pHYs", payload);
    append_chunk(bytes, "IEND", kEmptyData);
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("pHYs with the wrong data length")
  {
    std::vector<std::uint8_t> bytes = png_with_ihdr();
    const std::array<std::uint8_t, 8> broken_phys{};
    append_chunk(bytes, "pHYs", broken_phys);
    append_chunk(bytes, "IEND", kEmptyData);
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }
}

TEST_CASE("png: multiple pHYs chunks use the first one", "[core][png]")
{
  std::vector<std::uint8_t> bytes = png_with_ihdr();
  const std::array<std::uint8_t, 9> first = phys_payload(3780U);  // 96 dpi
  const std::array<std::uint8_t, 9> second = phys_payload(7559U); // 192 dpi
  append_chunk(bytes, "pHYs", first);
  append_chunk(bytes, "pHYs", second);
  append_chunk(bytes, "IEND", kEmptyData);

  const std::optional<int> dpi = visipilot::png::read_dpi(bytes);
  REQUIRE(dpi.has_value());
  REQUIRE(dpi.value() == 96);
}

TEST_CASE("png: unit=0 and degenerate ppu are treated as no DPI", "[core][png]")
{
  SECTION("unit=0 means unknown units")
  {
    const std::vector<std::uint8_t> bytes = make_png_with_phys(3780U, 0U);
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("unit=2 is invalid")
  {
    const std::vector<std::uint8_t> bytes = make_png_with_phys(3780U, 2U);
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("zero pixels per metre")
  {
    const std::vector<std::uint8_t> bytes = make_png_with_phys(0U);
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }

  SECTION("ppu too small to round to a positive DPI")
  {
    const std::vector<std::uint8_t> bytes = make_png_with_phys(1U);
    REQUIRE_FALSE(visipilot::png::read_dpi(bytes).has_value());
  }
}

TEST_CASE("png: write_with_dpi validates DPI and images", "[core][png]")
{
  TempDir directory("png-write-invalid");

  SECTION("empty image")
  {
    const visipilot::Result<void> result =
        visipilot::png::write_with_dpi(directory.path() / "empty.png", cv::Mat{}, 96);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::InvalidArgument);
  }

  SECTION("DPI out of range")
  {
    const cv::Mat pixels = make_bgr();
    for (const int dpi : {0, -3, 1'000'001})
    {
      CAPTURE(dpi);
      const visipilot::Result<void> result =
          visipilot::png::write_with_dpi(directory.path() / "range.png", pixels, dpi);
      REQUIRE_FALSE(result.has_value());
      REQUIRE(result.error().code == ErrorCode::InvalidArgument);
    }
  }

  SECTION("missing parent directory")
  {
    const visipilot::Result<void> result =
        visipilot::png::write_with_dpi(directory.path() / "missing" / "out.png", make_bgr(), 96);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::PermissionDenied);
  }

  SECTION("directory instead of file")
  {
    const visipilot::Result<void> result =
        visipilot::png::write_with_dpi(directory.path(), make_bgr(), 96);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::PermissionDenied);
  }
}

TEST_CASE("png: write_with_dpi reports encoder failures", "[core][png]")
{
  TempDir directory("png-write-encode");
  // PNG 编码器只接受 1/3/4 通道；两通道会让 cv::imencode 抛 cv::Exception，
  // write_with_dpi 必须把它转成 ErrorCode::ImageDecodeFailed 而不是让异常逃出去。
  const cv::Mat unsupported(4, 4, CV_8UC2, cv::Scalar(0, 0));

  const visipilot::Result<void> result =
      visipilot::png::write_with_dpi(directory.path() / "two-channel.png", unsupported, 96);
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::ImageDecodeFailed);
}

TEST_CASE("png: insert_phys_chunk validates the PNG structure", "[core][png]")
{
  SECTION("empty input")
  {
    const auto result = visipilot::png::detail::insert_phys_chunk({}, 96);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::ImageDecodeFailed);
  }

  SECTION("signature but no complete IHDR")
  {
    std::vector<std::uint8_t> bytes(kSignature.begin(), kSignature.end());
    bytes.resize(20U, 0U);
    const auto result = visipilot::png::detail::insert_phys_chunk(bytes, 96);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::ImageDecodeFailed);
  }

  SECTION("no PNG signature")
  {
    const std::vector<std::uint8_t> bytes(40U, 0U);
    const auto result = visipilot::png::detail::insert_phys_chunk(bytes, 96);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::ImageDecodeFailed);
  }

  SECTION("IHDR with the wrong data length")
  {
    std::vector<std::uint8_t> bytes(kSignature.begin(), kSignature.end());
    const std::array<std::uint8_t, 14> broken_ihdr{};
    append_chunk(bytes, "IHDR", broken_ihdr);
    const auto result = visipilot::png::detail::insert_phys_chunk(bytes, 96);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::ImageDecodeFailed);
  }

  SECTION("first chunk is not IHDR")
  {
    std::vector<std::uint8_t> bytes(kSignature.begin(), kSignature.end());
    const std::array<std::uint8_t, 13> idat{};
    append_chunk(bytes, "IDAT", idat);
    const auto result = visipilot::png::detail::insert_phys_chunk(bytes, 96);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error().code == ErrorCode::ImageDecodeFailed);
  }

  SECTION("DPI out of range")
  {
    for (const int dpi : {0, 1'000'001})
    {
      CAPTURE(dpi);
      const auto result = visipilot::png::detail::insert_phys_chunk(png_with_ihdr(), dpi);
      REQUIRE_FALSE(result.has_value());
      REQUIRE(result.error().code == ErrorCode::InvalidArgument);
    }
  }

  SECTION("valid PNG gains exactly one pHYs right after IHDR")
  {
    std::vector<std::uint8_t> input = png_with_ihdr();
    append_chunk(input, "IEND", kEmptyData);
    const auto result = visipilot::png::detail::insert_phys_chunk(input, 144);
    REQUIRE(result.has_value());

    const std::vector<std::uint8_t>& output = result.value();
    REQUIRE(output.size() == input.size() + 21U);
    const std::vector<Chunk> chunks = parse_chunks(output);
    REQUIRE(chunks.size() >= 2U);
    REQUIRE(chunks[0].type == "IHDR");
    REQUIRE(chunks[1].type == "pHYs");
    REQUIRE(chunks[1].crc == reference_crc32(chunks[1].type, chunks[1].data));
    // 原始输入没有被原地修改（按值传入，返回的是新向量）。
    REQUIRE(input.size() == png_with_ihdr().size() + 12U);
  }
}
