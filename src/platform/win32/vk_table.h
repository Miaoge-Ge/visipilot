/**
 * @file  vk_table.h
 * @brief 键名 → 虚拟键码（VK）的静态键表，以及 VK → 扫描码的系统查询。
 *
 * 为什么是手写静态数组而不是解析 `winuser.h`：键名要覆盖的是**脚本/配置里能写的名字**
 * （`Ctrl`、`F12`、`PageUp`、`;`），与头文件里的宏名并不是一一对应——宏名有 `VK_`
 * 前缀、别名（`VK_PRIOR`/`VK_PAGEDOWN` 一类）、还会随 SDK 版本增减。解析头文件会把
 * 构建绑死在 SDK 的预处理结果上，且 MinGW 与 MSVC 的 `winuser.h` 文本并不相同。静态
 * 数组让键表成为**代码里唯一的事实来源**，大小、别名、是否修饰键都能被单元测试断言。
 *
 * 与 docs/07-implementation-plan.md Step 7 的 `data/keys.csv`（`name,vk,scan,is_modifier`）
 * 相比，这里少了 `scan` 列：扫描码统一走 `MapVirtualKeyW`（`scan_from_vk`），不落表——
 * 扫描码是键盘布局的函数，抄进表里只会在换布局时变成过期数据。
 *
 * 键名规则：
 * - ASCII 大小写不敏感（`Ctrl`/`CTRL`/`ctrl` 等价），其余字节逐字节比较；
 * - 不做空白裁剪：`" Ctrl"`、`"Ctrl "` 都是未知键名。组合键的分词由调用方负责；
 * - 只收**单一物理键**的名字。`!`、`@` 这类需要 Shift 才能打出的字符不在表内：把
 *   `!` 映射成 `VK_1` 会静默送出 `1`，映射成 `Shift+1` 又会让组合键自己注入修饰键，
 *   两种做法都会骗过调用方，所以宁可在解析阶段报 `InvalidArgument`。
 */
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

// 只在本项目自己的头里收紧 windows.h：`WIN32_LEAN_AND_MEAN` 去掉 OLE/RPC 等无关声明，
// `NOMINMAX` 保住 `std::min/max`。两处都判断守卫，避免与调用方的定义冲突。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace visipilot::platform
{

/**
 * @brief 键表的一行：键名、虚拟键码、是否为修饰键。
 *
 * `modifier` 决定组合键解析时的顺序（修饰键先按、主键最后）以及"多主键"判据。它与
 * `vk` 冗余但**不**由 `vk` 推导：`VK_LWIN` 是修饰键，而将来若要支持 `LWin` 作为
 * 普通可观察键（长按开始菜单）时，同一 VK 的语义会由使用场景而不是 VK 值决定。
 */
struct VkEntry
{
  std::string_view name; ///< 规范键名，全小写 ASCII；别名各占一行。
  WORD vk = 0;           ///< Win32 虚拟键码。
  bool modifier = false; ///< true 表示 Ctrl/Shift/Alt/Win 一类修饰键。

  bool operator==(const VkEntry&) const = default;
};

/**
 * @brief 按键名查表（ASCII 大小写不敏感）。
 * @param name 键名，例如 `"Ctrl"`、`"f12"`、`";"`。
 * @return 命中时返回整行（含 vk 与 modifier）；未命中返回 `std::nullopt`。
 */
[[nodiscard]] std::optional<VkEntry> vk_entry_from_name(std::string_view name) noexcept;

/**
 * @brief 按键名查虚拟键码，`vk_entry_from_name` 的薄封装。
 * @param name 键名（大小写不敏感）。
 * @return 命中时返回虚拟键码；未命中返回 `std::nullopt`。
 */
[[nodiscard]] std::optional<WORD> vk_from_name(std::string_view name) noexcept;

/**
 * @brief 虚拟键码 → 扫描码（`MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)`）。
 *
 * 扫描码在 `SendInput` 里是可选的：`wVk` 已经足够让系统合成按键。但带上扫描码后，
 * 用原始扫描码判键的软件（部分游戏、远程桌面、DirectInput）才能识别；这也是架构 §11
 * "组合键走 VK+扫描码"的落点。
 *
 * @param vk 虚拟键码；0 与系统不认识的取值都视为失败。
 * @return 扫描码；查询失败（`MapVirtualKeyW` 返回 0）时返回 `std::nullopt`。
 */
[[nodiscard]] std::optional<WORD> scan_from_vk(WORD vk) noexcept;

/**
 * @brief 该 VK 是否属于"扩展键"，注入时要带 `KEYEVENTF_EXTENDEDKEY`。
 *
 * 方向键、Home/End/PageUp/PageDown/Insert/Delete 与右 Ctrl/右 Alt 和 Win 键在键盘上
 * 由 `E0` 前缀区分；不带扩展标志送出的 `VK_LEFT` 在消息里看起来正常，但原始扫描码
 * 会退化成小键盘 4，记事本/浏览器这类按扫描码处理的程序会走错分支。
 *
 * @param vk 虚拟键码。
 * @return 需要扩展标志时返回 true。
 */
[[nodiscard]] bool vk_needs_extended_flag(WORD vk) noexcept;

/**
 * @brief 整张键表（只读），供测试断言大小、唯一性与别名覆盖。
 * @return 键表视图，生命周期同进程。
 */
[[nodiscard]] std::span<const VkEntry> vk_table() noexcept;

} // namespace visipilot::platform
