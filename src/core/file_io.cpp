/**
 * @file  file_io.cpp
 * @brief 文件字节读写的平台实现（Windows：CreateFileW/ReadFile/WriteFile）。
 */

#include "core/file_io.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fstream>
#include <iterator>
#endif

namespace visipilot
{
namespace
{

/// 把 path 转成窄字符串（UTF-8 字节），只用于诊断 detail。
std::string to_utf8(const std::filesystem::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

#if defined(_WIN32)

/// 每次 ReadFile 的块大小：固定栈上缓冲，不依赖文件大小（文件可能在读取中被追加）。
constexpr DWORD kReadChunk = 64U * 1024U;

/// WriteFile 单次调用的上限（DWORD），大文件分块写。
constexpr DWORD kWriteChunk = 64U * 1024U;

/**
 * @brief 读失败的错误码映射。
 *
 * 只区分"路径不存在"与"权限"两类可恢复错误，其余（坏设备、介质错误）归到
 * `ImageDecodeFailed`（内容不可读）。
 */
ErrorCode read_error_code(DWORD code) noexcept
{
  if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
  {
    return ErrorCode::NotFound;
  }
  if (code == ERROR_ACCESS_DENIED)
  {
    return ErrorCode::PermissionDenied;
  }
  return ErrorCode::ImageDecodeFailed;
}

/// 生成 "cannot read '<path>': <system message> (win32 error N)" 形式的 detail。
std::string win32_detail(std::string_view action, const std::filesystem::path& path, DWORD code)
{
  return std::string(action) + " '" + to_utf8(path) +
         "' failed: " + std::system_category().message(static_cast<int>(code)) + " (win32 error " +
         std::to_string(code) + ")";
}

/// HANDLE 的 RAII 包装；析构时 CloseHandle（INVALID_HANDLE_VALUE 不关）。
class ScopedHandle
{
public:
  explicit ScopedHandle(HANDLE handle) noexcept : handle_(handle)
  {
  }

  ~ScopedHandle()
  {
    if (handle_ != INVALID_HANDLE_VALUE)
    {
      ::CloseHandle(handle_);
    }
  }

  ScopedHandle(const ScopedHandle&) = delete;
  ScopedHandle& operator=(const ScopedHandle&) = delete;

  [[nodiscard]] HANDLE get() const noexcept
  {
    return handle_;
  }

private:
  HANDLE handle_;
};

#endif

} // namespace

Result<std::vector<std::uint8_t>> read_file_bytes(const std::filesystem::path& path)
{
#if defined(_WIN32)
  // FILE_SHARE_*：允许其他进程同时读/写/删除（截图文件可能被图像查看器占用）。
  const ScopedHandle handle(::CreateFileW(path.c_str(), GENERIC_READ,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (handle.get() == INVALID_HANDLE_VALUE)
  {
    const DWORD code = ::GetLastError();
    return Error{read_error_code(code), win32_detail("cannot read", path, code)};
  }

  std::vector<std::uint8_t> bytes;
  std::array<std::uint8_t, kReadChunk> buffer{};
  while (true)
  {
    DWORD read = 0;
    if (::ReadFile(handle.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read,
                   nullptr) == FALSE)
    {
      // 打开成功之后的读失败属于 OS 级故障（设备移除、介质错误），进程内不可注入；
      // 记录在 tests/coverage-exclusions.txt。
      return Error{ErrorCode::ImageDecodeFailed,
                   win32_detail("cannot read", path, ::GetLastError())};
    }
    if (read == 0)
    {
      break;
    }
    bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(read));
  }
  return bytes;
#else
  std::ifstream input(path, std::ios::binary);
  if (!input)
  {
    return Error{ErrorCode::NotFound, "cannot read '" + to_utf8(path) + "'"};
  }
  const std::string data{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
  const auto* begin = reinterpret_cast<const std::uint8_t*>(data.data());
  return std::vector<std::uint8_t>(begin, begin + data.size());
#endif
}

Result<void> write_file_bytes(const std::filesystem::path& path,
                              std::span<const std::uint8_t> bytes)
{
#if defined(_WIN32)
  const ScopedHandle handle(::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                          FILE_ATTRIBUTE_NORMAL, nullptr));
  if (handle.get() == INVALID_HANDLE_VALUE)
  {
    const DWORD code = ::GetLastError();
    return Error{ErrorCode::PermissionDenied, win32_detail("cannot write", path, code)};
  }

  std::size_t offset = 0;
  while (offset < bytes.size())
  {
    const std::size_t remaining = bytes.size() - offset;
    const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, kWriteChunk));
    DWORD written = 0;
    const BOOL ok = ::WriteFile(handle.get(), bytes.data() + offset, chunk, &written, nullptr);
    if (ok == FALSE || written == 0)
    {
      // 打开成功之后的写失败（磁盘满、配额、介质错误）进程内不可稳定注入；
      // 记录在 tests/coverage-exclusions.txt。
      return Error{ErrorCode::PermissionDenied,
                   win32_detail("cannot write", path, ::GetLastError())};
    }
    offset += written;
  }
  return Result<void>{};
#else
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output)
  {
    return Error{ErrorCode::PermissionDenied, "cannot open for writing: '" + to_utf8(path) + "'"};
  }
  const char* data = bytes.empty() ? "" : reinterpret_cast<const char*>(bytes.data());
  output.write(data, static_cast<std::streamsize>(bytes.size()));
  if (!output)
  {
    return Error{ErrorCode::PermissionDenied, "cannot write '" + to_utf8(path) + "'"};
  }
  return Result<void>{};
#endif
}

} // namespace visipilot
