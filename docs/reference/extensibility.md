# VisiPilot 扩展架构

本版本不内置 OCR，也不加载第三方匹配算法；但核心层保留清晰的扩展边界，后续可以按 provider 插件接入，而不改动截图、匹配、输入和脚本层。

## 1. 当前边界

```text
Python / CLI / IDE
        │  统一 API：find / click / wait / capture / Settings
        ▼
Region / Screen（逻辑像素坐标、DPI 换算）
        │
        ▼
Finder（内置模板匹配）
        │  sqdiff / ccorr / ccoeff / gray / edge / chroma
        ▼
AutomationActor（串行、超时、可中止）
        │
        ▼
Win32 后端 / fake 后端
```

- `Finder` 只处理“模板图 → 匹配矩形”；算法枚举是内置模板匹配的**内部**选项，不承担 YOLO/语义检测。
- `ocr_provider.h` 只保留 `OcrProvider` 扩展说明；本版本没有 OCR 实现、Tesseract 依赖或 `tessdata`。
- `AutomationActor` 是唯一允许调用平台后端的线程；插件不得绕过它直接注入输入。

## 2. 目标匹配 provider

未来建议引入：

```cpp
struct MatchRequest {
    Image frame;
    Rect search_region;
    TargetSpec target;       // image / class / embedding / text
    double min_score;
    std::string options_json;
};

struct MatchCandidate {
    Rect rect;               // 逻辑像素
    double score;            // 0..1
    std::string label;
    Point target;
    std::string provider;
};

class IMatcher {
public:
    virtual ~IMatcher() = default;
    virtual std::string id() const = 0;
    virtual Capabilities capabilities() const = 0;
    virtual Result<void> configure(const json&) = 0;
    virtual Result<std::vector<MatchCandidate>> match(const MatchRequest&) = 0;
    virtual Result<void> warmup() = 0;
};
```

- 内置 `TemplateMatcher` 包装现有 `Finder`，保持 `sqdiff/ccorr/ccoeff/gray/edge/chroma` 行为不变。
- YOLO/ORB/embedding 作为独立 provider；上层用 `matcher="yolo"` 选择，不扩 `MatchAlgorithm` 枚举。
- `TargetSpec` 区分模板图、类别名、参考图特征，避免把“找相同像素”和“找同类对象”混为一谈。

## 3. OCR provider

```cpp
struct OcrRequest { Image image; Rect region; std::vector<std::string> languages; };
struct TextLine { Rect rect; std::string text; double confidence; };
class IOcrProvider {
public:
    virtual std::string id() const = 0;
    virtual Result<void> configure(const json&) = 0;
    virtual Result<std::vector<TextLine>> recognize(const OcrRequest&) = 0;
};
```

可接 Tesseract、RapidOCR、PaddleOCR、Windows OCR 或云 OCR；结果统一为逻辑像素行框。

## 4. 插件形态

### 进程内 C++ 插件

适合纯 C++/OpenCV 的可信插件。使用 **C ABI** 入口，避免跨编译器传 STL：

```cpp
extern "C" VISIPILOT_PLUGIN_EXPORT IMatcher* visipilot_create_matcher(const char* config);
```

### Sidecar 进程（推荐给 YOLO/OCR）

插件是独立进程，通过 stdin/stdout JSON 或命名管道通信：

- 崩溃/依赖隔离；
- 可使用 Python、ONNX Runtime、CUDA，不影响主程序 ABI；
- 模型常驻，避免每次调用重新加载；
- 可单独升级、单独分发模型与许可证。

## 5. 插件清单

```text
plugins/yolo/
  plugin.json
  bin/yolo-provider.exe
  models/yolov8n.onnx
```

```json
{
  "id": "yolo",
  "kind": "matcher",
  "abi": 1,
  "version": "0.1.0",
  "entry": "bin/yolo-provider.exe",
  "capabilities": ["class", "embedding"],
  "models": ["models/yolov8n.onnx"],
  "license": "AGPL-3.0"
}
```

发现路径：安装目录 `plugins/`、用户数据目录、`VISIPILOT_PLUGIN_PATH`；设置中启停、配置模型、健康检查。

## 6. 上层选择

- CLI：`--matcher template|yolo`、`--ocr rapidocr|paddle`
- Python：`find("x.png", matcher="yolo")`、`read_text(ocr="rapidocr")`
- IDE：下拉框内容来自 provider capability；目标类型随 provider 变化。

## 7. 约束

- 插件不得直接调用 `ScreenBackend`/`InputSink`；动作仍由 `AutomationActor` 串行执行。
- 每个 provider 单独定义性能预算；YOLO 不能用模板匹配的 100ms 门槛。
- 第三方 DLL 是任意代码执行；优先 sidecar + 签名/哈希 + 可选沙箱。
- 模型/权重许可证必须记录在插件清单和 `NOTICE`。

## 8. 本版本状态

- 未加载任何第三方匹配或 OCR 插件。
- `src/core/ocr_provider.h` 只有接口注释，不含实现。
- 模板匹配 `sqdiff/ccorr/ccoeff/gray/edge/chroma` 是当前唯一内置 matcher。
