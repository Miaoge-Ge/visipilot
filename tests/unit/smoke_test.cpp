/**
 * @file  smoke_test.cpp
 * @brief Step 1 冒烟测试：版本信息非空且符合 MAJOR.MINOR.PATCH。
 */

#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "visipilot/core/version.h"

namespace
{

/**
 * @brief 判断字符串是否为不带后缀的 MAJOR.MINOR.PATCH 形式。
 * @param text 待检查的字符串。
 * @return 三段数字且以 '.' 分隔时返回 true。
 */
bool is_version_triplet(std::string_view text)
{
  std::size_t index = 0;
  int parts = 0;
  while (index < text.size())
  {
    const std::size_t start = index;
    while (index < text.size() && text[index] >= '0' && text[index] <= '9')
    {
      ++index;
    }
    if (index == start)
    {
      return false;
    }

    ++parts;
    if (index == text.size())
    {
      break;
    }
    if (text[index] != '.')
    {
      return false;
    }
    ++index;
  }

  return parts == 3;
}

} // namespace

TEST_CASE("version metadata is consistent", "[core][version]")
{
  const std::string_view version = visipilot::version_string();

  REQUIRE_FALSE(version.empty());
  REQUIRE(is_version_triplet(version));
  REQUIRE(version == std::string_view{VISIPILOT_VERSION});
  REQUIRE(visipilot::version_stage() == std::string_view{VISIPILOT_VERSION_STAGE});
}
