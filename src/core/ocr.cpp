/**
 * @file  ocr.cpp
 * @brief `OcrEngine` 的实现。Tesseract 细节全部封在本文件（pimpl）。
 *
 * 为什么把 Tesseract 头文件只放在 .cpp：`baseapi.h` 会连带拉进 Leptonica 与
 * `publictypes.h` 的一大串宏，头文件保持干净；同时没有 Tesseract 的构建
 * （`VISIPILOT_HAS_TESSERACT` 未定义）也能编过本文件，只是 `initialize()` 恒返回
 * `OcrUnavailable`。
 *
 * 图像通道处理：Tesseract 5 的 `SetImage(raw, w, h, 3, step)` 只接受**逐像素 RGB**
 * （不是 OpenCV 的 BGR 内存序），所以 BGR→RGB、BGRA→RGB 都必须先转换。不写临时 PNG：
 * 本机的 Leptonica 没有 PNG 解码器，磁盘往返既慢又依赖可选组件。
 *
 * 行级 confidence：取 `ResultIterator::Confidence(RIL_TEXTLINE)`（该层级的平均置信度，
 * Tesseract 口径 0–100）。不用 `MeanTextConf()`：后者是**整页**平均，同一页里每行都会
 * 得到同一个分数，对"哪一行更可信"没有信息量；也没有 `GetConfidence` 这个 API，
 * v1 更不做词级。
 */
#include "core/ocr.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include <opencv2/imgproc.hpp>

#if defined(VISIPILOT_HAS_TESSERACT)
#include <tesseract/baseapi.h>
#include <tesseract/publictypes.h>
#include <tesseract/resultiterator.h>
#include <leptonica/allheaders.h>
#endif

namespace visipilot
{
#if defined(VISIPILOT_HAS_TESSERACT)
namespace
{

/// 构建期给定的默认 tessdata 目录；未定义时返回空路径。
[[nodiscard]] std::filesystem::path default_tessdata_dir()
{
#if defined(VISIPILOT_DEFAULT_TESSDATA_DIR)
  return std::filesystem::path{VISIPILOT_DEFAULT_TESSDATA_DIR};
#else
  return {};
#endif
}

/// 统一的错误 detail 前缀：路径 + 语言，便于直接贴进 issue 或日志。
[[nodiscard]] std::string describe(const std::filesystem::path& data_dir,
                                   const std::string& languages)
{
  return "data_dir='" + data_dir.string() + "', languages='" + languages + "'";
}

/// 按 Tesseract 的 `'+'` 语法拆分语言名；`"eng"` 与 `"chi_sim+eng"` 都支持。
[[nodiscard]] std::vector<std::string> split_languages(std::string_view languages)
{
  std::vector<std::string> tokens;
  std::size_t start = 0;
  while (start <= languages.size())
  {
    const std::size_t plus = languages.find('+', start);
    const std::size_t end = plus == std::string_view::npos ? languages.size() : plus;
    tokens.emplace_back(languages.substr(start, end - start));
    if (plus == std::string_view::npos)
    {
      break;
    }
    start = plus + 1;
  }
  return tokens;
}

/// 去掉首尾 ASCII 空白（Tesseract 的行文本常带尾部换行）；UTF-8 多字节内容不动。
[[nodiscard]] std::string trim_ascii(std::string_view text)
{
  const auto is_space = [](char value)
  {
    return value == ' ' || value == '\t' || value == '\n' || value == '\r' || value == '\f' ||
           value == '\v';
  };
  std::size_t begin = 0;
  while (begin < text.size() && is_space(text[begin]))
  {
    ++begin;
  }
  std::size_t end = text.size();
  while (end > begin && is_space(text[end - 1]))
  {
    --end;
  }
  return std::string{text.substr(begin, end - begin)};
}

} // namespace
#endif

/**
 * @brief 会话的实现细节：只有初始化成功后才持有 `TessBaseAPI`。
 */
class OcrEngine::Impl
{
public:
#if defined(VISIPILOT_HAS_TESSERACT)
  /// 当前生效的会话；nullptr 表示未初始化（或上次初始化失败且从未成功过）。
  std::unique_ptr<tesseract::TessBaseAPI> api_;
#endif
  bool initialized_ = false;
  /// 已生效的语言列表；与 `api_` 同步更新，失败的重初始化不改它。
  std::string languages_;
};

OcrEngine::OcrEngine() : impl_(std::make_unique<Impl>())
{
#if defined(VISIPILOT_HAS_TESSERACT)
  // Leptonica 缺少 PNG/TIFF 编解码时，Tesseract 会在 DebugPixa 里打印字体加载
  // 噪声；真正的失败已经通过 Result 返回，不需要它再写 stderr。
  ::setMsgSeverity(L_SEVERITY_NONE);
#endif
}

OcrEngine::~OcrEngine() = default;

Result<void> OcrEngine::initialize(const std::filesystem::path& data_dir, std::string languages)
{
#if defined(VISIPILOT_HAS_TESSERACT)
  // 1) 归一化入参：空目录用构建期默认值，空语言用 eng。
  const std::filesystem::path resolved_dir = data_dir.empty() ? default_tessdata_dir() : data_dir;
  if (languages.empty())
  {
    languages = "eng";
  }
#if !defined(VISIPILOT_DEFAULT_TESSDATA_DIR)
  // 没有构建期默认目录时，空 data_dir 只能报错；有宏时该分支在编译期消失，
  // 不留下永远走不到的运行时分支。
  if (resolved_dir.empty())
  {
    return Error{ErrorCode::OcrUnavailable, "no tessdata directory: pass data_dir or build with "
                                            "VISIPILOT_DEFAULT_TESSDATA_DIR"};
  }
#endif

  // 2) 目录体检（用 error_code 版本，不靠异常区分失败原因）。
  std::error_code error;
  if (!std::filesystem::exists(resolved_dir, error))
  {
    return Error{ErrorCode::OcrUnavailable,
                 "tessdata directory not found: " + describe(resolved_dir, languages)};
  }
  if (!std::filesystem::is_directory(resolved_dir, error))
  {
    return Error{ErrorCode::OcrUnavailable,
                 "tessdata path is not a directory: " + describe(resolved_dir, languages)};
  }

  // 3) 逐个语言检查模型文件：这是"模型缺失"与"目录不存在"的分界点。
  const std::vector<std::string> tokens = split_languages(languages);
  std::string missing_models;
  for (const std::string& language : tokens)
  {
    if (language.empty())
    {
      return Error{ErrorCode::InvalidArgument,
                   "empty language in list '" + languages + "' (expected e.g. 'eng+chi_sim')"};
    }
    const std::filesystem::path model = resolved_dir / (language + ".traineddata");
    if (!std::filesystem::is_regular_file(model, error))
    {
      if (!missing_models.empty())
      {
        missing_models += ", ";
      }
      missing_models += model.string();
    }
  }
  if (!missing_models.empty())
  {
    return Error{ErrorCode::OcrUnavailable, "missing language model(s): " + missing_models + " (" +
                                                describe(resolved_dir, languages) + ")"};
  }

  // 4) 在候选会话上 Init；成功后才替换旧会话（失败保留旧状态，见头文件注释）。
  auto candidate = std::make_unique<tesseract::TessBaseAPI>();
  const std::string native_dir = resolved_dir.string();
  const int init_code = candidate->Init(native_dir.c_str(), languages.c_str());
  if (init_code != 0)
  {
    // candidate 的析构函数会做 End()，这里不需要额外清理。
    return Error{ErrorCode::OcrUnavailable, "TessBaseAPI::Init failed with code " +
                                                std::to_string(init_code) + " (" +
                                                describe(resolved_dir, languages) + ")"};
  }
  if (impl_->api_ != nullptr)
  {
    impl_->api_->End();
  }
  impl_->api_ = std::move(candidate);
  impl_->initialized_ = true;
  impl_->languages_ = languages;
  return Result<void>{};
#else
  (void)data_dir;
  (void)languages;
  return Error{ErrorCode::OcrUnavailable,
               "built without Tesseract support (VISIPILOT_HAS_TESSERACT is not defined)"};
#endif
}

Result<std::vector<TextLine>> OcrEngine::lines(const Image& image)
{
  if (!impl_->initialized_)
  {
    return Error{ErrorCode::NotInitialized,
                 "OcrEngine::initialize() has not completed successfully"};
  }
#if defined(VISIPILOT_HAS_TESSERACT)
  const cv::Mat& source = image.mat();
  if (source.empty())
  {
    return Error{ErrorCode::InvalidArgument, "lines: image is empty"};
  }
  // Image 的不变量保证这里是 CV_8UC3（BGR）或 CV_8UC4（BGRA），因此只需要按通道数
  // 选择转换；不在这里重复校验类型（Image 的公开构造路径无法产生其他布局）。

  // Tesseract 要 RGB 逐像素；cvtColor 的输出连续，step 可安全作为 bytes_per_line。
  cv::Mat rgb;
  if (source.channels() == 4)
  {
    cv::cvtColor(source, rgb, cv::COLOR_BGRA2RGB);
  }
  else
  {
    cv::cvtColor(source, rgb, cv::COLOR_BGR2RGB);
  }

  tesseract::TessBaseAPI& api = *impl_->api_;
  // SetImage 会拷贝像素（thresholder 内部 pix 拷贝），rgb 生命周期覆盖到 Recognize 即可。
  api.SetImage(rgb.data, rgb.cols, rgb.rows, 3, static_cast<int>(rgb.step));
  if (api.Recognize(nullptr) < 0)
  {
    api.Clear();
    return Error{ErrorCode::OcrUnavailable, "Tesseract recognition failed for " +
                                                std::to_string(rgb.cols) + "x" +
                                                std::to_string(rgb.rows) + " image"};
  }

  std::vector<TextLine> collected;
  {
    // ResultIterator 持有指向会话内部 PAGE_RES 的指针：必须在 Clear()/End() 之前销毁。
    std::unique_ptr<tesseract::ResultIterator> iterator{api.GetIterator()};
    if (iterator != nullptr)
    {
      // 选 RIL_TEXTLINE（视觉上的单行）：RIL_PARA 会把多行段落合并成一条，
      // 与 docs/02-scope.md §5 的"行级"契约以及 findText 的"命中某一行"语义不符。
      do
      {
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;
        if (!iterator->BoundingBox(tesseract::RIL_TEXTLINE, &left, &top, &right, &bottom))
        {
          continue;
        }
        std::unique_ptr<char[]> raw_text{iterator->GetUTF8Text(tesseract::RIL_TEXTLINE)};
        if (raw_text == nullptr)
        {
          continue;
        }
        std::string text = trim_ascii(raw_text.get());
        if (text.empty())
        {
          continue;
        }
        TextLine line;
        line.rect = Rect{left, top, right - left, bottom - top};
        line.text = std::move(text);
        line.confidence = std::clamp(
            static_cast<double>(iterator->Confidence(tesseract::RIL_TEXTLINE)), 0.0, 100.0);
        collected.push_back(std::move(line));
      } while (iterator->Next(tesseract::RIL_TEXTLINE));
    }
  }
  // 主动丢弃本次的 PAGE_RES/阈值图，避免每次调用累积内存；下次 SetImage 也会重置。
  api.Clear();

  std::stable_sort(collected.begin(), collected.end(), [](const TextLine& lhs, const TextLine& rhs)
                   { return std::tie(lhs.rect.y, lhs.rect.x) < std::tie(rhs.rect.y, rhs.rect.x); });
  return collected;
#else
  (void)image;
  return Error{ErrorCode::OcrUnavailable,
               "built without Tesseract support (VISIPILOT_HAS_TESSERACT is not defined)"};
#endif
}

bool OcrEngine::initialized() const noexcept
{
  return impl_->initialized_;
}

const std::string& OcrEngine::languages() const noexcept
{
  return impl_->languages_;
}

} // namespace visipilot
