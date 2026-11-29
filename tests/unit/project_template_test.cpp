#include <filesystem>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "core/project_template.h"

namespace
{

std::filesystem::path unique_project()
{
  const auto base = std::filesystem::temp_directory_path() /
                    ("visipilot-project-" + std::to_string(std::rand()));
  std::filesystem::remove_all(base);
  return base;
}

std::string read_file(const std::filesystem::path& path)
{
  std::ifstream stream(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(stream), {});
}

} // namespace

TEST_CASE("project templates: ids are stable and unique", "[project]")
{
  const auto& templates = visipilot::project_templates();
  REQUIRE(templates.size() == 3U);
  CHECK(templates[0].id == "blank");
  CHECK(templates[1].id == "login");
  CHECK(templates[2].id == "capture");
  for (const auto& item : templates)
  {
    CHECK_FALSE(item.title.empty());
    CHECK_FALSE(item.description.empty());
  }
}

TEST_CASE("project templates: creates a runnable scaffold", "[project]")
{
  const auto directory = unique_project();
  const auto created = visipilot::create_project(directory, "Demo", "login");
  REQUIRE(created.has_value());
  CHECK(std::filesystem::is_regular_file(directory / "main.py"));
  CHECK(std::filesystem::is_regular_file(directory / "visipilot.json"));
  CHECK(std::filesystem::is_regular_file(directory / "README.md"));
  CHECK(std::filesystem::is_directory(directory / "images"));

  const std::string script = read_file(directory / "main.py");
  CHECK(script.find("username.png") != std::string::npos);
  const std::string manifest = read_file(directory / "visipilot.json");
  CHECK(manifest.find("\"template\": \"login\"") != std::string::npos);

  const auto second = visipilot::create_project(directory, "Demo", "blank");
  REQUIRE_FALSE(second.has_value());
  REQUIRE(second.error().code == visipilot::ErrorCode::InvalidArgument);
  std::filesystem::remove_all(directory);

  REQUIRE(visipilot::create_project(directory, "Demo \"A\"\\B\nC", "blank").has_value());
  const auto blank = read_file(directory / "main.py");
  CHECK(blank.starts_with("print(\"Hello from Demo \\\"A\\\"\\\\B\\nC\")\n"));
  std::filesystem::remove_all(directory);
}

TEST_CASE("project templates: rejects unknown templates", "[project]")
{
  const auto directory = unique_project();
  const auto created = visipilot::create_project(directory, "Demo", "nope");
  REQUIRE_FALSE(created.has_value());
  CHECK(created.error().code == visipilot::ErrorCode::InvalidArgument);
  CHECK_FALSE(std::filesystem::exists(directory));
}
