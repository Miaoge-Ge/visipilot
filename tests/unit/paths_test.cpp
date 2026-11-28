/**
 * @file  paths_test.cpp
 * @brief Step 3 路径测试：环境变量优先级与文档化回退链。
 */

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "core/paths.h"

namespace
{

namespace fs = std::filesystem;

fs::path path_of(const wchar_t* text)
{
  return fs::path(text);
}

/**
 * @brief 保存并恢复一个环境变量（析构时），测试里可随意 set/clear。
 */
class EnvironmentGuard
{
public:
  explicit EnvironmentGuard(const wchar_t* name) : name_(name)
  {
    wchar_t buffer[4096];
    std::size_t required = 0;
    if (::_wgetenv_s(&required, buffer, std::size(buffer), name_.c_str()) == 0 && required > 0)
    {
      original_.assign(buffer);
      present_ = true;
    }
  }

  ~EnvironmentGuard()
  {
    ::_wputenv_s(name_.c_str(), present_ ? original_.c_str() : L"");
  }

  EnvironmentGuard(const EnvironmentGuard&) = delete;
  EnvironmentGuard& operator=(const EnvironmentGuard&) = delete;

  void set(const wchar_t* value)
  {
    ::_wputenv_s(name_.c_str(), value);
  }

  void clear()
  {
    ::_wputenv_s(name_.c_str(), L"");
  }

private:
  std::wstring name_;
  std::wstring original_;
  bool present_ = false;
};

} // namespace

TEST_CASE("paths use the documented environment variables", "[core][paths]")
{
  EnvironmentGuard app_data(L"APPDATA");
  EnvironmentGuard local_data(L"LOCALAPPDATA");
  app_data.set(L"C:\\visipilot-test\\Roaming");
  local_data.set(L"C:\\visipilot-test\\Local");

  CHECK(visipilot::app_data_dir() == path_of(L"C:\\visipilot-test\\Roaming") / "VisiPilot");
  CHECK(visipilot::local_data_dir() == path_of(L"C:\\visipilot-test\\Local") / "VisiPilot");
  CHECK(visipilot::log_dir() == path_of(L"C:\\visipilot-test\\Local") / "VisiPilot" / "logs");
  CHECK(visipilot::app_data_dir().is_absolute());
  CHECK(visipilot::local_data_dir().is_absolute());
  CHECK(visipilot::log_dir().is_absolute());
}

TEST_CASE("app_data_dir falls back to USERPROFILE without APPDATA", "[core][paths]")
{
  EnvironmentGuard app_data(L"APPDATA");
  EnvironmentGuard profile(L"USERPROFILE");
  app_data.clear();
  profile.set(L"C:\\visipilot-test\\User");

  CHECK(visipilot::app_data_dir() == path_of(L"C:\\visipilot-test\\User") / ".visipilot" / "appdata");
}

TEST_CASE("local_data_dir falls back to USERPROFILE without LOCALAPPDATA", "[core][paths]")
{
  EnvironmentGuard local_data(L"LOCALAPPDATA");
  EnvironmentGuard profile(L"USERPROFILE");
  local_data.clear();
  profile.set(L"C:\\visipilot-test\\User");

  CHECK(visipilot::local_data_dir() == path_of(L"C:\\visipilot-test\\User") / ".visipilot" / "local");
}

TEST_CASE("home fallback uses HOMEDRIVE plus HOMEPATH and then the temp directory", "[core][paths]")
{
  EnvironmentGuard app_data(L"APPDATA");
  EnvironmentGuard profile(L"USERPROFILE");
  EnvironmentGuard drive(L"HOMEDRIVE");
  EnvironmentGuard home_path(L"HOMEPATH");
  app_data.clear();
  profile.clear();

  drive.set(L"Q:");
  home_path.set(L"\\visipilot-home");
  CHECK(visipilot::app_data_dir() == path_of(L"Q:") / L"\\visipilot-home" / ".visipilot" / "appdata");

  // HOMEDRIVE 有值但 HOMEPATH 缺失 → 落到临时目录。
  home_path.clear();
  const fs::path temp_fallback = fs::temp_directory_path() / "visipilot" / ".visipilot" / "appdata";
  CHECK(visipilot::app_data_dir() == temp_fallback);

  // 两者都缺失 → 同样落到临时目录。
  drive.clear();
  CHECK(visipilot::app_data_dir() == temp_fallback);
}

TEST_CASE("tessdata_dir prefers VISIPILOT_TESSDATA", "[core][paths]")
{
  EnvironmentGuard tessdata(L"VISIPILOT_TESSDATA");
  EnvironmentGuard local_data(L"LOCALAPPDATA");
  local_data.set(L"C:\\visipilot-test\\Local");

  tessdata.set(L"C:\\visipilot-test\\tessdata");
  CHECK(visipilot::tessdata_dir() == path_of(L"C:\\visipilot-test\\tessdata"));

  tessdata.clear();
  CHECK(visipilot::tessdata_dir() == path_of(L"C:\\visipilot-test\\Local") / "VisiPilot" / "tessdata");
  CHECK(visipilot::tessdata_dir().is_absolute());
}

TEST_CASE("python_dir prefers VISIPILOT_PYTHON_DIR over the install directory", "[core][paths]")
{
  EnvironmentGuard python(L"VISIPILOT_PYTHON_DIR");

  python.set(L"C:\\visipilot-test\\python");
  CHECK(visipilot::python_dir() == path_of(L"C:\\visipilot-test\\python"));

  python.clear();
  const fs::path installed = visipilot::python_dir();
  CHECK(installed.is_absolute());
  CHECK(installed.filename() == path_of(L"python"));
  CHECK_FALSE(installed.parent_path().empty());
  // 安装目录 = 测试可执行文件所在目录，必然存在。
  CHECK(fs::is_directory(installed.parent_path()));
}
