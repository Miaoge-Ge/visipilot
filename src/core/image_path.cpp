/**
 * @file  image_path.cpp
 * @brief ImagePath 的顺序解析、去重与 ".." 逃逸拒绝。
 */

#include "core/image_path.h"

#include <algorithm>
#include <cstddef>
#include <cwctype>
#include <string>
#include <utility>

namespace visipilot
{
namespace
{

std::string to_utf8(const std::filesystem::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

std::filesystem::path path_from_utf8(std::string_view text)
{
  const auto* begin = reinterpret_cast<const char8_t*>(text.data());
  return std::filesystem::path(std::u8string(begin, begin + text.size()));
}

/**
 * @brief 两个目录是否指向同一位置：先绝对化并做词法规范化，再按平台规则比较。
 *
 * Windows 上大小写不敏感（`C:\Images` 与 `c:\images` 等价），其他平台按精确字节比较。
 */
bool equal_directory(const std::filesystem::path& left, const std::filesystem::path& right)
{
  const std::filesystem::path left_key = std::filesystem::absolute(left).lexically_normal();
  const std::filesystem::path right_key = std::filesystem::absolute(right).lexically_normal();
#if defined(_WIN32)
  const std::wstring& left_text = left_key.native();
  const std::wstring& right_text = right_key.native();
  if (left_text.size() != right_text.size())
  {
    return false;
  }
  for (std::size_t index = 0; index < left_text.size(); ++index)
  {
    if (std::towlower(static_cast<std::wint_t>(left_text[index])) !=
        std::towlower(static_cast<std::wint_t>(right_text[index])))
    {
      return false;
    }
  }
  return true;
#else
  return left_key == right_key;
#endif
}

} // namespace

void ImagePath::add(const std::filesystem::path& directory)
{
  if (directory.empty())
  {
    warnings_.push_back("image path: ignoring an empty directory");
    return;
  }

  for (const std::filesystem::path& existing : entries_)
  {
    if (equal_directory(existing, directory))
    {
      return;
    }
  }

  entries_.push_back(directory);

  std::error_code ec;
  if (!std::filesystem::is_directory(directory, ec))
  {
    warnings_.push_back("image path does not exist yet: '" + to_utf8(directory) + "'");
  }
}

bool ImagePath::remove(const std::filesystem::path& directory)
{
  for (auto entry = entries_.begin(); entry != entries_.end(); ++entry)
  {
    if (equal_directory(*entry, directory))
    {
      entries_.erase(entry);
      return true;
    }
  }
  return false;
}

void ImagePath::clear() noexcept
{
  entries_.clear();
}

const std::vector<std::filesystem::path>& ImagePath::entries() const noexcept
{
  return entries_;
}

std::optional<std::filesystem::path>
ImagePath::resolve(std::string_view filename, const std::filesystem::path& script_dir) const
{
  if (filename.empty())
  {
    warnings_.push_back("resolve: ignoring an empty image file name");
    return std::nullopt;
  }

  const std::filesystem::path name = path_from_utf8(filename);
  const std::filesystem::path working_directory = std::filesystem::current_path();

  if (name.is_absolute())
  {
    const std::filesystem::path absolute_name = name.lexically_normal();
    std::error_code ec;
    if (std::filesystem::is_regular_file(absolute_name, ec))
    {
      return absolute_name;
    }
    return std::nullopt;
  }

  const std::filesystem::path relative_name = name.lexically_normal();
  const std::filesystem::path first_component = *relative_name.begin();
  if (first_component == std::filesystem::path(".."))
  {
    warnings_.push_back("resolve: rejecting '" + std::string(filename) +
                        "' because it escapes the image search directories");
    return std::nullopt;
  }

  std::vector<std::filesystem::path> search_directories;
  search_directories.reserve(entries_.size() + 2U);
  if (!script_dir.empty())
  {
    search_directories.push_back(script_dir);
  }
  search_directories.insert(search_directories.end(), entries_.begin(), entries_.end());
  search_directories.push_back(working_directory);

  std::error_code ec;
  for (const std::filesystem::path& directory : search_directories)
  {
    const std::filesystem::path base =
        directory.is_absolute() ? directory : working_directory / directory;
    const std::filesystem::path candidate = (base / relative_name).lexically_normal();
    if (std::filesystem::is_regular_file(candidate, ec))
    {
      return candidate;
    }
  }
  return std::nullopt;
}

const std::vector<std::string>& ImagePath::warnings() const noexcept
{
  return warnings_;
}

void ImagePath::clear_warnings()
{
  warnings_.clear();
}

} // namespace visipilot
