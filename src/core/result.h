/**
 * @file  result.h
 * @brief `Result<T>`：`std::variant<T, Error>` 的薄封装，用于"预期失败"的返回通道。
 *
 * 设计取舍：
 * - 不用异常表达预期失败（截图失败、输入被拦、模板损坏都是运行时的正常分支）；
 *   唯一保留的异常语义是 `FindFailed`（见 core/errors.h），因为脚本需要能 catch 它；
 * - 只是 variant 的薄封装：不引入自己的状态机、不做隐式日志、不吞错误；
 * - 取值接口在"访问错的那一侧"时抛出 `std::bad_variant_access`（来自 std::get），
 *   这是调用方的契约违反，属于编程错误，不是可恢复的运行时失败。
 *
 * 用法：
 * @code
 * Result<int> parse();
 *
 * Result<int> twice()
 * {
 *   VISIPILOT_TRY(auto value, parse());  // 出错时自动 return Result<int>{error}
 *   return value * 2;
 * }
 * @endcode
 */
#pragma once

#include <concepts>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

#include "core/errors.h"

namespace visipilot
{

/**
 * @brief 错误载体：错误码 + 面向开发者/日志的补充说明。
 *
 * `detail` 只是技术细节（路径、errno、Win32 错误码文本），不是面向终端用户的句子；
 * 需要用户可读文本时由 IDE 依据 `code` 本地化。
 */
struct Error
{
  ErrorCode code{ErrorCode::NotInitialized};
  std::string detail;

  bool operator==(const Error&) const = default;
};

/**
 * @brief 携带 T 或 Error 的返回类型（`std::variant<T, Error>` 的薄封装）。
 * @tparam T 成功时的值类型；不可为 `Error`。
 */
template <class T> class Result
{
  static_assert(!std::is_same_v<T, Error>, "Result<Error> is ambiguous: return Error directly");

public:
  using value_type = T;

  /**
   * @brief 用成功值构造。
   * @param value 成功值（移动入内）。
   */
  Result(T value) : storage_(std::in_place_index<0>, std::move(value))
  {
  }

  /**
   * @brief 用错误构造。
   * @param error 错误（移动入内）。
   */
  Result(Error error) : storage_(std::in_place_index<1>, std::move(error))
  {
  }

  Result(const Result&) = default;
  Result(Result&&) = default;
  Result& operator=(const Result&) = default;
  Result& operator=(Result&&) = default;
  ~Result() = default;

  /**
   * @brief 是否持有成功值。
   * @return 持有 T 时返回 true。
   */
  [[nodiscard]] bool has_value() const noexcept
  {
    return storage_.index() == 0U;
  }

  /// @brief 同 has_value()，便于 `if (auto r = f())`。
  explicit operator bool() const noexcept
  {
    return has_value();
  }

  /**
   * @brief 访问成功值。
   * @return 成功值的引用；持有 Error 时抛出 std::bad_variant_access。
   */
  [[nodiscard]] T& value() &
  {
    return std::get<0>(storage_);
  }

  /// @brief 访问成功值（const 左值）。
  [[nodiscard]] const T& value() const&
  {
    return std::get<0>(storage_);
  }

  /// @brief 取出成功值（右值，移动语义）。
  [[nodiscard]] T&& value() &&
  {
    return std::move(std::get<0>(storage_));
  }

  /**
   * @brief 访问错误。
   * @return 错误的引用；持有 T 时抛出 std::bad_variant_access。
   */
  [[nodiscard]] Error& error() &
  {
    return std::get<1>(storage_);
  }

  /// @brief 访问错误（const 左值）。
  [[nodiscard]] const Error& error() const&
  {
    return std::get<1>(storage_);
  }

  /// @brief 取出错误（右值，移动语义）。
  [[nodiscard]] Error&& error() &&
  {
    return std::move(std::get<1>(storage_));
  }

  /**
   * @brief 有值则返回它，否则返回给定回退值。
   *
   * 刻意不做成 `template <class U> value_or(U&&)`：那会为每个可转换的实参类型生成一份
   * 实例（`int`、`double`、`const char*`…），代码膨胀，而且每份实例的两个分支都必须
   * 各自被测到才不计入未覆盖。这里统一要求先转成 T，一个 `Result<T>` 只有一份实例。
   *
   * @param fallback 回退值（按值传入，有值时也只是一次可被省略的构造）。
   * @return T 的副本（左值版本）；要求 T 可拷贝。
   */
  [[nodiscard]] T value_or(T fallback) const&
    requires std::copy_constructible<T>
  {
    if (has_value())
    {
      return value();
    }
    return fallback;
  }

  /**
   * @brief 有值则移出它，否则返回给定回退值。
   * @param fallback 回退值。
   * @return 移出的值或回退值（右值版本）；要求 T 可移动。
   */
  [[nodiscard]] T value_or(T fallback) &&
    requires std::move_constructible<T>
  {
    if (has_value())
    {
      return std::move(*this).value();
    }
    return fallback;
  }

private:
  std::variant<T, Error> storage_;
};

/**
 * @brief 无返回值的 `Result`：只区分"成功"与"某个错误码"。
 *
 * 与 `Result<T>` 同样采用 variant 语义，`value()` 在失败时抛出 std::bad_variant_access。
 * 不提供 `value_or()`——对 void 而言没有有意义的回退值。
 */
template <> class Result<void>
{
public:
  using value_type = void;

  /// @brief 构造成功结果。
  Result() = default;

  /**
   * @brief 用错误构造。
   * @param error 错误（移动入内）。
   */
  Result(Error error) : storage_(std::in_place_index<1>, std::move(error))
  {
  }

  Result(const Result&) = default;
  Result(Result&&) = default;
  Result& operator=(const Result&) = default;
  Result& operator=(Result&&) = default;
  ~Result() = default;

  /**
   * @brief 是否成功。
   * @return 未持有 Error 时返回 true。
   */
  [[nodiscard]] bool has_value() const noexcept
  {
    return storage_.index() == 0U;
  }

  /// @brief 同 has_value()，便于 `if (auto r = f())`。
  explicit operator bool() const noexcept
  {
    return has_value();
  }

  /**
   * @brief 确认成功；失败时抛出 std::bad_variant_access。
   */
  void value() const
  {
    (void)std::get<0>(storage_);
  }

  /**
   * @brief 访问错误。
   * @return 错误的引用；成功时抛出 std::bad_variant_access。
   */
  [[nodiscard]] Error& error() &
  {
    return std::get<1>(storage_);
  }

  /// @brief 访问错误（const 左值）。
  [[nodiscard]] const Error& error() const&
  {
    return std::get<1>(storage_);
  }

  /// @brief 取出错误（右值，移动语义）。
  [[nodiscard]] Error&& error() &&
  {
    return std::move(std::get<1>(storage_));
  }

private:
  std::variant<std::monostate, Error> storage_{};
};

} // namespace visipilot

/**
 * @brief 让 `Result` 提前返回错误的语法糖。
 *
 * 展开为两条语句：先求值并检查 has_value()，失败就 `return` 该错误，成功则把值赋给
 * 第一个参数（可以写成 `auto name` 声明新变量）。不生成 goto，也不依赖可读性差的
 * 逗号表达式；代价是必须单独成句：
 *
 * @code
 * Result<int> parse();
 *
 * Result<int> twice()
 * {
 *   VISIPILOT_TRY(auto value, parse());
 *   return value * 2;
 * }
 * @endcode
 *
 * 约束：
 * - 所在函数必须返回某个 `Result<...>`（错误按 `Result(Error)` 隐式构造）；
 * - 只适用于 `Result<T>`（T 非 void），`Result<void>` 请直接用 `if (!r) return r;`；
 * - 一行只写一次（内部用 `__LINE__` 生成唯一临时变量名）；
 * - 不要写成 `if (cond) VISIPILOT_TRY(...)`——宏展开的第二条语句会逃出 if 的作用域。
 */
#define VISIPILOT_DETAIL_JOIN(prefix, suffix) VISIPILOT_DETAIL_JOIN_IMPL(prefix, suffix)
#define VISIPILOT_DETAIL_JOIN_IMPL(prefix, suffix) prefix##suffix

#define VISIPILOT_TRY(declaration, expression)                                                        \
  auto VISIPILOT_DETAIL_JOIN(visipilot_try_result_, __LINE__) = (expression);                            \
  if (!VISIPILOT_DETAIL_JOIN(visipilot_try_result_, __LINE__).has_value())                               \
  {                                                                                                \
    return std::move(VISIPILOT_DETAIL_JOIN(visipilot_try_result_, __LINE__)).error();                    \
  }                                                                                                \
  declaration = std::move(VISIPILOT_DETAIL_JOIN(visipilot_try_result_, __LINE__)).value()
