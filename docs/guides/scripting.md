# VisiPilot 脚本语法

VisiPilot 脚本是普通 Python 3。`python -m visipilot.runner script.py` 会在执行前自动初始化运行时，并把公开 API 注入脚本全局，因此可以直接写 `click(...)`，不需要 `from visipilot import *`，也不需要 `initialize()`。

## 小驼峰脚本速查

在 IDE 中运行下面的写法，图片换成工程里的实际素材。

```python
setAutoWaitTimeout(3)           # 当前运行的全局查找时间，秒
hover("images/button.png")      # 也接受 hower(...)
click("images/button.png")
rightClick("images/button.png")
doubleClick("images/button.png")
type("ESC")                     # 输入字母 E、S、C
type(Key.ESC)                   # 按下并释放 Esc
type(Key.WIN + "D")             # Windows+D
paste("第一行\n第二行")           # 写入系统剪贴板，并向当前焦点发送 Ctrl+V
wheel(WHEEL.DOWN, 3)            # 在当前鼠标位置向下滚三格
wheel(WHEEL.UP, 1)
wait(0.25)                      # 暂停四分之一秒
if exists("images/ready.png", 2):
    click("images/ready.png")
try:
    match = wait("images/done.png", 5)
    waitVanish("images/busy.png", 2)
except FindFailed as error:
    print(error.code, error.detail)
```

`exists(image, timeout)` 用作条件判断，未找到时返回 `False`。`exist(image, timeout)` 用作断言，命中返回 `Match`，模板缺失或等待失败时抛出 `FindFailed`。省略超时使用全局设置，显式传 `0` 只检查一次。`getAutoWaitTimeout()` 可读取当前秒数。`paste()` 会覆盖系统剪贴板中的原内容。

## 1. 运行方式

```powershell
python -m visipilot.runner script.py
python -m visipilot.runner script.py arg1 arg2
```

- 脚本目录会加入 `sys.path`，脚本内的相对图片路径优先按脚本目录解析。
- 脚本正常结束退出码 0；未捕获异常打印 traceback 并退出 1；`sys.exit(n)` 原样透传。
- 也可以显式 `from visipilot import *`，或使用 `python -c` / IDE 运行。

### 运行日志与失败诊断

```powershell
python -m visipilot.runner --log-file run.log script.py
$env:VISIPILOT_LOG_DIR = "logs"
python -m visipilot.runner script.py
```

- `--log-file PATH`：追加记录开始时间、脚本路径、cwd、参数数量、运行耗时、版本、异常 traceback 和退出码。
- `VISIPILOT_LOG_DIR`：未指定 `--log-file` 时自动生成 `runner-<时间>-<pid>.log`。
- `--verbose`：打印日志路径与运行阶段；`--quiet`：不打印启动标记。
- 失败时会尝试在日志旁保存 `*-failure.png`（桌面可用时）。
- `--no-failure-screenshot` 可关闭失败截图。选项必须在脚本路径之前；脚本参数原样进入 `sys.argv`，`--` 可结束选项解析。

### CLI 直接运行

```powershell
visipilot run script.py
visipilot run script.py arg1 arg2
visipilot run --json --log-file run.log script.py
visipilot run --python C:\Python315\python.exe script.py
```

`run` 把子进程退出码原样返回；`--json` 捕获并输出 `{ok, exit_code, script, output}`。未指定 `--python` 时使用 `VISIPILOT_PYTHON_EXE`，否则用 `python`。

### 查找重试

```powershell
visipilot find --image button.png --retries 5 --retry-interval-ms 200
visipilot click --image button.png --retries 5 --retry-interval-ms 200
```

`--retries` 只作用于实时桌面查找；`--source` 文件查找保持单次执行，避免误导。

## 1.1 API 风格（两套命名）

VisiPilot 同时提供两套命名，默认都导出：

| 风格 | 典型名字 |
|---|---|
| 原生 `native` | `click`、`double_click`、`right_click`、`middle_click`、`click_at`、`type_text`、`find_all`、`wait_vanish` |
| 兼容 `compat` | `click`、`doubleClick`、`rightClick`、`middleClick`、`clickAt`、`type`/`typeText`、`findAll`、`waitVanish` |
| `both`（默认） | 两套都可用；`type` 会覆盖 Python 内建，需内建时用 `builtins.type` |

选择方式：

```powershell
$env:VISIPILOT_API = "native"   # 或 compat / both
python -m visipilot.runner script.py
```

或脚本里在 `from visipilot import *` 之前：

```python
import visipilot
visipilot.configure_api("native")
from visipilot import *
```

IDE：**偏好设置 → 通用 → Python API 风格**，可选原生/兼容/两者；下次运行脚本时生效。

- `native` 不导出 `type`，不会覆盖内建；
- `compat` 不导出 `double_click`/`type_text` 等原生名，避免两套名字混用；
- `from sikuli import *` 始终使用兼容风格。

## 2. 坐标与图案

- 坐标一律是**逻辑像素**，左上角原点，允许负值（多显示器虚拟桌面）。
- 图片参数可以是：
  - 图片路径（字符串），如 `"button.png"`；
  - `Pattern` 对象；
  - `Match` 对象（已命中的结果）。
- 相对路径按脚本目录、`ImagePath`、当前工作目录顺序查找。

```python
click("button.png")
click(Pattern("button.png").similar(0.85))
m = find("button.png")
click(m)
```

### Pattern

```python
p = Pattern("button.png", similar=0.8)
p = Pattern("button.png").similar(0.85).target_offset(5, -3)
p = Pattern("button.png").exact()
```

| 方法 | 作用 |
|---|---|
| `similar(x)` | 相似度阈值，0.10–1.00 |
| `target_offset(dx, dy)` | 点击点相对匹配矩形中心的偏移 |
| `exact()` | 精确匹配（等价于高阈值 SQDIFF 路径） |
| `algorithm("auto"\|"sqdiff"\|"ccorr"\|"ccoeff")` | 选择匹配算法 |

## 3. 查找

| 函数 | 说明 |
|---|---|
| `find(image, algorithm="")` | 返回最佳 `Match`，找不到抛 `FindFailed(NotFound)` |
| `find_all(image, algorithm="")` | 返回所有命中的 `Match` 列表 |
| `exists(image, timeout=None, algorithm="")` | 是否存在，返回 bool |
| `wait(image, timeout=None, algorithm="")` | 等待出现，超时抛 `FindFailed(Timeout)` |
| `waitVanish(image, timeout=None, algorithm="")` | 等待消失 |
| `hover(image, algorithm="")` | 把光标移到命中中心 |

省略超时时使用 `Settings.AutoWaitTimeout`，显式传 `0` 执行一次扫描。

## 4. 点击

### 模块级函数

```python
click(image, algorithm="", hold_ms=-1, move_delay_ms=-1,
      double_click_ms=-1, post_click_ms=-1, button="left", count=1)
double_click(image, algorithm="", hold_ms=-1, move_delay_ms=-1,
             double_click_ms=-1, post_click_ms=-1)
right_click(image, algorithm="", hold_ms=-1, move_delay_ms=-1,
            double_click_ms=-1, post_click_ms=-1)
middle_click(image, algorithm="", hold_ms=-1, move_delay_ms=-1,
             double_click_ms=-1, post_click_ms=-1)
click_at(x, y, hold_ms=-1, move_delay_ms=-1, double_click_ms=-1,
         post_click_ms=-1, button="left", count=1)
```

| 参数 | 含义 | 默认 |
|---|---|---:|
| `hold_ms` | 鼠标按下到抬起的保持时长 | -1（用 Settings） |
| `move_delay_ms` | 移动前等待 | -1（用 Settings） |
| `double_click_ms` | 双击两次按下之间的间隔 | -1（用 Settings） |
| `post_click_ms` | 点击结束后的等待 | -1（用 Settings） |
| `button` | `left` / `right` / `middle` | `left` |
| `count` | 1 单击，2 双击 | 1 |

- `-1` 表示沿用 `Settings.MouseClickHoldMs` 等全局设置；`0–5000` 为本次调用的毫秒覆盖，不写回设置。
- `double_click` 固定左键、count=2；`right_click` 固定右键、count=1；`middle_click` 固定中键。
- `click_at` 直接点绝对坐标，不做查找，适合已有坐标的场景。
- `count=2` 与 `double_click` 等价，但 `double_click` 语义更明确。

示例：

```python
# 普通点击
click("ok.png")

# 慢按 120ms，移动前不等待
click("ok.png", hold_ms=120, move_delay_ms=0)

# 右键
right_click("row.png", hold_ms=60)

# 双击，间隔 180ms
double_click("file.png", double_click_ms=180)

# 中键、点击后等待 50ms
middle_click("link.png", post_click_ms=50)

# 直接点坐标
click_at(320, 240, hold_ms=80)
```

### Screen / Region 方法

```python
screen = Screen()
screen.click("button.png")
screen.double_click("button.png")
screen.right_click("button.png")

region = screen.region(100, 100, 400, 300)
region.click("button.png")
region.double_click("button.png")
region.right_click("button.png")
```

这些方法使用当前 `Settings` 的全局时序；需要按次覆盖时使用模块级 `click` / `double_click` / `right_click` / `middle_click`。

## 4.1 滚动、移动、拖拽与按键

```python
scroll("list.png", delta=3)       # 找到图片，在中心滚动 3 格
scroll_at(400, 300, delta=-2)     # 在绝对坐标滚动
move_to(400, 300)                 # 只移动光标

mouse_down(400, 300)              # 按下（必须自行配对 mouse_up）
mouse_up(400, 300)

drag_drop(100, 200, 500, 200)     # 从 (100,200) 拖到 (500,200)
drag_drop(100, 200, 500, 200, hold_ms=120, button="left")

key("CTRL", "S")                  # 组合键
hotkey("ALT", "F4")               # hotkey 是 key 的别名
```

`drag_drop` 的真实顺序是移动→按下→保持→移动→抬起；任何一步失败/中止都会补发 mouse_up。`hold_ms=-1` 使用默认 40ms。

## 5. 键盘与文本

```python
type("hello")           # 等价于 type_text，逐字符输入
type_text("你好🙂")
paste("text")           # 写入系统剪贴板并粘贴
```

`Key` 提供 `CTRL`、`ALT`、`SHIFT`、`META`、`ENTER`、`ESC`、`TAB`、`F1`–`F12` 等常量；组合键输入在 CLI 的 `type`/`key` 场景使用，脚本级 `keyDown`/`keyUp` 尚未提供。

## 6. 截图

```python
capture("shot.png")                 # 主屏截图并保存
img = capture()                     # 不保存，返回图像对象（由绑定层定义）
```

## 7. 设置

```python
print(Settings.MinSimilarity)
Settings.MinSimilarity = 0.85
Settings.MouseClickHoldMs = 60
Settings.MouseDoubleClickIntervalMs = 150
Settings.TextTypingIntervalMs = 20
```

可用字段：

- `MinSimilarity`
- `MouseMoveDelayMs`、`MouseClickHoldMs`、`MouseDoubleClickIntervalMs`、`MousePostClickDelayMs`
- `KeyPressDurationMs`、`KeyIntervalMs`
- `TextTypingIntervalMs`、`ScrollDelayMs`
- `WaitScanRate`、`AutoWaitTimeout`
- `OcrLanguage` 已随 OCR 移除，不再提供

越界赋值抛 `ValueError`；Settings 读取 JSON 时越界会钳制到 0–5000 并 warning。

## 8. 错误处理

```python
try:
    click("missing.png")
except FindFailed as error:
    print(error.code, error.detail)   # NotFound / Timeout / CaptureFailed ...
```

- `find`/`click` 找不到图：`FindFailed(code="NotFound")`
- `wait` 超时：`FindFailed(code="Timeout")`
- 未初始化：`NotInitialized`（runner 已自动初始化，手动调用 API 时需 `initialize()`）
- 非法参数：`ValueError`（如 `button="bogus"`、`hold_ms` 超出范围）

## 9. 完整示例

```python
# 等待登录窗口，输入账号密码，点击登录，再等待主界面
wait("login.png", timeout=10)
click("username.png", hold_ms=40)
type("demo@example.com")
click("password.png")
type("secret")
click("login_button.png", post_click_ms=200)
wait("dashboard.png", timeout=15)

# 右键菜单 + 双击文件
right_click("file_row.png", hold_ms=80)
double_click("file_row.png", double_click_ms=180)

# 直接点坐标
click_at(100, 200, hold_ms=60)
```

## 10. 扩展架构

当前内置模板匹配和输入 API 是稳定的脚本契约。未来匹配算法（YOLO/特征匹配）和 OCR 会通过 provider 插件接入，脚本侧使用 `matcher=` / `ocr=` 选择，详见 [扩展架构](../reference/extensibility.md)。
