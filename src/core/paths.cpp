/**
 * @file  paths.cpp
 * @brief 本地路径解析：环境变量优先，带文档化的回退链。
 */

#include "core/paths.h"

#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace visipilot
{
namespace
{

/// Windows 环境变量值的长度上限（字符数，含结尾的 NUL）。
constexpr std::size_t kMaxEnvironmentValue = 32768U;

constexpr const wchar_t* kAppDataVariable = L"APPDATA";
constexpr const wchar_t* kLocalAppDataVariable = L"LOCALAPPDATA";
constexpr const wchar_t* kUserProfileVariable = L"USERPROFILE";
constexpr const wchar_t* kHomeDriveVariable = L"HOMEDRIVE";
constexpr const wchar_t* kHomePathVariable = L"HOMEPATH";
constexpr const wchar_t* kTessdataVariable = L"VISIPILOT_TESSDATA";
constexpr const wchar_t* kPythonDirVariable = L"VISIPILOT_PYTHON_DIR";

#if defined(_WIN32)

/**
 * @brief 读取环境变量；未定义或空值返回 nullopt。
 *
 * 走宽字符 API，因此中文路径不会受当前 ANSI 代码页影响。
 */
std::optional<std::filesystem::path> environment_path(const wchar_t* name)
{
  std::wstring buffer(kMaxEnvironmentValue, L'\0');
  const DWORD written =
      ::GetEnvironmentVariableW(name, buffer.data(), static_cast<DWORD>(buffer.size()));
  if (written == 0)
  {
    return std::nullopt;
  }
  buffer.resize(written);
  return std::filesystem::path(buffer);
}

#else

std::optional<std::filesystem::path> environment_path(const wchar_t* name)
{
  // 非 Windows 主机只用于开发期编译；按 UTF-8 读取 POSIX 环境变量。
  std::string narrow;
  for (const wchar_t* cursor = name; *cursor != L'\0'; ++cursor)
  {
    narrow.push_back(static_cast<char>(*cursor));
  }
  const char* value = std::getenv(narrow.c_str());
  if (value == nullptr || *value == '\0')
  {
    return std::nullopt;
  }
  return std::filesystem::path(value);
}

#endif

/**
 * @brief 用户主目录：USERPROFILE → HOMEDRIVE+HOMEPATH → 临时目录。
 */
std::filesystem::path home_dir()
{
  if (const auto profile = environment_path(kUserProfileVariable))
  {
    return *profile;
  }
  const auto drive = environment_path(kHomeDriveVariable);
  const auto home_path = environment_path(kHomePathVariable);
  if (drive && home_path)
  {
    return *drive / *home_path;
  }
  return std::filesystem::temp_directory_path() / "visipilot";
}

/**
 * @brief 安装目录 = 当前可执行文件所在目录。
 */
std::filesystem::path install_dir()
{
#if defined(_WIN32)
  std::wstring buffer(kMaxEnvironmentValue, L'\0');
  const DWORD length =
      ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
  if (length == 0)
  {
    return std::filesystem::current_path();
  }
  buffer.resize(length);
  return std::filesystem::path(buffer).parent_path();
#else
  return std::filesystem::current_path();
#endif
}

} // namespace

std::filesystem::path app_data_dir()
{
  if (const auto base = environment_path(kAppDataVariable))
  {
    return *base / "VisiPilot";
  }
  return home_dir() / ".visipilot" / "appdata";
}

std::filesystem::path local_data_dir()
{
  if (const auto base = environment_path(kLocalAppDataVariable))
  {
    return *base / "VisiPilot";
  }
  return home_dir() / ".visipilot" / "local";
}

std::filesystem::path log_dir()
{
  return local_data_dir() / "logs";
}

std::filesystem::path tessdata_dir()
{
  if (const auto override_dir = environment_path(kTessdataVariable))
  {
    return *override_dir;
  }
  return local_data_dir() / "tessdata";
}

std::filesystem::path python_dir()
{
  if (const auto override_dir = environment_path(kPythonDirVariable))
  {
    return *override_dir;
  }
  return install_dir() / "python";
}

} // namespace visipilot
