# 贡献指南

## 从哪里开始

从[仓库地图](README.zh-CN.md#仓库地图)定位源码和工具。使用教程放在 `docs/guides/`，兼容性和故障资料放在 `docs/reference/`，发布流程和每版说明分别放在 `docs/maintenance/` 和 `docs/releases/`。文档移动后更新[文档索引](docs/README.md)、站内链接和包校验清单，原位置保留跳转指引。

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
tools/verify_release.ps1 -Version 0.4.0
```

0.4.0 的便携目录、ZIP、校验值和验证记录位于 `dist/0.4.0/`，由打包脚本生成。发布前请逐项核对[发布清单](docs/maintenance/release-checklist.md)。

## 提交

- 一个提交聚焦一个主题，写清用户可见变化。
- 不提交 `build/`、`dist/`、临时日志、凭据。
- 更新 `CHANGELOG.md` 和相关文档。
