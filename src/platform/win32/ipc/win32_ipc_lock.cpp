/**
 * @file  win32_ipc_lock.cpp
 * @brief `Win32IpcLock` 的实现：命名互斥体的懒创建、阻塞等待、释放与错误翻译。
 *
 * Win32 细节集中在这里，公开头文件保持平台无关（不含 `<windows.h>`）。错误翻译沿用
 * win32_screen.cpp 的格式（`<API> failed (Win32 error N)`），便于日志统一检索。
 */

// 与 win32_screen.cpp 相同：min/max 宏会破坏 geometry.h 的 std::min/std::max，且
// 只需要内核对象相关的声明。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "platform/win32/ipc/win32_ipc_lock.h"

#include <string>

namespace visipilot::platform::win32
{
namespace
{

/// 把 Win32 错误码拼进 `Error::detail`（构造 detail 时不再调用 Win32，避免覆盖错误码）。
std::string win32_error_detail(const char* what, DWORD code)
{
  return std::string{what} + " failed (Win32 error " + std::to_string(code) + ")";
}

} // namespace

Win32IpcLock::HandleGuard::~HandleGuard()
{
  if (handle != nullptr)
  {
    // 只关句柄，不 ReleaseMutex：所有权属于线程，释放在 unlock() 里成对完成。
    (void)::CloseHandle(static_cast<HANDLE>(handle));
  }
}

Win32IpcLock::~Win32IpcLock() = default;

Result<void> Win32IpcLock::lock()
{
  // 懒创建：第一次 lock() 才碰 Win32。CreateMutexW 在名字已存在时只是"打开"，
  // bInitialOwner = FALSE 表示创建者不自动持有——所有权统一由下面的等待获得，
  // 这样"创建"与"获取"只有一条路径，测试也就能用两个实例覆盖真正的互斥。
  if (handle_.handle == nullptr)
  {
    const HANDLE created = ::CreateMutexW(nullptr, FALSE, kMutexName);
    if (created == nullptr)
    {
      return Error{ErrorCode::PermissionDenied,
                   win32_error_detail("CreateMutexW", ::GetLastError())};
    }
    handle_.handle = created;
  }

  const DWORD wait_result = ::WaitForSingleObject(static_cast<HANDLE>(handle_.handle), INFINITE);
  if (wait_result == WAIT_OBJECT_0 || wait_result == WAIT_ABANDONED)
  {
    // WAIT_ABANDONED：上一个持有者没解锁就退出了。锁现在归本线程，不是失败；
    // 是否要提示"上一轮异常退出"属于上层策略，本层不制造额外错误码。
    return {};
  }

  if (wait_result == WAIT_FAILED)
  {
    return Error{ErrorCode::InputBlocked,
                 win32_error_detail("WaitForSingleObject", ::GetLastError())};
  }

  // INFINITE 下只可能是 WAIT_TIMEOUT 一类意外返回值；报出来，不静默继续。
  return Error{ErrorCode::InputBlocked,
               "WaitForSingleObject returned unexpected value " +
                   std::to_string(static_cast<unsigned long>(wait_result))};
}

Result<void> Win32IpcLock::unlock()
{
  if (handle_.handle == nullptr)
  {
    // 从未 lock() 就 unlock()：没有句柄可用，也不能替别人释放。
    return Error{ErrorCode::InputBlocked,
                 "unlock called before lock: mutex handle has not been created"};
  }

  if (::ReleaseMutex(static_cast<HANDLE>(handle_.handle)) == FALSE)
  {
    // 典型是 ERROR_NOT_OWNER：当前线程不持有（重复 unlock，或在另一个线程 unlock）。
    return Error{ErrorCode::InputBlocked, win32_error_detail("ReleaseMutex", ::GetLastError())};
  }

  return {};
}

} // namespace visipilot::platform::win32
