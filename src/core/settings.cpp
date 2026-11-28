/**
 * @file  settings.cpp
 * @brief settings.json 的读取、校验、clamp 与写回（format 1）。
 */

#include "core/settings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace visipilot
{
namespace
{

/// docs/03-architecture.md §9 的 schema 版本。
constexpr int kFormatVersion = 1;

/// WaitScanRate 必须为正；越界时回到这个默认值。
constexpr double kDefaultWaitScanRate = 3.0;

/**
 * @brief 八个毫秒级时序字段：JSON 键 → Settings 成员。
 *
 * 用表驱动把"读取 / 钳制 / 写回"收敛到一处，新增字段只需在这里加一行；迁移规则
 * （旧 MoveMouseDelay/ClickDelay）仍然单独写，因为它涉及"新键是否出现"的判断。
 */
struct TimingField
{
  const char* key;
  int Settings::* member;
};

constexpr std::array<TimingField, 8> kTimingFields{{
    {"MouseMoveDelayMs", &Settings::mouse_move_delay_ms},
    {"MouseClickHoldMs", &Settings::mouse_click_hold_ms},
    {"MouseDoubleClickIntervalMs", &Settings::mouse_double_click_interval_ms},
    {"MousePostClickDelayMs", &Settings::mouse_post_click_delay_ms},
    {"KeyPressDurationMs", &Settings::key_press_duration_ms},
    {"KeyIntervalMs", &Settings::key_interval_ms},
    {"TextTypingIntervalMs", &Settings::text_typing_interval_ms},
    {"ScrollDelayMs", &Settings::scroll_delay_ms},
}};

/// 已知的顶层键；用于把不认识的键收进 Settings::extra。
constexpr std::array<std::string_view, 18> kKnownTopLevelKeys{
    "format",          "MinSimilarity", "MoveMouseDelay",
    "ClickDelay",      "WaitScanRate",  "AutoWaitTimeout",
    "ImagePath",       "Highlight",     "Ocr",
    "Hotkeys",         "MouseMoveDelayMs",
    "MouseClickHoldMs", "MouseDoubleClickIntervalMs",
    "MousePostClickDelayMs", "KeyPressDurationMs",
    "KeyIntervalMs",   "TextTypingIntervalMs",
    "ScrollDelayMs"};

std::string to_utf8(const std::filesystem::path& path)
{
  const std::u8string text = path.u8string();
  return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

bool is_known_top_level_key(std::string_view key)
{
  return std::find(kKnownTopLevelKeys.begin(), kKnownTopLevelKeys.end(), key) !=
         kKnownTopLevelKeys.end();
}

/// 读取数值字段；缺失时保持默认，类型不符时记 warning 并保持默认。
void apply_number(const nlohmann::json& object, const char* key, double& field,
                  std::vector<std::string>& warnings)
{
  const auto entry = object.find(key);
  if (entry == object.end())
  {
    return;
  }
  if (!entry->is_number())
  {
    warnings.push_back(std::string(key) + ": expected a number, keeping the default");
    return;
  }
  field = entry->get<double>();
}

/**
 * @brief 读取毫秒整数字段。
 *
 * 接受 JSON 整数或浮点数（四舍五入），类型不符记 warning 并保持默认。返回值表示
 * "键存在且是数字"，供旧字段迁移判断"新键是否已经出现"。
 *
 * @param object   顶层对象。
 * @param key      JSON 键。
 * @param field    目标字段（毫秒）。
 * @param warnings 警告收集器。
 * @return 键存在且为数字时返回 true。
 */
bool apply_milliseconds(const nlohmann::json& object, const char* key, int& field,
                        std::vector<std::string>& warnings)
{
  const auto entry = object.find(key);
  if (entry == object.end())
  {
    return false;
  }
  if (!entry->is_number())
  {
    warnings.push_back(std::string(key) + ": expected a number, keeping the default");
    return false;
  }
  const double value = entry->get<double>();
  if (!std::isfinite(value))
  {
    warnings.push_back(std::string(key) + ": expected a finite number, keeping the default");
    return false;
  }
  // 先收进 int 可表示的范围再四舍五入：巨大/极小的 JSON 数值（1e300）直接 llround
  // 是未定义行为；收进 ±1e9 后仍远在 [0, 5000] 之外，clamp_values 会照常记 warning。
  const double bounded = std::clamp(value, -1.0e9, 1.0e9);
  field = static_cast<int>(std::llround(bounded));
  return true;
}

/**
 * @brief 把秒迁移成毫秒（旧 MoveMouseDelay/ClickDelay 的兼容路径）。
 *
 * 非有限值（JSON 里写不出，但防御未来的 double 来源）按 0 处理；结果按
 * [kMinInputTimingMs, kMaxInputTimingMs] 截断，随后统一走 clamp_values 记 warning。
 *
 * @param seconds 旧字段的秒值。
 * @return 对应的毫秒值（已截断到 int 范围）。
 */
int milliseconds_from_seconds(double seconds)
{
  if (!std::isfinite(seconds))
  {
    return kMinInputTimingMs;
  }
  const double millis = seconds * 1000.0;
  const double bounded = std::clamp(millis, static_cast<double>(kMinInputTimingMs),
                                    static_cast<double>(kMaxInputTimingMs));
  return static_cast<int>(std::llround(bounded));
}

void apply_boolean(const nlohmann::json& object, const char* key, bool& field,
                   std::vector<std::string>& warnings)
{
  const auto entry = object.find(key);
  if (entry == object.end())
  {
    return;
  }
  if (!entry->is_boolean())
  {
    warnings.push_back(std::string(key) + ": expected a boolean, keeping the default");
    return;
  }
  field = entry->get<bool>();
}

void apply_string(const nlohmann::json& object, const char* key, std::string& field,
                  std::vector<std::string>& warnings)
{
  const auto entry = object.find(key);
  if (entry == object.end())
  {
    return;
  }
  if (!entry->is_string())
  {
    warnings.push_back(std::string(key) + ": expected a string, keeping the default");
    return;
  }
  field = entry->get<std::string>();
}

/// 读取字符串数组；非数组忽略，数组里的非字符串元素跳过并记 warning。
void apply_string_array(const nlohmann::json& object, const char* key,
                        std::vector<std::string>& field, std::vector<std::string>& warnings)
{
  const auto entry = object.find(key);
  if (entry == object.end())
  {
    return;
  }
  if (!entry->is_array())
  {
    warnings.push_back(std::string(key) + ": expected an array of strings, ignoring the key");
    return;
  }

  std::vector<std::string> values;
  values.reserve(entry->size());
  for (const nlohmann::json& element : *entry)
  {
    if (!element.is_string())
    {
      warnings.push_back(std::string(key) + ": skipping a non-string entry");
      continue;
    }
    values.push_back(element.get<std::string>());
  }
  field = std::move(values);
}

/// 取出 value 里不在 known_keys 中的子键；非对象返回空对象。
nlohmann::json unknown_subkeys(const nlohmann::json& value,
                               std::initializer_list<std::string_view> known_keys)
{
  nlohmann::json unknown = nlohmann::json::object();
  if (!value.is_object())
  {
    return unknown;
  }

  for (auto entry = value.begin(); entry != value.end(); ++entry)
  {
    const std::string_view key = entry.key();
    if (std::find(known_keys.begin(), known_keys.end(), key) != known_keys.end())
    {
      continue;
    }
    unknown[entry.key()] = *entry;
  }
  return unknown;
}

/// 把不认识的顶层键与 Ocr/Hotkeys 的不认识子键收进 extra。
void collect_extra(const nlohmann::json& root, nlohmann::json& extra)
{
  for (auto entry = root.begin(); entry != root.end(); ++entry)
  {
    const std::string& key = entry.key();
    if (key == "Ocr")
    {
      const nlohmann::json unknown = unknown_subkeys(*entry, {"language", "dataPath"});
      if (!unknown.empty())
      {
        extra[key] = unknown;
      }
      continue;
    }
    if (key == "Hotkeys")
    {
      const nlohmann::json unknown = unknown_subkeys(*entry, {"capture", "abort"});
      if (!unknown.empty())
      {
        extra[key] = unknown;
      }
      continue;
    }
    if (is_known_top_level_key(key))
    {
      continue;
    }
    extra[key] = *entry;
  }
}

void apply_format(const nlohmann::json& root, std::vector<std::string>& warnings)
{
  double format_version = static_cast<double>(kFormatVersion);
  apply_number(root, "format", format_version, warnings);
  if (format_version != static_cast<double>(kFormatVersion))
  {
    warnings.push_back("format: unsupported schema version, reading with format 1 semantics");
  }
}

void apply_ocr(const nlohmann::json& root, Settings& settings, std::vector<std::string>& warnings)
{
  const auto entry = root.find("Ocr");
  if (entry == root.end())
  {
    return;
  }
  if (!entry->is_object())
  {
    warnings.push_back("Ocr: expected an object, keeping the defaults");
    return;
  }
  apply_string(*entry, "language", settings.ocr_language, warnings);
  apply_string(*entry, "dataPath", settings.ocr_data_path, warnings);
}

void apply_hotkeys(const nlohmann::json& root, Settings& settings,
                   std::vector<std::string>& warnings)
{
  const auto entry = root.find("Hotkeys");
  if (entry == root.end())
  {
    return;
  }
  if (!entry->is_object())
  {
    warnings.push_back("Hotkeys: expected an object, keeping the defaults");
    return;
  }
  apply_string(*entry, "capture", settings.hotkey_capture, warnings);
  apply_string(*entry, "abort", settings.hotkey_abort, warnings);
}

/**
 * @brief 读取八个毫秒时序字段，并处理旧秒字段的迁移。
 *
 * 迁移规则（见 settings.h 文件头）：
 * - 新键存在（且类型正确）→ 新键优先，旧字段只做普通 round-trip；
 * - 新键缺失、旧键存在且是数字 → `round(seconds * 1000)` 迁移，记一条 warning；
 * - 两者都缺 → 保持新字段默认值。
 */
void apply_input_timing(const nlohmann::json& root, Settings& settings,
                        std::vector<std::string>& warnings)
{
  std::array<bool, kTimingFields.size()> present{};
  for (std::size_t index = 0; index < kTimingFields.size(); ++index)
  {
    present[index] = apply_milliseconds(root, kTimingFields[index].key,
                                        settings.*(kTimingFields[index].member), warnings);
  }

  // 旧键 -> 新字段：MoveMouseDelay 是"移动前等待"，ClickDelay 是"点击后等待"。
  const auto migrate_legacy = [&root](const char* legacy_key) -> std::optional<double>
  {
    const auto entry = root.find(legacy_key);
    if (entry == root.end() || !entry->is_number())
    {
      return std::nullopt;
    }
    return entry->get<double>();
  };

  if (!present[0])
  {
    if (const std::optional<double> legacy = migrate_legacy("MoveMouseDelay");
        legacy.has_value())
    {
      settings.mouse_move_delay_ms = milliseconds_from_seconds(*legacy);
      warnings.push_back("MoveMouseDelay: migrated to MouseMoveDelayMs");
    }
  }
  if (!present[3])
  {
    if (const std::optional<double> legacy = migrate_legacy("ClickDelay"); legacy.has_value())
    {
      settings.mouse_post_click_delay_ms = milliseconds_from_seconds(*legacy);
      warnings.push_back("ClickDelay: migrated to MousePostClickDelayMs");
    }
  }
}

/// 越界值 clamp 到安全区间，并各记一条 warning。
void clamp_values(Settings& settings, std::vector<std::string>& warnings)
{
  const double similarity = std::clamp(settings.min_similarity, 0.0, 1.0);
  if (similarity != settings.min_similarity)
  {
    settings.min_similarity = similarity;
    warnings.push_back("MinSimilarity: clamped to [0, 1]");
  }
  if (!(settings.wait_scan_rate > 0.0))
  {
    settings.wait_scan_rate = kDefaultWaitScanRate;
    warnings.push_back("WaitScanRate: must be positive, reset to 3.0");
  }
  if (!(settings.auto_wait_timeout >= 0.0))
  {
    settings.auto_wait_timeout = 0.0;
    warnings.push_back("AutoWaitTimeout: must be non-negative, clamped to 0.0");
  }

  for (const TimingField& field : kTimingFields)
  {
    int& value = settings.*(field.member);
    if (value < kMinInputTimingMs || value > kMaxInputTimingMs)
    {
      value = std::clamp(value, kMinInputTimingMs, kMaxInputTimingMs);
      warnings.push_back(std::string(field.key) + ": clamped to [" +
                         std::to_string(kMinInputTimingMs) + ", " +
                         std::to_string(kMaxInputTimingMs) + "]");
    }
  }
}

/// 取（或创建）parent[key] 并保证它是对象，用来合并 extra 里已有的子键。
nlohmann::json& ensure_object(nlohmann::json& parent, const char* key)
{
  nlohmann::json& child = parent[key];
  if (!child.is_object())
  {
    child = nlohmann::json::object();
  }
  return child;
}

nlohmann::json to_json(const Settings& settings)
{
  // extra 作底：未知键先铺好，已知键随后覆盖，从而保留 Ocr.engine 之类的字段。
  nlohmann::json root = settings.extra.is_object() ? settings.extra : nlohmann::json::object();

  root["format"] = kFormatVersion;
  root["MinSimilarity"] = settings.min_similarity;
  // 旧秒字段继续写：旧版本程序仍能读到它们；新版本读盘时以毫秒键为准。
  root["MoveMouseDelay"] = settings.move_mouse_delay;
  root["ClickDelay"] = settings.click_delay;
  root["WaitScanRate"] = settings.wait_scan_rate;
  root["AutoWaitTimeout"] = settings.auto_wait_timeout;

  for (const TimingField& field : kTimingFields)
  {
    root[field.key] = settings.*(field.member);
  }

  root["ImagePath"] = nlohmann::json::array();
  for (const std::string& entry : settings.image_path)
  {
    root["ImagePath"].push_back(entry);
  }

  nlohmann::json& ocr = ensure_object(root, "Ocr");
  ocr["language"] = settings.ocr_language;
  ocr["dataPath"] = settings.ocr_data_path;

  nlohmann::json& hotkeys = ensure_object(root, "Hotkeys");
  hotkeys["capture"] = settings.hotkey_capture;
  hotkeys["abort"] = settings.hotkey_abort;

  root["Highlight"] = settings.highlight;
  return root;
}

} // namespace

SettingsLoadResult load_settings(const std::filesystem::path& file)
{
  SettingsLoadResult result;
  result.ok = true;

  std::error_code ec;
  if (!std::filesystem::exists(file, ec))
  {
    // 首次启动：文件不存在不是错误。
    return result;
  }

  std::ifstream input(file, std::ios::binary);
  if (!input)
  {
    result.ok = false;
    result.error = "cannot read settings file '" + to_utf8(file) + "'";
    return result;
  }

  const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};

  nlohmann::json root;
  try
  {
    root = nlohmann::json::parse(text);
  }
  catch (const nlohmann::json::exception& exception)
  {
    result.ok = false;
    result.error = "cannot parse settings file '" + to_utf8(file) + "': " + exception.what();
    return result;
  }

  if (!root.is_object())
  {
    result.ok = false;
    result.error = "settings file '" + to_utf8(file) + "' must contain a JSON object";
    return result;
  }

  Settings& settings = result.settings;
  apply_format(root, result.warnings);
  apply_number(root, "MinSimilarity", settings.min_similarity, result.warnings);
  apply_number(root, "MoveMouseDelay", settings.move_mouse_delay, result.warnings);
  apply_number(root, "ClickDelay", settings.click_delay, result.warnings);
  apply_number(root, "WaitScanRate", settings.wait_scan_rate, result.warnings);
  apply_number(root, "AutoWaitTimeout", settings.auto_wait_timeout, result.warnings);
  apply_string_array(root, "ImagePath", settings.image_path, result.warnings);
  apply_ocr(root, settings, result.warnings);
  apply_hotkeys(root, settings, result.warnings);
  apply_boolean(root, "Highlight", settings.highlight, result.warnings);
  apply_input_timing(root, settings, result.warnings);
  collect_extra(root, settings.extra);
  clamp_values(settings, result.warnings);

  return result;
}

bool save_settings(const std::filesystem::path& file, const Settings& settings, std::string* error)
{
  const nlohmann::json root = to_json(settings);

  const std::filesystem::path directory = file.parent_path();
  if (!directory.empty())
  {
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
  }

  try
  {
    std::ofstream output;
    // 打开或写入失败都抛异常，统一在上面的 try 里转成 error 字符串。
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output.open(file, std::ios::binary | std::ios::trunc);
    output << root.dump(2) << '\n';
    output.close();
  }
  catch (const std::exception& exception)
  {
    if (error != nullptr)
    {
      *error = "cannot write settings file '" + to_utf8(file) + "': " + exception.what();
    }
    return false;
  }
  return true;
}

} // namespace visipilot
