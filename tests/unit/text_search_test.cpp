/**
 * @file  text_search_test.cpp
 * @brief Step 10 find_text 测试：大小写、UTF-8（中文）、空 needle、无命中、取第一个命中。
 *
 * 全部用合成 `TextLine`，不依赖 Tesseract/图像——查找是纯数据操作，应该能在没有
 * 模型的机器上单独验证。中文用例直接写 UTF-8 字节串（源文件是 UTF-8），
 * 断言"多字节按字节精确比较"这一契约。
 */

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/text_search.h"

namespace
{

using visipilot::ErrorCode;
using visipilot::Rect;
using visipilot::TextLine;

TextLine make_line(int x, int y, int w, int h, std::string text, double confidence = 88.0)
{
  return TextLine{Rect{x, y, w, h}, std::move(text), confidence};
}

void require_error(const visipilot::Result<std::optional<TextLine>>& result, ErrorCode expected)
{
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code == expected);
}

/// 两行文本，模拟 OcrEngine::lines() 的 y 升序输出。
std::vector<TextLine> sample_lines()
{
  return {
      make_line(10, 20, 220, 30, "VISIPILOT 12345"),
      make_line(10, 60, 240, 30, "second line: hello world"),
  };
}

} // namespace

TEST_CASE("find_text: case-insensitive is the default", "[core][ocr][text_search]")
{
  const std::vector<TextLine> lines = sample_lines();

  const auto upper = find_text(lines, "VISIPILOT");
  REQUIRE(upper.has_value());
  REQUIRE(upper.value().has_value());
  CHECK(upper.value()->text == "VISIPILOT 12345");
  CHECK(upper.value()->rect == Rect{10, 20, 220, 30});

  // 反过来：小写 needle 命中大写行。
  const auto lower = find_text(lines, "visipilot");
  REQUIRE(lower.has_value());
  REQUIRE(lower.value().has_value());
  CHECK(lower.value()->text == "VISIPILOT 12345");

  // 行内子串（不是整行相等）。
  const auto suffix = find_text(lines, "WORLD");
  REQUIRE(suffix.has_value());
  REQUIRE(suffix.value().has_value());
  CHECK(suffix.value()->text == "second line: hello world");
}

TEST_CASE("find_text: case_sensitive requires an exact ASCII match", "[core][ocr][text_search]")
{
  const std::vector<TextLine> lines = sample_lines();

  const auto exact = find_text(lines, "VISIPILOT", true);
  REQUIRE(exact.has_value());
  REQUIRE(exact.value().has_value());

  const auto wrong_case = find_text(lines, "visipilot", true);
  REQUIRE(wrong_case.has_value());
  CHECK_FALSE(wrong_case.value().has_value());
}

TEST_CASE("find_text: returns the first matching line in vector order", "[core][ocr][text_search]")
{
  const std::vector<TextLine> lines{
      make_line(0, 10, 100, 20, "alpha one"),
      make_line(0, 40, 100, 20, "ALPHA two"),
      make_line(0, 70, 100, 20, "alpha three"),
  };
  const auto hit = find_text(lines, "alpha");
  REQUIRE(hit.has_value());
  REQUIRE(hit.value().has_value());
  CHECK(hit.value()->text == "alpha one");
  CHECK(hit.value()->rect.y == 10);
}

TEST_CASE("find_text: no match yields nullopt", "[core][ocr][text_search]")
{
  const std::vector<TextLine> lines = sample_lines();

  const auto absent = find_text(lines, "not there");
  REQUIRE(absent.has_value());
  CHECK_FALSE(absent.value().has_value());

  // needle 比每一行都长：覆盖 contains 的快速失败分支。
  const auto too_long = find_text(lines, std::string(500, 'x'));
  REQUIRE(too_long.has_value());
  CHECK_FALSE(too_long.value().has_value());

  const std::vector<TextLine> empty;
  const auto nothing = find_text(empty, "anything");
  REQUIRE(nothing.has_value());
  CHECK_FALSE(nothing.value().has_value());
}

TEST_CASE("find_text: full-line and end-of-line matches are accepted", "[core][ocr][text_search]")
{
  const std::vector<TextLine> lines = sample_lines();

  const auto full = find_text(lines, "VISIPILOT 12345");
  REQUIRE(full.has_value());
  REQUIRE(full.value().has_value());

  // 命中位置在行尾：覆盖偏移循环的最后一个起点。
  const auto tail = find_text(lines, "12345");
  REQUIRE(tail.has_value());
  REQUIRE(tail.value().has_value());
  CHECK(tail.value()->rect.x == 10);
}

TEST_CASE("find_text: matches UTF-8 Chinese byte sequences exactly", "[core][ocr][text_search]")
{
  const std::vector<TextLine> lines{
      make_line(5, 30, 180, 28, "登录 用户名"),
      make_line(5, 70, 180, 28, "密码 Password"),
  };

  const auto chinese = find_text(lines, "登录");
  REQUIRE(chinese.has_value());
  REQUIRE(chinese.value().has_value());
  CHECK(chinese.value()->text == "登录 用户名");

  const auto middle = find_text(lines, "用户");
  REQUIRE(middle.has_value());
  REQUIRE(middle.value().has_value());

  // 只差一个汉字就不是同一字节序列。
  const auto different = find_text(lines, "登錄");
  REQUIRE(different.has_value());
  CHECK_FALSE(different.value().has_value());

  // 中文没有大小写：区分/不区分都命中同一行。
  const auto sensitive = find_text(lines, "密码", true);
  REQUIRE(sensitive.has_value());
  REQUIRE(sensitive.value().has_value());
}

TEST_CASE("find_text: folds only ASCII, never non-ASCII bytes", "[core][ocr][text_search]")
{
  // "Ä" = C3 84，"ä" = C3 A4：ASCII 折叠不应把它们当成同一个字符。
  const std::vector<TextLine> lines{make_line(0, 0, 120, 24, "Ärger")};

  const auto folded = find_text(lines, "ärger");
  REQUIRE(folded.has_value());
  CHECK_FALSE(folded.value().has_value());

  const auto exact = find_text(lines, "Ärger", true);
  REQUIRE(exact.has_value());
  REQUIRE(exact.value().has_value());
}

TEST_CASE("find_text: empty needle is an argument error", "[core][ocr][text_search]")
{
  const std::vector<TextLine> lines = sample_lines();

  require_error(find_text(lines, ""), ErrorCode::InvalidArgument);
  const std::vector<TextLine> no_lines;
  require_error(visipilot::find_text(no_lines, std::string_view{}), ErrorCode::InvalidArgument);
}
