/**
 * @file  image_path_test.cpp
 * @brief Step 3 ImagePath 测试：顺序、去重、脚本目录优先、大小写与 ".." 拒绝。
 */

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

#include <process.h>

#include <catch2/catch_test_macros.hpp>

#include "core/image_path.h"

namespace
{

namespace fs = std::filesystem;

std::atomic<int> g_temp_counter{2000};

/**
 * @brief 每个用例一个唯一临时目录：visipilot-tests-<pid>-<n>，析构时静默清理。
 */
class TempDir
{
public:
  TempDir()
  {
    const int index = g_temp_counter.fetch_add(1);
    path_ = fs::temp_directory_path() /
            ("visipilot-tests-" + std::to_string(::_getpid()) + "-" + std::to_string(index));
    std::error_code ec;
    fs::remove_all(path_, ec);
    fs::create_directories(path_, ec);
  }

  ~TempDir()
  {
    std::error_code ec;
    fs::remove_all(path_, ec);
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

class ScopedCurrentPath
{
public:
  explicit ScopedCurrentPath(const fs::path& path) : original_(fs::current_path())
  {
    fs::current_path(path);
  }

  ~ScopedCurrentPath()
  {
    std::error_code ec;
    fs::current_path(original_, ec);
  }

  ScopedCurrentPath(const ScopedCurrentPath&) = delete;
  ScopedCurrentPath& operator=(const ScopedCurrentPath&) = delete;

private:
  fs::path original_;
};

void write_file(const fs::path& file, std::string_view content)
{
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  std::ofstream output(file, std::ios::binary);
  output << content;
}

std::string to_utf8(const fs::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

} // namespace

TEST_CASE("ImagePath::add keeps insertion order and deduplicates", "[core][image_path]")
{
  TempDir temp;
  const fs::path first = temp.path() / "images";
  const fs::path second = temp.path() / "other";
  fs::create_directories(first);
  fs::create_directories(second);

  visipilot::ImagePath path;
  path.add(first);
  path.add(second);
  path.add(first);
  // Windows 目录名大小写不敏感 → 视为同一条。
  path.add(temp.path() / "IMAGES");

  REQUIRE(path.entries().size() == 2U);
  CHECK(path.entries()[0] == first);
  CHECK(path.entries()[1] == second);
  CHECK(path.warnings().empty());
}

TEST_CASE("ImagePath::add records a warning for a missing directory", "[core][image_path]")
{
  TempDir temp;
  visipilot::ImagePath path;
  const fs::path missing = temp.path() / "does-not-exist";

  path.add(missing);

  REQUIRE(path.entries().size() == 1U);
  REQUIRE(path.warnings().size() == 1U);
  CHECK(path.warnings()[0].find("does not exist") != std::string::npos);
  CHECK(path.warnings()[0].find("does-not-exist") != std::string::npos);

  path.clear_warnings();
  CHECK(path.warnings().empty());
  CHECK(path.entries().size() == 1U);
}

TEST_CASE("ImagePath::add ignores an empty directory", "[core][image_path]")
{
  visipilot::ImagePath path;
  path.add(fs::path{});

  CHECK(path.entries().empty());
  REQUIRE(path.warnings().size() == 1U);
  CHECK(path.warnings()[0].find("empty") != std::string::npos);
}

TEST_CASE("ImagePath::remove matches case-insensitively and clear empties the list",
          "[core][image_path]")
{
  TempDir temp;
  fs::create_directories(temp.path() / "a");
  fs::create_directories(temp.path() / "b");

  visipilot::ImagePath path;
  path.add(temp.path() / "a");
  path.add(temp.path() / "b");

  CHECK(path.remove(temp.path() / "A"));
  REQUIRE(path.entries().size() == 1U);
  CHECK(path.entries()[0] == temp.path() / "b");
  CHECK_FALSE(path.remove(temp.path() / "a"));
  CHECK_FALSE(path.remove(temp.path() / "does-not-exist"));

  path.clear();
  CHECK(path.entries().empty());
}

TEST_CASE("ImagePath::resolve searches script dir, list order, then the working directory",
          "[core][image_path]")
{
  TempDir temp;
  const fs::path script = temp.path() / "script";
  const fs::path first = temp.path() / "first";
  const fs::path second = temp.path() / "second";
  const fs::path working = temp.path() / "working";
  for (const fs::path& directory : {script, first, second, working})
  {
    fs::create_directories(directory);
    write_file(directory / "x.png", "x");
  }
  write_file(script / "special.png", "special");

  visipilot::ImagePath path;
  path.add(first);
  path.add(second);
  const ScopedCurrentPath guard(working);

  const auto with_script = path.resolve("x.png", script);
  REQUIRE(with_script.has_value());
  CHECK(*with_script == (script / "x.png").lexically_normal());

  const auto without_script = path.resolve("x.png");
  REQUIRE(without_script.has_value());
  CHECK(*without_script == (first / "x.png").lexically_normal());

  CHECK(path.remove(first));
  const auto after_remove = path.resolve("x.png");
  REQUIRE(after_remove.has_value());
  CHECK(*after_remove == (second / "x.png").lexically_normal());

  CHECK(path.remove(second));
  const auto from_working = path.resolve("x.png");
  REQUIRE(from_working.has_value());
  CHECK(from_working->is_absolute());
  CHECK(fs::equivalent(*from_working, working / "x.png"));

  // 空列表 + 脚本目录：脚本目录仍然优先。
  visipilot::ImagePath empty;
  const auto script_only = empty.resolve("special.png", script);
  REQUIRE(script_only.has_value());
  CHECK(*script_only == (script / "special.png").lexically_normal());
}

TEST_CASE("ImagePath::resolve accepts relative search directories", "[core][image_path]")
{
  TempDir temp;
  write_file(temp.path() / "relative" / "y.png", "y");
  const ScopedCurrentPath guard(temp.path());

  visipilot::ImagePath path;
  path.add(fs::path("relative"));

  const auto resolved = path.resolve("y.png");
  REQUIRE(resolved.has_value());
  CHECK(resolved->is_absolute());
  CHECK(fs::equivalent(*resolved, temp.path() / "relative" / "y.png"));
}

TEST_CASE("ImagePath::resolve accepts an absolute file name", "[core][image_path]")
{
  TempDir temp;
  write_file(temp.path() / "absolute.png", "a");

  visipilot::ImagePath path;
  const fs::path target = (temp.path() / "absolute.png").lexically_normal();

  const auto resolved = path.resolve(to_utf8(target));
  REQUIRE(resolved.has_value());
  CHECK(*resolved == target);

  CHECK_FALSE(path.resolve(to_utf8(temp.path() / "missing.png")).has_value());
  CHECK(path.warnings().empty());
}

TEST_CASE("ImagePath::resolve matches file names case-insensitively on Windows",
          "[core][image_path]")
{
  TempDir temp;
  write_file(temp.path() / "Shot.PNG", "s");

  visipilot::ImagePath path;
  path.add(temp.path());

  const auto resolved = path.resolve("shot.png");
  REQUIRE(resolved.has_value());
  CHECK(fs::equivalent(*resolved, temp.path() / "Shot.PNG"));
}

TEST_CASE("ImagePath::resolve handles supported file names", "[core][image_path]")
{
  TempDir temp;
  const fs::path images = temp.path() / "images";
  write_file(images / "sub" / "z.png", "z");

  visipilot::ImagePath path;
  path.add(images);

  const auto nested = path.resolve("sub/z.png");
  REQUIRE(nested.has_value());
  CHECK(*nested == (images / "sub" / "z.png").lexically_normal());

  // 目录不是普通文件 → 不匹配，也不记录 warning。
  CHECK_FALSE(path.resolve("sub").has_value());
  CHECK_FALSE(path.resolve("nope.png").has_value());
  CHECK(path.warnings().empty());
}

TEST_CASE("ImagePath::resolve rejects paths that escape the search directories",
          "[core][image_path]")
{
  TempDir temp;
  const fs::path images = temp.path() / "images";
  fs::create_directories(images);
  write_file(temp.path() / "secret.png", "secret");
  write_file(images / "sub" / "inner.png", "inner");

  visipilot::ImagePath path;
  path.add(images);

  CHECK_FALSE(path.resolve("../secret.png").has_value());
  CHECK_FALSE(path.resolve("sub/../../secret.png").has_value());
  REQUIRE(path.warnings().size() == 2U);
  CHECK(path.warnings()[0].find("escapes") != std::string::npos);
  CHECK(path.warnings()[1].find("escapes") != std::string::npos);
}

TEST_CASE("ImagePath::resolve rejects an empty file name", "[core][image_path]")
{
  visipilot::ImagePath path;
  CHECK_FALSE(path.resolve("").has_value());
  REQUIRE(path.warnings().size() == 1U);
  CHECK(path.warnings()[0].find("empty") != std::string::npos);
}

TEST_CASE("ImagePath::resolve falls back to the working directory for an empty list",
          "[core][image_path]")
{
  TempDir temp;
  write_file(temp.path() / "only.png", "o");
  const ScopedCurrentPath guard(temp.path());

  visipilot::ImagePath path;
  const auto resolved = path.resolve("only.png");

  REQUIRE(resolved.has_value());
  CHECK(resolved->is_absolute());
  CHECK(fs::equivalent(*resolved, temp.path() / "only.png"));
}
