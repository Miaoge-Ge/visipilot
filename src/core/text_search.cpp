/**
 * @file  text_search.cpp
 * @brief 行级包含匹配的实现：ASCII 大小写折叠 + UTF-8 字节比较。
 *
 * 为什么不用 `std::search` + 自定义谓词：谓词要同时处理"区分/不区分大小写"两种模式，
 * 写成带状态的 lambda 反而比这二十行朴素循环更难读；行文本长度通常 < 200 字节，
 * 朴素 O(n*m) 足够。也不做 Unicode case folding（需要 ICU/大小写表），v1 的契约就是
 * "ASCII 大小写 + UTF-8 字节精确"，见 docs/02-scope.md §5。
 */
#include "core/text_search.h"

#include <cstddef>
#include <string>

namespace visipilot
{
namespace
{

/// 只折叠 ASCII 大写字母；>= 0x80 的字节原样返回（UTF-8 序列按字节比较）。
[[nodiscard]] constexpr char fold_ascii(char value) noexcept
{
  return (value >= 'A' && value <= 'Z') ? static_cast<char>(value - 'A' + 'a') : value;
}

/// 两字节是否相等；`case_sensitive == false` 时只折叠 ASCII。
[[nodiscard]] bool bytes_equal(char lhs, char rhs, bool case_sensitive) noexcept
{
  if (case_sensitive)
  {
    return lhs == rhs;
  }
  return fold_ascii(lhs) == fold_ascii(rhs);
}

/// 朴素子串查找；调用方保证 `needle` 非空。
[[nodiscard]] bool contains_text(std::string_view haystack, std::string_view needle,
                                 bool case_sensitive) noexcept
{
  if (needle.size() > haystack.size())
  {
    return false;
  }
  const std::size_t last_start = haystack.size() - needle.size();
  for (std::size_t start = 0; start <= last_start; ++start)
  {
    std::size_t offset = 0;
    while (offset < needle.size() &&
           bytes_equal(haystack[start + offset], needle[offset], case_sensitive))
    {
      ++offset;
    }
    if (offset == needle.size())
    {
      return true;
    }
  }
  return false;
}

} // namespace

Result<std::optional<TextLine>> find_text(const std::vector<TextLine>& lines,
                                          std::string_view needle, bool case_sensitive)
{
  if (needle.empty())
  {
    return Error{ErrorCode::InvalidArgument, "find_text: needle is empty"};
  }
  for (const TextLine& line : lines)
  {
    if (contains_text(line.text, needle, case_sensitive))
    {
      return std::optional<TextLine>{line};
    }
  }
  return std::optional<TextLine>{};
}

} // namespace visipilot
