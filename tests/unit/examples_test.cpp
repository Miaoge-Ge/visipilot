#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "core/examples.h"

namespace
{

std::filesystem::path unique_examples_dir()
{
  const auto base = std::filesystem::temp_directory_path() /
                    ("visipilot-examples-" + std::to_string(std::rand()));
  std::filesystem::remove_all(base);
  return base;
}

std::string read_text(const std::filesystem::path& path)
{
  std::ifstream stream(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(stream), {});
}

} // namespace

TEST_CASE("examples: stable list", "[examples]")
{
  const auto& examples = visipilot::example_scripts();
  REQUIRE(examples.size() == 5U);
  CHECK(examples[0].id == "hello");
  CHECK(examples[1].id == "login");
  CHECK(examples[2].id == "capture");
  CHECK(examples[3].id == "find_all");
  CHECK(examples[4].id == "drag_drop");
  CHECK(visipilot::example_source("hello").find("Hello from VisiPilot") != std::string::npos);
  CHECK(visipilot::example_source("missing").empty());
}

TEST_CASE("examples: writes all scripts", "[examples]")
{
  const auto directory = unique_examples_dir();
  const auto written = visipilot::write_all_examples(directory);
  REQUIRE(written.has_value());
  CHECK(written.value().size() == 5U);
  CHECK(std::filesystem::is_regular_file(directory / "hello.py"));
  CHECK(read_text(directory / "login.py").find("username.png") != std::string::npos);

  const auto unknown = visipilot::write_example(directory, "missing");
  REQUIRE_FALSE(unknown.has_value());
  CHECK(unknown.error().code == visipilot::ErrorCode::InvalidArgument);
  std::filesystem::remove_all(directory);
}
