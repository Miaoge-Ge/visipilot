/**
 * @file  png_dpi.h
 * @brief 手工解析 / 写入 PNG 的 `pHYs` chunk（图像 DPI 元数据）。
 *
 * 为什么不用第三方 PNG 库：本模块只需要读写一个 9 字节的元数据 chunk，引 libpng 会把
 * 像素编解码责任也拽进来。这里只做"找 pHYs / 在 IHDR 后插 pHYs"；像素编解码仍交给
 * OpenCV，CRC32 用本文件的 256 项查表实现。
 *
 * 语义约定：
 * - `pHYs` 的 unit 必须为 1（米）才认为携带 DPI；unit=0（未知单位）按"没有 DPI"
 *   处理，返回 nullopt；
 * - 没有 pHYs（或结构非法/文件读不到）返回 nullopt；调用方用 `kDefaultDpi=96` 兜底；
 * - 多个 pHYs：PNG 规范不允许重复，这里不纠错，**取第一个出现的**并立即返回
 *   （见 png_dpi.cpp 注释）；
 * - `read_dpi` 只校验 chunk 结构，不校验 CRC：它只负责定位元数据，像素/文件完整性
 *   由 `cv::imread` 的完整解码路径负责。
 *
 * 命名空间统一为 `visipilot::png`，`Image` 通过 `png::read_dpi / png::write_with_dpi`
 * 使用，不与其他模块的 png 符号混在一起。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include <opencv2/core.hpp>

#include "core/result.h"

namespace visipilot::png
{

/**
 * @brief 从 PNG 文件中读取 DPI（pHYs chunk）。
 *
 * @param path PNG 文件路径。
 * @return 成功时返回 DPI；文件打不开、不是 PNG、无 pHYs、unit 不为 1、ppu 为 0 或
 *         换算结果 <= 0 时返回 nullopt。
 */
[[nodiscard]] std::optional<int> read_dpi(const std::filesystem::path& path);

/**
 * @brief 从内存中的 PNG 字节流读取 DPI，语义与文件版本一致。
 *
 * 单独暴露字节版本便于测试构造非法/截断/重复 chunk 的输入，也避免调用方为了解析
 * 元数据先把文件读两遍。
 *
 * @param png 完整的 PNG 字节流（从 8 字节签名开始）。
 * @return 解析出的 DPI；结构非法或无 pHYs 时返回 nullopt。
 */
[[nodiscard]] std::optional<int> read_dpi(std::span<const std::uint8_t> png);

/**
 * @brief 编码图像为 PNG 并写入带 pHYs 的 DPI 元数据。
 *
 * pHYs 被插入在 IHDR chunk 之后（PNG 规范要求 IHDR 是第一个 chunk），
 * ppu = round(dpi / 0.0254)，unit = 1。
 *
 * @param path  目标文件路径；父目录必须已存在。
 * @param image 待编码图像（BGR/BGRA 等 OpenCV 支持的 8 位/16 位布局）。
 * @param dpi   目标 DPI，范围 (0, 1000000]。
 * @return 成功返回空 Result；空图像或 DPI 越界返回 `InvalidArgument`，
 *         PNG 字节流非法/编码失败返回 `ImageDecodeFailed`，写文件失败返回
 *         `PermissionDenied`。
 */
[[nodiscard]] Result<void> write_with_dpi(const std::filesystem::path& path, const cv::Mat& image,
                                          int dpi);

namespace detail
{

/**
 * @brief 在已编码 PNG 的 IHDR 之后插入 pHYs chunk（供 write_with_dpi 与测试复用）。
 *
 * @param png 完整 PNG 字节流；必须以 13 字节的 IHDR 开头。
 * @param dpi 目标 DPI。
 * @return 插入后的新字节流；DPI 越界返回 `InvalidArgument`，字节流不是合法 PNG
 *         （坏签名 / 没有 IHDR / IHDR 长度不对）返回 `ImageDecodeFailed`。
 */
[[nodiscard]] Result<std::vector<std::uint8_t>> insert_phys_chunk(std::vector<std::uint8_t> png,
                                                                  int dpi);

} // namespace detail

} // namespace visipilot::png
