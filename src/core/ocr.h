/**
 * @file  ocr.h
 * @brief 行级 OCR：Tesseract 会话（`TessBaseAPI`）封装 + 一行文本的结果类型。
 *
 * 范围（docs/02-scope.md §5、docs/07-implementation-plan.md Step 10）：
 * - v1 只做**行级**识别；词级坐标、正则、金额变体放 v1.5，故本文件没有 `words()`；
 * - 识别结果统一为 `TextLine{Rect, text, confidence}`，坐标是**输入图像像素坐标**
 *   （与 `Image::mat()` 同尺度，不做 DPI 换算——调用方裁剪时自己加偏移）。
 *
 * 线程模型（docs/03-architecture.md §6 "OCR 句柄池"）：
 * - 一个 `OcrEngine` 恰好持有一个 Tesseract 会话；`TessBaseAPI` 不是线程安全的，
 *   也**不可跨线程共享**。并发识别请每线程一个 `OcrEngine`（或由上层句柄池
 *   串行分配），本类内部不加锁——加锁只会把竞争藏起来，并不能让 Tesseract 变安全；
 * - `initialize()` 与 `lines()` 互斥：不要在识别进行中重初始化；
 * - 构造/析构是廉价的（构造不加载模型），真正的开销在 `initialize()`。
 *
 * 失败语义：预期失败走 `Result`：
 * - 未初始化调用 `lines()` → `NotInitialized`；
 * - 空图像 → `InvalidArgument`；
 * - tessdata 目录/模型缺失、`TessBaseAPI::Init` 失败 → `OcrUnavailable`（detail 带
 *   路径与语言，能区分"目录不存在"与"缺哪个 .traineddata"）。
 *
 * 生命周期：本类不可拷贝、不可移动（Tesseract 会话与线程/资源绑定，移动只会让
 * 所有权更难追踪；需要转移请用 `std::unique_ptr<OcrEngine>`）。
 */
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/geometry.h"
#include "core/image.h"
#include "core/result.h"

namespace visipilot
{

/**
 * @brief 一行识别结果。
 */
struct TextLine
{
  Rect rect;               ///< 行包围盒（输入图像像素坐标；宽高恒为正）
  std::string text;        ///< UTF-8 文本，首尾 ASCII 空白已 trim；保证非空
  double confidence = 0.0; ///< 行平均置信度 0–100（Tesseract 口径）；未知时为 0

  bool operator==(const TextLine&) const = default;
};

/**
 * @brief 一个 Tesseract 会话：`initialize()` 一次，`lines()` 多次。
 */
class OcrEngine
{
public:
  /// @brief 构造空会话（未初始化，不加载任何模型）。
  OcrEngine();

  /// @brief 结束会话并释放 Tesseract 资源。
  ~OcrEngine();

  OcrEngine(const OcrEngine&) = delete;
  OcrEngine& operator=(const OcrEngine&) = delete;
  OcrEngine(OcrEngine&&) = delete;
  OcrEngine& operator=(OcrEngine&&) = delete;

  /**
   * @brief 初始化（或重初始化）Tesseract 会话。
   *
   * 参数归一化：
   * - `data_dir` 为空时使用构建期宏 `VISIPILOT_DEFAULT_TESSDATA_DIR`
   *   （未定义则为 `OcrUnavailable`）；
   * - `languages` 为空时默认 `"eng"`；其余按 Tesseract 语法用 `'+'` 连接，
   *   如 `"chi_sim+eng"`。空语言段（`"eng+"`）属于调用方错误 → `InvalidArgument`。
   *
   * 校验顺序：目录存在 → 是目录 → 每个 `<lang>.traineddata` 存在 → `Init()`。
   * 这样"语言名写错"在 Init 之前就能返回 `OcrUnavailable`，detail 里直接给出缺失的
   * 文件名，而不是只有 Tesseract 打印到 stderr 的一行日志。
   *
   * 重初始化语义（docs/07 Step 10 未规定，这里选择"失败不改变旧状态"）：
   * 先在**新的** `TessBaseAPI` 上完成 `Init()`，成功后才 `End()` 旧会话并接管新会话；
   * 校验或 `Init()` 失败时旧会话原封不动，`initialized()`/`languages()`/后续
   * `lines()` 仍按旧的可用会话工作。代价是重初始化期间短暂存在两个会话（模型内存
   * 峰值翻倍），换来调用方不需要"重初始化失败就重建引擎"的恢复逻辑。
   *
   * @param data_dir  tessdata 目录（为空则用 `VISIPILOT_DEFAULT_TESSDATA_DIR`）。
   * @param languages 语言列表（为空则 `"eng"`）。
   * @return 成功返回空 `Result<void>`；失败返回 `OcrUnavailable` / `InvalidArgument`。
   */
  Result<void> initialize(const std::filesystem::path& data_dir, std::string languages);

  /**
   * @brief 识别一张图像的全部文本行（按 y、再按 x 升序）。
   *
   * 实现：BGR/BGRA 统一转 RGB → `SetImage`（拷贝像素，无临时文件）→ `Recognize`
   * → `GetIterator()` 按 `RIL_TEXTLINE` 遍历。空文本行（Tesseract 偶尔产出纯空白）
   * 被丢弃；返回空 vector 表示"图里没有可识别的文本"，不是错误。
   *
   * @param image 输入图像（BGR `CV_8UC3` 或 BGRA `CV_8UC4`，alpha 被丢弃）。
   * @return 文本行列表；未初始化 → `NotInitialized`；空图 → `InvalidArgument`；
   *         识别失败 → `OcrUnavailable`。
   */
  Result<std::vector<TextLine>> lines(const Image& image);

  /// @brief 是否已经成功初始化（失败的重初始化不会改变本值）。
  [[nodiscard]] bool initialized() const noexcept;

  /// @brief 当前生效的语言列表（未初始化时为空字符串）。
  [[nodiscard]] const std::string& languages() const noexcept;

private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace visipilot
