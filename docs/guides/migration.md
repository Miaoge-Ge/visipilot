# 升级到 VisiPilot 0.3.1

## 从 0.3.0 或截图修复便携版升级

1. 保存打开的脚本，备份项目目录（包括引用的 PNG）和自定义设置。退出所有旧版 IDE，让出全局快捷键。
2. **便携版**：将 `visipilot-0.3.1-win64.zip` 完整解压到新目录，从新目录双击 `VisiPilot.exe`。项目可以继续从原位置打开。
3. **用户级安装**：在新包根目录运行 `.\install.cmd`。如果此前选择了自定义安装位置，请用 `.\install.cmd -InstallDir "D:\Apps\VisiPilot"` 并替换为原安装目录。个人脚本应放在独立的项目目录。
4. 在新包或安装目录打开 PowerShell，运行 `.\bin\visipilot.exe version` 确认显示 `0.3.1`。打开已有脚本，展开桌面右键菜单，按 `Alt+Shift+2`，拖选并确认插入的图中保留菜单。

便携版如需回退，关闭新版后启动先前目录中的 `VisiPilot.exe`。安装版可保留原安装包与升级前备份，以便重新安装旧版本并恢复项目文件。[安装与更新](install.md) · [版本说明](../releases/0.3.1.md)

## 从 0.2.x 升级

使用上面的步骤安装 0.3.1，再用 `visipilot doctor --json` 检查路径和 Python。`click`、`find`、`Pattern`、`Settings` 和 `key` 等原有脚本 API 保持兼容。依赖旧 OCR 接口的脚本需要单独迁移。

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
