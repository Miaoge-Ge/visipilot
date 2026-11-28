/**
 * @file  factory.h
 * @brief 后端工厂：按 `VISIPILOT_BACKEND` 组装 `Platform` 三件套。
 *
 * 为什么 `create_platform()` 声明在独立头文件而不是 backend.h：backend.h 只描述
 * "平台能力是什么"（纯虚接口 + 值类型，供 core 引用），工厂回答"本进程用哪套实现"，
 * 属于组装层。Step 6/7 落地 win32 实现时只改 factory.cpp，不动接口头。
 *
 * v1 的取值：
 * - `fake`  → platform/fake/fake_backend.h 的三件套（不触碰真实桌面，CI/单测默认）；
 * - 未设置、空串或 `win32` → Win32 三件套（屏幕/输入/命名互斥体）；
 * - 其他任何取值 → `ErrorCode::InvalidArgument`（明确 detail，不静默回退）。
 *
 * 刻意不做的事：不读 `--backend` 参数、不做进程级缓存、不回退到 fake。回退会让
 * "在 CI 上假通过、在真实桌面静默不动"同时发生，是最难查的一类 bug；调用方（CLI 的
 * 隐藏参数）负责把用户意图翻译成环境变量。
 */
#pragma once

#include <string_view>

#include "platform/backend.h"

namespace visipilot::platform
{

/// 选择后端的环变量名。
inline constexpr std::string_view kBackendEnvVar = "VISIPILOT_BACKEND";

/// `VISIPILOT_BACKEND` 的假后端取值。
inline constexpr std::string_view kFakeBackendName = "fake";

/**
 * @brief 按 `VISIPILOT_BACKEND` 创建平台对象。
 *
 * 每次调用都重新读环境变量（不缓存）：测试需要在同一进程内切换取值。
 *
 * @return 成功时返回三项均非空的 `Platform`；取值未知时返回
 *         `ErrorCode::InvalidArgument`（detail 回显原值）。本函数不抛异常、不返回半成品。
 */
[[nodiscard]] Result<Platform> create_platform();

} // namespace visipilot::platform
