# 故障排查

## 启动/安装

**双击 VisiPilot.exe 没反应**
- 用 `visipilot-ide.cmd` 启动，能看到控制台错误。
- 确认 `bin/` 下有 Qt6*.dll、`platforms/`；不要单独复制 exe。

**安装脚本被 Windows 阻止**
- 右键 `install.cmd` → 属性 → 解除锁定，或运行：
  `powershell -ExecutionPolicy Bypass -File install.ps1`。
- 安装不需要管理员权限；不要装到 `Program Files`。

**开始菜单没有快捷方式**
- 检查 `%APPDATA%\Microsoft\Windows\Start Menu\Programs\VisiPilot.lnk`。
- 重新运行 `install.cmd`。

**卸载后设置还在**
- 这是有意的：设置/脚本在 `%APPDATA%\VisiPilot`，卸载器不删除用户数据。

## Python

**`ModuleNotFoundError: visipilot`**
- 用包根目录的 `visipilot-run.cmd`，或设置
  `set PYTHONPATH=<包根目录>;%PYTHONPATH%`。
- 需要 CPython **3.15 x64**；其他版本 ABI 不匹配。

**`ImportError: DLL load failed`**
- 包内 `_visipilot.pyd` 需要同目录的 MinGW/OpenCV 运行库；不要只复制 pyd。
- 在包根目录运行，或使用 `visipilot-run.cmd`。

**脚本找不到图片**
- 图片放在脚本同目录、项目 `images/`，或加入 `Settings.ImagePath`。
- 用 `find(..., algorithm="ccoeff")` / 降低 `similar()` 调试。
- `--source` 文件匹配不依赖桌面，可先离线验证模板。

## 截图/匹配

**截图全黑 / 只有部分屏幕**
- 锁屏、UAC 安全桌面、受保护视频无法捕获。
- 多显示器/DPI：用逻辑坐标；需要时指定 `--region`。
- 高 DPI 缩放下截图尺寸可能大于逻辑分辨率，VisiPilot 会按 DPI 换算坐标。

**点击没生效**
- 目标窗口可能以管理员权限运行，普通进程无法注入（UIPI）。
- 用 `--dry-run` 确认匹配位置，再检查 `--button`/`--count`。
- 某些应用需要更长按住：`click(..., hold_ms=120)`。

**匹配很慢**
- `--timings` 看总耗时；`--threads 2/4` 调整并行度。
- 缩小 `--region`，或使用更小的模板图。

## 脚本运行

**退出码非 0**
- 未捕获异常退出 1；`sys.exit(n)` 原样返回。
- 用 `--log-file run.log` 查看 traceback 和失败截图路径。

**IDE 控制台没有输出**
- 确认脚本已保存；按 `F5`。
- 检查 Python 路径：偏好设置 → 通用 → Python 可执行文件。
- 用 `visipilot run --json script.py` 直接验证。

## 诊断

```powershell
visipilot doctor --json
visipilot --version
visipilot-ide.exe --version
python -m visipilot.runner --log-file run.log script.py
```

日志默认目录：`%LOCALAPPDATA%\VisiPilot\logs`。
