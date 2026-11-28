/**
 * @file  paths.h
 * @brief 配置、日志、tessdata 与 Python 运行时的本地路径解析。
 *
 * 所有函数都只做路径拼接与（只读的）环境变量查询，**不创建任何目录**，
 * 也不会因为文件不存在而失败：调用方需要时自己 create_directories。
 */

#pragma once

#include <filesystem>

namespace visipilot
{

/**
 * @brief 用户配置目录。
 *
 * 优先 `%APPDATA%\VisiPilot`；`APPDATA` 缺失时回退到 `%USERPROFILE%\.visipilot\appdata`，
 * `USERPROFILE` 也缺失时回退到 `%HOMEDRIVE%%HOMEPATH%\.visipilot\appdata`，
 * 最后回退到临时目录下的 `visipilot\.visipilot\appdata`（保证返回绝对路径）。
 */
[[nodiscard]] std::filesystem::path app_data_dir();

/**
 * @brief 日志/缓存目录：`%LOCALAPPDATA%\VisiPilot`。
 *
 * 回退链与 app_data_dir() 相同，只是最后一级目录名为 `.visipilot\local`。
 */
[[nodiscard]] std::filesystem::path local_data_dir();

/**
 * @brief 日志目录：local_data_dir() / "logs"（docs/03-architecture.md §9）。
 *
 * 目录是否已存在由 log::init() 负责创建，本函数只做拼接。
 */
[[nodiscard]] std::filesystem::path log_dir();

/**
 * @brief Tesseract 语言数据目录。
 *
 * `VISIPILOT_TESSDATA` 环境变量优先（安装包可用它指向随包 tessdata，例如
 * `<安装目录>\share\visipilot\tessdata`）；否则为 local_data_dir() / "tessdata"。
 */
[[nodiscard]] std::filesystem::path tessdata_dir();

/**
 * @brief 随包 Python 目录。
 *
 * `VISIPILOT_PYTHON_DIR` 环境变量优先；否则为安装目录（可执行文件所在目录）/ "python"，
 * 对应 docs/03-architecture.md §10 的安装布局。
 */
[[nodiscard]] std::filesystem::path python_dir();

} // namespace visipilot
