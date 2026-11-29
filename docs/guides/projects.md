# VisiPilot 项目

0.4.0 预览版使用 `.vpt` 工程目录。单个 Python 文件仍可独立编辑和运行。

```powershell
visipilot init 登录测试.vpt
visipilot check 登录测试.vpt --json
visipilot run 登录测试.vpt
```

`visipilot.json` 的 `entry` 指定工程内的相对 Python 路径，例如 `scripts/login.py`。有清单时以它为准，无清单时先查找同名脚本，再查找 `main.py`。脚本在工程根目录运行，可以通过 `images/按钮.png` 引用素材。打开工程会聚焦入口，其余脚本可从文件树打开。

在 IDE 选择 **工具 → 检查工程**，可检查已保存脚本的语法、定位常见视觉 API 中直接写出的缺失图片，并查看未发现静态引用的素材。动态生成的图片路径需要由作者核对。列表支持复制及重新检查。

模板项目的目录结构如下。

```text
MyProject.vpt/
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
visipilot init MyProject.vpt
visipilot init MyProject.vpt --name "My Project" --template login
visipilot init MyProject.vpt --json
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
