#include "i18n.h"

namespace visipilot::ide
{
namespace
{

QString pick(bool chinese, const char* zh, const char* en)
{
  return QString::fromUtf8(chinese ? zh : en);
}

} // namespace

Translator& Translator::instance()
{
  static Translator translator;
  return translator;
}

Translator::Translator(QObject* parent) : QObject(parent)
{
}

Lang Translator::language() const
{
  return language_;
}

void Translator::setLanguage(Lang language)
{
  if (language_ == language)
  {
    return;
  }
  language_ = language;
  emit languageChanged(language_);
}

QString Translator::text(Text key) const
{
  const bool zh = language_ == Lang::Chinese;
  switch (key)
  {
  case Text::AppTitle:
    return pick(zh, "VisiPilot IDE", "VisiPilot IDE");
  case Text::WindowTitleFmt:
    return pick(zh, "VisiPilot IDE — %1", "VisiPilot IDE — %1");
  case Text::FileMenu:
    return pick(zh, "文件(&F)", "&File");
  case Text::EditMenu:
    return pick(zh, "编辑(&E)", "&Edit");
  case Text::RunMenu:
    return pick(zh, "运行(&R)", "&Run");
  case Text::ViewMenu:
    return pick(zh, "视图(&V)", "&View");
  case Text::ToolsMenu:
    return pick(zh, "工具(&T)", "&Tools");
  case Text::HelpMenu:
    return pick(zh, "帮助(&H)", "&Help");
  case Text::ActionNew:
    return pick(zh, "新建脚本(&N)", "&New Script");
  case Text::ActionNewProject:
    return pick(zh, "新建项目(&J)…", "New &Project…");
  case Text::NewProjectTitle:
    return pick(zh, "新建项目", "New Project");
  case Text::NewProjectName:
    return pick(zh, "项目名称（自动添加 .vpt）", "Project name (.vpt is added automatically)");
  case Text::NewProjectTemplate:
    return pick(zh, "模板", "Template");
  case Text::ActionOpen:
    return pick(zh, "打开(&O)…", "&Open…");
  case Text::ActionOpenRecent:
    return pick(zh, "最近文件(&R)", "Open &Recent");
  case Text::ActionSave:
    return pick(zh, "保存(&S)", "&Save");
  case Text::ActionSaveAs:
    return pick(zh, "另存为(&A)…", "Save &As…");
  case Text::ActionExit:
    return pick(zh, "退出(&X)", "E&xit");
  case Text::ActionUndo:
    return pick(zh, "撤销", "Undo");
  case Text::ActionRedo:
    return pick(zh, "重做", "Redo");
  case Text::ActionCut:
    return pick(zh, "剪切", "Cut");
  case Text::ActionCopy:
    return pick(zh, "复制", "Copy");
  case Text::ActionPaste:
    return pick(zh, "粘贴", "Paste");
  case Text::ActionSelectAll:
    return pick(zh, "全选", "Select All");
  case Text::ActionRun:
    return pick(zh, "运行(&R)", "&Run");
  case Text::ActionStop:
    return pick(zh, "停止(&S)", "&Stop");
  case Text::ThemeMenu:
    return pick(zh, "主题(&T)", "&Theme");
  case Text::ThemeDark:
    return pick(zh, "深色", "Dark");
  case Text::ThemeLight:
    return pick(zh, "浅色", "Light");
  case Text::ActionFullScreen:
    return pick(zh, "全屏(&F)", "&Full Screen");
  case Text::ActionPreferences:
    return pick(zh, "偏好设置(&P)…", "&Preferences…");
  case Text::ActionWelcome:
    return pick(zh, "欢迎页", "Welcome Page");
  case Text::ActionAbout:
    return pick(zh, "关于 VisiPilot(&A)", "&About VisiPilot");
  case Text::ActionAboutQt:
    return pick(zh, "关于 Qt(&Q)", "About &Qt");
  case Text::WelcomeTab:
    return pick(zh, "欢迎", "Welcome");
  case Text::WelcomeTitle:
    return pick(zh, "欢迎使用 VisiPilot", "Welcome to VisiPilot");
  case Text::WelcomeBody:
    return pick(zh,
                "VisiPilot Native 是兼容 SikuliX 脚本的 Windows 自动化 IDE。\n\n"
                "图片引用会以单行缩略图出现在代码中；按 F5 运行当前脚本，IDE 会自动最小化。"
                "双击图片可预览真实桌面匹配并拖动相似度滑杆。",
                "VisiPilot Native is a Windows automation IDE compatible with SikuliX "
                "scripts.\n\nImage references appear as single-line thumbnails; press F5 to "
                "run the current script and the IDE minimizes itself. Double-click an image "
                "to preview the live desktop match and drag the similarity slider.");
  case Text::WelcomeHint:
    return pick(zh, "VisiPilot 0.2 · 图像匹配 · 全局热键 · 桌面预览",
                "VisiPilot 0.2 · image matching · global hotkeys · desktop preview");
  case Text::UntitledScript:
    return pick(zh, "未命名 %1", "Untitled %1");
  case Text::StatusReady:
    return pick(zh, "就绪", "Ready");
  case Text::StatusLastRun:
    return pick(zh, "最近运行：无", "Last run: none");
  case Text::StatusSaved:
    return pick(zh, "已保存：%1", "Saved: %1");
  case Text::StatusOpened:
    return pick(zh, "已打开：%1", "Opened: %1");
  case Text::StatusThemeChanged:
    return pick(zh, "主题已切换", "Theme changed");
  case Text::CloseTitle:
    return pick(zh, "退出 VisiPilot", "Exit VisiPilot");
  case Text::CloseMessage:
    return pick(zh, "确定要退出 VisiPilot 吗？", "Are you sure you want to exit VisiPilot?");
  case Text::SaveChangesTitle:
    return pick(zh, "未保存的更改", "Unsaved Changes");
  case Text::SaveChangesMessage:
    return pick(zh, "是否保存对“%1”的更改？", "Do you want to save the changes to \"%1\"?");
  case Text::SaveButton:
    return pick(zh, "保存(&S)", "&Save");
  case Text::DiscardButton:
    return pick(zh, "不保存(&D)", "&Discard");
  case Text::CancelButton:
    return pick(zh, "取消", "Cancel");
  case Text::Yes:
    return pick(zh, "是", "Yes");
  case Text::No:
    return pick(zh, "否", "No");
  case Text::PrefsTitle:
    return pick(zh, "偏好设置", "Preferences");
  case Text::PrefsTabGeneral:
    return pick(zh, "通用", "General");
  case Text::PrefsTabHotkeys:
    return pick(zh, "热键", "Hotkeys");
  case Text::PrefsTheme:
    return pick(zh, "主题", "Theme");
  case Text::PrefsLanguage:
    return pick(zh, "语言", "Language");
  case Text::PrefsTabWidth:
    return pick(zh, "Tab 宽度（空格）", "Tab width (spaces)");
  case Text::PrefsFontSize:
    return pick(zh, "界面字号（pt）", "UI font size (pt)");
  case Text::PrefsApiStyle:
    return pick(zh, "Python API 风格", "Python API style");
  case Text::PrefsApiNative:
    return pick(zh, "原生 snake_case", "Native snake_case");
  case Text::PrefsApiCompat:
    return pick(zh, "兼容 camelCase", "Compatible camelCase");
  case Text::PrefsApiBoth:
    return pick(zh, "两者都导出", "Both surfaces");
  case Text::PrefsLanguageChinese:
    return pick(zh, "中文", "Chinese");
  case Text::PrefsLanguageEnglish:
    return pick(zh, "English", "English");
  case Text::PrefsBrowse:
    return pick(zh, "浏览…", "Browse…");
  case Text::PrefsHotkeysRun:
    return pick(zh, "运行脚本（应用内）", "Run script (in-app)");
  case Text::PrefsHotkeysStop:
    return pick(zh, "停止脚本（全局）", "Stop script (global)");
  case Text::PrefsHotkeysScreenshot:
    return pick(zh, "截图（全局）", "Screenshot (global)");
  case Text::PrefsHotkeysHint:
    return pick(zh, "全局热键在 IDE 不在前台时也生效。",
                "Global hotkeys work while the IDE is in the background.");
  case Text::PrefsTabInput:
    return pick(zh, "鼠标/键盘", "Mouse/Keyboard");
  case Text::PrefsMouseMoveDelay:
    return pick(zh, "移动前等待", "Delay before moving the mouse");
  case Text::PrefsMouseClickHold:
    return pick(zh, "按下保持", "Mouse down hold");
  case Text::PrefsMouseDoubleClickInterval:
    return pick(zh, "双击间隔", "Double-click interval");
  case Text::PrefsMousePostClickDelay:
    return pick(zh, "点击后等待", "Delay after clicking");
  case Text::PrefsKeyPressDuration:
    return pick(zh, "按键保持", "Key press duration");
  case Text::PrefsKeyInterval:
    return pick(zh, "按键间隔", "Key interval");
  case Text::PrefsTextTypingInterval:
    return pick(zh, "字符输入间隔", "Typing interval");
  case Text::PrefsScrollDelay:
    return pick(zh, "滚动前等待", "Delay before scrolling");
  case Text::PrefsInputTimingHint:
    return pick(zh, "单位毫秒，范围 0–5000；保存后下一次运行脚本立即生效。",
                "Values are in milliseconds (0–5000) and apply to the next script run.");
  case Text::PrefsPythonExecutable:
    return pick(zh, "Python 可执行文件", "Python executable");
  case Text::PrefsPythonPath:
    return pick(zh, "Python 模块目录", "Python module folder");
  case Text::PrefsPythonHint:
    return pick(zh, "包含 visipilot 包与 _visipilot.pyd；留空自动查找。",
                "Folder containing visipilot and _visipilot.pyd; leave empty to auto-detect.");
  case Text::PrefsOk:
    return pick(zh, "确定", "OK");
  case Text::PrefsCancel:
    return pick(zh, "取消", "Cancel");
  case Text::OpenScriptTitle:
    return pick(zh, "打开 VisiPilot 脚本", "Open VisiPilot Script");
  case Text::SaveScriptTitle:
    return pick(zh, "保存 VisiPilot 脚本", "Save VisiPilot Script");
  case Text::ScriptFilter:
    return pick(zh, "VisiPilot 脚本 (*.py);;所有文件 (*)", "VisiPilot scripts (*.py);;All files (*)");
  case Text::ExeFilter:
    return pick(zh, "可执行文件 (*.exe);;所有文件 (*)", "Executables (*.exe);;All files (*)");
  case Text::ErrorTitle:
    return pick(zh, "错误", "Error");
  case Text::ErrorOpenFailed:
    return pick(zh, "无法打开文件：%1\n%2", "Could not open the file: %1\n%2");
  case Text::ErrorSaveFailed:
    return pick(zh, "无法保存文件：%1\n%2", "Could not save the file: %1\n%2");
  case Text::ErrorImageFailed:
    return pick(zh, "无法插入图片：%1", "Could not insert the image: %1");
  case Text::FileMissing:
    return pick(zh, "文件已不存在：%1", "The file no longer exists: %1");
  case Text::AboutTitle:
    return pick(zh, "关于 VisiPilot", "About VisiPilot");
  case Text::AboutText:
    return pick(zh,
                "VisiPilot Native 0.2.0\n\n"
                "兼容 SikuliX 脚本的 Windows 自动化 IDE。\n\n"
                "Qt %1 · 图像匹配、桌面预览与全局热键。",
                "VisiPilot Native 0.2.0\n\n"
                "A Windows automation IDE compatible with SikuliX scripts.\n\n"
                "Qt %1 · image matching, desktop preview and global hotkeys.");
  case Text::NoRecentFiles:
    return pick(zh, "（无）", "(None)");
  case Text::ClearRecentFiles:
    return pick(zh, "清除最近文件", "Clear Recent Files");
  case Text::ActionOpenProjectFolder:
    return pick(zh, "打开工程目录(&K)（.vpt）…", "Open Project &Folder (.vpt)…");
  case Text::ActionInsertImage:
    return pick(zh, "插入图片(&I)…", "&Insert Image…");
  case Text::ActionCaptureInsert:
    return pick(zh, "截图并插入(&C)", "&Capture and Insert");
  case Text::ActionToggleConsole:
    return pick(zh, "控制台(&C)", "&Console");
  case Text::OpenProjectFolderTitle:
    return pick(zh, "打开工程目录（.vpt）", "Open Project Folder (.vpt)");
  case Text::OpenProjectFolderEmpty:
    return pick(zh, "该目录中没有 .py 脚本。", "This folder contains no .py scripts.");
  case Text::ProjectEntryMissing:
    return pick(zh, "请检查 visipilot.json 中的 entry 是否指向工程内的 Python 脚本。没有清单时使用同名脚本或 main.py。",
                "Check that the manifest entry refers to a Python file inside the project. Without a manifest, use the folder-named script or main.py.");
  case Text::ProjectNameInvalid:
    return pick(zh, "请输入不含路径的工程名称。", "Enter a project name without a path.");
  case Text::InsertImageTitle:
    return pick(zh, "插入图片", "Insert Image");
  case Text::ImageFilter:
    return pick(zh, "图片文件 (*.png *.jpg *.jpeg *.bmp *.gif *.webp);;所有文件 (*)",
                "Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp);;All files (*)");
  case Text::ScreenshotInserted:
    return pick(zh, "已插入截图：%1", "Inserted screenshot: %1");
  case Text::ScreenshotFailed:
    return pick(zh, "截图失败：%1", "Capture failed: %1");
  case Text::RenameImageTitle:
    return pick(zh, "重命名图片引用", "Rename Image Reference");
  case Text::RenameImageLabel:
    return pick(zh, "输入新的图片路径（相对脚本目录或绝对路径）：",
                "New image path (relative to the script folder or absolute):");
  case Text::ImageSettingsTitle:
    return pick(zh, "样式设置", "Style settings");
  case Text::ImageSettingsPath:
    return pick(zh, "图片路径", "Image path");
  case Text::ImageSettingsBrowse:
    return pick(zh, "浏览…", "Browse…");
  case Text::ImageSettingsSimilarity:
    return pick(zh, "相似度阈值", "Similarity threshold");
  case Text::ImageSettingsOffsetX:
    return pick(zh, "点击偏移 X", "Target offset X");
  case Text::ImageSettingsOffsetY:
    return pick(zh, "点击偏移 Y", "Target offset Y");
  case Text::ImageSettingsExact:
    return pick(zh, "精确匹配（exact）", "Exact match (exact)");
  case Text::ImageSettingsApply:
    return pick(zh, "应用", "Apply");
  case Text::ImageSettingsMatchTab:
    return pick(zh, "匹配预览", "Match preview");
  case Text::ImageSettingsOffsetTab:
    return pick(zh, "目标位置偏移", "Target offset");
  case Text::ImageSettingsScoreFmt:
    return pick(zh, "分数 %1", "Score %1");
  case Text::ImageSettingsOffsetHint:
    return pick(zh, "点击预览图或输入 X/Y 调整点击位置",
                "Click the preview or enter X/Y to adjust the click target");
  case Text::ActionImageSettings:
    return pick(zh, "图片设置(&S)…", "Image &Settings…");
  case Text::PreviewTitle:
    return pick(zh, "桌面预览", "Desktop preview");
  case Text::PreviewNoImage:
    return pick(zh, "没有可用的桌面截图。", "No desktop screenshot is available.");
  case Text::PreviewNoMatch:
    return pick(zh, "未找到匹配。", "No match found.");
  case Text::PreviewMatchScoreFmt:
    return pick(zh, "匹配分数 %1 / 阈值 %2", "Match score %1 / threshold %2");
  case Text::PreviewMatchStateOk:
    return pick(zh, "达到阈值", "above threshold");
  case Text::PreviewMatchStateLow:
    return pick(zh, "低于阈值", "below threshold");
  case Text::PreviewClickHint:
    return pick(zh, "在预览图上点击可设置点击位置。", "Click the preview to set the click target.");
  case Text::PreviewClickInfoFmt:
    return pick(zh, "点击位置 (%1, %2) / 偏移 (%3, %4)", "Click target (%1, %2) / offset (%3, %4)");
  case Text::PreviewClickNoMatch:
    return pick(zh, "未找到匹配，无法设置点击位置；请先降低相似度阈值。",
                "No match means the click target cannot be set; lower the similarity threshold "
                "first.");
  case Text::PreviewBelowThresholdFmt:
    return pick(zh, "匹配分数 %1 低于阈值 %2；请先降低相似度阈值。",
                "Match score %1 is below the threshold %2; lower the similarity threshold "
                "first.");
  case Text::PreviewClickDisabledHint:
    return pick(zh, "当前无法点击预览设置位置。", "Clicking the preview is currently disabled.");
  case Text::PreviewEngineMissing:
    return pick(zh,
                "未找到引擎命令行（visipilot.exe），可在环境变量 VISIPILOT_ENGINE 中指定；"
                "仍可手动编辑路径与相似度。",
                "The engine CLI (visipilot.exe) was not found; set VISIPILOT_ENGINE to its path. "
                "The path and similarity can still be edited manually.");
  case Text::PreviewEngineFailedFmt:
    return pick(zh, "引擎调用失败：%1；仍可手动编辑路径与相似度。",
                "The engine call failed: %1; the path and similarity can still be edited "
                "manually.");
  case Text::PreviewEngineTimeoutFmt:
    return pick(zh, "引擎调用超时（%1 毫秒）。", "The engine call timed out (%1 ms).");
  case Text::PreviewCaptureFailedFmt:
    return pick(zh, "桌面截图失败：%1；仍可手动编辑路径与相似度。",
                "Desktop capture failed: %1; the path and similarity can still be edited "
                "manually.");
  case Text::PreviewTargetMissingFmt:
    return pick(zh, "目标图片不存在：%1", "The target image does not exist: %1");
  case Text::PreviewAlgorithm:
    return pick(zh, "匹配算法", "Matching algorithm");
  case Text::PreviewAlgorithmAuto:
    return pick(zh, "自动 (auto)", "Automatic (auto)");
  case Text::PreviewAlgorithmSqdiff:
    return pick(zh, "平方差 (sqdiff)", "Squared difference (sqdiff)");
  case Text::PreviewAlgorithmCcorr:
    return pick(zh, "互相关 (ccorr)", "Cross correlation (ccorr)");
  case Text::PreviewAlgorithmCcoeff:
    return pick(zh, "归一化互相关 (ccoeff)", "Normalized correlation (ccoeff)");
  case Text::FileBrowserTitle:
    return pick(zh, "资源管理器", "Explorer");
  case Text::FileBrowserOpenFolder:
    return pick(zh, "打开文件夹…", "Open Folder…");
  case Text::FileBrowserOpen:
    return pick(zh, "打开", "Open");
  case Text::FileBrowserReveal:
    return pick(zh, "在资源管理器中显示", "Show in Explorer");
  case Text::FileBrowserRefresh:
    return pick(zh, "刷新", "Refresh");
  case Text::FileBrowserCollapse:
    return pick(zh, "折叠全部", "Collapse All");
  case Text::FileBrowserFilter:
    return pick(zh, "筛选文件，例如 .py", "Filter files, e.g. .py");
  case Text::FileBrowserNoFolder:
    return pick(zh, "未打开文件夹", "No folder open");
  case Text::ConsoleTitle:
    return pick(zh, "控制台", "Console");
  case Text::A11yScriptEditor:
    return pick(zh, "脚本编辑器", "Script editor");
  case Text::A11yConsole:
    return pick(zh, "脚本控制台输出", "Script console output");
  case Text::A11yTabs:
    return pick(zh, "脚本标签页", "Script tabs");
  case Text::ConsoleClear:
    return pick(zh, "清空", "Clear");
  case Text::ConsoleCopy:
    return pick(zh, "复制", "Copy");
  case Text::ConsoleClearHint:
    return pick(zh, "清空控制台输出", "Clear console output");
  case Text::ConsoleCopyHint:
    return pick(zh, "复制选中的输出（无选中时复制全部）",
                "Copy selected output (all when nothing is selected)");
  case Text::ConsoleIdle:
    return pick(zh, "空闲", "Idle");
  case Text::ConsoleRunning:
    return pick(zh, "运行中", "Running");
  case Text::ConsoleStopping:
    return pick(zh, "正在停止…", "Stopping…");
  case Text::ConsoleFinishedFmt:
    return pick(zh, "已结束（退出码 %1）", "Finished (exit code %1)");
  case Text::ConsoleStoppedFmt:
    return pick(zh, "已停止（退出码 %1）", "Stopped (exit code %1)");
  case Text::RunNoScriptMessage:
    return pick(zh, "没有可运行的脚本。请先新建或打开一个 .py 脚本。",
                "There is no script to run. Create or open a .py script first.");
  case Text::StatusRunStartedFmt:
    return pick(zh, "正在运行：%1", "Running: %1");
  case Text::StatusRunFinishedFmt:
    return pick(zh, "最近运行：%1（退出码 %2）", "Last run: %1 (exit code %2)");
  case Text::StatusRunStopped:
    return pick(zh, "脚本已停止", "Script stopped");
  case Text::StatusRunFailedFmt:
    return pick(zh, "无法运行：%1", "Could not run: %1");
  case Text::StatusPythonPathMissing:
    return pick(zh, "未找到 visipilot Python 模块目录，请在偏好设置中指定。",
                "The visipilot Python module folder was not found; set it in Preferences.");
  case Text::StatusCaptureStarted:
    return pick(zh, "正在截图…", "Capturing…");
  case Text::StatusImageInserted:
    return pick(zh, "已插入图片：%1", "Inserted image: %1");
  case Text::ActionAppWindows:
    return pick(zh, "应用窗口(&W)…", "Application &Windows…");
  case Text::AppWindowTitle:
    return pick(zh, "应用窗口", "Application Windows");
  case Text::AppWindowTitleColumn:
    return pick(zh, "标题", "Title");
  case Text::AppWindowProcessColumn:
    return pick(zh, "进程", "Process");
  case Text::AppWindowRefresh:
    return pick(zh, "刷新", "Refresh");
  case Text::AppWindowActivate:
    return pick(zh, "切换到窗口", "Focus Window");
  case Text::AppWindowClose:
    return pick(zh, "关闭窗口", "Close Window");
  case Text::AppWindowHint:
    return pick(zh,
                "共 %1 个可见顶层窗口。双击切换前台；关闭会向目标窗口发送 WM_CLOSE。"
                "这里只控制已运行的桌面窗口，不是引擎的 App 启动类。",
                "%1 visible top-level windows. Double-click to focus; Close posts WM_CLOSE "
                "to the target. This only controls windows that are already running, not the "
                "engine's App launcher class.");
  case Text::AppWindowFocusFailedFmt:
    return pick(zh, "无法切换到窗口：%1", "Could not focus the window: %1");
  case Text::AppWindowCloseFailedFmt:
    return pick(zh, "无法关闭窗口：%1", "Could not close the window: %1");
  case Text::ScreenshotNoEditor:
    return pick(zh, "截图已保存，但没有打开的编辑器：\n%1",
                "The screenshot was saved, but no editor is open:\n%1");
  case Text::ScreenshotCanceled:
    return pick(zh, "已取消截图", "Screenshot canceled");
  case Text::OverlayHint:
    return pick(zh, "拖选截图 · Shift 拖选后微调：方向键移动，Shift+方向键改大小，Enter 确认，Esc 取消",
                "Drag to capture · Shift-drag to adjust: arrows move, Shift+arrows resize, Enter saves, Esc cancels");
  case Text::OverlaySizeFmt:
    return pick(zh, "%1 × %2", "%1 × %2");
  case Text::OverlayNoScreens:
    return pick(zh, "未检测到可用屏幕，无法截图。", "No screen is available for capture.");
  case Text::StatusHotkeysFmt:
    return pick(zh, "截图 %1 · 中止 %2", "Screenshot %1 · Stop %2");
  case Text::StatusHotkeyFailedFmt:
    return pick(zh, "全局热键 %1 注册失败：%2", "Global hotkey %1 could not be registered: %2");
  }
  return {};
}

QString localized(Text key)
{
  return Translator::instance().text(key);
}

QString languageKey(Lang language)
{
  return language == Lang::English ? QStringLiteral("en") : QStringLiteral("zh_CN");
}

Lang languageFromKey(const QString& key, Lang fallback)
{
  const QString normalized = key.trimmed();
  if (normalized == QLatin1String("en") || normalized == QLatin1String("en_US") ||
      normalized == QLatin1String("English"))
  {
    return Lang::English;
  }
  if (normalized == QLatin1String("zh_CN") || normalized == QLatin1String("zh") ||
      normalized == QLatin1String("Chinese"))
  {
    return Lang::Chinese;
  }
  return fallback;
}

} // namespace visipilot::ide
