/**
 * @file  examples.h
 * @brief 内置示例脚本：CLI/IDE/文档共用的稳定清单与导出。
 */

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "core/result.h"

namespace visipilot
{

struct ExampleScript
{
  std::string id;
  std::string title;
  std::string description;
  std::string filename;
};

[[nodiscard]] const std::vector<ExampleScript>& example_scripts();

/// 示例源码；未知 id 返回空串。
[[nodiscard]] std::string example_source(std::string_view id);

/// 把单个示例写入 `directory`（自动创建目录）。
[[nodiscard]] Result<void> write_example(const std::filesystem::path& directory,
                                         std::string_view id);

/// 写入全部示例并返回写出的文件路径（相对 directory 的文件名）。
[[nodiscard]] Result<std::vector<std::filesystem::path>> write_all_examples(
    const std::filesystem::path& directory);

} // namespace visipilot
