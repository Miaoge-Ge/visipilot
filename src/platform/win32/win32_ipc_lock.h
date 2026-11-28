/**
 * @file  win32_ipc_lock.h
 * @brief `IpcLock` 的 Win32 实现：命名互斥体 `Local\VisiPilotScreen`。
 *
 * 为什么用命名互斥体而不是文件锁/共享内存：互斥体是内核对象，进程崩溃时内核自动把
 * 它标成"被放弃"（`WAIT_ABANDONED`），下一个等待者立刻拿到锁并**知道**上一个持有者
 * 没走正常释放路径；文件锁在进程被杀时会留下需要人工清理的残留，正好是最不该在
 * 无人值守场景里出现的行为。
 *
 * 名字里的 `Local\`（而不是 `Global\`）是**有意的**：互斥体只在当前登录会话内可见。
 * IDE/CLI/Python 是同一会话里的不同进程，共享这一把锁；而另一个用户的会话（或
 * RDP 会话）操作的是另一块桌面，跟他们互斥没有意义，`Global\` 还要求额外权限。
 *
 * 语义与 `IpcLock` 契约（platform/backend.h）的对应关系：
 * - **构造不创建**：构造函数不碰 Win32，`CreateMutexW` 推迟到第一次 `lock()`。这样
 *   `create_platform()` 可以在无桌面/无用户会话的环境里构造出完整三件套（工厂测试
 *   就是这么用的），也不会因为"进程里没人点自动化"而占用一个内核对象；
 * - **懒创建 + 无限等待**：`lock()` 先确保句柄存在（`CreateMutexW(nullptr, FALSE,
 *   kMutexName)` 打开或创建同名互斥体），再 `WaitForSingleObject(INFINITE)`。接口没有
 *   超时参数，跨进程串行化的语义就是"等到轮到我"；
 * - **可重复 lock/unlock（同一实例）**：Win32 互斥体按线程递归计数，同一线程连续
 *   `lock()` 两次要求 `unlock()` 两次才真正放开。本类不做自己的计数，直接让系统计数
 *   成为唯一事实来源；
 * - **析构只关句柄**：析构**不**调用 `ReleaseMutex`。互斥体所有权属于线程而不是句柄，
 *   替别的线程"释放"只可能得到 `ERROR_NOT_OWNER`；而在自己的线程上释放别人正在等的
 *   锁更是破坏互斥。正常路径由 `unlock()`（或 `ScopedIpcLock` 析构）释放，本对象的
 *   析构只 `CloseHandle`。若持有锁的线程在解锁前销毁对象/退出，内核把锁标成 abandoned，
 *   等待方仍能前进并被通知"上一次没有正常收尾"。
 *
 * 失败映射（沿用架构 §8，只有两个错误码，便于调用方分支）：
 * - `CreateMutexW` 失败 → `PermissionDenied`（最常见：名字被别的安全描述符占用）；
 * - `WaitForSingleObject` 失败 → `InputBlocked`（拿不到跨进程串行化，继续注入就可能
 *   与另一个进程交叠点击，所以按"输入被阻止"上报，detail 带 Win32 错误码）；
 * - `unlock()` 在未创建句柄或当前线程不持有时 → `InputBlocked`，detail 指明原因。
 *
 * 为什么等待失败映射成 `InputBlocked` 而不是 `NotInitialized`：`NotInitialized` 在
 * 本项目的约定里专指"引擎/后端没起来"，而这里后端是好的、只是这一次没能拿到屏幕的
 * 独占权；把它记成输入侧失败，CLI 的提示才会指向"另一个 VisiPilot 客户端正在操作"。
 *
 * 线程约定：与 `platform/backend.h` 一致，一个实例只由**一个**线程使用；`lock()` 与
 * `unlock()` 必须配对在**同一线程**（Win32 互斥体所有权按线程计）。`AutomationActor`
 * 在工作线程内构造/析构 `ScopedIpcLock`，满足这一条。
 */
#pragma once

#include "core/result.h"
#include "platform/backend.h"

namespace visipilot::platform::win32
{

/**
 * @brief `IpcLock` 的 Win32 命名互斥体实现。
 *
 * 典型用法（等价于 `AutomationActor` 内部的动作段包装）：
 * @code
 * Win32IpcLock lock;
 * {
 *   platform::ScopedIpcLock guard{lock};
 *   if (!guard.locked())
 *   {
 *     return guard.status();  // PermissionDenied / InputBlocked
 *   }
 *   // 捕获 + 动作
 * }
 * @endcode
 */
class Win32IpcLock final : public IpcLock
{
public:
  /**
   * @brief 互斥体名：`Local\` = 当前登录会话内可见（跨进程、不跨会话）。
   *
   * 公开出来是为了让诊断日志与测试能引用同一个字符串，避免两处手写字面量漂移。
   */
  static constexpr wchar_t kMutexName[] = L"Local\\VisiPilotScreen";

  /// @brief 构造不做任何 Win32 调用；句柄在第一次 `lock()` 时懒创建。
  Win32IpcLock() noexcept = default;

  Win32IpcLock(const Win32IpcLock&) = delete;
  Win32IpcLock& operator=(const Win32IpcLock&) = delete;

  /// @brief 只关闭句柄，不调用 `ReleaseMutex`（见文件头注释）。
  ~Win32IpcLock() override;

  /**
   * @brief 获取互斥体（必要时先创建/打开）。
   *
   * 成功后本线程持有互斥体，直到成对调用 `unlock()`。上一次持有者异常退出时
   * `WaitForSingleObject` 返回 `WAIT_ABANDONED`，本实现把它当作**成功**：锁已经
   * 归我们所有，只是上一轮没有正常收尾。
   *
   * @return 成功为空；`CreateMutexW` 失败返回 `PermissionDenied`；
   *         `WaitForSingleObject` 失败返回 `InputBlocked`。失败时句柄保留，可重试。
   */
  Result<void> lock() override;

  /**
   * @brief 释放互斥体（递归计数减一）。
   *
   * @return 成功为空；句柄尚未创建（从未 `lock()`）或当前线程不持有（重复 unlock、
   *         跨线程 unlock）时返回 `InputBlocked`，detail 指明是哪一种。
   */
  Result<void> unlock() override;

private:
  /**
   * @brief 互斥体句柄的 RAII 包装。
   *
   * 成员是 `void*` 而不是 `HANDLE`：公开头文件**不包含 `<windows.h>`**（与
   * `win32_screen.h` 的约定一致），因此把窄依赖留在 .cpp 里。析构定义在 .cpp，
   * 那里才看得到 `CloseHandle`。
   */
  struct HandleGuard
  {
    void* handle = nullptr;

    HandleGuard() noexcept = default;
    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;
    ~HandleGuard();
  };

  HandleGuard handle_;
};

} // namespace visipilot::platform::win32
