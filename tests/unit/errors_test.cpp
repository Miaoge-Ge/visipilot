/**
 * @file  errors_test.cpp
 * @brief Step 2：错误码名称与 FindFailed 的字段/消息。
 *
 * 覆盖重点：`to_string` 对**每一个**枚举取值的映射（由 k_all_error_codes 遍历保证不漏）、
 * 名称唯一性、非法枚举值退化为 "Unknown"，以及 FindFailed 的四个诊断字段、
 * `what()` 的稳定英文消息、作为 std::runtime_error/std::exception 可捕获性。
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "core/errors.h"
#include "core/geometry.h"

using visipilot::ErrorCode;
using visipilot::FindFailed;
using visipilot::Rect;

namespace
{

// what() 覆写自 std::exception，必须 noexcept，否则日志/catch 路径可能二次抛出。
static_assert(noexcept(std::declval<const FindFailed&>().what()));
static_assert(std::is_base_of_v<std::runtime_error, FindFailed>);

} // namespace

TEST_CASE("errors: to_string maps every code to its documented identifier", "[core][errors]")
{
  REQUIRE(visipilot::to_string(ErrorCode::NotInitialized) == "NotInitialized");
  REQUIRE(visipilot::to_string(ErrorCode::ScreenUnavailable) == "ScreenUnavailable");
  REQUIRE(visipilot::to_string(ErrorCode::CaptureFailed) == "CaptureFailed");
  REQUIRE(visipilot::to_string(ErrorCode::ImageDecodeFailed) == "ImageDecodeFailed");
  REQUIRE(visipilot::to_string(ErrorCode::TemplateInvalid) == "TemplateInvalid");
  REQUIRE(visipilot::to_string(ErrorCode::NotFound) == "NotFound");
  REQUIRE(visipilot::to_string(ErrorCode::Timeout) == "Timeout");
  REQUIRE(visipilot::to_string(ErrorCode::InputBlocked) == "InputBlocked");
  REQUIRE(visipilot::to_string(ErrorCode::PermissionDenied) == "PermissionDenied");
  REQUIRE(visipilot::to_string(ErrorCode::OcrUnavailable) == "OcrUnavailable");
  REQUIRE(visipilot::to_string(ErrorCode::ScriptError) == "ScriptError");
  REQUIRE(visipilot::to_string(ErrorCode::InvalidArgument) == "InvalidArgument");
}

TEST_CASE("errors: k_all_error_codes is complete and maps to unique names", "[core][errors]")
{
  REQUIRE(visipilot::k_all_error_codes.size() == 12U);

  std::array<std::string_view, visipilot::k_all_error_codes.size()> names{};
  for (std::size_t index = 0; index < visipilot::k_all_error_codes.size(); ++index)
  {
    CAPTURE(visipilot::k_all_error_codes[index]);
    names[index] = visipilot::to_string(visipilot::k_all_error_codes[index]);
    REQUIRE_FALSE(names[index].empty());
  }

  // 名称唯一，才能作为 CLI 的 JSON 字段值使用。
  for (std::size_t left = 0; left < names.size(); ++left)
  {
    for (std::size_t right = left + 1; right < names.size(); ++right)
    {
      REQUIRE(names[left] != names[right]);
    }
  }
}

TEST_CASE("errors: out-of-range enum values degrade to Unknown", "[core][errors]")
{
  REQUIRE(visipilot::to_string(static_cast<ErrorCode>(999)) == "Unknown");
  REQUIRE(visipilot::to_string(static_cast<ErrorCode>(-1)) == "Unknown");
}

TEST_CASE("errors: FindFailed carries all find diagnostics", "[core][errors]")
{
  const FindFailed failure{"C:/images/button.png", 0.42, 1500, Rect{0, 0, 1920, 1080}};

  REQUIRE(failure.pattern_path() == "C:/images/button.png");
  REQUIRE(failure.score() == 0.42);
  REQUIRE(failure.elapsed_ms() == 1500);
  REQUIRE(failure.search_rect() == Rect{0, 0, 1920, 1080});

  const std::string_view message{failure.what()};
  REQUIRE_FALSE(message.empty());
  REQUIRE(message ==
          "FindFailed: pattern 'C:/images/button.png' not found (score=0.420, elapsed_ms=1500, "
          "search_rect=(0, 0, 1920, 1080))");
}

TEST_CASE("errors: FindFailed keeps degenerate inputs readable", "[core][errors]")
{
  const FindFailed failure{"", 0.0, 0, Rect{}};

  REQUIRE(failure.pattern_path().empty());
  REQUIRE(failure.score() == 0.0);
  REQUIRE(failure.elapsed_ms() == 0);
  REQUIRE(failure.search_rect().empty());
  REQUIRE(std::string_view{failure.what()} ==
          "FindFailed: pattern '' not found (score=0.000, elapsed_ms=0, search_rect=(0, 0, 0, 0))");
}

TEST_CASE("errors: FindFailed is catchable and keeps its message after copying", "[core][errors]")
{
  bool caught_runtime_error = false;
  try
  {
    throw FindFailed{"x.png", 0.5, 10, Rect{1, 2, 3, 4}};
  }
  catch (const std::runtime_error& error)
  {
    caught_runtime_error = true;
    REQUIRE(std::string_view{error.what()}.find("x.png") != std::string_view::npos);
  }
  REQUIRE(caught_runtime_error);

  bool caught_std_exception = false;
  try
  {
    throw FindFailed{"y.png", 0.5, 10, Rect{}};
  }
  catch (const std::exception& error)
  {
    caught_std_exception = true;
    REQUIRE(error.what() != nullptr);
  }
  REQUIRE(caught_std_exception);

  // 消息在构造时生成，拷贝出来的异常对象看到的是同一条消息。
  const FindFailed original{"z.png", 0.75, 0, Rect{}};
  const FindFailed copy = original;
  REQUIRE(std::string_view{copy.what()} == std::string_view{original.what()});
  REQUIRE(copy.pattern_path() == "z.png");
  REQUIRE(copy.score() == 0.75);
  REQUIRE(copy.elapsed_ms() == 0);
  REQUIRE(copy.search_rect().empty());
}
