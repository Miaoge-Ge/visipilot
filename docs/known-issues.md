# 已知问题

- **UAC/管理员窗口**：普通进程无法捕获或注入更高完整性级别窗口（UIPI）。
- **锁屏/安全桌面**：不能截图或输入，这是 Windows 安全边界。
- **OCR**：0.3.0 不内置 OCR；没有 Tesseract/tessdata。未来通过 `OcrProvider` 插件接入。
- **MCP**：不提供 MCP 服务器；不要从旧版本迁移 MCP 配置。
- **高对比度主题**：未作为独立主题；Windows 系统高对比度只部分继承。
- **屏幕阅读器**：图片预览是自绘控件，提供文本状态但空间描述有限。
- **多显示器负坐标**：逻辑坐标支持负值；部分旧脚本假设左上角为 (0,0)。
- **模板匹配**：缩放/旋转/透明背景变化会降低分数；必要时使用 `Pattern.similar()` 或外部图像预处理。
- **安装器**：PowerShell 执行策略可能阻止 `.ps1`；用 `install.cmd` 或 `-ExecutionPolicy Bypass`。
- **更新检查**：需要访问 GitHub API；离线环境会返回明确错误，不影响主程序。

发现问题请附 `visipilot doctor --json`、`visipilot --version`、运行日志和最小复现脚本。
