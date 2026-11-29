# VisiPilot 0.3.1

**Windows 原生视觉自动化 IDE —— C++20 + Qt 6，无需 JVM。**

[English](README.md) · [文档](docs/README.md) · [快速开始](docs/guides/quickstart.md) · [脚本语法](docs/guides/scripting.md) · [示例](examples/README.md) · [安装](docs/guides/install.md) · [迁移](docs/guides/migration.md) · [兼容性](docs/reference/compatibility.md) · [已知问题](docs/reference/known-issues.md) · [安全](SECURITY.md) · [许可证](LICENSE)

VisiPilot 把截屏、模板匹配、鼠标键盘自动化、全局热键和脚本编辑器整合为一个原生 Windows 应用。脚本就是普通 Python 3，直接使用你机器上的解释器运行。

## 截图并插入

先在 IDE 中打开脚本，把光标放在插图位置，再切到桌面或目标应用。展开右键菜单，按默认全局快捷键 `Alt+Shift+2`，拖过需要的菜单项并松开鼠标。0.3.1 在框选窗口打开前固定画面，预览和插入的 PNG 使用同一帧。按 `Esc` 可取消。通过 **工具 → 截图并插入** 启动时，IDE 会先隐藏。

从 0.3.0（含截图修复便携包）升级时，先保存脚本并退出旧 IDE，释放全局快捷键。将 0.3.1 解压到新目录后运行 `VisiPilot.exe`。用户级安装与回退步骤见[升级指南](docs/guides/migration.md)。[版本说明](docs/releases/0.3.1.md)

## 功能

- **截图与匹配** — GDI 捕获（DIB 零拷贝）、相似度阈值、`auto` / `sqdiff` / `ccorr` / `ccoeff`、多尺度搜索、`findAll`、逐屏 DPI 处理。
- **区域与屏幕** — `Screen`、`Region`、`Pattern`、`Match`、图片路径和 `.sikuli` 工程目录。
- **CLI** — `find`、`click`、`wait`、`capture`、`type`、`scroll`、`run`；支持文本/JSON 输出；文件源模式不需要桌面。
- **Python API** — `from visipilot import *`；可选两套命名（`native` snake_case、`compat` camelCase、或两者），通过 `VISIPILOT_API` / 偏好设置切换；runner 自动注入 `click()`、`type()`、`Key`，无需 `initialize()`。
- **IDE** — 内嵌截图、语法高亮、行号、文件浏览区、控制台、脚本运行、桌面匹配预览、全局热键、深浅主题、中英界面。
- **输入时序** — 移动延迟、按下保持时长、双击间隔、点击后延迟、按键保持/间隔、输入间隔、滚动延迟都可在设置、CLI 和偏好设置中调整。
- **可脚本化 CLI** — `--algorithm`、时序参数、`--json`、稳定退出码。
- **便携** — 包根 `VisiPilot.exe` 双击启动 IDE，无控制台黑框。

## 构建

要求：Windows 10/11 x64、CMake ≥ 3.25、Qt 6.8.3（MinGW 13.1）、Python 3.15 x64（绑定用），以及静态 OpenCV。

```powershell
# Qt 自带的 MinGW 13.1 和 Qt DLL 必须在 PATH 前面
$env:PATH = "$PWD\third_party\qt\Tools\mingw1310_64\bin;$PWD\third_party\qt\6.8.3\mingw_64\bin;$env:PATH"
$env:TEMP = "$PWD\build\tmp"; $env:TMP = $env:TEMP

cmake --preset mingw1310-debug
cmake --build build/mingw1310-debug --parallel 8
ctest --test-dir build/mingw1310-debug --output-on-failure
```

发布包：

```powershell
pwsh tools/package.ps1
```

## 快速开始

```powershell
# IDE（无控制台）
.\VisiPilot.exe

# CLI
.\bin\visipilot.exe version
.\bin\visipilot.exe find --image target.png --source screenshot.png --algorithm ccoeff
.\bin\visipilot.exe click --image target.png --click-hold-ms 60

# Python
python -m visipilot.runner script.py
```

```python
from visipilot import *

click("button.png", similar=0.9)
type("hello")
wait("done.png", timeout=5)
```

runner 会注入公开名字，所以脚本也可以只写：

```python
click("button.png")
type("hello")
```

## 设置

`Settings` 是 JSON 文件（IDE 偏好设置会写入），常用字段：

```json
{
  "MinSimilarity": 0.7,
  "MoveMouseDelay": 0.5,
  "ClickDelay": 0.0,
  "MouseMoveDelayMs": 250,
  "MouseClickHoldMs": 40,
  "MouseDoubleClickIntervalMs": 120,
  "MousePostClickDelayMs": 20,
  "KeyPressDurationMs": 30,
  "KeyIntervalMs": 20,
  "TextTypingIntervalMs": 10,
  "ScrollDelayMs": 50
}
```

旧的 `MoveMouseDelay` / `ClickDelay`（秒）仍可读取；存在毫秒字段时优先使用。IDE 中对应 **偏好设置 → 鼠标/键盘**。

## 仓库地图

| 位置 | 内容 |
|---|---|
| `src/core/`、`src/platform/` | 匹配、图像和设置；Win32 `capture/`、`input/` 和 `ipc/` 后端 |
| `src/ide/`、`src/launcher/` | Qt 编辑器、截图框选、脚本运行器和 Windows 启动器 |
| `src/cli/`、`src/py/`、`src/bench/` | 命令行、Python 绑定和性能基准 |
| `examples/`、`tests/` | 可运行脚本与回归测试，`tests/cli/` 集中收录命令行用例 |
| `docs/` | 使用指南、兼容性与故障参考、发布清单和版本说明 |
| `cmake/`、`tools/`、`.github/workflows/` | 构建配置、依赖/打包/校验工具、持续集成 |
| `third_party/`、`build/`、`dist/0.3.1/` | 本地依赖、构建输出和按版本存放的发布产物 |

[文档导航](docs/README.md) · [贡献指南](CONTRIBUTING.md)

## 包结构

```
VisiPilot.exe                 根启动器（GUI 子系统，无控制台）
bin/visipilot.exe             CLI
bin/visipilot-ide.exe         Qt IDE
visipilot/  sikuli.py  _visipilot.pyd   Python 绑定
LICENSE  NOTICE  CHANGELOG.md  README.md  README.zh-CN.md
```

Python 脚本需要系统 CPython 3.15 x64，包内不内置解释器。

本版本**不内置 OCR**。引擎保留了清晰的扩展位，未来可以在不改截图/匹配/输入层的情况下接入 OCR 后端。

## 测试

```powershell
ctest --test-dir build/mingw1310-debug --output-on-failure
ctest --test-dir build/mingw1310-debug -R "^ide\." --output-on-failure
```

覆盖引擎/CLI/Python、Finder 算法、DPI 兜底、输入时序、IDE 编辑器/预览/文件区以及打包冒烟。

## 许可证

MIT，见 [LICENSE](LICENSE)。第三方组件与许可证见 [NOTICE](NOTICE)。
