/**
 * @file  key_combo_test.cpp
 * @brief Step 7 的无桌面单元测试：键表、组合键解析、UTF-8 → UTF-16、注入序列与幂等性。
 *
 * 为什么注入相关的用例也放在这里：Step 7 的输入实现只有一个单元测试文件（本文件），
 * `tests/integration/input_test.cpp` 负责真实桌面。为了在没有桌面的 CI 上也能覆盖
 * "注入被拦/部分按下"这类分支，`Win32InputSink` 允许替换注入函数（见 win32_input.h），
 * 下面的 `fake_send_input` 就是替身：它按调用顺序记录 `INPUT`，并可让指定的第 N 次调用
 * 返回 0（模拟 UIPI 丢弃注入）。
 *
 * 覆盖矩阵（docs/07-implementation-plan.md §0.6，按被测函数列出分支）：
 * - `vk_from_name`：命中、大小写、别名、长度不符、未知键名；
 * - `scan_from_vk`：命中、VK 0、系统不识别；
 * - `vk_needs_extended_flag`：扩展键与普通键；
 * - `parse_combo`：成功、大小写、去重、多主键、空组合、未知键名、纯修饰键、重排序；
 * - `utf8_to_utf16`：ASCII、中文、emoji 代理对、空串、过长编码、截断、孤立续字节、CESU-8；
 * - `text`：空文本、逐码元 down/up、代理对、非法 UTF-8 不发送、注入失败 → InputBlocked；
 * - `key`：按下/抬起顺序、纯修饰键、解析失败不发事件、中途失败回滚、不松开外部按住的键；
 * - `key_down`/`key_up`：幂等、逆序、部分失败回滚、抬起失败保留 held 状态。
 */

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/errors.h"
#include "core/result.h"
#include "platform/backend.h"
#include "platform/win32/input/key_combo.h"
#include "platform/win32/input/vk_table.h"
#include "platform/win32/input/win32_input.h"

namespace
{

using visipilot::ErrorCode;
using visipilot::Result;
using visipilot::platform::KeyCombo;
using visipilot::platform::parse_combo;
using visipilot::platform::ParsedCombo;
using visipilot::platform::scan_from_vk;
using visipilot::platform::utf8_to_utf16;
using visipilot::platform::vk_entry_from_name;
using visipilot::platform::vk_from_name;
using visipilot::platform::vk_needs_extended_flag;
using visipilot::platform::vk_table;
using visipilot::platform::Win32InputSink;

/**
 * @brief 把 C++20 的 `char8_t` 字面量转成 `std::string_view`（接口收的是 UTF-8 字节）。
 * @param text `u8"..."` 字面量。
 * @return 指向同一字节序列的视图。
 */
std::string_view utf8_view(std::u8string_view text)
{
  return std::string_view(reinterpret_cast<const char*>(text.data()), text.size());
}

/**
 * @brief 用字节值拼一个字符串，避免源码里的转义序列在编译期被折叠成别的东西。
 * @param values 字节值（0–255）。
 * @return 对应的字节串。
 */
std::string bytes(std::initializer_list<int> values)
{
  std::string out;
  out.reserve(values.size());
  for (const int value : values)
  {
    out.push_back(static_cast<char>(value));
  }
  return out;
}

// ---------------------------------------------------------------------------
// 注入替身：记录 INPUT，可按调用序号注入失败。
// ---------------------------------------------------------------------------

/// 一次被注入的按键事件（只保留与断言相关的字段）。
struct SentEvent
{
  WORD vk = 0;
  WORD scan = 0;
  DWORD flags = 0;

  bool operator==(const SentEvent&) const = default;
};

/// 替身的全部状态；每个用例开头调用 reset_fake() 复位。
struct FakeSendInputState
{
  std::vector<SentEvent> events;
  unsigned calls = 0;
  int last_size = 0;
  /// 第几次调用（0 基）返回失败；-1 表示永不失败。单次失败才能区分"回滚成功"与"回滚也失败"。
  int fail_on_call = -1;
};

FakeSendInputState g_fake;

/// 复位替身状态。
void reset_fake() noexcept
{
  g_fake = FakeSendInputState{};
}

/**
 * @brief `SendInput` 的替身：记录每个事件，按 `fail_on_call` 注入单次失败。
 *
 * 失败时设置 `ERROR_ACCESS_DENIED`，与真实 UIPI 拦截时 `SendInput` 留下的错误码一致，
 * 便于断言 detail 里带的是"真"错误码而不是残留值。
 */
UINT WINAPI fake_send_input(UINT count, LPINPUT inputs, int size)
{
  const unsigned call = g_fake.calls++;
  g_fake.last_size = size;

  if (g_fake.fail_on_call >= 0 && call == static_cast<unsigned>(g_fake.fail_on_call))
  {
    ::SetLastError(ERROR_ACCESS_DENIED);
    return 0;
  }

  for (UINT i = 0; i < count; ++i)
  {
    g_fake.events.push_back(SentEvent{inputs[i].ki.wVk, inputs[i].ki.wScan, inputs[i].ki.dwFlags});
  }
  return count;
}

/**
 * @brief 每个用例开头构造，保证替身状态干净（断言失败会抛异常，不能只在结尾复位）。
 */
struct FakeReset
{
  FakeReset() noexcept
  {
    reset_fake();
  }
  ~FakeReset()
  {
    reset_fake();
  }

  FakeReset(const FakeReset&) = delete;
  FakeReset& operator=(const FakeReset&) = delete;
};

/// 按下事件的 flags 里不应包含 KEYEVENTF_KEYUP。
bool is_key_up(const SentEvent& event) noexcept
{
  return (event.flags & KEYEVENTF_KEYUP) != 0;
}

// ---------------------------------------------------------------------------
// 键表
// ---------------------------------------------------------------------------

TEST_CASE("vk_table: size, uniqueness and modifier flags", "[platform][win32][vk_table]")
{
  const std::span<const visipilot::platform::VkEntry> table = vk_table();
  REQUIRE(table.size() >= 80U);
  REQUIRE(table.size() <= 120U);

  std::vector<std::string_view> names;
  names.reserve(table.size());
  for (const visipilot::platform::VkEntry& entry : table)
  {
    REQUIRE_FALSE(entry.name.empty());
    REQUIRE(entry.vk != 0);

    // 键名必须是全小写 ASCII：查表只折叠输入，不改表，混进大写会让"大小写不敏感"变成
    // 两套写法各自命中，掩盖重复行。
    for (const char letter : entry.name)
    {
      REQUIRE_FALSE((letter >= 'A' && letter <= 'Z'));
      REQUIRE(static_cast<unsigned char>(letter) < 0x80U);
    }

    names.push_back(entry.name);
  }

  std::sort(names.begin(), names.end());
  REQUIRE(std::adjacent_find(names.begin(), names.end()) == names.end());

  // 修饰键标记抽查：四个修饰键是真，字母/标点不是。
  REQUIRE(vk_entry_from_name("ctrl")->modifier);
  REQUIRE(vk_entry_from_name("shift")->modifier);
  REQUIRE(vk_entry_from_name("alt")->modifier);
  REQUIRE(vk_entry_from_name("win")->modifier);
  REQUIRE(vk_entry_from_name("meta")->modifier);
  REQUIRE_FALSE(vk_entry_from_name("a")->modifier);
  REQUIRE_FALSE(vk_entry_from_name("f1")->modifier);
  REQUIRE_FALSE(vk_entry_from_name("enter")->modifier);
}

TEST_CASE("vk_table: lookup covers letters, digits, function keys and aliases",
          "[platform][win32][vk_table]")
{
  // 字母与数字：A–Z / 0–9 直接对应 ASCII 大写。
  for (char letter = 'a'; letter <= 'z'; ++letter)
  {
    const std::string name(1, letter);
    REQUIRE(vk_from_name(name) == static_cast<WORD>(letter - 'a' + 'A'));
    // 大写形式等价。
    const std::string upper(1, static_cast<char>(letter - 'a' + 'A'));
    REQUIRE(vk_from_name(upper) == static_cast<WORD>(letter - 'a' + 'A'));
  }
  for (char digit = '0'; digit <= '9'; ++digit)
  {
    REQUIRE(vk_from_name(std::string(1, digit)) == static_cast<WORD>(digit));
  }

  // F1–F24。
  for (int index = 1; index <= 24; ++index)
  {
    REQUIRE(vk_from_name("f" + std::to_string(index)) == static_cast<WORD>(VK_F1 + index - 1));
  }

  // 命名键与别名必须指向同一个 VK。
  const std::pair<std::string_view, WORD> expected[] = {
      {"enter", VK_RETURN},   {"return", VK_RETURN},   {"esc", VK_ESCAPE},
      {"escape", VK_ESCAPE},  {"tab", VK_TAB},         {"space", VK_SPACE},
      {"spacebar", VK_SPACE}, {"backspace", VK_BACK},  {"back", VK_BACK},
      {"delete", VK_DELETE},  {"del", VK_DELETE},      {"insert", VK_INSERT},
      {"ins", VK_INSERT},     {"home", VK_HOME},       {"end", VK_END},
      {"pageup", VK_PRIOR},   {"pgup", VK_PRIOR},      {"pagedown", VK_NEXT},
      {"pgdn", VK_NEXT},      {"up", VK_UP},           {"arrowup", VK_UP},
      {"down", VK_DOWN},      {"arrowdown", VK_DOWN},  {"left", VK_LEFT},
      {"arrowleft", VK_LEFT}, {"right", VK_RIGHT},     {"arrowright", VK_RIGHT},
      {"ctrl", VK_CONTROL},   {"control", VK_CONTROL}, {"shift", VK_SHIFT},
      {"alt", VK_MENU},       {"win", VK_LWIN},        {"meta", VK_LWIN},
  };
  for (const auto& [name, vk] : expected)
  {
    REQUIRE(vk_from_name(name) == vk);
  }

  // 标点：同一物理键的两个字符都映射到同一个 OEM VK。
  REQUIRE(vk_from_name(";") == VK_OEM_1);
  REQUIRE(vk_from_name(":") == VK_OEM_1);
  REQUIRE(vk_from_name("\\") == VK_OEM_5);
  REQUIRE(vk_from_name("|") == VK_OEM_5);
  REQUIRE(vk_from_name("\"") == VK_OEM_7);
  REQUIRE(vk_from_name("?") == VK_OEM_2);
}

TEST_CASE("vk_table: unknown names return nullopt", "[platform][win32][vk_table]")
{
  const std::string_view unknown[] = {"",      "f25",  "f0",   "hyper", "ctrl ",
                                      " ctrl", "f1 2", "回车", "KeyA"};
  for (const std::string_view name : unknown)
  {
    REQUIRE_FALSE(vk_from_name(name).has_value());
    REQUIRE_FALSE(vk_entry_from_name(name).has_value());
  }
}

TEST_CASE("vk_table: scan code lookup", "[platform][win32][vk_table]")
{
  // 0 是"无键"，必须显式失败而不是返回 0 号扫描码。
  REQUIRE_FALSE(scan_from_vk(0).has_value());

  const std::optional<WORD> scan_a = scan_from_vk('A');
  REQUIRE(scan_a.has_value());
  REQUIRE(*scan_a == static_cast<WORD>(::MapVirtualKeyW('A', MAPVK_VK_TO_VSC)));
  REQUIRE(*scan_a != 0);

  // 常用键的扫描码都应可查（键盘布局可能不同，因此只断言非 0）。
  const WORD common[] = {'0', VK_RETURN, VK_ESCAPE, VK_F12, VK_CONTROL};
  for (const WORD vk : common)
  {
    REQUIRE(scan_from_vk(vk).has_value());
  }
}

TEST_CASE("vk_table: scan code lookup fails for VKs the system cannot map",
          "[platform][win32][vk_table]")
{
  // 与上一条用例的 `vk == 0` 守卫不同：这里考的是"非 0 但系统查不到扫描码"的路径。
  // 0x0A/0x0B 在 winuser.h 里没有分配给任何物理键（VK_BACK 是 0x08、VK_TAB 是 0x09），
  // 任何键盘布局都不会给它们扫描码；scan_from_vk 必须把这种情况翻译成 nullopt，
  // 而不是把 0 当成合法的 0 号扫描码交给 INPUT（那等于让 SendInput 自己猜键）。
  const WORD unmapped[] = {0x0A, 0x0B};
  for (const WORD vk : unmapped)
  {
    // 前提断言：将来若有系统真的给这些 VK 分配了扫描码，这里先失败并暴露前提变化，
    // 而不是让用例悄悄变成"测了个不存在的场景"。
    REQUIRE(::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) == 0);
    REQUIRE_FALSE(scan_from_vk(vk).has_value());
  }
}

TEST_CASE("vk_table: extended-key detection", "[platform][win32][vk_table]")
{
  const WORD extended[] = {VK_LEFT, VK_UP,     VK_DOWN,   VK_RIGHT, VK_HOME, VK_END,   VK_PRIOR,
                           VK_NEXT, VK_INSERT, VK_DELETE, VK_LWIN,  VK_RWIN, VK_RMENU, VK_RCONTROL};
  for (const WORD vk : extended)
  {
    REQUIRE(vk_needs_extended_flag(vk));
  }

  const WORD plain[] = {'A', '0', VK_RETURN, VK_ESCAPE, VK_CONTROL, VK_SHIFT, VK_TAB};
  for (const WORD vk : plain)
  {
    REQUIRE_FALSE(vk_needs_extended_flag(vk));
  }
}

// ---------------------------------------------------------------------------
// 组合键解析
// ---------------------------------------------------------------------------

TEST_CASE("parse_combo: modifiers first, main key last", "[platform][win32][key_combo]")
{
  const Result<ParsedCombo> parsed = parse_combo(KeyCombo{{"Ctrl", "Shift", "Esc"}});
  REQUIRE(parsed.has_value());
  REQUIRE(parsed.value().vk == std::vector<WORD>{VK_CONTROL, VK_SHIFT, VK_ESCAPE});
  REQUIRE(parsed.value().modifier_count == 2U);
}

TEST_CASE("parse_combo: case insensitive with aliases", "[platform][win32][key_combo]")
{
  const Result<ParsedCombo> parsed = parse_combo(KeyCombo{{"cTrL", "a"}});
  REQUIRE(parsed.has_value());
  REQUIRE(parsed.value().vk == std::vector<WORD>{VK_CONTROL, 'A'});
  REQUIRE(parsed.value().modifier_count == 1U);

  const Result<ParsedCombo> aliased = parse_combo(KeyCombo{{"Control", "Return"}});
  REQUIRE(aliased.has_value());
  REQUIRE(aliased.value().vk == std::vector<WORD>{VK_CONTROL, VK_RETURN});
}

TEST_CASE("parse_combo: duplicate modifiers and main keys collapse", "[platform][win32][key_combo]")
{
  const Result<ParsedCombo> parsed = parse_combo(KeyCombo{{"Ctrl", "Control", "SHIFT", "a"}});
  REQUIRE(parsed.has_value());
  REQUIRE(parsed.value().vk == std::vector<WORD>{VK_CONTROL, VK_SHIFT, 'A'});
  REQUIRE(parsed.value().modifier_count == 2U);

  // 同一个物理键的两种写法（别名/大小写）不算"多主键"。
  const Result<ParsedCombo> duplicated = parse_combo(KeyCombo{{"Enter", "enter", "Return"}});
  REQUIRE(duplicated.has_value());
  REQUIRE(duplicated.value().vk == std::vector<WORD>{VK_RETURN});
  REQUIRE(duplicated.value().modifier_count == 0U);
}

TEST_CASE("parse_combo: modifier-only combos are allowed", "[platform][win32][key_combo]")
{
  const Result<ParsedCombo> parsed = parse_combo(KeyCombo{{"Ctrl"}});
  REQUIRE(parsed.has_value());
  REQUIRE(parsed.value().vk == std::vector<WORD>{VK_CONTROL});
  REQUIRE(parsed.value().modifier_count == 1U);

  const Result<ParsedCombo> two = parse_combo(KeyCombo{{"Shift", "Ctrl"}});
  REQUIRE(two.has_value());
  REQUIRE(two.value().vk == std::vector<WORD>{VK_SHIFT, VK_CONTROL});
  REQUIRE(two.value().modifier_count == 2U);
}

TEST_CASE("parse_combo: main key before modifiers is normalised", "[platform][win32][key_combo]")
{
  const Result<ParsedCombo> parsed = parse_combo(KeyCombo{{"a", "Ctrl"}});
  REQUIRE(parsed.has_value());
  REQUIRE(parsed.value().vk == std::vector<WORD>{VK_CONTROL, 'A'});
  REQUIRE(parsed.value().modifier_count == 1U);
}

TEST_CASE("parse_combo: empty combo returns InvalidArgument", "[platform][win32][key_combo]")
{
  const Result<ParsedCombo> parsed = parse_combo(KeyCombo{});
  REQUIRE_FALSE(parsed.has_value());
  REQUIRE(parsed.error().code == ErrorCode::InvalidArgument);
  REQUIRE_FALSE(parsed.error().detail.empty());
}

TEST_CASE("parse_combo: unknown key name returns InvalidArgument with the original spelling",
          "[platform][win32][key_combo]")
{
  const Result<ParsedCombo> parsed = parse_combo(KeyCombo{{"Ctrl", "Hyper"}});
  REQUIRE_FALSE(parsed.has_value());
  REQUIRE(parsed.error().code == ErrorCode::InvalidArgument);
  REQUIRE(parsed.error().detail.find("Hyper") != std::string::npos);

  // 空字符串不是"忽略该项"，而是未知键名。
  const Result<ParsedCombo> empty_part = parse_combo(KeyCombo{{"Ctrl", ""}});
  REQUIRE_FALSE(empty_part.has_value());
  REQUIRE(empty_part.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("parse_combo: multiple main keys return InvalidArgument", "[platform][win32][key_combo]")
{
  const Result<ParsedCombo> parsed = parse_combo(KeyCombo{{"Ctrl", "A", "B"}});
  REQUIRE_FALSE(parsed.has_value());
  REQUIRE(parsed.error().code == ErrorCode::InvalidArgument);

  // 两个不带修饰键的主键同样是错误。
  const Result<ParsedCombo> bare = parse_combo(KeyCombo{{"A", "B"}});
  REQUIRE_FALSE(bare.has_value());
  REQUIRE(bare.error().code == ErrorCode::InvalidArgument);
}

// ---------------------------------------------------------------------------
// UTF-8 → UTF-16
// ---------------------------------------------------------------------------

TEST_CASE("utf8_to_utf16: ASCII and empty input", "[platform][win32][text]")
{
  const Result<std::u16string> ascii = utf8_to_utf16("visipilot");
  REQUIRE(ascii.has_value());
  REQUIRE(ascii.value() == u"visipilot");

  const Result<std::u16string> empty = utf8_to_utf16("");
  REQUIRE(empty.has_value());
  REQUIRE(empty.value().empty());
}

TEST_CASE("utf8_to_utf16: Chinese text and emoji surrogate pairs", "[platform][win32][text]")
{
  const Result<std::u16string> chinese = utf8_to_utf16(utf8_view(u8"中文"));
  REQUIRE(chinese.has_value());
  REQUIRE(chinese.value().size() == 2U);
  REQUIRE(chinese.value()[0] == static_cast<char16_t>(0x4E2D));
  REQUIRE(chinese.value()[1] == static_cast<char16_t>(0x6587));

  // U+1F642 🙂：UTF-16 是 D83D DE42（高/低代理各一个码元）。
  const Result<std::u16string> emoji = utf8_to_utf16(utf8_view(u8"🙂"));
  REQUIRE(emoji.has_value());
  REQUIRE(emoji.value().size() == 2U);
  REQUIRE(emoji.value()[0] == static_cast<char16_t>(0xD83D));
  REQUIRE(emoji.value()[1] == static_cast<char16_t>(0xDE42));

  // 混合文本：每个码元按 UTF-8 顺序展开。
  const Result<std::u16string> mixed = utf8_to_utf16(utf8_view(u8"a中🙂"));
  REQUIRE(mixed.has_value());
  REQUIRE(mixed.value().size() == 4U);
  REQUIRE(mixed.value()[0] == u'a');
  REQUIRE(mixed.value()[1] == static_cast<char16_t>(0x4E2D));
  REQUIRE(mixed.value()[2] == static_cast<char16_t>(0xD83D));
  REQUIRE(mixed.value()[3] == static_cast<char16_t>(0xDE42));
}

TEST_CASE("utf8_to_utf16: invalid bytes return InvalidArgument", "[platform][win32][text]")
{
  struct Case
  {
    std::string text;
    const char* what;
  };

  // 每个用例都是"看起来像 UTF-8、实际非法"的字节序列，必须整段拒绝而不是替换成 U+FFFD。
  const Case cases[] = {
      {bytes({0xFF}), "非法起始字节 0xFF"},
      {bytes({0x80}), "孤立的续字节"},
      {bytes({0xE4, 0xB8}), "截断的三字节序列（中）"},
      {bytes({0xF0, 0x9F, 0x99}), "截断的四字节序列（emoji）"},
      {bytes({0xC0, 0xAF}), "过长编码（overlong）"},
      {bytes({0xED, 0xA0, 0x80}), "以 UTF-8 编码的代理对（CESU-8）"},
      {bytes({0x61, 0xFF, 0x62}), "合法前缀后跟非法字节"},
  };

  for (const Case& test_case : cases)
  {
    INFO(test_case.what);
    const Result<std::u16string> converted = utf8_to_utf16(test_case.text);
    REQUIRE_FALSE(converted.has_value());
    REQUIRE(converted.error().code == ErrorCode::InvalidArgument);
    REQUIRE_FALSE(converted.error().detail.empty());
  }
}

// ---------------------------------------------------------------------------
// Win32InputSink：text
// ---------------------------------------------------------------------------

TEST_CASE("Win32InputSink::text sends one down/up pair per UTF-16 unit", "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  const Result<void> result = sink.text("ab");
  REQUIRE(result.has_value());
  REQUIRE(g_fake.calls == 2U);
  REQUIRE(g_fake.last_size == static_cast<int>(sizeof(INPUT)));
  REQUIRE(g_fake.events.size() == 4U);

  // 每个字符两条事件：wVk=0、wScan=码元、第一条带 KEYEVENTF_UNICODE。
  for (std::size_t i = 0; i < g_fake.events.size(); ++i)
  {
    REQUIRE(g_fake.events[i].vk == 0);
    REQUIRE((g_fake.events[i].flags & KEYEVENTF_UNICODE) != 0);
  }
  REQUIRE(g_fake.events[0].scan == static_cast<WORD>('a'));
  REQUIRE_FALSE(is_key_up(g_fake.events[0]));
  REQUIRE(g_fake.events[1].scan == static_cast<WORD>('a'));
  REQUIRE(is_key_up(g_fake.events[1]));
  REQUIRE(g_fake.events[2].scan == static_cast<WORD>('b'));
  REQUIRE_FALSE(is_key_up(g_fake.events[2]));
  REQUIRE(g_fake.events[3].scan == static_cast<WORD>('b'));
  REQUIRE(is_key_up(g_fake.events[3]));

  // 文本注入不碰组合键的 held 集合。
  REQUIRE(sink.held_count() == 0U);
}

TEST_CASE("Win32InputSink::text sends nothing for empty text", "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  REQUIRE(sink.text("").has_value());
  REQUIRE(g_fake.calls == 0U);
  REQUIRE(g_fake.events.empty());
}

TEST_CASE("Win32InputSink::text sends surrogate pairs as two units", "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  REQUIRE(sink.text(utf8_view(u8"🙂")).has_value());
  REQUIRE(g_fake.calls == 2U);
  REQUIRE(g_fake.events.size() == 4U);
  REQUIRE(g_fake.events[0].scan == static_cast<char16_t>(0xD83D));
  REQUIRE(g_fake.events[1].scan == static_cast<char16_t>(0xD83D));
  REQUIRE(g_fake.events[2].scan == static_cast<char16_t>(0xDE42));
  REQUIRE(g_fake.events[3].scan == static_cast<char16_t>(0xDE42));
}

TEST_CASE("Win32InputSink::text rejects invalid UTF-8 before sending anything",
          "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  // "a" + 截断的 emoji：即使前半段合法，也不能把 "a" 打出去再报错。
  const Result<void> result = sink.text(bytes({0x61, 0xF0, 0x9F, 0x99}));
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::InvalidArgument);
  REQUIRE(g_fake.calls == 0U);
  REQUIRE(g_fake.events.empty());
}

TEST_CASE("Win32InputSink::text reports InputBlocked when injection fails",
          "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);
  g_fake.fail_on_call = 0;

  const Result<void> result = sink.text("a");
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::InputBlocked);
  REQUIRE_FALSE(result.error().detail.empty());
  REQUIRE(g_fake.events.empty());
}

// ---------------------------------------------------------------------------
// Win32InputSink：key
// ---------------------------------------------------------------------------

TEST_CASE("Win32InputSink::key presses modifiers, then main key, then releases in reverse",
          "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  const Result<void> result = sink.key(KeyCombo{{"Ctrl", "A"}});
  REQUIRE(result.has_value());
  REQUIRE(g_fake.calls == 4U);
  REQUIRE(g_fake.events ==
          std::vector<SentEvent>{{VK_CONTROL, *scan_from_vk(VK_CONTROL), 0},
                                 {'A', *scan_from_vk('A'), 0},
                                 {'A', *scan_from_vk('A'), KEYEVENTF_KEYUP},
                                 {VK_CONTROL, *scan_from_vk(VK_CONTROL), KEYEVENTF_KEYUP}});
  REQUIRE(sink.held_count() == 0U);
}

TEST_CASE("Win32InputSink::key taps modifier-only combos", "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  REQUIRE(sink.key(KeyCombo{{"Shift", "Ctrl"}}).has_value());
  REQUIRE(g_fake.events.size() == 4U);
  REQUIRE(g_fake.events[0].vk == VK_SHIFT);
  REQUIRE(g_fake.events[1].vk == VK_CONTROL);
  REQUIRE(g_fake.events[2].vk == VK_CONTROL);
  REQUIRE(g_fake.events[3].vk == VK_SHIFT);
  REQUIRE(sink.held_count() == 0U);
}

TEST_CASE("Win32InputSink::key sets the extended flag for arrow keys", "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  REQUIRE(sink.key(KeyCombo{{"Ctrl", "Left"}}).has_value());
  REQUIRE(g_fake.events.size() == 4U);

  // 主键是 VK_LEFT：按下与抬起都必须带 KEYEVENTF_EXTENDEDKEY。
  REQUIRE(g_fake.events[1].vk == VK_LEFT);
  REQUIRE((g_fake.events[1].flags & KEYEVENTF_EXTENDEDKEY) != 0);
  REQUIRE((g_fake.events[2].flags & KEYEVENTF_EXTENDEDKEY) != 0);
  REQUIRE((g_fake.events[2].flags & KEYEVENTF_KEYUP) != 0);

  // 左 Ctrl 不是扩展键。
  REQUIRE((g_fake.events[0].flags & KEYEVENTF_EXTENDEDKEY) == 0);
}

TEST_CASE("Win32InputSink::key sends nothing when parsing fails", "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  const Result<void> unknown = sink.key(KeyCombo{{"Ctrl", "Hyper"}});
  REQUIRE_FALSE(unknown.has_value());
  REQUIRE(unknown.error().code == ErrorCode::InvalidArgument);

  const Result<void> multi = sink.key(KeyCombo{{"A", "B"}});
  REQUIRE_FALSE(multi.has_value());
  REQUIRE(multi.error().code == ErrorCode::InvalidArgument);

  const Result<void> empty = sink.key(KeyCombo{});
  REQUIRE_FALSE(empty.has_value());
  REQUIRE(empty.error().code == ErrorCode::InvalidArgument);

  REQUIRE(g_fake.calls == 0U);
  REQUIRE(g_fake.events.empty());
  REQUIRE(sink.held_count() == 0U);
}

TEST_CASE("Win32InputSink::key rolls back keys pressed before a mid-way failure",
          "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);
  g_fake.fail_on_call = 1; // Ctrl 按下成功，A 按下失败

  const Result<void> result = sink.key(KeyCombo{{"Ctrl", "A"}});
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::InputBlocked);

  // 事件序列：Ctrl 按下 → 失败 → Ctrl 抬起（回滚）。
  REQUIRE(g_fake.events.size() == 2U);
  REQUIRE(g_fake.events[0] == SentEvent{VK_CONTROL, *scan_from_vk(VK_CONTROL), 0});
  REQUIRE(g_fake.events[1] == SentEvent{VK_CONTROL, *scan_from_vk(VK_CONTROL), KEYEVENTF_KEYUP});
  REQUIRE(sink.held_count() == 0U);
}

TEST_CASE("Win32InputSink::key keeps keys that were already held by key_down",
          "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  REQUIRE(sink.key_down(KeyCombo{{"A"}}).has_value());
  REQUIRE(sink.held_count() == 1U);

  // A 已经按住：本次 key() 只按/抬 Ctrl。
  REQUIRE(sink.key(KeyCombo{{"Ctrl", "A"}}).has_value());
  REQUIRE(g_fake.events.size() == 3U);
  REQUIRE(g_fake.events[1].vk == VK_CONTROL);
  REQUIRE(sink.held_count() == 1U);

  REQUIRE(sink.key_up(KeyCombo{{"A"}}).has_value());
  REQUIRE(sink.held_count() == 0U);
}

// ---------------------------------------------------------------------------
// Win32InputSink：key_down / key_up
// ---------------------------------------------------------------------------

TEST_CASE("Win32InputSink::key_down is idempotent", "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  REQUIRE(sink.key_down(KeyCombo{{"Ctrl"}}).has_value());
  REQUIRE(g_fake.calls == 1U);
  REQUIRE(sink.held_count() == 1U);

  // 第二次按下不再发 keydown，也不改变状态。
  REQUIRE(sink.key_down(KeyCombo{{"Ctrl"}}).has_value());
  REQUIRE(g_fake.calls == 1U);
  REQUIRE(sink.held_count() == 1U);

  // Ctrl+Shift 中只有 Shift 是新的。
  REQUIRE(sink.key_down(KeyCombo{{"Ctrl", "Shift"}}).has_value());
  REQUIRE(g_fake.calls == 2U);
  REQUIRE(g_fake.events[1].vk == VK_SHIFT);
  REQUIRE(sink.held_count() == 2U);
}

TEST_CASE("Win32InputSink::key_up releases in reverse order and is idempotent",
          "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  REQUIRE(sink.key_down(KeyCombo{{"Ctrl", "Shift"}}).has_value());
  REQUIRE(g_fake.events.size() == 2U);

  // 逆序：先 Shift 后 Ctrl。
  REQUIRE(sink.key_up(KeyCombo{{"Ctrl", "Shift"}}).has_value());
  REQUIRE(g_fake.events.size() == 4U);
  REQUIRE(g_fake.events[2].vk == VK_SHIFT);
  REQUIRE(is_key_up(g_fake.events[2]));
  REQUIRE(g_fake.events[3].vk == VK_CONTROL);
  REQUIRE(is_key_up(g_fake.events[3]));
  REQUIRE(sink.held_count() == 0U);

  // 再抬一次：没有可抬的键，不发事件也不报错。
  REQUIRE(sink.key_up(KeyCombo{{"Ctrl", "Shift"}}).has_value());
  REQUIRE(g_fake.calls == 4U);
}

TEST_CASE("Win32InputSink::key_up skips keys it did not press", "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  // 从未 key_down 过：抬起是合法的 no-op。
  REQUIRE(sink.key_up(KeyCombo{{"Ctrl"}}).has_value());
  REQUIRE(g_fake.calls == 0U);
}

TEST_CASE("Win32InputSink::key_down rolls back keys pressed before a mid-way failure",
          "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);
  g_fake.fail_on_call = 2; // Ctrl、Shift 成功，A 失败

  const Result<void> result = sink.key_down(KeyCombo{{"Ctrl", "Shift", "A"}});
  REQUIRE_FALSE(result.has_value());
  REQUIRE(result.error().code == ErrorCode::InputBlocked);

  // Ctrl 按下、Shift 按下、A 失败、Shift 抬起、Ctrl 抬起。
  REQUIRE(g_fake.events.size() == 4U);
  REQUIRE(g_fake.events[0].vk == VK_CONTROL);
  REQUIRE(g_fake.events[1].vk == VK_SHIFT);
  REQUIRE(g_fake.events[2].vk == VK_SHIFT);
  REQUIRE(is_key_up(g_fake.events[2]));
  REQUIRE(g_fake.events[3].vk == VK_CONTROL);
  REQUIRE(is_key_up(g_fake.events[3]));
  REQUIRE(sink.held_count() == 0U);
}

TEST_CASE("Win32InputSink::key_up keeps held state when the release fails",
          "[platform][win32][input]")
{
  FakeReset guard;
  Win32InputSink sink(&fake_send_input);

  REQUIRE(sink.key_down(KeyCombo{{"Ctrl"}}).has_value());
  REQUIRE(sink.held_count() == 1U);

  g_fake.fail_on_call = 1; // 下一次（抬起 Ctrl）失败
  const Result<void> failed = sink.key_up(KeyCombo{{"Ctrl"}});
  REQUIRE_FALSE(failed.has_value());
  REQUIRE(failed.error().code == ErrorCode::InputBlocked);
  // 抬起失败 ⇒ Ctrl 仍然认为被按下，调用方可以重试。
  REQUIRE(sink.held_count() == 1U);

  g_fake.fail_on_call = -1;
  REQUIRE(sink.key_up(KeyCombo{{"Ctrl"}}).has_value());
  REQUIRE(sink.held_count() == 0U);
}

TEST_CASE("Win32InputSink uses the system SendInput by default", "[platform][win32][input]")
{
  // 不注入任何按键：只验证默认构造可用、且 held 集合初始为空。
  const Win32InputSink sink;
  REQUIRE(sink.held_count() == 0U);

  // 传 nullptr 与默认构造等价（不触发真实注入，只验证构造路径）。
  const Win32InputSink explicit_null(nullptr);
  REQUIRE(explicit_null.held_count() == 0U);
}

} // namespace
