/**
 * @file  cli_app.h
 * @brief `visipilot` 命令行解析与子命令实现（Step 12）。
 *
 * 这里只暴露进程入口与一个便于单测的重载：`run_cli(int, char**)` 从真实命令行取
 * UTF-8 参数后转交第二个重载；测试把构造好的参数（**不含程序名**）和输出流直接交给
 * 第二个重载，因此不需要重定向 `std::cout` / `std::cerr`，也不会碰真实桌面。
 *
 * 退出码契约（docs/03-architecture.md §8、docs/07-implementation-plan.md Step 12）：
 * - 0：成功；
 * - 1：未找到 / 等待超时 / 运行期失败（捕获、输入、OCR 不可用等）；
 * - 2：用法、参数、IO（含模板/源图读不到或解码失败）。
 *
 * 所有面向脚本的输出都走传入的 `out`，诊断信息走 `err`；`--json` 时失败也以 JSON
 * 写到 `out`。错误码字符串取自 `visipilot::to_string(ErrorCode)`，保持稳定。
 */

#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace visipilot::cli
{

/**
 * @brief 真实进程入口：解析 `argv` 并执行一个子命令。
 *
 * Windows 上通过 CLI11 的 `GetCommandLineW` 转换重建 UTF-8 参数（避免 ANSI 代码页
 * 破坏中文路径）；其他平台按原样使用 `argv`。
 *
 * @param argc 参数个数（含程序名）。
 * @param argv 参数数组（含程序名）。
 * @return 进程退出码，见文件头。
 */
int run_cli(int argc, char** argv);

/**
 * @brief 可测试入口：直接给出一组 UTF-8 参数并指定输出流。
 *
 * @param arguments 参数列表，**不含程序名**（例如 `{"find", "--image", "x.png"}`）。
 * @param out       标准输出（成功结果、`--json` 失败对象）。
 * @param err       标准错误（文本模式的诊断信息）。
 * @return 进程退出码，见文件头。
 */
int run_cli(const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err);

} // namespace visipilot::cli
