# 安装与更新

VisiPilot 提供两种使用方式：**便携包**和**用户级安装**。安装不需要管理员权限。

## 便携使用

将 `visipilot-0.3.1-win64.zip` 完整解压到自己的目录，双击 `VisiPilot.exe`。已有版本请先退出旧 IDE；具体步骤见[升级与回退](migration.md)。

## 用户级安装

在解压后的包根目录运行：

```powershell
.\install.cmd
```

默认安装到 `%LOCALAPPDATA%\Programs\VisiPilot`，并创建：

- 开始菜单 `VisiPilot.lnk`
- `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\VisiPilot`（Apps & Features 卸载项）

可选参数：

```powershell
.\install.cmd -DesktopShortcut
.\install.cmd -AddToPath
.\install.cmd -InstallDir D:\Apps\VisiPilot
.\install.cmd -NoRegistry -Quiet
```

- `-DesktopShortcut`：额外创建桌面快捷方式。
- `-AddToPath`：把 `<InstallDir>\bin` 加入**用户** PATH，新开终端后可直接运行 `visipilot`。
- `-InstallDir`：自定义目录。
- `-NoRegistry`：跳过卸载注册项。

用户设置与脚本位于 `%APPDATA%\VisiPilot`，安装/卸载不会删除它们。

## 卸载

```powershell
.\uninstall.cmd
```

或 **设置 → 应用 → 已安装的应用 → VisiPilot → 卸载**。

卸载会删除快捷方式、注册表项、可选 PATH 项和安装目录，保留用户数据。

## 检查更新

```powershell
.\check_update.cmd
.\check_update.cmd --json
```

读取 GitHub 最新 Release 并与本地 `BUILD-INFO.txt` 比较，只提示，不自动下载/覆盖。

## 构建信息

包根目录的 `BUILD-INFO.txt` 记录版本、工具链、Qt、Python 和构建时间；安装器和更新检查都从这里读取版本。
