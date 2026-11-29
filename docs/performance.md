# 性能

## 匹配并行度

CLI：

```powershell
visipilot find --image button.png --threads 4 --timings
visipilot click --image button.png --threads 1 --timings
```

Python：

```python
import visipilot
print(visipilot.get_threads())
visipilot.set_threads(4)
# ... 匹配 ...
visipilot.set_threads(0)   # 关闭并行匹配
```

`--threads N` / `set_threads(N)` 直接设置 OpenCV 的 worker 数，同时决定 Finder 的分块数（`min(4, hardware, N)`）。`0` 关闭并行；`1` 为单线程整图匹配。

## 耗时输出

```powershell
visipilot find --image button.png --timings
# match 0 0 200 100 0.9800 time 27.3ms

visipilot find --image button.png --timings --json
# {"ok":true,"match":{...},"timings":{"total_ms":27.3}}
```

`--timings` 只加在 find/click 成功结果上；耗时包含图片加载/桌面捕获、匹配和点击排队，不是纯 `matchTemplate` 时间。

## 基准

```powershell
visipilot_bench all --iterations 20 --threads 4 --backend win32 --json
```

报告包含 `capture`、`find`、`click` 的 min/avg/p95/max、预算和 `finder-slices`。`--strict` 在超过发布门槛时返回非零。

## 调优建议

- 先用 `--timings` 确认瓶颈在捕获还是匹配。
- 1080p 模板匹配通常 2–4 线程收益最大；线程过多会增加调度与内存带宽竞争。
- 单次脚本大量 `find` 时复用同一个 `Pattern` 对象，避免重复解析。
- `--source` 文件匹配不启动桌面后端，适合离线验证/调参。
