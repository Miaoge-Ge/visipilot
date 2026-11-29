/**
 * @file  project.h
 * @brief `.vpt` / `.sikuli` 脚本目录：脚本基目录 + 图片解析（复用 `ImagePath` 的搜索顺序）。
 *
 * `.sikuli` 目录就是上游的"脚本 + 图片"单元：脚本文件与它引用的 PNG 放在同一个目录里，
 * 脚本里的 `find("ok.png")` 只写文件名，解析顺序固定为
 *
 *   1. 脚本目录（`.sikuli` 目录本身）——**最高优先级**，脚本自带的图不会被 ImagePath 里
 *      同名的图覆盖；
 *   2. `Settings::ImagePath` 列表（按用户配置的顺序）；
 *   3. 当前工作目录（命令行 `python run.py` 与 IDE 里表现一致）。
 *
 * 顺序与"拒绝 `..` 逃逸"都复用 `core/image_path.h` 的 `ImagePath::resolve`：那边已经
 * 有测试与警告通道，这里只负责"已知脚本目录"的一层包装，不重写查找逻辑。
 *
 * 本文件不做的事：不扫描目录内容、不管理脚本文件、不做 zip/`.skl` 打包（docs/02-scope.md
 * §2 C 永久裁）。`Project` 只是一个路径 + 解析器。
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "core/image.h"
#include "core/image_path.h"
#include "core/result.h"

namespace visipilot
{

/**
 * @brief 把图片文件名解析成已解码的 `Image`。
 *
 * 顺序：`base_dir`（脚本目录，可为空）→ `image_path` 条目 → 当前工作目录。
 *
 * @param base_dir   脚本目录（`.sikuli`）；空表示不提供。
 * @param image_name 图片文件名（UTF-8，可含子目录；也可直接是绝对路径）。
 * @param image_path 图片搜索路径（通常由 `Settings::image_path` 构造）。
 * @return 成功时返回解码后的图像；解析不到文件返回 `NotFound`；解码失败返回
 *         `ImageDecodeFailed`（detail 带文件名与解析到的路径）。
 */
[[nodiscard]] Result<Image> resolve_image(const std::filesystem::path& base_dir,
                                          std::string_view image_name, const ImagePath& image_path);

/// Resolve a regular script or the entry of a .vpt/.sikuli directory.
/// Both look for <directory stem>.py. Only .vpt also accepts main.py.
[[nodiscard]] Result<std::filesystem::path> resolve_script_entry(const std::filesystem::path& path);

/**
 * @brief 脚本目录（路径 + 图片解析器，支持 `.vpt` 和 `.sikuli`）。
 *
 * 构造不要求目录存在（脚本可能还没保存到磁盘），但 `open()` 会校验它确实是目录，供
 * CLI/IDE 打开项目时给出明确错误。
 */
class Project
{
public:
  /**
   * @brief 用脚本目录构造（不校验目录是否存在）。
   * @param script_dir 脚本目录（`.sikuli`）。
   * @param image_path 图片搜索路径（优先于当前工作目录、低于脚本目录）。
   */
  explicit Project(std::filesystem::path script_dir, ImagePath image_path = {});

  /**
   * @brief 打开一个项目目录并校验它是目录。
   * @param directory  脚本目录。
   * @param image_path 图片搜索路径。
   * @return 成功时返回 Project；`directory` 为空返回 `InvalidArgument`，不存在或不是
   *         目录返回 `NotFound`（detail 带路径）。
   */
  [[nodiscard]] static Result<Project> open(const std::filesystem::path& directory,
                                            ImagePath image_path = {});

  /// @brief 脚本目录（构造时原样保存，不绝对化）。
  [[nodiscard]] const std::filesystem::path& script_dir() const noexcept;

  /**
   * @brief 项目名：目录名的 stem（`foo.sikuli` → `foo`）。
   * @return UTF-8 名称；目录为空（或名称为空）时返回空串。
   */
  [[nodiscard]] std::string name() const;

  /// @brief 图片搜索路径。
  [[nodiscard]] const ImagePath& image_path() const noexcept;

  /**
   * @brief 按搜索顺序解析图片文件名。
   * @param image_name 文件名（UTF-8）。
   * @return 解析到的绝对路径；找不到返回 `std::nullopt`。
   */
  [[nodiscard]] std::optional<std::filesystem::path> resolve(std::string_view image_name) const;

  /**
   * @brief 解析并解码图片（`resolve` + `Image::from_file`）。
   * @param image_name 文件名（UTF-8）。
   * @return 图像或错误（`NotFound`/`ImageDecodeFailed`，见 `resolve_image`）。
   */
  [[nodiscard]] Result<Image> image(std::string_view image_name) const;

private:
  std::filesystem::path script_dir_;
  ImagePath image_path_;
};

} // namespace visipilot
