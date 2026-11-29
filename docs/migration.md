# 迁移到 0.3.0

## 从 0.2.x 升级

0.3.0 保持 0.2.x 的脚本 API（`click`、`find`、`Pattern`、`Settings`、`key` 等）兼容。升级步骤：

1. 备份项目目录和 `%APPDATA%\VisiPilot`。
2. 用 `install.cmd` 覆盖安装，或直接替换便携包。
3. 运行 `visipilot doctor --json` 检查版本、路径和 Python。
4. 重新运行脚本；`click`/`find` 的默认行为不变。

## 重要变化（相对 0.2.0）

- **OCR 已移除**：没有 `read_text`/`find_text`、CLI `ocr` 或 Tesseract/tessdata；
  扩展位见 `src/core/ocr_provider.h`。
- **两套 API 可选**：`native`（snake_case）、`compat`（camelCase）、`both`（默认）。
  用 `VISIPILOT_API` 或 IDE 偏好设置选择；`native` 不会覆盖内建 `type`。
- **`visipilot run` 可用**：真实执行脚本并透传退出码；`--json` 捕获输出。
- **输入 API 扩展**：`double_click`、`right_click`、`middle_click`、`click_at`、
  `drag_drop`、`scroll`、`move_to`、`key` 等。
- **安装方式**：新增用户级 `install.ps1`、`uninstall.ps1`、`check_update.ps1`。

## 旧名称

`OculiX`/`oculix` 名称和历史已删除；项目名、包名、可执行文件均为 **VisiPilot**。

## 兼容性检查

```powershell
visipilot --version
visipilot doctor --json
python -m visipilot.runner --log-file run.log script.py
```

如脚本依赖已移除的 OCR API，请改用外部 OCR 工具或等待未来的 `OcrProvider` 插件。
