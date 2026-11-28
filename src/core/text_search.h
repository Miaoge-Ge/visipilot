/**
 * @file  text_search.h
 * @brief 行级文本查找：在 `OcrEngine::lines()` 的结果上做包含匹配。
 *
 * 与 `OcrEngine` 分开的理由：查找是纯数据操作（不碰 Tesseract），可以独立测试、
 * 独立复用（CLI `visipilot ocr --find`、Region::findText 都走这一层）。
 * 词级/正则/金额变体在 v1.5（docs/02-scope.md §5），这里只做行级子串。
 */
#pragma once

#include <optional>
#include <string_view>
#include <vector>

#include "core/ocr.h"
#include "core/result.h"

namespace visipilot
{

/**
 * @brief 返回第一个文本包含 `needle` 的行。
 *
 * 匹配规则：
 * - 只做**子串包含**，不是整行相等，也不做正则；
 * - `case_sensitive == false` 时只折叠 ASCII `A–Z`，其余 UTF-8 字节原样比较——
 *   中文、日文等无大小写概念，多字节序列按字节精确匹配；希腊/西里尔等有大小写的
 *   非 ASCII 文本不做折叠（v1 明确只承诺 ASCII 大小写，见 docs/02-scope.md §5）；
 * - 按 `lines` 的现有顺序返回**第一个**命中项（`OcrEngine::lines()` 已按 y 排序，
 *   因此即"最靠上的一行"）；调用方给未排序的 vector 时按给的顺序。
 *
 * @param lines          待搜索的文本行。
 * @param needle         要找的子串（UTF-8）；空串是调用方错误。
 * @param case_sensitive 是否区分大小写；默认不区分。
 * @return 命中行；无命中返回 `std::nullopt`；空 `needle` 返回 `InvalidArgument`。
 */
Result<std::optional<TextLine>> find_text(const std::vector<TextLine>& lines,
                                          std::string_view needle, bool case_sensitive = false);

} // namespace visipilot
