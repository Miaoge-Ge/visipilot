# VisiPilot 项目

一个项目就是一个目录：

```text
MyProject/
  main.py
  visipilot.json
  README.md
  images/
    README.txt
```

`visipilot.json` 记录项目名、模板 id、入口和格式版本；`main.py` 可直接通过 runner 运行。

## CLI

```powershell
visipilot templates
visipilot init MyProject
visipilot init MyProject --name "My Project" --template login
visipilot init MyProject --json
```

模板：

| id | 内容 |
|---|---|
| `blank` | 最小脚本 + 点击示例 |
| `login` | 等待/填写/提交登录表单 |
| `capture` | 截屏并保存 PNG |

`init` 不会覆盖已存在且非空的目录；错误时返回 `InvalidArgument`。

## IDE

**文件 → 新建项目…**（`Ctrl+Shift+N`）：

1. 选择父目录
2. 输入项目名
3. 选择模板
4. 生成后自动打开 `main.py`，文件浏览器根目录切到项目目录

## 运行

```powershell
python -m visipilot.runner main.py
visipilot run main.py
```

图片放在项目目录或 `images/` 下；脚本里的相对图片名按项目目录解析。
