// Main IDE window. Step 18 supplies the inline-image script editor, console
// dock and script runner; Step 19 adds global hotkeys, the Qt capture overlay
// and the application-window dialog. Step 22 adds the closable welcome tab, the
// image-settings dialog and a VS Code-style file explorer dock; the main window
// keeps a single menu bar (no action toolbar).
//
// The window still links Qt (+ Win32 user32 for the hotkeys/window list) only.
// Scripts run as system-Python child processes and screenshots come from the
// IDE-side QScreen overlay, so the MSVCRT IDE never loads the UCRT engine DLLs.

#pragma once

#include <QDockWidget>
#include <QMainWindow>
#include <QStringList>

#include "i18n.h"
#include "theme.h"

class QAction;
class QActionGroup;
class QCloseEvent;
class QDockWidget;
class QFileSystemModel;
class QImage;
class QLabel;
class QLineEdit;
class QMenu;
class QModelIndex;
class QTabWidget;
class QToolButton;
class QTreeView;

namespace visipilot::ide
{

class CaptureOverlay;
class Console;
class Editor;
class HotkeyManager;
class ScriptRunner;

// Left-side file explorer (VS Code style): a QFileSystemModel-backed tree with
// an "Open Folder" header and a root-path label. The dock only presents files;
// MainWindow decides what opening a path means.
class FileBrowserDock final : public QDockWidget
{
  Q_OBJECT

public:
  explicit FileBrowserDock(QWidget* parent = nullptr);

  void setRootPath(const QString& path);
  QString rootPath() const;
  void retranslateUi();

  // Localized file-tree context menu (Open / Show in Explorer). The caller owns
  // the returned menu; CTest uses it to verify the action texts.
  QMenu* createContextMenu(const QModelIndex& index);

signals:
  void rootPathChanged(const QString& path);
  void fileActivated(const QString& path);
  void openFolderRequested();
  void openRequested(const QString& path);
  void revealRequested(const QString& path);

private:
  void showContextMenu(const QPoint& position);
  void applyNameFilter(const QString& text);
  void refreshRoot();

  QFileSystemModel* model_ = nullptr;
  QTreeView* tree_ = nullptr;
  QLineEdit* pathEdit_ = nullptr;
  QLineEdit* filterEdit_ = nullptr;
  QToolButton* openFolderButton_ = nullptr;
  QToolButton* refreshButton_ = nullptr;
  QToolButton* revealButton_ = nullptr;
  QToolButton* collapseButton_ = nullptr;
  QString rootPath_;
};

class WelcomePage;

class MainWindow final : public QMainWindow
{
  Q_OBJECT

public:
  explicit MainWindow(QWidget* parent = nullptr);
  ~MainWindow() override;

  // Re-reads theme and language settings; used after the preferences
  // dialog closes (accepted or cancelled).
  void applyPreferences();

  // Opens a Python script or a project directory (.vpt or .sikuli).
  void openPath(const QString& path);
  bool createProject(const QString& parent, const QString& name, const QString& templateId,
                     QString* error);

  // Headless runs (--self-test, --screenshot) must not block on the exit
  // confirmation dialog, which would be invisible under the offscreen platform.
  // Geometry is only persisted for interactive sessions as well.
  void setExitConfirmationEnabled(bool enabled);

protected:
  void closeEvent(QCloseEvent* event) override;

private:
  void createActions();
  void createMenus();
  void createCentralWidget();
  void createConsoleDock();
  void createFileBrowserDock();
  void createStatusBar();
  void retranslateUi();
  void updateWindowTitle();
  void updateThemeActions();
  void updateEditorActions();
  void applyShortcuts();
  void updateRecentFilesMenu();
  void loadRecentFiles();
  void addRecentFile(const QString& path);

  void newScript();
  void newProject();
  void openScript();
  void openProjectFolder();
  void openScriptFile(const QString& path, bool addToRecent = true);
  void openProjectFolderPath(const QString& path);
  void openRecentFile(const QString& path);
  void saveScript();
  void saveScriptAs();
  void closeTab(int index);
  void showPreferences();
  void showWelcomeTab();
  void showAbout();
  void toggleFullScreen();
  void runScript();
  void stopScript();
  void restoreAfterRun();
  void insertImage();
  void showAppWindows();
  enum class CaptureSource
  {
    Hotkey,
    Menu,
  };
  void startCapture(CaptureSource source);
  void restoreAfterCapture();
  void handleCaptured(const QImage& image, const QString& filePath);
  void handleCaptureCanceled();
  void handleCaptureFailed(const QString& reason);
  void finishCapture();
  void applyHotkeys(bool interactive);
  void updateHotkeyStatus();
  QString captureDirectory() const;
  bool ensureSavedForRun(Editor* editor);
  void setTheme(Theme theme);
  void applyTheme(Theme theme);

  void setFileBrowserRoot(const QString& path, bool pinned = false);
  void chooseFileBrowserRoot();
  void openFileBrowserEntry(const QString& path);
  void revealInExplorer(const QString& path);

  Editor* currentEditor() const;
  Editor* findOpenEditor(const QString& path) const;
  Editor* addEditor(const QString& filePath, const QString& contents);
  void updateTabTitle(Editor* editor);
  QString editorName(const Editor* editor) const;
  bool saveEditor(Editor* editor, bool saveAs);
  bool maybeSaveEditor(Editor* editor);
  bool maybeSaveAll();
  QString lastScriptDir() const;

  QTabWidget* tabs_ = nullptr;
  WelcomePage* welcomePage_ = nullptr;
  QLabel* readyLabel_ = nullptr;
  QLabel* lastRunLabel_ = nullptr;
  QLabel* hotkeyLabel_ = nullptr;
  QMenu* fileMenu_ = nullptr;
  QMenu* editMenu_ = nullptr;
  QMenu* runMenu_ = nullptr;
  QMenu* viewMenu_ = nullptr;
  QMenu* toolsMenu_ = nullptr;
  QMenu* helpMenu_ = nullptr;
  QMenu* recentMenu_ = nullptr;
  QMenu* themeMenu_ = nullptr;
  QActionGroup* themeGroup_ = nullptr;

  QAction* actionNew_ = nullptr;
  QAction* actionNewProject_ = nullptr;
  QAction* actionOpen_ = nullptr;
  QAction* actionOpenProjectFolder_ = nullptr;
  QAction* actionSave_ = nullptr;
  QAction* actionSaveAs_ = nullptr;
  QAction* actionExit_ = nullptr;
  QAction* actionUndo_ = nullptr;
  QAction* actionRedo_ = nullptr;
  QAction* actionCut_ = nullptr;
  QAction* actionCopy_ = nullptr;
  QAction* actionPaste_ = nullptr;
  QAction* actionInsertImage_ = nullptr;
  QAction* actionRun_ = nullptr;
  QAction* actionStop_ = nullptr;
  QAction* actionCheck_ = nullptr;
  QAction* actionCapture_ = nullptr;
  QAction* actionAppWindows_ = nullptr;
  QAction* actionToggleConsole_ = nullptr;
  QAction* actionFileBrowser_ = nullptr;
  QAction* actionPreferences_ = nullptr;
  QAction* actionFullScreen_ = nullptr;
  QAction* actionThemeDark_ = nullptr;
  QAction* actionThemeLight_ = nullptr;
  QAction* actionWelcome_ = nullptr;
  QAction* actionAbout_ = nullptr;
  QAction* actionAboutQt_ = nullptr;

  Console* console_ = nullptr;
  QDockWidget* consoleDock_ = nullptr;
  FileBrowserDock* fileBrowserDock_ = nullptr;
  ScriptRunner* runner_ = nullptr;
  HotkeyManager* hotkeys_ = nullptr;
  CaptureSource captureSource_ = CaptureSource::Menu;
  CaptureOverlay* overlay_ = nullptr;

  QStringList recentFiles_;
  Theme theme_ = Theme::Dark;
  int untitledCounter_ = 0;
  bool exitConfirmationEnabled_ = true;
  bool fileBrowserRootPinned_ = false;
  QString fileBrowserInitialRoot_;
  bool fileBrowserInitialPinned_ = false;
  bool minimizedForRun_ = false;
  QString currentRunName_;
};

} // namespace visipilot::ide
