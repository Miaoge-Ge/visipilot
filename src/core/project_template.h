/**
 * @file  project_template.h
 * @brief 项目脚手架：内置模板、manifest 与目录创建。
 *
 * 一个 VisiPilot 项目就是一个目录：`main.py`、图片、`visipilot.json` 和说明文件。
 * 模板只创建初始文件，不依赖 IDE/CLI，便于 `visipilot init` 和 IDE 新建项目复用。
 */

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "core/result.h"

namespace visipilot
{

struct ProjectTemplate
{
  std::string id;
  std::string title;
  std::string description;
};

/// Resolve the default UTF-8 display name, including relative and trailing-slash paths.
[[nodiscard]] std::string default_project_name(const std::filesystem::path& directory);

/// 内置模板（稳定顺序，CLI/IDE 直接展示）。
[[nodiscard]] const std::vector<ProjectTemplate>& project_templates();

/**
 * @brief 创建项目目录与初始文件。
 *
 * @param directory   目标目录；已存在且非空时返回 `InvalidArgument`，不覆盖用户文件。
 * @param name        项目名；空时使用目录名。
 * @param template_id 模板 id；未知时返回 `InvalidArgument`。
 * @return 成功为空；IO 失败返回 `PermissionDenied`/`InvalidArgument`。
 */
[[nodiscard]] Result<void> create_project(const std::filesystem::path& directory,
                                          std::string_view name, std::string_view template_id);

} // namespace visipilot
