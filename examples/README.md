# VisiPilot 示例

这些脚本是普通 Python，可直接运行：

```powershell
python -m visipilot.runner examples/hello.py
```

也可以复制到项目里：

```powershell
visipilot examples --copy MyExamples
```

| 文件 | 内容 |
|---|---|
| `hello.py` | 最小脚本，打印并演示 click 注释 |
| `login.py` | 等待/填写/提交登录表单 |
| `capture.py` | 截屏保存 `screenshot.png` |
| `find_all.py` | 遍历所有匹配 |
| `drag_drop.py` | 从坐标拖到坐标 |

`login.py`、`find_all.py` 需要你自己的 PNG；把图片放在脚本同目录或 `images/`。
