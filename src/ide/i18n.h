// Step 17 UI text for the Qt IDE shell.
//
// The plan (docs/07 Step 17) reserves a .ts/.qm translator for later; this step
// ships an in-code Chinese/English table so switching languages needs no
// lrelease step. Every visible string goes through localized()/Translator::text
// and MainWindow::retranslateUi() re-applies them at runtime.

#pragma once

#include <QObject>
#include <QString>

namespace visipilot::ide
{

enum class Lang
{
  Chinese,
  English,
};

enum class Text
{
  AppTitle,
  WindowTitleFmt,
  FileMenu,
  EditMenu,
  RunMenu,
  ViewMenu,
  ToolsMenu,
  HelpMenu,
  ActionNew,
  ActionNewProject,
  NewProjectTitle,
  NewProjectName,
  NewProjectTemplate,
  ActionOpen,
  ActionOpenRecent,
  ActionSave,
  ActionSaveAs,
  ActionExit,
  ActionUndo,
  ActionRedo,
  ActionCut,
  ActionCopy,
  ActionPaste,
  ActionSelectAll,
  ActionRun,
  ActionStop,
  ThemeMenu,
  ThemeDark,
  ThemeLight,
  ActionFullScreen,
  ActionPreferences,
  ActionWelcome,
  ActionAbout,
  ActionAboutQt,
  WelcomeTab,
  WelcomeTitle,
  WelcomeBody,
  WelcomeHint,
  UntitledScript,
  StatusReady,
  StatusLastRun,
  StatusSaved,
  StatusOpened,
  StatusThemeChanged,
  CloseTitle,
  CloseMessage,
  SaveChangesTitle,
  SaveChangesMessage,
  SaveButton,
  DiscardButton,
  CancelButton,
  Yes,
  No,
  PrefsTitle,
  PrefsTabGeneral,
  PrefsTabHotkeys,
  PrefsTheme,
  PrefsLanguage,
  PrefsTabWidth,
  PrefsFontSize,
  PrefsApiStyle,
  PrefsApiNative,
  PrefsApiCompat,
  PrefsApiBoth,
  PrefsLanguageChinese,
  PrefsLanguageEnglish,
  PrefsBrowse,
  PrefsHotkeysRun,
  PrefsHotkeysStop,
  PrefsHotkeysScreenshot,
  PrefsHotkeysHint,
  PrefsTabInput,
  PrefsMouseMoveDelay,
  PrefsMouseClickHold,
  PrefsMouseDoubleClickInterval,
  PrefsMousePostClickDelay,
  PrefsKeyPressDuration,
  PrefsKeyInterval,
  PrefsTextTypingInterval,
  PrefsScrollDelay,
  PrefsInputTimingHint,
  PrefsOk,
  PrefsCancel,
  OpenScriptTitle,
  SaveScriptTitle,
  ScriptFilter,
  ExeFilter,
  ErrorTitle,
  ErrorOpenFailed,
  ErrorSaveFailed,
  ErrorImageFailed,
  FileMissing,
  AboutTitle,
  AboutText,
  NoRecentFiles,
  ClearRecentFiles,
  ActionOpenProjectFolder,
  ActionInsertImage,
  ActionCaptureInsert,
  ActionToggleConsole,
  OpenProjectFolderTitle,
  OpenProjectFolderEmpty,
  ProjectEntryMissing,
  ProjectNameInvalid,
  InsertImageTitle,
  ImageFilter,
  ScreenshotInserted,
  ScreenshotFailed,
  RenameImageTitle,
  RenameImageLabel,
  ImageSettingsTitle,
  ImageSettingsPath,
  ImageSettingsBrowse,
  ImageSettingsSimilarity,
  ImageSettingsOffsetX,
  ImageSettingsOffsetY,
  ImageSettingsExact,
  ImageSettingsApply,
  ImageSettingsMatchTab,
  ImageSettingsOffsetTab,
  ImageSettingsScoreFmt,
  ImageSettingsOffsetHint,
  ActionImageSettings,
  PreviewTitle,
  PreviewNoImage,
  PreviewNoMatch,
  PreviewMatchScoreFmt,
  PreviewMatchStateOk,
  PreviewMatchStateLow,
  PreviewClickHint,
  PreviewClickInfoFmt,
  PreviewClickNoMatch,
  PreviewBelowThresholdFmt,
  PreviewClickDisabledHint,
  PreviewEngineMissing,
  PreviewEngineFailedFmt,
  PreviewEngineTimeoutFmt,
  PreviewCaptureFailedFmt,
  PreviewTargetMissingFmt,
  PreviewAlgorithm,
  PreviewAlgorithmAuto,
  PreviewAlgorithmSqdiff,
  PreviewAlgorithmCcorr,
  PreviewAlgorithmCcoeff,
  FileBrowserTitle,
  FileBrowserOpenFolder,
  FileBrowserOpen,
  FileBrowserReveal,
  FileBrowserRefresh,
  FileBrowserCollapse,
  FileBrowserFilter,
  FileBrowserNoFolder,
  ConsoleTitle,
  A11yScriptEditor,
  A11yConsole,
  A11yTabs,
  ConsoleClear,
  ConsoleCopy,
  ConsoleClearHint,
  ConsoleCopyHint,
  ConsoleIdle,
  ConsoleRunning,
  ConsoleStopping,
  ConsoleFinishedFmt,
  ConsoleStoppedFmt,
  RunNoScriptMessage,
  StatusRunStartedFmt,
  StatusRunFinishedFmt,
  StatusRunStopped,
  StatusRunFailedFmt,
  StatusPythonPathMissing,
  StatusCaptureStarted,
  StatusImageInserted,
  PrefsPythonExecutable,
  PrefsPythonPath,
  PrefsPythonHint,
  ActionAppWindows,
  AppWindowTitle,
  AppWindowTitleColumn,
  AppWindowProcessColumn,
  AppWindowRefresh,
  AppWindowActivate,
  AppWindowClose,
  AppWindowHint,
  AppWindowFocusFailedFmt,
  AppWindowCloseFailedFmt,
  ScreenshotNoEditor,
  ScreenshotCanceled,
  OverlayHint,
  OverlaySizeFmt,
  OverlayNoScreens,
  StatusHotkeysFmt,
  StatusHotkeyFailedFmt,
};

// Process-wide current language; emits languageChanged() after a real switch so
// every window and dialog can retranslate itself.
class Translator final : public QObject
{
  Q_OBJECT

public:
  static Translator& instance();

  Lang language() const;
  void setLanguage(Lang language);

  QString text(Text key) const;

signals:
  void languageChanged(Lang language);

private:
  explicit Translator(QObject* parent = nullptr);

  Lang language_ = Lang::Chinese;
};

// Convenience wrapper so call sites read as localized(Text::ActionRun).
QString localized(Text key);

// QSettings spelling of the language ("zh_CN" / "en").
QString languageKey(Lang language);
Lang languageFromKey(const QString& key, Lang fallback = Lang::Chinese);

} // namespace visipilot::ide
