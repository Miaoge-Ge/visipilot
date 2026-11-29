/**
 * @file  vk_table.cpp
 * @brief 静态键表与 VK/扫描码查询的实现。
 *
 * 表按"修饰键 → 字母 → 数字 → 功能键 → 方向/编辑键 → 标点"分组，组内顺序不影响解析
 * （别名同一行一个），只是为了审阅时能一眼看出覆盖面。名字全部小写、ASCII；查询端
 * 做大小写折叠，因此这里重复写 `ctrl`/`CTRL` 只会让表变脏。
 *
 * 两个编译期断言把"表的形状"变成构建期契约：
 * - 大小落在 Step 7 要求的 80–120 项区间（少了说明覆盖面不足，多了说明混进了不该由
 *   本层负责的键）；
 * - 键名两两不同。重复键名是纯粹的复制粘贴错误，运行期查表只会命中第一行，静默吞掉
 *   后一行——这种 bug 用测试发现太晚，直接让编译失败。
 */

#include "platform/win32/input/vk_table.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace visipilot::platform
{
namespace
{

/**
 * @brief 完整键表。
 *
 * `VK_*` 常量来自 `winuser.h`；标点与字母数字用字符本身（`'A'`/`'0'`/`';'`）而不是
 * 宏，因为这几类 VK 就是 ASCII 大写字母/数字/分号，直接写字符更不容易错。
 *
 * 标点只收"不用 Shift 也能输入"的那一半：`;` 与 `:` 共用 `VK_OEM_1`，`[` 与 `{` 共用
 * `VK_OEM_4`，以此类推。两种写法都映射到同一个物理键，这是对的——组合键按的是**键**，
 * 不是字符。超出 OEM 键单键能力的字符（`!`、`@`、`中`）故意不在表内，见头文件说明。
 */
constexpr VkEntry k_vk_entries[] = {
    // ---- 修饰键 ----
    {"ctrl", VK_CONTROL, true},
    {"control", VK_CONTROL, true},
    {"shift", VK_SHIFT, true},
    {"alt", VK_MENU, true},
    {"win", VK_LWIN, true},
    {"meta", VK_LWIN, true},

    // ---- 字母 A–Z ----
    {"a", 'A', false},
    {"b", 'B', false},
    {"c", 'C', false},
    {"d", 'D', false},
    {"e", 'E', false},
    {"f", 'F', false},
    {"g", 'G', false},
    {"h", 'H', false},
    {"i", 'I', false},
    {"j", 'J', false},
    {"k", 'K', false},
    {"l", 'L', false},
    {"m", 'M', false},
    {"n", 'N', false},
    {"o", 'O', false},
    {"p", 'P', false},
    {"q", 'Q', false},
    {"r", 'R', false},
    {"s", 'S', false},
    {"t", 'T', false},
    {"u", 'U', false},
    {"v", 'V', false},
    {"w", 'W', false},
    {"x", 'X', false},
    {"y", 'Y', false},
    {"z", 'Z', false},

    // ---- 主键盘数字 0–9 ----
    {"0", '0', false},
    {"1", '1', false},
    {"2", '2', false},
    {"3", '3', false},
    {"4", '4', false},
    {"5", '5', false},
    {"6", '6', false},
    {"7", '7', false},
    {"8", '8', false},
    {"9", '9', false},

    // ---- 功能键 F1–F24 ----
    {"f1", VK_F1, false},
    {"f2", VK_F2, false},
    {"f3", VK_F3, false},
    {"f4", VK_F4, false},
    {"f5", VK_F5, false},
    {"f6", VK_F6, false},
    {"f7", VK_F7, false},
    {"f8", VK_F8, false},
    {"f9", VK_F9, false},
    {"f10", VK_F10, false},
    {"f11", VK_F11, false},
    {"f12", VK_F12, false},
    {"f13", VK_F13, false},
    {"f14", VK_F14, false},
    {"f15", VK_F15, false},
    {"f16", VK_F16, false},
    {"f17", VK_F17, false},
    {"f18", VK_F18, false},
    {"f19", VK_F19, false},
    {"f20", VK_F20, false},
    {"f21", VK_F21, false},
    {"f22", VK_F22, false},
    {"f23", VK_F23, false},
    {"f24", VK_F24, false},

    // ---- 方向键 ----
    {"up", VK_UP, false},
    {"arrowup", VK_UP, false},
    {"down", VK_DOWN, false},
    {"arrowdown", VK_DOWN, false},
    {"left", VK_LEFT, false},
    {"arrowleft", VK_LEFT, false},
    {"right", VK_RIGHT, false},
    {"arrowright", VK_RIGHT, false},

    // ---- 回车 / 取消 ----
    {"enter", VK_RETURN, false},
    {"return", VK_RETURN, false},
    {"esc", VK_ESCAPE, false},
    {"escape", VK_ESCAPE, false},

    // ---- 编辑键 ----
    {"tab", VK_TAB, false},
    {"space", VK_SPACE, false},
    {"spacebar", VK_SPACE, false},
    {"backspace", VK_BACK, false},
    {"back", VK_BACK, false},
    {"delete", VK_DELETE, false},
    {"del", VK_DELETE, false},
    {"insert", VK_INSERT, false},
    {"ins", VK_INSERT, false},
    {"home", VK_HOME, false},
    {"end", VK_END, false},
    {"pageup", VK_PRIOR, false},
    {"pgup", VK_PRIOR, false},
    {"pagedown", VK_NEXT, false},
    {"pgdn", VK_NEXT, false},

    // ---- 常见标点：每个 OEM 键的两个字符都映射到同一个物理键 ----
    {";", VK_OEM_1, false},
    {":", VK_OEM_1, false},
    {"=", VK_OEM_PLUS, false},
    {"+", VK_OEM_PLUS, false},
    {",", VK_OEM_COMMA, false},
    {"<", VK_OEM_COMMA, false},
    {"-", VK_OEM_MINUS, false},
    {"_", VK_OEM_MINUS, false},
    {".", VK_OEM_PERIOD, false},
    {">", VK_OEM_PERIOD, false},
    {"/", VK_OEM_2, false},
    {"?", VK_OEM_2, false},
    {"`", VK_OEM_3, false},
    {"~", VK_OEM_3, false},
    {"[", VK_OEM_4, false},
    {"{", VK_OEM_4, false},
    {"\\", VK_OEM_5, false},
    {"|", VK_OEM_5, false},
    {"]", VK_OEM_6, false},
    {"}", VK_OEM_6, false},
    {"'", VK_OEM_7, false},
    {"\"", VK_OEM_7, false},
};

static_assert(std::size(k_vk_entries) >= 80, "the key table must cover at least 80 key names");
static_assert(std::size(k_vk_entries) <= 120, "the key table must stay under 120 key names");

/**
 * @brief 键名是否两两不同（编译期检查重复行）。
 * @param entries 键表。
 * @return 无重复时返回 true。
 */
template <std::size_t N> constexpr bool names_unique(const VkEntry (&entries)[N]) noexcept
{
  for (std::size_t i = 0; i < N; ++i)
  {
    for (std::size_t j = i + 1; j < N; ++j)
    {
      if (entries[i].name == entries[j].name)
      {
        return false;
      }
    }
  }
  return true;
}

static_assert(names_unique(k_vk_entries), "the key table contains a duplicated key name");

/// 把一个 ASCII 字节折成小写；非 ASCII 原样返回（键名只认 ASCII）。
constexpr char ascii_lower(char value) noexcept
{
  return (value >= 'A' && value <= 'Z') ? static_cast<char>(value - 'A' + 'a') : value;
}

} // namespace

std::optional<VkEntry> vk_entry_from_name(std::string_view name) noexcept
{
  for (const VkEntry& entry : k_vk_entries)
  {
    // 先比长度：绝大多数未命中（`"f25"`、`"hyper"`）在这一步就结束，不做逐字节折叠。
    if (entry.name.size() != name.size())
    {
      continue;
    }

    bool equal = true;
    for (std::size_t i = 0; i < name.size(); ++i)
    {
      if (entry.name[i] != ascii_lower(name[i]))
      {
        equal = false;
        break;
      }
    }

    if (equal)
    {
      return entry;
    }
  }

  return std::nullopt;
}

std::optional<WORD> vk_from_name(std::string_view name) noexcept
{
  const std::optional<VkEntry> entry = vk_entry_from_name(name);
  if (!entry.has_value())
  {
    return std::nullopt;
  }
  return entry->vk;
}

std::optional<WORD> scan_from_vk(WORD vk) noexcept
{
  // VK 0 是"无键"，MapVirtualKeyW 对它返回 0；显式挡掉，免得把 0 当成合法扫描码。
  if (vk == 0)
  {
    return std::nullopt;
  }

  const UINT scan = ::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
  if (scan == 0)
  {
    return std::nullopt;
  }

  // MapVirtualKeyW 返回 UINT，但扫描码在 INPUT 里就是 WORD 宽度；高字节恒 0。
  return static_cast<WORD>(scan);
}

bool vk_needs_extended_flag(WORD vk) noexcept
{
  switch (vk)
  {
  case VK_UP:
  case VK_DOWN:
  case VK_LEFT:
  case VK_RIGHT:
  case VK_HOME:
  case VK_END:
  case VK_PRIOR:
  case VK_NEXT:
  case VK_INSERT:
  case VK_DELETE:
  case VK_DIVIDE:
  case VK_NUMLOCK:
  case VK_RCONTROL:
  case VK_RMENU:
  case VK_LWIN:
  case VK_RWIN:
  case VK_APPS:
  case VK_SNAPSHOT:
    return true;
  default:
    return false;
  }
}

std::span<const VkEntry> vk_table() noexcept
{
  return k_vk_entries;
}

} // namespace visipilot::platform
