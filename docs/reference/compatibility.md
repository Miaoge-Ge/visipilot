# 兼容性

## 系统

- Windows 10/11 x64。
- 需要交互式桌面；锁屏、UAC 安全桌面、受保护视频不能捕获/注入。
- 高 DPI：Qt Per-Monitor，PassThrough 取整；逻辑坐标 API。

## Python

- CPython **3.15 x64**（`_visipilot.pyd` ABI）。
- 不捆绑解释器；`visipilot-run.cmd` / `visipilot run` 使用系统 `python` 或
  `VISIPILOT_PYTHON_EXE`。
- 脚本是普通 Python 3；runner 自动初始化并注入 API。

## 构建

- C++20、CMake ≥3.25、MinGW 13.1（Qt 6.8.3 工具链）。
- OpenCV 4.12 静态链接；无 Tesseract/Leptonica。
- Qt 6.8.3 动态部署在包内。

## API 兼容

- `native` / `compat` / `both` 三选一；默认 `both`。
- `Pattern`、`Match`、`Region`、`Screen`、`Settings` 保持 0.2.x 行为。
- 时序参数：全局 Settings + 单次 `hold_ms` / `move_delay_ms` /
  `double_click_ms` / `post_click_ms`。
- OCR/text-search API 自 0.2.0 起移除。

## 安装

- 用户级安装，无需管理员；安装到 `%LOCALAPPDATA%\Programs\VisiPilot`。
- 便携包不写注册表。
- 更新检查只读 GitHub API，不自动下载。

## 已知限制

见 [known-issues.md](known-issues.md)。
