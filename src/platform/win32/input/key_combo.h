/**
 * @file  key_combo.h
 * @brief `KeyCombo`（字符串数据）→ `ParsedCombo`（可直接注入的 VK 序列）。
 *
 * 分层理由：`backend.h` 的 `KeyCombo` 只是"键名列表"，刻意不含 VK——那样平台接口就
 * 会泄漏 Win32 常量，fake 后端与将来的 X11/Cocoa 后端都得假装认识 `VK_*`。解析放在
 * win32 目录，`InputSink` 的调用方继续传字符串，只有真实后端在最后一刻翻译成 VK。
 *
 * 解析规则（顺序即按下顺序）：
 * 1. 每个部分交给 `vk_entry_from_name`（ASCII 大小写不敏感，别名见 `vk_table`）；
 * 2. 命中 `modifier` 的行先收集，按**首次出现**的顺序去重后排在前面；
 * 3. 非修饰键按首次出现去重；允许 0 个（纯修饰键，供 `key_down`/`key_up` 长按）或
 *    1 个（主键，放在最后）；≥2 个不同的非修饰键报 `InvalidArgument`——本层不做
 *    "同时按多个主键"（`key()` 的语义是"敲一下组合键"，不是一个和弦）；
 * 4. 输入里修饰键写在主键之后（`{"A", "Ctrl"}`）也能接受，归一化成 `Ctrl` 在前。
 *
 * 空组合（`parts` 为空）与未知键名都返回 `InvalidArgument`，`detail` 里带出错的名字，
 * 便于 CLI 直接回显"哪个键不认识"而不是让用户猜。
 */
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "platform/backend.h"
#include "platform/win32/input/vk_table.h"

namespace visipilot::platform
{

/**
 * @brief 解析后的组合键：VK 序列 + 修饰键个数。
 *
 * 不变量（由 `parse_combo` 保证，测试直接断言）：
 * - `vk.size() == modifier_count`（纯修饰键）或 `modifier_count + 1`（带一个主键）；
 * - 前 `modifier_count` 项全部是修饰键，且互不相同；
 * - 若有主键，它是 `vk.back()`。
 *
 * 保留 `modifier_count` 而不是让调用方自己 `is_modifier_vk(vk[i])` 判断：注入端要的
 * 是"哪些是修饰键、主键是哪个"，而这个信息在解析时就已知；再查一遍表只是把同一判断
 * 写两遍。
 */
struct ParsedCombo
{
  std::vector<WORD> vk;         ///< 按下顺序：修饰键（首次出现序）→ 主键。
  std::size_t modifier_count{}; ///< 前面的修饰键个数。

  bool operator==(const ParsedCombo&) const = default;
};

/**
 * @brief 把 `KeyCombo` 解析成 VK 序列。
 * @param combo 字符串组合键，例如 `{"Ctrl", "Shift", "Esc"}`。
 * @return 成功时返回 `ParsedCombo`；空组合、未知键名、多个主键返回 `InvalidArgument`。
 */
[[nodiscard]] Result<ParsedCombo> parse_combo(const KeyCombo& combo);

} // namespace visipilot::platform
