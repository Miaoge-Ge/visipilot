#include "core/project_template.h"

#include <fstream>
#include <system_error>

#include <nlohmann/json.hpp>

namespace visipilot
{
namespace
{

using Json = nlohmann::json;

const std::vector<ProjectTemplate> kTemplates{
    {"blank", "Blank script", "Minimal Python script with a click example."},
    {"login", "Login flow", "Wait for, fill and submit a login form."},
    {"capture", "Capture screenshot", "Capture the desktop and save a PNG."},
};

const ProjectTemplate* find_template(std::string_view id)
{
  for (const ProjectTemplate& item : kTemplates)
  {
    if (item.id == id)
    {
      return &item;
    }
  }
  return nullptr;
}

Result<void> write_text(const std::filesystem::path& path, const std::string& text)
{
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if (!stream)
  {
    return Error{ErrorCode::PermissionDenied, "cannot write " + path.string()};
  }
  stream.write(text.data(), static_cast<std::streamsize>(text.size()));
  if (!stream)
  {
    return Error{ErrorCode::PermissionDenied, "failed while writing " + path.string()};
  }
  return {};
}

std::string main_script(const std::string& name, std::string_view template_id)
{
  if (template_id == "login")
  {
    return "wait(\"username.png\", 10)\n"
           "click(\"username.png\")\n"
           "type(\"demo@example.com\")\n"
           "click(\"password.png\")\n"
           "type(\"secret\")\n"
           "click(\"login_button.png\")\n"
           "wait(\"dashboard.png\", 15)\n";
  }
  if (template_id == "capture")
  {
    return "capture(\"screenshot.png\")\n"
           "print(\"saved screenshot.png\")\n";
  }
  return "print(" + Json("Hello from " + name).dump() + ")\n"
         "\n"
         "# Replace with your own images:\n"
         "# click(\"button.png\")\n";
}

std::string readme(const std::string& name, std::string_view template_id)
{
  return "# " + name + "\n"
         "\n"
         "VisiPilot project created from the `" + std::string{template_id} + "` template.\n"
         "\n"
         "## Run\n"
         "\n"
         "```powershell\n"
         "python -m visipilot.runner main.py\n"
         "```\n"
         "\n"
         "Put referenced PNG files next to `main.py` or in `images/`.\n";
}

} // namespace

std::string default_project_name(const std::filesystem::path& directory)
{
  std::error_code error;
  auto path = std::filesystem::absolute(directory, error).lexically_normal();
  if (error)
  {
    path = directory.lexically_normal();
  }
  if (!path.has_filename())
  {
    path = path.parent_path();
  }
  const auto bytes = path.filename().u8string();
  return std::string(bytes.begin(), bytes.end());
}

const std::vector<ProjectTemplate>& project_templates()
{
  return kTemplates;
}

Result<void> create_project(const std::filesystem::path& directory, std::string_view name,
                            std::string_view template_id)
{
  if (directory.empty())
  {
    return Error{ErrorCode::InvalidArgument, "project directory is empty"};
  }
  if (find_template(template_id) == nullptr)
  {
    return Error{ErrorCode::InvalidArgument,
                 "unknown template '" + std::string{template_id} + "'; use 'visipilot templates' to list IDs"};
  }

  std::error_code error;
  const bool exists = std::filesystem::exists(directory, error);
  if (error)
  {
    return Error{ErrorCode::PermissionDenied, error.message()};
  }
  if (exists)
  {
    if (!std::filesystem::is_directory(directory, error) || error)
    {
      return Error{ErrorCode::InvalidArgument, "project path is not a directory"};
    }
    if (!std::filesystem::is_empty(directory, error) || error)
    {
      return Error{ErrorCode::InvalidArgument, "project directory is not empty"};
    }
  }
  else
  {
    std::filesystem::create_directories(directory, error);
    if (error)
    {
      return Error{ErrorCode::PermissionDenied, error.message()};
    }
  }

  std::string project_name{name};
  if (project_name.empty())
  {
    project_name = default_project_name(directory);
  }

  Json manifest;
  manifest["name"] = project_name;
  manifest["template"] = std::string{template_id};
  manifest["entry"] = "main.py";
  manifest["version"] = 1;

  Result<void> written =
      write_text(directory / "main.py", main_script(project_name, template_id));
  if (!written)
  {
    return written;
  }
  written = write_text(directory / "visipilot.json", manifest.dump(2) + "\n");
  if (!written)
  {
    return written;
  }
  written = write_text(directory / "README.md", readme(project_name, template_id));
  if (!written)
  {
    return written;
  }

  std::filesystem::create_directories(directory / "images", error);
  if (error)
  {
    return Error{ErrorCode::PermissionDenied, error.message()};
  }
  return write_text(directory / "images" / "README.txt",
                    "Put screenshots and template PNG files here.\n");
}

} // namespace visipilot
