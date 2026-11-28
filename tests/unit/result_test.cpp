/**
 * @file  result_test.cpp
 * @brief Step 2：Result<T> / Result<void> 的值路径、错误路径与移动语义。
 *
 * 覆盖重点：has_value/operator bool、value/error 的错侧访问（std::bad_variant_access）、
 * value_or 的左值与右值两条路径、移动之后源对象的状态、Result<void> 特化，以及
 * VISIPILOT_TRY 的成功与错误传播。
 */

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

#include "core/errors.h"
#include "core/result.h"

using visipilot::Error;
using visipilot::ErrorCode;
using visipilot::Result;

namespace
{

static_assert(!std::is_default_constructible_v<Result<int>>);
static_assert(std::is_copy_constructible_v<Result<int>>);
static_assert(std::is_move_constructible_v<Result<int>>);
static_assert(std::is_copy_assignable_v<Result<int>>);
static_assert(std::is_move_assignable_v<Result<int>>);
static_assert(std::is_nothrow_move_constructible_v<Result<int>>);
static_assert(!std::is_copy_constructible_v<Result<std::unique_ptr<int>>>);
static_assert(std::is_default_constructible_v<Result<void>>);
static_assert(std::is_same_v<Result<int>::value_type, int>);
static_assert(std::is_same_v<Result<void>::value_type, void>);

/**
 * @brief VISIPILOT_TRY 的示例：成功时自增，失败时原样返回错误。
 * @param input 上游结果。
 * @return 自增后的值或上游错误。
 */
Result<int> increment(Result<int> input)
{
  VISIPILOT_TRY(auto value, std::move(input));
  return value + 1;
}

/**
 * @brief VISIPILOT_TRY 作用于非平凡类型：成功时追加感叹号。
 * @param input 上游结果。
 * @return 追加后的字符串或上游错误。
 */
Result<std::string> exclaim(Result<std::string> input)
{
  VISIPILOT_TRY(auto text, std::move(input));
  return text + "!";
}

/**
 * @brief Result<void> 的错误传播写法（VISIPILOT_TRY 不适用于 void）。
 * @param input 上游结果。
 * @return 上游成功或上游错误。
 */
Result<void> require_ok(Result<void> input)
{
  if (!input)
  {
    return std::move(input).error();
  }
  return {};
}

} // namespace

TEST_CASE("result: value path", "[core][result]")
{
  const Result<int> result{42};

  REQUIRE(result.has_value());
  REQUIRE(static_cast<bool>(result));
  REQUIRE(result.value() == 42);
  REQUIRE(result.value_or(7) == 42);
  REQUIRE_THROWS_AS(result.error(), std::bad_variant_access);
}

TEST_CASE("result: error path", "[core][result]")
{
  const Result<int> result{Error{ErrorCode::NotFound, "no match in region"}};

  REQUIRE_FALSE(result.has_value());
  REQUIRE_FALSE(static_cast<bool>(result));
  REQUIRE(result.error().code == ErrorCode::NotFound);
  REQUIRE(result.error().detail == "no match in region");
  REQUIRE(result.error() == Error{ErrorCode::NotFound, "no match in region"});
  REQUIRE_THROWS_AS(result.value(), std::bad_variant_access);
  REQUIRE(result.value_or(7) == 7);
}

TEST_CASE("result: Error compares every field", "[core][result]")
{
  REQUIRE(Error{ErrorCode::Timeout, "wait"} == Error{ErrorCode::Timeout, "wait"});
  // 先比 code，不同即短路
  REQUIRE(Error{ErrorCode::Timeout, "wait"} != Error{ErrorCode::NotFound, "wait"});
  // code 相同再比 detail
  REQUIRE(Error{ErrorCode::Timeout, "wait"} != Error{ErrorCode::Timeout, "abort"});
}

TEST_CASE("result: copy keeps both sides intact", "[core][result]")
{
  const Result<std::string> original{"hello"};
  const Result<std::string> copy = original;

  REQUIRE(copy.has_value());
  REQUIRE(copy.value() == "hello");
  REQUIRE(original.value() == "hello");

  const Result<std::string> failed{Error{ErrorCode::Timeout, "wait timed out"}};
  const Result<std::string> failed_copy = failed;

  REQUIRE_FALSE(failed_copy.has_value());
  REQUIRE(failed_copy.error() == failed.error());
}

TEST_CASE("result: moving leaves the source valid but moved-from", "[core][result]")
{
  Result<std::string> source{"moved"};
  const Result<std::string> destination = std::move(source);

  REQUIRE(destination.has_value());
  REQUIRE(destination.value() == "moved");

  // std::variant 的移动构造保持索引不变：源仍是"成功"分支，但值已被移走，
  // 因此只能依赖 has_value()，不能依赖具体内容。
  REQUIRE(source.has_value());
  REQUIRE_THROWS_AS(source.error(), std::bad_variant_access);
}

TEST_CASE("result: assignment in both directions", "[core][result]")
{
  const Result<int> error_source{Error{ErrorCode::Timeout, "slow"}};
  Result<int> copy_target{1};
  copy_target = error_source;

  REQUIRE_FALSE(copy_target.has_value());
  REQUIRE(copy_target.error().code == ErrorCode::Timeout);

  Result<int> move_target{2};
  Result<int> move_source{Error{ErrorCode::CaptureFailed, "secure desktop"}};
  move_target = std::move(move_source);

  REQUIRE_FALSE(move_target.has_value());
  REQUIRE(move_target.error().code == ErrorCode::CaptureFailed);
  REQUIRE_FALSE(move_source.has_value()); // 索引不变，仍是错误分支
  REQUIRE(move_source.error().code == ErrorCode::CaptureFailed);
}

TEST_CASE("result<void>: success and failure", "[core][result]")
{
  const Result<void> ok;
  REQUIRE(ok.has_value());
  REQUIRE(static_cast<bool>(ok));
  REQUIRE_NOTHROW(ok.value());
  REQUIRE_THROWS_AS(ok.error(), std::bad_variant_access);

  const Result<void> failed{Error{ErrorCode::CaptureFailed, "secure desktop"}};
  REQUIRE_FALSE(failed.has_value());
  REQUIRE_FALSE(static_cast<bool>(failed));
  REQUIRE(failed.error().code == ErrorCode::CaptureFailed);
  REQUIRE(failed.error().detail == "secure desktop");
  REQUIRE_THROWS_AS(failed.value(), std::bad_variant_access);
}

TEST_CASE("result<void>: copy, move and assignment", "[core][result]")
{
  const Result<void> failed{Error{ErrorCode::PermissionDenied, "denied"}};
  const Result<void> copy = failed;
  REQUIRE_FALSE(copy.has_value());
  REQUIRE(copy.error() == failed.error());

  Result<void> success;
  success = failed;
  REQUIRE_FALSE(success.has_value());
  success = Result<void>{};
  REQUIRE(success.has_value());

  Result<void> move_source{Error{ErrorCode::ScriptError, "boom"}};
  Result<void> move_target;
  move_target = std::move(move_source);
  REQUIRE_FALSE(move_target.has_value());
  REQUIRE(move_target.error().code == ErrorCode::ScriptError);
  REQUIRE_FALSE(move_source.has_value());
  REQUIRE(move_source.error().code == ErrorCode::ScriptError);
}

TEST_CASE("result: value_or on lvalues and rvalues", "[core][result]")
{
  // 左值版本：有值取自身，无值取回退。
  Result<std::string> with_value{"abc"};
  REQUIRE(with_value.value_or(std::string{"fallback"}) == "abc");

  Result<std::string> with_error{Error{ErrorCode::NotFound, "missing"}};
  REQUIRE(with_error.value_or(std::string{"fallback"}) == "fallback");

  // 右值版本：有值时把值移出，无值时取回退。
  Result<std::string> movable{"abc"};
  REQUIRE(std::move(movable).value_or(std::string{"fallback"}) == "abc");

  Result<std::string> movable_error{Error{ErrorCode::NotFound, "missing"}};
  REQUIRE(std::move(movable_error).value_or(std::string{"fallback"}) == "fallback");
}

TEST_CASE("result: value_or rejects non-copyable payloads on lvalues", "[core][result]")
{
  // 左值重载要求 T 可拷贝；unique_ptr 只能走右值重载（编译期约束，这里只做静态断言）。
  static_assert(!std::is_copy_constructible_v<Result<std::unique_ptr<int>>>);
  static_assert(std::is_move_constructible_v<Result<std::unique_ptr<int>>>);
}

TEST_CASE("result: move-only payloads", "[core][result]")
{
  Result<std::unique_ptr<int>> holder{std::make_unique<int>(7)};
  REQUIRE(holder.has_value());
  REQUIRE(*holder.value() == 7);

  Result<std::unique_ptr<int>> moved = std::move(holder);
  REQUIRE(moved.has_value());
  REQUIRE(*moved.value() == 7);

  // 右值 value_or 走移动分支
  const std::unique_ptr<int> extracted = std::move(moved).value_or(nullptr);
  REQUIRE(extracted != nullptr);
  REQUIRE(*extracted == 7);

  // 右值 value_or 走回退分支
  Result<std::unique_ptr<int>> empty{Error{ErrorCode::TemplateInvalid, "broken png"}};
  const std::unique_ptr<int> fallback = std::move(empty).value_or(nullptr);
  REQUIRE(fallback == nullptr);
}

TEST_CASE("result: VISIPILOT_TRY propagates values and errors", "[core][result]")
{
  REQUIRE(increment(Result<int>{1}).value() == 2);

  const Result<int> int_error = increment(Result<int>{Error{ErrorCode::Timeout, "slow"}});
  REQUIRE_FALSE(int_error.has_value());
  REQUIRE(int_error.error().code == ErrorCode::Timeout);
  REQUIRE(int_error.error().detail == "slow");

  const Result<std::string> text = exclaim(Result<std::string>{"hi"});
  REQUIRE(text.has_value());
  REQUIRE(text.value() == "hi!");

  const Result<std::string> text_error =
      exclaim(Result<std::string>{Error{ErrorCode::ScriptError, "boom"}});
  REQUIRE_FALSE(text_error.has_value());
  REQUIRE(text_error.error().code == ErrorCode::ScriptError);

  REQUIRE(require_ok(Result<void>{}).has_value());

  const Result<void> void_error = require_ok(Result<void>{Error{ErrorCode::InputBlocked, "uipi"}});
  REQUIRE_FALSE(void_error.has_value());
  REQUIRE(void_error.error().code == ErrorCode::InputBlocked);
  REQUIRE(void_error.error().detail == "uipi");
}
