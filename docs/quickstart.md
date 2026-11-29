# 快速开始

## 1. 启动

**便携**：解压 zip，双击 `VisiPilot.exe`。

**安装**：在包根目录运行 `install.cmd`，然后从开始菜单启动。

## 2. 第一个脚本

新建脚本，输入：

```python
print("Hello VisiPilot")
```

按 `F5` 运行，控制台显示输出。runner 会自动初始化，不需要 `initialize()`。

## 3. 找一个按钮并点击

1. 准备按钮截图 `button.png`，放在脚本同目录。
2. 写：

```python
click("button.png", hold_ms=60)
```

3. `F5` 运行。

如果找不到图，先降低相似度：

```python
click(Pattern("button.png").similar(0.75))
```

## 4. 示例

```powershell
visipilot examples
visipilot examples --copy MyExamples
python -m visipilot.runner examples/hello.py
```

IDE 里可直接打开 `examples/` 下的脚本；`login.py`、`find_all.py` 需要你自己的 PNG。

## 5. 新建项目

IDE：**文件 → 新建项目…**（`Ctrl+Shift+N`），或：

```powershell
visipilot templates
visipilot init MyProject --template login
visipilot run MyProject/main.py
```

## 6. CLI 速查

```powershell
visipilot doctor
visipilot find --image button.png --timings
visipilot click --image button.png --retries 3 --retry-interval-ms 200
visipilot capture --out screen.png
visipilot run script.py
```

## 7. 下一步

- [脚本语法](scripting.md)
- [项目](projects.md)
- [编辑器快捷键](editor-shortcuts.md)
- [故障排查](troubleshooting.md)
