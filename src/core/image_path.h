/**
 * @file  image_path.h
 * @brief 有序的图片搜索路径（对应上游 SikuliX 的 ImagePath 设置）。
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace visipilot
{

/**
 * @brief 有序、去重的图片搜索目录列表。
 *
 * 语义与上游一致：`resolve("x.png")` 依次尝试脚本所在目录 → 列表顺序 → 当前工作目录。
 * Windows 上目录名大小写不敏感（去重与 remove 都按大小写不敏感比较）；
 * 目录允许暂时不存在（记录一条 warning，稍后仍按列表顺序参与解析）。
 *
 * @par 线程安全
 * 本身不加锁；resolve() 期间只读 entries_，但会向 warnings_ 追加诊断信息。
 *
 * @par 当前工作目录
 * add()/remove() 用绝对化后的路径判重，resolve() 用当前工作目录展开相对目录；
 * 因此三者都要求进程的当前工作目录可用（否则抛 std::filesystem::filesystem_error）。
 */
class ImagePath
{
public:
  /**
   * @brief 追加一个搜索目录（保持插入顺序）。
   *
   * - 空路径：忽略并记录 warning；
   * - 与已有目录等价（Windows 大小写不敏感、路径规范化后相同）：静默忽略；
   * - 目录此刻不存在：仍然加入列表，并记录一条 warning，便于诊断"图片找不到"。
   *
   * @param directory 搜索目录，可为相对或绝对路径。
   */
  void add(const std::filesystem::path& directory);

  /**
   * @brief 移除与 directory 等价的搜索目录。
   * @return 确实移除了条目时返回 true。
   */
  [[nodiscard]] bool remove(const std::filesystem::path& directory);

  /**
   * @brief 清空搜索目录列表（不清空 warnings）。
   */
  void clear() noexcept;

  /**
   * @brief 当前搜索目录，保持插入顺序。
   */
  [[nodiscard]] const std::vector<std::filesystem::path>& entries() const noexcept;

  /**
   * @brief 按搜索顺序把文件名解析为绝对路径。
   *
   * 顺序：script_dir（非空时）→ entries() 顺序 → 当前工作目录。
   * 返回的路径一定是绝对路径（相对目录按当前工作目录展开并做词法规范化）。
   *
   * 以下情况返回 nullopt 并记录 warning：
   * - filename 为空；
   * - filename 规范化后以 `..` 开头（会逃逸出候选目录）。
   *
   * 文件名本身可以是绝对路径：此时直接校验该文件是否存在，不搜索列表。
   * 找不到文件时只返回 nullopt，不记录 warning（避免循环里刷屏）。
   *
   * @param filename   图片文件名，UTF-8；可含子目录，例如 "sub/button.png"。
   * @param script_dir 脚本所在目录，优先于 ImagePath 列表；为空表示不提供。
   * @return 匹配到的文件绝对路径；未找到或输入非法时为 nullopt。
   * @throws std::filesystem::filesystem_error 仅当进程当前工作目录不可用时。
   */
  [[nodiscard]] std::optional<std::filesystem::path>
  resolve(std::string_view filename, const std::filesystem::path& script_dir = {}) const;

  /**
   * @brief 目前为止记录的诊断信息（英文，供日志展示；核心不返回本地化句子）。
   */
  [[nodiscard]] const std::vector<std::string>& warnings() const noexcept;

  /**
   * @brief 清空 warnings。
   */
  void clear_warnings();

private:
  std::vector<std::filesystem::path> entries_;
  mutable std::vector<std::string> warnings_;
};

} // namespace visipilot
