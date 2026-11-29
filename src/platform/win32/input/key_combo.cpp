/**
 * @file  key_combo.cpp
 * @brief 组合键解析的实现：查表、去重、重排序、多主键拒绝。
 */

#include "platform/win32/input/key_combo.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace visipilot::platform
{
namespace
{

/// 空组合的错误说明：`KeyCombo{}` 在任何后端都没有可注入的东西，属于调用方 bug。
constexpr const char* kEmptyComboDetail = "empty key combo: at least one key name is required";

/// 序列里是否已经有这个 VK（去重与"多主键"判据共用）。
bool contains(const std::vector<WORD>& vks, WORD vk) noexcept
{
  return std::find(vks.begin(), vks.end(), vk) != vks.end();
}

} // namespace

Result<ParsedCombo> parse_combo(const KeyCombo& combo)
{
  if (combo.parts.empty())
  {
    return Error{ErrorCode::InvalidArgument, kEmptyComboDetail};
  }

  ParsedCombo parsed;
  std::vector<WORD> main_keys;

  for (const std::string& part : combo.parts)
  {
    const std::optional<VkEntry> entry = vk_entry_from_name(part);
    if (!entry.has_value())
    {
      // 带上原始写法而不是折叠后的名字：用户写的是 `Ctrl`，报错就不该回显 `ctrl`。
      return Error{ErrorCode::InvalidArgument, "unknown key name in combo: '" + part + "'"};
    }

    if (entry->modifier)
    {
      // 修饰键按首次出现序去重：`Ctrl+Control+A` 与 `Ctrl+A` 完全等价。
      if (!contains(parsed.vk, entry->vk))
      {
        parsed.vk.push_back(entry->vk);
        ++parsed.modifier_count;
      }
      continue;
    }

    // 主键去重：`{"A", "a"}` 与 `{"Enter", "Return"}` 是同一个物理键，不算多主键。
    if (!contains(main_keys, entry->vk))
    {
      main_keys.push_back(entry->vk);
    }
  }

  if (main_keys.size() > 1U)
  {
    return Error{ErrorCode::InvalidArgument, "combo has " + std::to_string(main_keys.size()) +
                                                 " non-modifier keys; at most one is allowed"};
  }

  // 主键永远排在最后：注入顺序因此固定为"先按下所有修饰键，再主键"。
  if (!main_keys.empty())
  {
    parsed.vk.push_back(main_keys.front());
  }

  return parsed;
}

} // namespace visipilot::platform
