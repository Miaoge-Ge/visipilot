/**
 * @file  factory.cpp
 * @brief `create_platform()` 的实现：按 `VISIPILOT_BACKEND` 组装 fake 或 win32 三件套。
 *
 * 取值规则（Step 8 接线后）：
 * - `fake`  → platform/fake/fake_backend.h 的三件套，不触碰真实桌面；
 * - `win32` → Win32ScreenBackend + Win32InputSink + Win32IpcLock；
 * - 未设置（或空串；Windows CRT 把空值当作删除变量）→ 同 `win32`：真实后端是
 *   CLI/IDE 的默认行为，正常使用不应要求用户先设置环境变量；
 * - 其他任何取值（拼错、大小写不符、带空格）→ `InvalidArgument`，detail 里带上
 *   实际取值与允许值。**绝不**静默回退到 fake 或 win32：回退会让"在 CI 上假通过、
 *   在真实桌面静默不动"同时发生，是最难查的一类 bug。
 *
 * 三个 Win32 对象的构造函数都不做 Win32 调用（`Win32IpcLock` 的互斥体在第一次
 * `lock()` 时才创建），因此即使在无桌面/无用户会话的环境里，工厂也能给出完整三件套
 * 供测试断言类型；真正的系统调用留到第一次动作。
 */

#include "platform/factory.h"

#include <cstddef>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "platform/fake/fake_backend.h"
#include "platform/win32/input/win32_input.h"
#include "platform/win32/ipc/win32_ipc_lock.h"
#include "platform/win32/capture/win32_screen.h"

namespace visipilot::platform
{
namespace
{

/**
 * @brief `VISIPILOT_BACKEND` 的真实后端取值。
 *
 * 只放在 .cpp：`fake` 的名字是 Step 5 公开的契约（factory.h 的 `kFakeBackendName`），
 * 而 `win32` 是 Step 8 才接上的实现细节，暂时没有必要扩大公开常量面；测试用字面量
 * `"win32"`，与文档保持一致。
 */
constexpr std::string_view kWin32BackendName = "win32";

/**
 * @brief 读取环境变量。
 *
 * MSVC 把 `getenv` 标记为不安全（C4996），在 `/W4 /WX` 下是错误，因此走 `_dupenv_s`；
 * 其他平台用 `std::getenv`。两者都从 CRT 环境读取，与测试里的 `_putenv_s` 一致。
 *
 * @param name 变量名（非空、以 NUL 结尾）。
 * @return 变量存在时返回其值（可为空串）；不存在时返回 std::nullopt。
 */
std::optional<std::string> read_env(const char* name)
{
#if defined(_MSC_VER)
  char* raw = nullptr;
  std::size_t size = 0;
  if (_dupenv_s(&raw, &size, name) != 0 || raw == nullptr)
  {
    return std::nullopt;
  }
  std::string value{raw};
  std::free(raw);
  return value;
#else
  const char* raw = std::getenv(name);
  if (raw == nullptr)
  {
    return std::nullopt;
  }
  return std::string{raw};
#endif
}

/// 组装 fake 三件套（记录型，不触碰真实桌面）。
Platform make_fake_platform()
{
  Platform platform;
  platform.screen = std::make_unique<FakeScreenBackend>();
  platform.input = std::make_unique<FakeInputSink>();
  platform.lock = std::make_unique<FakeIpcLock>();
  return platform;
}

/// 组装 Win32 三件套（构造函数不触发系统调用，见文件头）。
Platform make_win32_platform()
{
  Platform platform;
  platform.screen = std::make_unique<win32::Win32ScreenBackend>();
  platform.input = std::make_unique<Win32InputSink>();
  platform.lock = std::make_unique<win32::Win32IpcLock>();
  return platform;
}

/// 未知取值的诊断文本：带上实际取值，调用方/日志不必再去读环境变量。
std::string unknown_backend_detail(std::string_view value)
{
  return "unknown VISIPILOT_BACKEND value '" + std::string{value} +
         "': expected 'fake' or 'win32' (unset selects 'win32')";
}

} // namespace

Result<Platform> create_platform()
{
  const std::optional<std::string> requested = read_env(kBackendEnvVar.data());

  // 未设置与"设置为空串"合并成一个判断：Windows 的 `_putenv_s(name, "")` 直接删除变量，
  // 进程内无法制造"变量存在但值为空"的状态；把两种呈现收敛到同一个 `empty()`，语义
  // （默认 win32）不变，也少了一条永远走不到的分支。
  const std::string_view backend =
      requested.has_value() ? std::string_view{*requested} : std::string_view{};

  if (backend.empty() || backend == kWin32BackendName)
  {
    return make_win32_platform();
  }

  if (backend == kFakeBackendName)
  {
    return make_fake_platform();
  }

  return Error{ErrorCode::InvalidArgument, unknown_backend_detail(backend)};
}

} // namespace visipilot::platform
