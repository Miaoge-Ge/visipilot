/**
 * @file  file_io.h
 * @brief 原始字节的文件读写；Windows 下走宽字符 API，中文路径不依赖当前代码页。
 *
 * 为什么不用裸 `std::ifstream`/`std::ofstream`：MinGW 的窄字符文件 API 用当前 ANSI
 * 代码页解释路径，`C:\\截图\\按钮.png` 这类路径在非中文系统、或代码页切换后会打开
 * 失败。本模块在 Windows 上统一用 `CreateFileW`/`ReadFile`/`WriteFile`
 * （`std::filesystem::path::c_str()` 在 Windows 上是 `const wchar_t*`），其他平台
 * 退回 `std::ifstream`/`std::ofstream`。`<windows.h>` 只出现在 .cpp 里，头文件保持
 * 平台中立。
 *
 * 错误映射：
 * - `read_file_bytes`：路径不存在 → `NotFound`；权限/共享冲突 → `PermissionDenied`；
 *   其余 I/O 失败 → `ImageDecodeFailed`；
 * - `write_file_bytes`：所有失败（父目录不存在、目标是目录、权限、磁盘错误）→
 *   `PermissionDenied`，与 `png::write_with_dpi` 的既有契约一致。
 *
 * `Error::detail` 带 UTF-8 路径与 Win32 错误文本，便于日志定位；它只是技术细节，
 * 面向用户的本地化文本由调用方依据 `code` 生成。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

#include "core/result.h"

namespace visipilot
{

/**
 * @brief 读取整个文件为字节流。
 *
 * @param path 文件路径（可为中文/空格路径）。
 * @return 成功时返回文件内容（空文件返回空 vector）；失败时返回映射后的错误码。
 */
[[nodiscard]] Result<std::vector<std::uint8_t>> read_file_bytes(const std::filesystem::path& path);

/**
 * @brief 用给定字节流覆盖写文件（父目录必须已存在）。
 *
 * 目标已存在时截断重写；不会自动创建父目录（父目录缺失属于 `PermissionDenied`，
 * 由调用方决定是否先创建目录）。
 *
 * @param path  目标文件路径。
 * @param bytes 待写入的字节；可为空（生成 0 字节文件）。
 * @return 成功返回空 Result；失败返回 `PermissionDenied`。
 */
[[nodiscard]] Result<void> write_file_bytes(const std::filesystem::path& path,
                                            std::span<const std::uint8_t> bytes);

} // namespace visipilot
