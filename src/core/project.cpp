/**
 * @file  project.cpp
 * @brief `Project` 与 `resolve_image` 的实现：复用 `ImagePath::resolve` 的搜索顺序。
 */

#include "core/project.h"

#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <system_error>
#include <utility>

namespace visipilot
{
namespace
{

/// 路径转 UTF-8 字符串（Windows 上 `path::string()` 是 ANSI 代码页，中文会坏）。
std::string to_utf8(const std::filesystem::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

/// 解析失败时统一的 detail：写清名字与搜索顺序，便于日志定位。
std::string not_found_detail(std::string_view image_name)
{
  return "image not found: '" + std::string{image_name} +
         "' (searched the script directory, ImagePath entries and the working directory)";
}

} // namespace

Result<std::filesystem::path> resolve_script_entry(const std::filesystem::path& path)
{
  namespace fs = std::filesystem;
  std::error_code error;
  if (fs::is_regular_file(path, error))
  {
    return path;
  }
  if (!fs::is_directory(path, error))
  {
    return Error{ErrorCode::ScriptError, "script not found: " + to_utf8(path)};
  }

  // Resolve '.' and trailing separators before deriving the bundle's basename.
  auto directory = fs::absolute(path, error).lexically_normal();
  if (error)
  {
    return Error{ErrorCode::ScriptError, "cannot resolve project directory: " + to_utf8(path)};
  }
  if (!directory.has_filename())
  {
    directory = directory.parent_path();
  }
  std::string suffix = to_utf8(directory.extension());
  for (char& ch : suffix)
  {
    if (ch >= 'A' && ch <= 'Z')
    {
      ch = static_cast<char>(ch - 'A' + 'a');
    }
  }
  if (suffix != ".vpt")
  {
    return Error{ErrorCode::ScriptError, "expected a .vpt project: " + to_utf8(path)};
  }
  const auto manifest = directory / "visipilot.json";
  const auto contained = [&](const fs::path& candidate) {
    const auto relative = fs::relative(candidate, directory, error);
    return !error && !relative.empty() && *relative.begin() != ".." && !relative.has_root_path();
  };
  fs::path entry = directory / (directory.stem() += ".py");
  if (fs::exists(manifest) || fs::is_symlink(manifest))
  {
    if (!contained(manifest)) return Error{ErrorCode::ScriptError, "manifest outside project"};
    std::ifstream stream(manifest);
    const auto json = nlohmann::json::parse(stream, nullptr, false);
    if (!json.is_object() || !json.contains("entry") || !json["entry"].is_string())
      return Error{ErrorCode::ScriptError, "visipilot.json requires an entry string"};
    const auto text = json["entry"].get<std::string>();
    const fs::path relative(std::u8string(text.begin(), text.end()));
    auto extension = relative.extension().wstring();
    for (auto& c : extension) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
    if (relative.has_root_path() || extension != L".py" ||
        std::find(relative.begin(), relative.end(), fs::path("..")) != relative.end())
      return Error{ErrorCode::ScriptError, "invalid Python entry in visipilot.json"};
    entry = directory / relative;
  }
  else if (!fs::is_regular_file(entry, error)) entry = directory / "main.py";
  if (!contained(entry) || !fs::is_regular_file(entry, error))
    return Error{ErrorCode::ScriptError, "invalid or missing project entry: " + to_utf8(entry)};
  return entry;
}

Result<Image> resolve_image(const std::filesystem::path& base_dir, std::string_view image_name,
                            const ImagePath& image_path)
{
  const std::optional<std::filesystem::path> resolved = image_path.resolve(image_name, base_dir);
  if (!resolved.has_value())
  {
    return Error{ErrorCode::NotFound, not_found_detail(image_name)};
  }

  auto image = Image::from_file(*resolved);
  if (!image.has_value())
  {
    // 文件在但解码不了：保留底层原因，同时补上"用户写的是哪个名字、实际打开的是哪个文件"。
    Error error = image.error();
    error.detail = "failed to load '" + std::string{image_name} + "' from '" + to_utf8(*resolved) +
                   "': " + error.detail;
    return error;
  }
  return std::move(image).value();
}

Project::Project(std::filesystem::path script_dir, ImagePath image_path)
    : script_dir_(std::move(script_dir)), image_path_(std::move(image_path))
{
}

Result<Project> Project::open(const std::filesystem::path& directory, ImagePath image_path)
{
  if (directory.empty())
  {
    return Error{ErrorCode::InvalidArgument, "project directory is empty"};
  }

  std::error_code error;
  if (!std::filesystem::is_directory(directory, error))
  {
    return Error{ErrorCode::NotFound, "not a project directory: '" + to_utf8(directory) + "'"};
  }
  return Project{directory, std::move(image_path)};
}

const std::filesystem::path& Project::script_dir() const noexcept
{
  return script_dir_;
}

std::string Project::name() const
{
  return to_utf8(script_dir_.stem());
}

const ImagePath& Project::image_path() const noexcept
{
  return image_path_;
}

std::optional<std::filesystem::path> Project::resolve(std::string_view image_name) const
{
  return image_path_.resolve(image_name, script_dir_);
}

Result<Image> Project::image(std::string_view image_name) const
{
  return resolve_image(script_dir_, image_name, image_path_);
}

} // namespace visipilot
