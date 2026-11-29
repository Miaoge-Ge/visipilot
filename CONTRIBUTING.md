# 贡献指南

## 构建

```powershell
cmake --preset mingw1310-debug
cmake --build build/mingw1310-debug --parallel 8
ctest --test-dir build/mingw1310-debug --output-on-failure
```

依赖目录 `third_party/`、`build/_deps/` 已离线准备；不要提交构建产物。

## 代码

- C++20，遵循 `.clang-format` / `.editorconfig`。
- 核心逻辑放 `src/core`，平台代码放 `src/platform`，IDE 不链接 core。
- 新 API 需要单元/CLI/Python 测试和文档。
- 修改点击/时序时同时检查 `Settings`、CLI、Python、IDE。

## 测试

```powershell
ctest --test-dir build/mingw1310-debug -R "python|cli|ide" --output-on-failure
python tests/python/test_basic.py
```

IDE 无桌面环境使用 `QT_QPA_PLATFORM=offscreen`。

## 打包

```powershell
tools/package.ps1
tools/verify_release.ps1 -Version 0.3.0
```

不要手工修改 dist 里的文件；通过 `tools/package.ps1` 生成。

## 提交

- 一个提交聚焦一个主题，写清用户可见变化。
- 不提交 `build/`、`dist/`、临时日志、凭据。
- 更新 `CHANGELOG.md` 和相关文档。
