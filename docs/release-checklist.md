# 发布检查清单

## 版本

- [ ] `CMakeLists.txt` 的 `project(... VERSION)` 为目标版本
- [ ] `VISIPILOT_VERSION_STAGE` 为目标阶段（0.3）
- [ ] `tools/package.ps1 -Stage` 与版本一致
- [ ] `CHANGELOG.md` 有对应版本段
- [ ] 文档中的版本/路径已更新

## 测试

- [ ] `ctest` 全部通过（当前 338）
- [ ] IDE 7 个 self-test 通过
- [ ] Python `test_basic` / `test_runner` / `test_sikuli_shim` / `test_migrate`
- [ ] `visipilot --version` 与 `visipilot-ide.exe --version` 一致
- [ ] `visipilot doctor --json` 正常

## 包

- [ ] `tools/package.ps1` 成功
- [ ] `tools/verify_release.ps1 -Version <x.y.z>` 全部通过
- [ ] 包内 `examples/`、`docs/`、安装/卸载/更新脚本存在
- [ ] 无 OCR/Tesseract/tessdata/MCP 产物
- [ ] SHA-256 与 `visipilot-<version>-win64.json` 一致
- [ ] 安装 → 启动 → 卸载 smoke test 通过

## Release

- [ ] `git status` 干净，提交已推送
- [ ] tag `v<version>` 指向当前提交
- [ ] Release 资产：zip + `.sha256`
- [ ] Release notes 列出主要变化、包大小/SHA、升级注意
- [ ] `check_update.ps1` 报告的 latest 与当前版本一致
