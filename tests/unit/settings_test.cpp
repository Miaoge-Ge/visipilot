/**
 * @file  settings_test.cpp
 * @brief Step 3 设置测试：默认值、round-trip、未知键、损坏 JSON、clamp、Unicode。
 */

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <process.h>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "core/settings.h"

namespace
{

namespace fs = std::filesystem;

std::atomic<int> g_temp_counter{3000};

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

std::string read_file(const fs::path& file)
{
  std::ifstream input(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("load_settings returns defaults when the file is missing", "[core][settings]")
{
  TempDir temp;
  const auto result = visipilot::load_settings(temp.path() / "settings.json");

  REQUIRE(result.ok);
  CHECK(result.error.empty());
  CHECK(result.warnings.empty());
  CHECK(result.settings == visipilot::Settings{});
  CHECK(result.settings.min_similarity == 0.7);
  CHECK(result.settings.move_mouse_delay == 0.5);
  CHECK(result.settings.click_delay == 0.0);
  CHECK(result.settings.wait_scan_rate == 3.0);
  CHECK(result.settings.auto_wait_timeout == 3.0);
  CHECK(result.settings.image_path.empty());
  CHECK(result.settings.ocr_language == "eng");
  CHECK(result.settings.ocr_data_path.empty());
  CHECK(result.settings.highlight);
  CHECK(result.settings.hotkey_capture == "Alt+Shift+2");
  CHECK(result.settings.hotkey_abort == "Alt+Shift+C");
  CHECK(result.settings.mouse_move_delay_ms == 250);
  CHECK(result.settings.mouse_click_hold_ms == 40);
  CHECK(result.settings.mouse_double_click_interval_ms == 120);
  CHECK(result.settings.mouse_post_click_delay_ms == 20);
  CHECK(result.settings.key_press_duration_ms == 30);
  CHECK(result.settings.key_interval_ms == 20);
  CHECK(result.settings.text_typing_interval_ms == 10);
  CHECK(result.settings.scroll_delay_ms == 50);
  CHECK(result.settings.extra.is_object());
}

TEST_CASE("save_settings round-trips every field", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";

  visipilot::Settings expected;
  expected.min_similarity = 0.85;
  expected.move_mouse_delay = 0.25;
  expected.click_delay = 0.1;
  expected.wait_scan_rate = 5.0;
  expected.auto_wait_timeout = 7.5;
  expected.image_path = {"C:\\work\\images", "D:\\shared\\shots"};
  expected.ocr_language = "eng+chi_sim";
  expected.ocr_data_path = "C:\\work\\tessdata";
  expected.highlight = false;
  expected.hotkey_capture = "Ctrl+Alt+1";
  expected.hotkey_abort = "Ctrl+Alt+Q";
  expected.mouse_move_delay_ms = 120;
  expected.mouse_click_hold_ms = 15;
  expected.mouse_double_click_interval_ms = 260;
  expected.mouse_post_click_delay_ms = 35;
  expected.key_press_duration_ms = 45;
  expected.key_interval_ms = 55;
  expected.text_typing_interval_ms = 5;
  expected.scroll_delay_ms = 65;
  expected.extra = {{"CustomKey", 42}, {"Ocr", {{"engine", "tesseract"}}}};

  std::string error;
  REQUIRE(visipilot::save_settings(file, expected, &error));
  CHECK(error.empty());
  REQUIRE(fs::is_regular_file(file));

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.error.empty());
  CHECK(result.warnings.empty());
  CHECK(result.settings == expected);
}

TEST_CASE("save_settings writes format 1 and the documented keys", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  REQUIRE(visipilot::save_settings(file, visipilot::Settings{}, nullptr));

  const nlohmann::json root = nlohmann::json::parse(read_file(file));
  REQUIRE(root.is_object());
  CHECK(root["format"] == 1);
  CHECK(root.contains("MinSimilarity"));
  CHECK(root.contains("MoveMouseDelay"));
  CHECK(root.contains("ClickDelay"));
  CHECK(root.contains("WaitScanRate"));
  CHECK(root.contains("AutoWaitTimeout"));
  CHECK(root["ImagePath"].is_array());
  CHECK(root["Ocr"]["language"] == "eng");
  CHECK(root["Ocr"]["dataPath"] == "");
  CHECK(root["Highlight"] == true);
  CHECK(root["Hotkeys"]["capture"] == "Alt+Shift+2");
  CHECK(root["Hotkeys"]["abort"] == "Alt+Shift+C");
  CHECK(root["MouseMoveDelayMs"] == 250);
  CHECK(root["MouseClickHoldMs"] == 40);
  CHECK(root["MouseDoubleClickIntervalMs"] == 120);
  CHECK(root["MousePostClickDelayMs"] == 20);
  CHECK(root["KeyPressDurationMs"] == 30);
  CHECK(root["KeyIntervalMs"] == 20);
  CHECK(root["TextTypingIntervalMs"] == 10);
  CHECK(root["ScrollDelayMs"] == 50);
}

TEST_CASE("load_settings keeps unknown keys, including nested ones", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({
  "format": 1,
  "MinSimilarity": 0.5,
  "UnknownTop": {"nested": [1, 2]},
  "Ocr": {"engine": "tesseract", "language": "deu", "dataPath": "C:\\tess"},
  "Hotkeys": {"capture": "Alt+1", "abort": "Alt+2", "extraHotkey": "Alt+3"}
})");

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.warnings.empty());
  CHECK(result.settings.min_similarity == 0.5);
  CHECK(result.settings.ocr_language == "deu");
  CHECK(result.settings.ocr_data_path == "C:\\tess");
  CHECK(result.settings.hotkey_capture == "Alt+1");
  CHECK(result.settings.hotkey_abort == "Alt+2");

  REQUIRE(result.settings.extra.contains("UnknownTop"));
  CHECK(result.settings.extra["UnknownTop"]["nested"].size() == 2U);
  REQUIRE(result.settings.extra.contains("Ocr"));
  CHECK(result.settings.extra["Ocr"]["engine"] == "tesseract");
  CHECK_FALSE(result.settings.extra["Ocr"].contains("language"));
  REQUIRE(result.settings.extra.contains("Hotkeys"));
  CHECK(result.settings.extra["Hotkeys"]["extraHotkey"] == "Alt+3");
  CHECK_FALSE(result.settings.extra["Hotkeys"].contains("capture"));

  // 再存一次：未知键仍原样保留，第二次读取与第一次完全一致。
  const fs::path second = temp.path() / "settings-2.json";
  REQUIRE(visipilot::save_settings(second, result.settings, nullptr));
  const auto reloaded = visipilot::load_settings(second);
  REQUIRE(reloaded.ok);
  CHECK(reloaded.settings == result.settings);
  CHECK(reloaded.settings.extra == result.settings.extra);
}

TEST_CASE("load_settings reports damaged JSON instead of crashing", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "broken.json";

  write_file(file, "{ this is not json");
  auto result = visipilot::load_settings(file);
  CHECK_FALSE(result.ok);
  CHECK(result.error.find("cannot parse") != std::string::npos);
  CHECK(result.warnings.empty());
  CHECK(result.settings == visipilot::Settings{});

  write_file(file, "");
  result = visipilot::load_settings(file);
  CHECK_FALSE(result.ok);
  CHECK(result.error.find("cannot parse") != std::string::npos);

  // 单个 "{"：解析器在等待对象剩余部分时失败，同样必须走 parse 的 catch。
  write_file(file, "{");
  result = visipilot::load_settings(file);
  CHECK_FALSE(result.ok);
  CHECK(result.error.find("cannot parse") != std::string::npos);
  CHECK(result.settings == visipilot::Settings{});

  write_file(file, "[1, 2, 3]");
  result = visipilot::load_settings(file);
  CHECK_FALSE(result.ok);
  CHECK(result.error.find("JSON object") != std::string::npos);
}

TEST_CASE("settings: equality distinguishes every field", "[core][settings]")
{
  const visipilot::Settings base;
  CHECK(base == visipilot::Settings{});

  // 每次只改一个字段：默认 operator== 的 12 个字段比较必须各自产生"不相等"分支，
  // 否则说明某个字段没有参与比较（或比较被短路掩盖）。
  visipilot::Settings changed = base;

  changed.min_similarity = base.min_similarity + 0.01;
  CHECK(changed != base);

  changed = base;
  changed.move_mouse_delay = base.move_mouse_delay + 0.01;
  CHECK(changed != base);

  changed = base;
  changed.click_delay = base.click_delay + 0.01;
  CHECK(changed != base);

  changed = base;
  changed.wait_scan_rate = base.wait_scan_rate + 0.5;
  CHECK(changed != base);

  changed = base;
  changed.auto_wait_timeout = base.auto_wait_timeout + 0.5;
  CHECK(changed != base);

  changed = base;
  changed.image_path = {"C:\\images"};
  CHECK(changed != base);

  changed = base;
  changed.ocr_language = "chi_sim";
  CHECK(changed != base);

  changed = base;
  changed.ocr_data_path = "C:\\tessdata";
  CHECK(changed != base);

  changed = base;
  changed.highlight = false;
  CHECK(changed != base);

  changed = base;
  changed.hotkey_capture = "Alt+Shift+1";
  CHECK(changed != base);

  changed = base;
  changed.hotkey_abort = "Alt+Shift+B";
  CHECK(changed != base);

  changed = base;
  changed.extra = {{"CustomKey", 1}};
  CHECK(changed != base);
}

TEST_CASE("load_settings clamps out-of-range input timing", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({
  "MouseMoveDelayMs": -5,
  "MouseClickHoldMs": 5001,
  "KeyIntervalMs": 12345
})");

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.settings.mouse_move_delay_ms == visipilot::kMinInputTimingMs);
  CHECK(result.settings.mouse_click_hold_ms == visipilot::kMaxInputTimingMs);
  CHECK(result.settings.key_interval_ms == visipilot::kMaxInputTimingMs);
  // 未出现的时序字段保持默认。
  CHECK(result.settings.text_typing_interval_ms == 10);
  REQUIRE(result.warnings.size() == 3U);
  CHECK(result.warnings[0].find("MouseMoveDelayMs") != std::string::npos);
  CHECK(result.warnings[1].find("MouseClickHoldMs") != std::string::npos);
  CHECK(result.warnings[2].find("KeyIntervalMs") != std::string::npos);
}

TEST_CASE("load_settings survives huge timing values", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({"ScrollDelayMs": 1e300, "KeyIntervalMs": -1e300})");

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.settings.scroll_delay_ms == visipilot::kMaxInputTimingMs);
  CHECK(result.settings.key_interval_ms == visipilot::kMinInputTimingMs);
  REQUIRE(result.warnings.size() == 2U);
}

TEST_CASE("load_settings migrates the legacy seconds fields", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({"MoveMouseDelay": 0.5, "ClickDelay": 0.125})");

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.settings.move_mouse_delay == 0.5);
  CHECK(result.settings.click_delay == 0.125);
  CHECK(result.settings.mouse_move_delay_ms == 500);
  CHECK(result.settings.mouse_post_click_delay_ms == 125);
  REQUIRE(result.warnings.size() == 2U);
  CHECK(result.warnings[0].find("migrated") != std::string::npos);
  CHECK(result.warnings[1].find("migrated") != std::string::npos);

  // 再保存时新旧键都写；重新读取以毫秒键为准，旧值仅原样 round-trip。
  const fs::path second = temp.path() / "settings-2.json";
  REQUIRE(visipilot::save_settings(second, result.settings, nullptr));
  const auto reloaded = visipilot::load_settings(second);
  REQUIRE(reloaded.ok);
  CHECK(reloaded.warnings.empty());
  CHECK(reloaded.settings.mouse_move_delay_ms == 500);
  CHECK(reloaded.settings.mouse_post_click_delay_ms == 125);
  CHECK(reloaded.settings.move_mouse_delay == 0.5);
  CHECK(reloaded.settings.click_delay == 0.125);
}

TEST_CASE("new millisecond fields take precedence over the legacy seconds fields",
          "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({
  "MoveMouseDelay": 9.0,
  "ClickDelay": 9.0,
  "MouseMoveDelayMs": 77,
  "MousePostClickDelayMs": 88
})");

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.settings.mouse_move_delay_ms == 77);
  CHECK(result.settings.mouse_post_click_delay_ms == 88);
  CHECK(result.settings.move_mouse_delay == 9.0);
  CHECK(result.settings.click_delay == 9.0);
  CHECK(result.warnings.empty());
}

TEST_CASE("load_settings keeps defaults for wrong-typed timing fields", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({"MouseMoveDelayMs": "fast", "ScrollDelayMs": null})");

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.settings == visipilot::Settings{});
  REQUIRE(result.warnings.size() == 2U);
  CHECK(result.warnings[0].find("MouseMoveDelayMs") != std::string::npos);
  CHECK(result.warnings[1].find("ScrollDelayMs") != std::string::npos);
}

TEST_CASE("load_settings reports an unreadable settings path", "[core][settings]")
{
  TempDir temp;
  const fs::path directory = temp.path() / "settings-dir";
  fs::create_directories(directory);

  const auto result = visipilot::load_settings(directory);

  CHECK_FALSE(result.ok);
  CHECK(result.error.find("cannot read") != std::string::npos);
  CHECK(result.settings == visipilot::Settings{});
}

TEST_CASE("load_settings clamps out-of-range values", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";

  write_file(file, R"({"MinSimilarity": 2.5, "WaitScanRate": 0, "AutoWaitTimeout": -4})");
  const auto high = visipilot::load_settings(file);
  REQUIRE(high.ok);
  CHECK(high.settings.min_similarity == 1.0);
  CHECK(high.settings.wait_scan_rate == 3.0);
  CHECK(high.settings.auto_wait_timeout == 0.0);
  REQUIRE(high.warnings.size() == 3U);
  CHECK(high.warnings[0].find("MinSimilarity") != std::string::npos);
  CHECK(high.warnings[1].find("WaitScanRate") != std::string::npos);
  CHECK(high.warnings[2].find("AutoWaitTimeout") != std::string::npos);

  write_file(file, R"({"MinSimilarity": -0.5, "WaitScanRate": -1, "AutoWaitTimeout": 0})");
  const auto low = visipilot::load_settings(file);
  REQUIRE(low.ok);
  CHECK(low.settings.min_similarity == 0.0);
  CHECK(low.settings.wait_scan_rate == 3.0);
  CHECK(low.settings.auto_wait_timeout == 0.0);
  REQUIRE(low.warnings.size() == 2U);
}

TEST_CASE("load_settings keeps defaults for missing fields", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({"MinSimilarity": 0.9, "ImagePath": []})");

  const auto result = visipilot::load_settings(file);

  REQUIRE(result.ok);
  CHECK(result.warnings.empty());
  CHECK(result.settings.min_similarity == 0.9);
  CHECK(result.settings.move_mouse_delay == 0.5);
  CHECK(result.settings.image_path.empty());
  CHECK(result.settings.ocr_language == "eng");
  CHECK(result.settings.hotkey_capture == "Alt+Shift+2");
  CHECK(result.settings.extra.is_object());
  CHECK(result.settings.extra.empty());
}

TEST_CASE("load_settings ignores fields with the wrong type", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({
  "format": "1",
  "MinSimilarity": "high",
  "MoveMouseDelay": null,
  "ClickDelay": true,
  "WaitScanRate": [1],
  "AutoWaitTimeout": {"v": 1},
  "ImagePath": "C:\\images",
  "Highlight": "yes",
  "Ocr": 5,
  "Hotkeys": "Alt+X"
})");

  const auto result = visipilot::load_settings(file);

  REQUIRE(result.ok);
  CHECK(result.settings == visipilot::Settings{});
  REQUIRE(result.warnings.size() == 10U);
  CHECK(result.warnings[0].find("format") != std::string::npos);
}

TEST_CASE("load_settings keeps only string entries in ImagePath", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({"ImagePath": ["C:\\a", 5, null, "C:\\b"]})");

  const auto result = visipilot::load_settings(file);

  REQUIRE(result.ok);
  REQUIRE(result.settings.image_path.size() == 2U);
  CHECK(result.settings.image_path[0] == "C:\\a");
  CHECK(result.settings.image_path[1] == "C:\\b");
  REQUIRE(result.warnings.size() == 2U);
  CHECK(result.warnings[0].find("ImagePath") != std::string::npos);
}

TEST_CASE("load_settings warns about an unsupported format version", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";

  write_file(file, R"({"format": 2, "MinSimilarity": 0.6})");
  const auto future = visipilot::load_settings(file);
  REQUIRE(future.ok);
  CHECK(future.settings.min_similarity == 0.6);
  REQUIRE(future.warnings.size() == 1U);
  CHECK(future.warnings[0].find("format") != std::string::npos);

  write_file(file, R"({"format": 1})");
  const auto current = visipilot::load_settings(file);
  REQUIRE(current.ok);
  CHECK(current.warnings.empty());
}

TEST_CASE("load_settings ignores a wrong-typed Ocr field", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";
  write_file(file, R"({"Ocr": {"language": 5, "dataPath": true}})");

  const auto result = visipilot::load_settings(file);

  REQUIRE(result.ok);
  CHECK(result.settings.ocr_language == "eng");
  CHECK(result.settings.ocr_data_path.empty());
  REQUIRE(result.warnings.size() == 2U);
}

TEST_CASE("save_settings reports failures without throwing", "[core][settings]")
{
  TempDir temp;
  const fs::path directory = temp.path() / "settings-dir";
  fs::create_directories(directory);

  std::string error = "untouched";
  CHECK_FALSE(visipilot::save_settings(directory, visipilot::Settings{}, &error));
  CHECK(error.find("cannot write") != std::string::npos);
  CHECK(error != "untouched");

  // error 允许为 nullptr。
  CHECK_FALSE(visipilot::save_settings(directory, visipilot::Settings{}, nullptr));
}

TEST_CASE("save_settings reports a regular file blocking the parent directory", "[core][settings]")
{
  TempDir temp;
  // 父路径是普通文件 → create_directories 失败、ofstream 打开也失败，
  // 必须走 save_settings 的 catch 分支而不是抛异常。
  const fs::path blocker = temp.path() / "blocker";
  {
    std::ofstream output(blocker);
    output << "not a directory";
  }
  const fs::path file = blocker / "settings.json";

  std::string error = "untouched";
  CHECK_FALSE(visipilot::save_settings(file, visipilot::Settings{}, &error));
  CHECK(error.find("cannot write") != std::string::npos);
  CHECK(error != "untouched");
  CHECK_FALSE(fs::exists(file));

  // error 允许为 nullptr。
  CHECK_FALSE(visipilot::save_settings(file, visipilot::Settings{}, nullptr));
}

TEST_CASE("save_settings creates the parent directory and accepts bare names", "[core][settings]")
{
  TempDir temp;
  const fs::path nested = temp.path() / "nested" / "deeper" / "settings.json";
  REQUIRE(visipilot::save_settings(nested, visipilot::Settings{}, nullptr));
  CHECK(fs::is_regular_file(nested));

  // 没有父目录的裸文件名（相对当前工作目录）。
  const ScopedCurrentPath guard(temp.path());
  REQUIRE(visipilot::save_settings(fs::path("settings-relative.json"), visipilot::Settings{}, nullptr));
  CHECK(fs::is_regular_file(temp.path() / "settings-relative.json"));
}

TEST_CASE("save_settings tolerates a non-object extra", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";

  visipilot::Settings settings;
  settings.extra = 42;
  REQUIRE(visipilot::save_settings(file, settings, nullptr));

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.settings == visipilot::Settings{});
}

TEST_CASE("save_settings repairs non-object Ocr and Hotkeys in extra", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / "settings.json";

  visipilot::Settings settings;
  settings.extra = {{"Ocr", 7}, {"Hotkeys", "Alt+X"}};
  REQUIRE(visipilot::save_settings(file, settings, nullptr));

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.warnings.empty());
  CHECK(result.settings.ocr_language == "eng");
  CHECK(result.settings.hotkey_capture == "Alt+Shift+2");
  CHECK_FALSE(result.settings.extra.contains("Ocr"));
  CHECK_FALSE(result.settings.extra.contains("Hotkeys"));
  CHECK(result.settings == visipilot::Settings{});
}

TEST_CASE("save_settings round-trips Unicode paths", "[core][settings]")
{
  TempDir temp;
  const fs::path file = temp.path() / fs::path(L"配置") / fs::path(L"设置.json");

  visipilot::Settings settings;
  settings.image_path = {"C:\\图片\\按钮.png", "D:\\数据\\登录界面.png"};
  settings.ocr_data_path = "E:\\OCR\\中文数据";
  settings.ocr_language = "chi_sim+eng";

  std::string error;
  REQUIRE(visipilot::save_settings(file, settings, &error));
  CHECK(error.empty());
  REQUIRE(fs::is_regular_file(file));

  const auto result = visipilot::load_settings(file);
  REQUIRE(result.ok);
  CHECK(result.warnings.empty());
  CHECK(result.settings == settings);

  // dump() 默认不转义非 ASCII：文件里是原始 UTF-8，便于人工查看与 diff。
  const std::string text = read_file(file);
  CHECK(text.find("图片") != std::string::npos);
  CHECK(text.find("\\u56fe") == std::string::npos);
}
