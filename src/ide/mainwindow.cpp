#include "mainwindow.h"
#include "welcome_page.h"
#include <QSignalBlocker>
#include "project_diagnostics.h"
#include "project_paths.h"

#include "app_window.h"
#include "capture_overlay.h"
#include "console.h"
#include "editor/editor.h"
#include "hotkey.h"
#include "preferences.h"
#include "script_runner.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QShortcut>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStringConverter>
#include <QStyle>
#include <QTabWidget>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <utility>

namespace visipilot::ide
{
namespace
{

constexpr int kMaxRecentFiles = 10;
constexpr const char* kFileBrowserRootKey = "fileBrowserRoot";

QString settingKey(const char* key)
{
  return QString::fromLatin1(key);
}

QString hotkeySettingKey(HotkeyAction action)
{
  return settingKey(action == HotkeyAction::Screenshot ? settings_key::kHotkeyScreenshot
                                                       : settings_key::kHotkeyStop);
}

QString hotkeyLabel(HotkeyAction action)
{
  return localized(action == HotkeyAction::Screenshot ? Text::PrefsHotkeysScreenshot
                                                      : Text::PrefsHotkeysStop);
}

struct IdeProjectTemplate
{
  const char* id;
  const char* title;
};

constexpr IdeProjectTemplate kProjectTemplates[] = {
    {"blank", "Blank script"},
    {"login", "Login flow"},
    {"capture", "Capture screenshot"},
};

QString projectMainScript(const QString& name, const QString& id)
{
  if (id == QStringLiteral("login"))
  {
    return QStringLiteral("wait(\"username.png\", 10)\n"
                          "click(\"username.png\")\n"
                          "type(\"demo@example.com\")\n"
                          "click(\"password.png\")\n"
                          "type(\"secret\")\n"
                          "click(\"login_button.png\")\n"
                          "wait(\"dashboard.png\", 15)\n");
  }
  if (id == QStringLiteral("capture"))
  {
    return QStringLiteral("capture(\"screenshot.png\")\n"
                          "print(\"saved screenshot.png\")\n");
  }
  // QJsonDocument serializes an array at the root; use its quoted string element.
  const QByteArray greeting = QJsonDocument(QJsonArray{QStringLiteral("Hello from ") + name})
                                  .toJson(QJsonDocument::Compact);
  return QStringLiteral("print(%1)\n\n# click(\"button.png\")\n")
      .arg(QString::fromUtf8(greeting.mid(1, greeting.size() - 2)));
}

bool writeProjectFile(const QString& path, const QByteArray& data, QString* error)
{
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
  {
    *error = file.errorString();
    return false;
  }
  if (file.write(data) != data.size())
  {
    *error = file.errorString();
    return false;
  }
  return true;
}

bool createProjectScaffold(const QString& directory, const QString& name, const QString& id,
                           QString* error)
{
  QDir project(directory);
  if (project.exists() && !project.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty())
  {
    *error = QStringLiteral("project directory is not empty");
    return false;
  }
  if (!QDir().mkpath(directory) || !QDir().mkpath(directory + QStringLiteral("/images")))
  {
    *error = QStringLiteral("cannot create project directory");
    return false;
  }

  QJsonObject manifest;
  manifest.insert(QStringLiteral("name"), name);
  manifest.insert(QStringLiteral("template"), id);
  manifest.insert(QStringLiteral("entry"), QStringLiteral("main.py"));
  manifest.insert(QStringLiteral("version"), 1);
  const QByteArray manifestJson = QJsonDocument(manifest).toJson(QJsonDocument::Indented);

  const QString readme =
      QStringLiteral("# %1\n\nVisiPilot project created from the `%2` template.\n\n"
                     "Run `python -m visipilot.runner main.py`.\n")
          .arg(name, id);
  if (!writeProjectFile(directory + QStringLiteral("/main.py"),
                        projectMainScript(name, id).toUtf8(), error) ||
      !writeProjectFile(directory + QStringLiteral("/visipilot.json"), manifestJson, error) ||
      !writeProjectFile(directory + QStringLiteral("/README.md"), readme.toUtf8(), error) ||
      !writeProjectFile(directory + QStringLiteral("/images/README.txt"),
                        QByteArrayLiteral("Put screenshots and template PNG files here.\n"),
                        error))
  {
    return false;
  }
  return true;
}

} // namespace

// ---------------------------------------------------------------------------
// FileBrowserDock
// ---------------------------------------------------------------------------

FileBrowserDock::FileBrowserDock(QWidget* parent) : QDockWidget(parent)
{
  setObjectName(QStringLiteral("fileBrowserDock"));
  setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
              QDockWidget::DockWidgetClosable);

  auto* container = new QWidget(this);
  container->setObjectName(QStringLiteral("fileBrowserBody"));
  auto* layout = new QVBoxLayout(container);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);

  auto* pathRow = new QHBoxLayout();
  pathRow->setSpacing(6);
  pathEdit_ = new QLineEdit(container);
  pathEdit_->setObjectName(QStringLiteral("fileBrowserPath"));
  pathEdit_->setReadOnly(true);
  pathEdit_->setFrame(false);
  pathEdit_->setCursorPosition(0);
  pathEdit_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  pathRow->addWidget(pathEdit_, 1);

  openFolderButton_ = new QToolButton(container);
  openFolderButton_->setObjectName(QStringLiteral("fileBrowserOpenFolder"));
  openFolderButton_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  openFolderButton_->setIcon(style()->standardIcon(QStyle::SP_DirOpenIcon));
  openFolderButton_->setFixedSize(26, 26);
  connect(openFolderButton_, &QToolButton::clicked, this, &FileBrowserDock::openFolderRequested);
  pathRow->addWidget(openFolderButton_);
  layout->addLayout(pathRow);

  auto* actionRow = new QHBoxLayout();
  actionRow->setSpacing(4);
  filterEdit_ = new QLineEdit(container);
  filterEdit_->setObjectName(QStringLiteral("fileBrowserFilter"));
  filterEdit_->setClearButtonEnabled(true);
  filterEdit_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  actionRow->addWidget(filterEdit_, 1);

  auto makeButton = [container](const QString& objectName, QStyle::StandardPixmap icon)
  {
    auto* button = new QToolButton(container);
    button->setObjectName(objectName);
    button->setAutoRaise(true);
    button->setIcon(button->style()->standardIcon(icon));
    button->setIconSize(QSize(16, 16));
    button->setFixedSize(26, 26);
    return button;
  };
  refreshButton_ = makeButton(QStringLiteral("fileBrowserRefresh"), QStyle::SP_BrowserReload);
  revealButton_ = makeButton(QStringLiteral("fileBrowserReveal"), QStyle::SP_DirLinkIcon);
  collapseButton_ = makeButton(QStringLiteral("fileBrowserCollapse"), QStyle::SP_ArrowUp);
  actionRow->addWidget(refreshButton_);
  actionRow->addWidget(revealButton_);
  actionRow->addWidget(collapseButton_);
  layout->addLayout(actionRow);

  model_ = new QFileSystemModel(this);
  model_->setFilter(QDir::AllDirs | QDir::Files | QDir::NoDotAndDotDot);
  model_->setReadOnly(true);
  model_->setNameFilterDisables(false);

  tree_ = new QTreeView(container);
  tree_->setObjectName(QStringLiteral("fileBrowserTree"));
  tree_->setModel(model_);
  tree_->setHeaderHidden(true);
  tree_->setRootIsDecorated(true);
  tree_->setUniformRowHeights(true);
  tree_->setAnimated(true);
  tree_->setIndentation(14);
  tree_->setIconSize(QSize(16, 16));
  tree_->setSortingEnabled(true);
  tree_->sortByColumn(0, Qt::AscendingOrder);
  tree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
  tree_->setContextMenuPolicy(Qt::CustomContextMenu);
  tree_->setExpandsOnDoubleClick(true);
  tree_->setFrameShape(QFrame::NoFrame);
  for (int column = 1; column < model_->columnCount(); ++column)
  {
    tree_->setColumnHidden(column, true);
  }
  connect(tree_, &QTreeView::doubleClicked, this,
          [this](const QModelIndex& index)
          {
            if (index.isValid() && !model_->isDir(index))
            {
              emit fileActivated(model_->filePath(index));
            }
          });
  connect(tree_, &QTreeView::customContextMenuRequested, this, &FileBrowserDock::showContextMenu);
  layout->addWidget(tree_, 1);

  pathEdit_->setAccessibleName(localized(Text::FileBrowserTitle));
  filterEdit_->setAccessibleName(localized(Text::FileBrowserFilter));
  tree_->setAccessibleName(localized(Text::FileBrowserTitle));
  tree_->setAccessibleDescription(localized(Text::FileBrowserFilter));

  auto* refreshShortcut = new QShortcut(QKeySequence::Refresh, tree_);
  refreshShortcut->setObjectName(QStringLiteral("fileBrowserRefreshShortcut"));
  connect(refreshShortcut, &QShortcut::activated, this, &FileBrowserDock::refreshRoot);
  auto* parentShortcut = new QShortcut(QKeySequence(Qt::Key_Backspace), tree_);
  parentShortcut->setObjectName(QStringLiteral("fileBrowserParentShortcut"));
  connect(parentShortcut, &QShortcut::activated, this,
          [this]
          {
            const QString root = rootPath();
            if (root.isEmpty())
            {
              return;
            }
            const QString parent = QFileInfo(root).dir().absolutePath();
            if (!parent.isEmpty() && parent != root)
            {
              setRootPath(parent);
            }
          });

  connect(filterEdit_, &QLineEdit::textChanged, this, &FileBrowserDock::applyNameFilter);
  connect(refreshButton_, &QToolButton::clicked, this, &FileBrowserDock::refreshRoot);
  connect(revealButton_, &QToolButton::clicked, this,
          [this]
          {
            if (!rootPath_.isEmpty())
            {
              emit revealRequested(rootPath_);
            }
          });
  connect(collapseButton_, &QToolButton::clicked, this, [this] { tree_->collapseAll(); });

  setWidget(container);
  retranslateUi();
}

void FileBrowserDock::setRootPath(const QString& path)
{
  const QFileInfo info(path);
  if (!info.exists() || !info.isDir())
  {
    return;
  }
  const QString absolute = info.absoluteFilePath();
  if (absolute == rootPath_)
  {
    tree_->setRootIndex(model_->index(rootPath_));
    return;
  }

  rootPath_ = absolute;
  model_->setRootPath(rootPath_);
  tree_->setRootIndex(model_->index(rootPath_));
  tree_->expand(model_->index(rootPath_));

  const QString native = QDir::toNativeSeparators(rootPath_);
  pathEdit_->setText(native);
  pathEdit_->setToolTip(native);
  pathEdit_->setCursorPosition(native.size());
  emit rootPathChanged(rootPath_);
}

QString FileBrowserDock::rootPath() const
{
  return rootPath_;
}

void FileBrowserDock::applyNameFilter(const QString& text)
{
  const QString filter = text.trimmed();
  if (filter.isEmpty())
  {
    model_->setNameFilters({});
  }
  else
  {
    model_->setNameFilters({QStringLiteral("*%1*").arg(filter)});
  }
  model_->setNameFilterDisables(false);
}

void FileBrowserDock::refreshRoot()
{
  if (rootPath_.isEmpty())
  {
    return;
  }
  model_->setRootPath(QString());
  model_->setRootPath(rootPath_);
  tree_->setRootIndex(model_->index(rootPath_));
  tree_->expand(model_->index(rootPath_));
}

void FileBrowserDock::retranslateUi()
{
  setWindowTitle(localized(Text::FileBrowserTitle));
  if (openFolderButton_ != nullptr)
  {
    openFolderButton_->setText(localized(Text::FileBrowserOpenFolder));
    openFolderButton_->setToolTip(localized(Text::FileBrowserOpenFolder));
  }
  if (filterEdit_ != nullptr)
  {
    filterEdit_->setPlaceholderText(localized(Text::FileBrowserFilter));
  }
  if (pathEdit_ != nullptr)
  {
    pathEdit_->setPlaceholderText(localized(Text::FileBrowserNoFolder));
  }
  if (refreshButton_ != nullptr)
  {
    refreshButton_->setToolTip(localized(Text::FileBrowserRefresh));
  }
  if (revealButton_ != nullptr)
  {
    revealButton_->setToolTip(localized(Text::FileBrowserReveal));
  }
  if (collapseButton_ != nullptr)
  {
    collapseButton_->setToolTip(localized(Text::FileBrowserCollapse));
  }
}

QMenu* FileBrowserDock::createContextMenu(const QModelIndex& index)
{
  if (!index.isValid())
  {
    return nullptr;
  }
  auto* menu = new QMenu(this);
  menu->addAction(localized(Text::FileBrowserOpen));
  menu->addAction(localized(Text::FileBrowserReveal));
  return menu;
}

void FileBrowserDock::showContextMenu(const QPoint& position)
{
  const QModelIndex index = tree_->indexAt(position);
  if (!index.isValid())
  {
    return;
  }

  const QString path = model_->filePath(index);
  QMenu* menu = createContextMenu(index);
  if (menu == nullptr)
  {
    return;
  }
  QAction* open = menu->actions().value(0);
  QAction* reveal = menu->actions().value(1);
  QAction* chosen = menu->exec(tree_->viewport()->mapToGlobal(position));
  menu->deleteLater();
  if (chosen == open)
  {
    emit openRequested(path);
  }
  else if (chosen == reveal)
  {
    emit revealRequested(path);
  }
}

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent)
{
  setObjectName(QStringLiteral("mainWindow"));
  setMinimumSize(900, 600);
  resize(1200, 800);

  QSettings settings;
  theme_ = themeFromKey(
      settings.value(settingKey(settings_key::kTheme), QString::fromLatin1(defaults::kTheme))
          .toString());
  if (!restoreGeometry(settings.value(settingKey(settings_key::kWindowGeometry)).toByteArray()))
  {
    resize(1200, 800);
  }

  createActions();
  createMenus();
  createCentralWidget();
  createConsoleDock();
  createFileBrowserDock();
  restoreState(settings.value(settingKey(settings_key::kWindowState)).toByteArray());
  fileBrowserDock_->show();
  consoleDock_->show();
  createStatusBar();
  loadRecentFiles();
  retranslateUi();
  updateThemeActions();
  updateEditorActions();

  runner_ = new ScriptRunner(this);
  connect(runner_, &ScriptRunner::outputReceived, console_, &Console::appendStdout);
  connect(runner_, &ScriptRunner::errorReceived, console_, &Console::appendStderr);
  connect(runner_, &ScriptRunner::started, this, [this] { console_->setRunning(); });
  connect(runner_, &ScriptRunner::stateChanged, this,
          [this](ScriptRunner::State) { updateEditorActions(); });
  connect(runner_, &ScriptRunner::finished, this,
          [this](int exitCode, QProcess::ExitStatus exitStatus)
          {
            const bool crashed = exitStatus == QProcess::CrashExit;
            console_->setFinished(exitCode, crashed);
            if (!currentRunName_.isEmpty())
            {
              lastRunLabel_->setText(
                  localized(Text::StatusRunFinishedFmt).arg(currentRunName_).arg(exitCode));
            }
            if (crashed)
            {
              statusBar()->showMessage(localized(Text::StatusRunStopped), 5000);
            }
            restoreAfterRun();
            updateEditorActions();
          });
  connect(runner_, &ScriptRunner::launchFailed, this,
          [this](const QString& message)
          {
            console_->appendStderr(message + QLatin1Char('\n'));
            statusBar()->showMessage(localized(Text::StatusRunFailedFmt).arg(message), 8000);
            restoreAfterRun();
            updateEditorActions();
          });

  hotkeys_ = new HotkeyManager(this);
  connect(hotkeys_, &HotkeyManager::screenshotRequested, this,
          [this] { startCapture(CaptureSource::Hotkey); });
  connect(hotkeys_, &HotkeyManager::stopRequested, this,
          [this]
          {
            // The global stop hotkey is a no-op when nothing is running.
            if (runner_ != nullptr && runner_->isRunning())
            {
              stopScript();
            }
          });
  applyHotkeys(false);

  applyShortcuts();

  connect(&Translator::instance(), &Translator::languageChanged, this,
          [this](Lang) { retranslateUi(); });
}

MainWindow::~MainWindow()
{
  delete overlay_;
  overlay_ = nullptr;
  if (runner_ != nullptr)
  {
    runner_->shutdown();
  }
}

void MainWindow::setExitConfirmationEnabled(bool enabled)
{
  exitConfirmationEnabled_ = enabled;
}

void MainWindow::openPath(const QString& path)
{
  if (!path.isEmpty())
  {
    openScriptFile(QFileInfo(path).absoluteFilePath());
  }
}

void MainWindow::applyShortcuts()
{
  QSettings settings;
  const auto loadSequence = [&settings](const char* key, const char* fallback)
  {
    return QKeySequence(settings.value(settingKey(key), QString::fromLatin1(fallback)).toString(),
                        QKeySequence::PortableText);
  };

  QList<QKeySequence> runSequences{QKeySequence(QStringLiteral("F5"))};
  const QKeySequence run = loadSequence(settings_key::kHotkeyRun, defaults::kRunHotkey);
  if (!run.isEmpty() && !runSequences.contains(run))
  {
    runSequences.append(run);
  }
  actionRun_->setShortcuts(runSequences);

  QList<QKeySequence> stopSequences{QKeySequence(QStringLiteral("Shift+F5"))};
  const QKeySequence stop = loadSequence(settings_key::kHotkeyStop, defaults::kStopHotkey);
  if (!stop.isEmpty() && !stopSequences.contains(stop))
  {
    stopSequences.append(stop);
  }
  actionStop_->setShortcuts(stopSequences);

  const QKeySequence screenshot =
      loadSequence(settings_key::kHotkeyScreenshot, defaults::kScreenshotHotkey);
  if (!screenshot.isEmpty())
  {
    actionCapture_->setShortcut(screenshot);
  }
}

void MainWindow::createActions()
{
  actionNew_ = new QAction(this);
  actionNew_->setObjectName(QStringLiteral("actionNew"));
  actionNew_->setShortcut(QKeySequence::New);
  connect(actionNew_, &QAction::triggered, this, &MainWindow::newScript);

  actionNewProject_ = new QAction(this);
  actionNewProject_->setObjectName(QStringLiteral("actionNewProject"));
  actionNewProject_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+N")));
  connect(actionNewProject_, &QAction::triggered, this, &MainWindow::newProject);

  actionOpen_ = new QAction(this);
  actionOpen_->setShortcut(QKeySequence::Open);
  connect(actionOpen_, &QAction::triggered, this, &MainWindow::openScript);

  actionOpenProjectFolder_ = new QAction(this);
  actionOpenProjectFolder_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+O")));
  connect(actionOpenProjectFolder_, &QAction::triggered, this, &MainWindow::openProjectFolder);

  actionSave_ = new QAction(this);
  actionSave_->setShortcut(QKeySequence::Save);
  connect(actionSave_, &QAction::triggered, this, &MainWindow::saveScript);

  actionSaveAs_ = new QAction(this);
  actionSaveAs_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
  connect(actionSaveAs_, &QAction::triggered, this, &MainWindow::saveScriptAs);

  actionExit_ = new QAction(this);
  actionExit_->setShortcut(QKeySequence::Quit);
  connect(actionExit_, &QAction::triggered, this, &QWidget::close);

  actionUndo_ = new QAction(this);
  actionUndo_->setShortcut(QKeySequence::Undo);
  connect(actionUndo_, &QAction::triggered, this,
          [this]
          {
            if (auto* editor = currentEditor())
            {
              editor->undo();
            }
          });

  actionRedo_ = new QAction(this);
  actionRedo_->setShortcut(QKeySequence::Redo);
  connect(actionRedo_, &QAction::triggered, this,
          [this]
          {
            if (auto* editor = currentEditor())
            {
              editor->redo();
            }
          });

  actionCut_ = new QAction(this);
  actionCut_->setShortcut(QKeySequence::Cut);
  connect(actionCut_, &QAction::triggered, this,
          [this]
          {
            if (auto* editor = currentEditor())
            {
              editor->cut();
            }
          });

  actionCopy_ = new QAction(this);
  actionCopy_->setShortcut(QKeySequence::Copy);
  connect(actionCopy_, &QAction::triggered, this,
          [this]
          {
            if (auto* editor = currentEditor())
            {
              editor->copy();
            }
          });

  actionPaste_ = new QAction(this);
  actionPaste_->setShortcut(QKeySequence::Paste);
  connect(actionPaste_, &QAction::triggered, this,
          [this]
          {
            if (auto* editor = currentEditor())
            {
              editor->paste();
            }
          });

  actionInsertImage_ = new QAction(this);
  actionInsertImage_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+I")));
  connect(actionInsertImage_, &QAction::triggered, this, &MainWindow::insertImage);

  actionRun_ = new QAction(this);
  actionRun_->setObjectName(QStringLiteral("actionRun"));
  connect(actionRun_, &QAction::triggered, this, &MainWindow::runScript);

  actionStop_ = new QAction(this);
  actionStop_->setObjectName(QStringLiteral("actionStop"));
  connect(actionStop_, &QAction::triggered, this, &MainWindow::stopScript);

  actionCapture_ = new QAction(this);
  actionCapture_->setObjectName(QStringLiteral("actionCapture"));
  connect(actionCapture_, &QAction::triggered, this,
          [this] { startCapture(CaptureSource::Menu); });

  actionAppWindows_ = new QAction(this);
  connect(actionAppWindows_, &QAction::triggered, this, &MainWindow::showAppWindows);

  actionToggleConsole_ = new QAction(this);
  actionToggleConsole_->setObjectName(QStringLiteral("actionToggleConsole"));
  actionToggleConsole_->setCheckable(true);
  actionToggleConsole_->setChecked(true);
  actionToggleConsole_->setShortcut(QKeySequence(QStringLiteral("Ctrl+`")));

  actionFileBrowser_ = new QAction(this);
  actionFileBrowser_->setObjectName(QStringLiteral("actionFileBrowser"));
  actionFileBrowser_->setCheckable(true);
  actionFileBrowser_->setChecked(true);
  connect(actionFileBrowser_, &QAction::toggled, this,
          [this](bool visible)
          {
            if (fileBrowserDock_ != nullptr)
            {
              fileBrowserDock_->setVisible(visible);
            }
          });

  actionPreferences_ = new QAction(this);
  actionPreferences_->setShortcut(QKeySequence(QStringLiteral("Ctrl+,")));
  connect(actionPreferences_, &QAction::triggered, this, &MainWindow::showPreferences);

  actionFullScreen_ = new QAction(this);
  actionFullScreen_->setShortcut(QKeySequence(QStringLiteral("F11")));
  connect(actionFullScreen_, &QAction::triggered, this, &MainWindow::toggleFullScreen);

  themeGroup_ = new QActionGroup(this);
  themeGroup_->setExclusive(true);

  actionThemeDark_ = new QAction(this);
  actionThemeDark_->setCheckable(true);
  themeGroup_->addAction(actionThemeDark_);
  connect(actionThemeDark_, &QAction::triggered, this, [this] { setTheme(Theme::Dark); });

  actionThemeLight_ = new QAction(this);
  actionThemeLight_->setCheckable(true);
  themeGroup_->addAction(actionThemeLight_);
  connect(actionThemeLight_, &QAction::triggered, this, [this] { setTheme(Theme::Light); });

  actionWelcome_ = new QAction(this);
  actionWelcome_->setObjectName(QStringLiteral("actionWelcome"));
  connect(actionWelcome_, &QAction::triggered, this, &MainWindow::showWelcomeTab);

  actionAbout_ = new QAction(this);
  connect(actionAbout_, &QAction::triggered, this, &MainWindow::showAbout);

  actionAboutQt_ = new QAction(this);
  connect(actionAboutQt_, &QAction::triggered, qApp, &QApplication::aboutQt);
}

void MainWindow::createMenus()
{
  fileMenu_ = menuBar()->addMenu(QString());
  fileMenu_->addAction(actionNew_);
  fileMenu_->addAction(actionNewProject_);
  fileMenu_->addAction(actionOpen_);
  fileMenu_->addAction(actionOpenProjectFolder_);
  recentMenu_ = fileMenu_->addMenu(QString());
  fileMenu_->addSeparator();
  fileMenu_->addAction(actionSave_);
  fileMenu_->addAction(actionSaveAs_);
  fileMenu_->addSeparator();
  fileMenu_->addAction(actionExit_);

  editMenu_ = menuBar()->addMenu(QString());
  editMenu_->addAction(actionUndo_);
  editMenu_->addAction(actionRedo_);
  editMenu_->addSeparator();
  editMenu_->addAction(actionCut_);
  editMenu_->addAction(actionCopy_);
  editMenu_->addAction(actionPaste_);
  editMenu_->addSeparator();
  editMenu_->addAction(actionInsertImage_);

  runMenu_ = menuBar()->addMenu(QString());
  runMenu_->addAction(actionRun_);
  runMenu_->addAction(actionStop_);

  viewMenu_ = menuBar()->addMenu(QString());
  themeMenu_ = viewMenu_->addMenu(QString());
  themeMenu_->addAction(actionThemeDark_);
  themeMenu_->addAction(actionThemeLight_);
  viewMenu_->addSeparator();
  viewMenu_->addAction(actionFileBrowser_);
  viewMenu_->addAction(actionToggleConsole_);
  viewMenu_->addAction(actionFullScreen_);

  toolsMenu_ = menuBar()->addMenu(QString());
  toolsMenu_->addAction(actionCapture_);
  actionCheck_ = toolsMenu_->addAction(QString());
  actionCheck_->setObjectName(QStringLiteral("actionCheckProject"));
  connect(actionCheck_, &QAction::triggered, this, [this] {
    const QString root = currentEditor() ? projectRootFor(currentEditor()->filePath()) : QString();
    if (root.isEmpty()) { statusBar()->showMessage(localized(Text::OpenProjectFolderTitle), 5000); return; }
    showProjectDiagnostics(this, root, configuredPythonExecutable(), configuredPythonPath(),
                           [this](const QString& path, int line) {
                             openScriptFile(path, false);
                             if (auto* editor = findOpenEditor(path)) editor->goToLine(qMax(1, line));
                           });
  });
  toolsMenu_->addAction(actionAppWindows_);
  toolsMenu_->addSeparator();
  toolsMenu_->addAction(actionPreferences_);

  helpMenu_ = menuBar()->addMenu(QString());
  helpMenu_->addAction(actionWelcome_);
  helpMenu_->addSeparator();
  helpMenu_->addAction(actionAbout_);
  helpMenu_->addAction(actionAboutQt_);
}

void MainWindow::createFileBrowserDock()
{
  fileBrowserDock_ = new FileBrowserDock(this);
  addDockWidget(Qt::LeftDockWidgetArea, fileBrowserDock_);
  resizeDocks({fileBrowserDock_}, {250}, Qt::Horizontal);

  connect(fileBrowserDock_, &FileBrowserDock::fileActivated, this,
          [this](const QString& path) { openFileBrowserEntry(path); });
  connect(fileBrowserDock_, &FileBrowserDock::openRequested, this,
          [this](const QString& path) { openFileBrowserEntry(path); });
  connect(fileBrowserDock_, &FileBrowserDock::revealRequested, this, &MainWindow::revealInExplorer);
  connect(fileBrowserDock_, &FileBrowserDock::openFolderRequested, this,
          &MainWindow::chooseFileBrowserRoot);
  connect(fileBrowserDock_, &FileBrowserDock::rootPathChanged, this,
          [this](const QString& path)
          {
            QSettings settings;
            settings.setValue(settingKey(kFileBrowserRootKey), path);
          });
  connect(fileBrowserDock_, &QDockWidget::visibilityChanged, this,
          [this](bool visible)
          {
            if (actionFileBrowser_ != nullptr)
            {
              const QSignalBlocker blocker(actionFileBrowser_);
              actionFileBrowser_->setChecked(!fileBrowserDock_->isHidden());
            }
            if (visible && fileBrowserDock_ != nullptr && fileBrowserDock_->rootPath().isEmpty() &&
                !fileBrowserInitialRoot_.isEmpty())
            {
              setFileBrowserRoot(fileBrowserInitialRoot_, fileBrowserInitialPinned_);
            }

          });

  QSettings settings;
  const QString storedRoot = settings.value(settingKey(kFileBrowserRootKey)).toString();
  const bool storedRootValid = !storedRoot.isEmpty() && QFileInfo(storedRoot).isDir();
  QString root = storedRootValid ? storedRoot : lastScriptDir();
  if (root.isEmpty() || !QFileInfo(root).isDir())
  {
    root = QDir::homePath();
  }
  fileBrowserRootPinned_ = storedRootValid;

  actionFileBrowser_->setChecked(true);
  fileBrowserDock_->show();

  // Set the lazy root after the initial visibility change above, otherwise the
  // dock's visibilityChanged handler would populate it synchronously.
  fileBrowserInitialRoot_ = root;
  fileBrowserInitialPinned_ = storedRootValid;

  // Populating QFileSystemModel (and asking the shell for icons) is the most
  // expensive part of constructing the window. Do it after the first event-loop
  // turn, and only when the dock is actually visible; toggling it on later
  // populates the root lazily.
  QTimer::singleShot(0, this, [this, root, storedRootValid]
                     { if (fileBrowserDock_->rootPath().isEmpty()) setFileBrowserRoot(root, storedRootValid); });
}

void MainWindow::setFileBrowserRoot(const QString& path, bool pinned)
{
  if (fileBrowserDock_ == nullptr)
  {
    return;
  }
  fileBrowserDock_->setRootPath(path);
  if (fileBrowserDock_->rootPath().isEmpty())
  {
    return;
  }
  fileBrowserRootPinned_ = pinned;
  QSettings settings;
  settings.setValue(settingKey(kFileBrowserRootKey), fileBrowserDock_->rootPath());
}

void MainWindow::chooseFileBrowserRoot()
{
  const QString start = fileBrowserDock_ != nullptr && !fileBrowserDock_->rootPath().isEmpty()
                            ? fileBrowserDock_->rootPath()
                            : lastScriptDir();
  const QString path =
      QFileDialog::getExistingDirectory(this, localized(Text::FileBrowserTitle), start);
  if (!path.isEmpty())
  {
    setFileBrowserRoot(path, true);
  }
}

void MainWindow::openFileBrowserEntry(const QString& path)
{
  const QFileInfo info(path);
  if (info.isDir())
  {
    setFileBrowserRoot(info.absoluteFilePath(), true);
    return;
  }
  if (info.suffix().compare(QLatin1String("py"), Qt::CaseInsensitive) == 0)
  {
    openScriptFile(info.absoluteFilePath());
    return;
  }
  QDesktopServices::openUrl(QUrl::fromLocalFile(info.absoluteFilePath()));
}

void MainWindow::revealInExplorer(const QString& path)
{
  const QFileInfo info(path);
  if (!info.exists())
  {
    return;
  }
#ifdef Q_OS_WIN
  QProcess::startDetached(
      QStringLiteral("explorer.exe"),
      {QStringLiteral("/select,"), QDir::toNativeSeparators(info.absoluteFilePath())});
#else
  QDesktopServices::openUrl(
      QUrl::fromLocalFile(info.isDir() ? info.absoluteFilePath() : info.absolutePath()));
#endif
}

void MainWindow::createCentralWidget()
{
  tabs_ = new QTabWidget(this);
  tabs_->setAccessibleName(localized(Text::A11yTabs));
  tabs_->setAccessibleDescription(QStringLiteral("Open script editors"));
  tabs_->setObjectName(QStringLiteral("mainTabs"));
  tabs_->setTabsClosable(true);
  tabs_->setMovable(true);
  connect(tabs_, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
  connect(tabs_, &QTabWidget::currentChanged, this,
          [this](int)
          {
            updateWindowTitle();
            updateEditorActions();
          });

  welcomePage_ = new WelcomePage(tabs_);
  connect(welcomePage_, &WelcomePage::createRequested, actionNewProject_, &QAction::trigger);
  connect(welcomePage_, &WelcomePage::projectRequested, actionOpenProjectFolder_, &QAction::trigger);
  connect(welcomePage_, &WelcomePage::scriptRequested, actionOpen_, &QAction::trigger);
  connect(welcomePage_, &WelcomePage::recentRequested, this, &MainWindow::openRecentFile);

  // The welcome page is a normal closable tab (Step 22): closing it only
  // removes it from the tab bar, Help -> Welcome re-inserts the same page.
  tabs_->addTab(welcomePage_, QString());

  setCentralWidget(tabs_);
}

void MainWindow::createConsoleDock()
{
  console_ = new Console(this);
  consoleDock_ = new QDockWidget(this);
  consoleDock_->setObjectName(QStringLiteral("consoleDock"));
  consoleDock_->setWidget(console_);
  consoleDock_->setAllowedAreas(Qt::BottomDockWidgetArea | Qt::TopDockWidgetArea);
  consoleDock_->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                            QDockWidget::DockWidgetClosable);
  addDockWidget(Qt::BottomDockWidgetArea, consoleDock_);
  resizeDocks({consoleDock_}, {210}, Qt::Vertical);

  connect(actionToggleConsole_, &QAction::toggled, consoleDock_, &QDockWidget::setVisible);
  connect(consoleDock_, &QDockWidget::visibilityChanged, this, [this] {
    const QSignalBlocker blocker(actionToggleConsole_);
    actionToggleConsole_->setChecked(!consoleDock_->isHidden());
  });

  // QPlainTextEdit's default context menu is English; replace it with the i18n
  // table's copy/select-all/clear entries.
  if (auto* output = console_->findChild<QPlainTextEdit*>(QStringLiteral("consoleOutput")))
  {
    output->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(output, &QWidget::customContextMenuRequested, this,
            [this, output](const QPoint& position)
            {
              QMenu menu(output);
              QAction* copy = menu.addAction(localized(Text::ConsoleCopy));
              QAction* selectAll = menu.addAction(localized(Text::ActionSelectAll));
              menu.addSeparator();
              QAction* clear = menu.addAction(localized(Text::ConsoleClear));
              QAction* chosen = menu.exec(output->mapToGlobal(position));
              if (chosen == copy)
              {
                console_->copySelectionOrAll();
              }
              else if (chosen == selectAll)
              {
                QTextCursor cursor = output->textCursor();
                cursor.select(QTextCursor::Document);
                output->setTextCursor(cursor);
              }
              else if (chosen == clear)
              {
                console_->clearOutput();
              }
            });
  }
}

void MainWindow::createStatusBar()
{
  readyLabel_ = new QLabel(this);
  hotkeyLabel_ = new QLabel(this);
  lastRunLabel_ = new QLabel(this);
  statusBar()->addWidget(readyLabel_, 1);
  statusBar()->addPermanentWidget(hotkeyLabel_);
  statusBar()->addPermanentWidget(lastRunLabel_);
  statusBar()->setSizeGripEnabled(true);
}

void MainWindow::retranslateUi()
{
  fileMenu_->setTitle(localized(Text::FileMenu));
  editMenu_->setTitle(localized(Text::EditMenu));
  runMenu_->setTitle(localized(Text::RunMenu));
  viewMenu_->setTitle(localized(Text::ViewMenu));
  toolsMenu_->setTitle(localized(Text::ToolsMenu));
  helpMenu_->setTitle(localized(Text::HelpMenu));
  recentMenu_->setTitle(localized(Text::ActionOpenRecent));
  themeMenu_->setTitle(localized(Text::ThemeMenu));

  actionNew_->setText(localized(Text::ActionNew));
  actionNewProject_->setText(localized(Text::ActionNewProject));
  actionOpen_->setText(localized(Text::ActionOpen));
  actionOpenProjectFolder_->setText(localized(Text::ActionOpenProjectFolder));
  actionSave_->setText(localized(Text::ActionSave));
  actionSaveAs_->setText(localized(Text::ActionSaveAs));
  actionExit_->setText(localized(Text::ActionExit));
  actionUndo_->setText(localized(Text::ActionUndo));
  actionRedo_->setText(localized(Text::ActionRedo));
  actionCut_->setText(localized(Text::ActionCut));
  actionCopy_->setText(localized(Text::ActionCopy));
  actionPaste_->setText(localized(Text::ActionPaste));
  actionInsertImage_->setText(localized(Text::ActionInsertImage));
  actionRun_->setText(localized(Text::ActionRun));
  actionStop_->setText(localized(Text::ActionStop));
  actionCheck_->setText(Translator::instance().language() == Lang::Chinese ? QStringLiteral("检查工程…") : QStringLiteral("Check project…"));
  actionCapture_->setText(localized(Text::ActionCaptureInsert));
  actionAppWindows_->setText(localized(Text::ActionAppWindows));
  actionToggleConsole_->setText(localized(Text::ActionToggleConsole));
  actionFileBrowser_->setText(localized(Text::FileBrowserTitle));
  actionPreferences_->setText(localized(Text::ActionPreferences));
  actionFullScreen_->setText(localized(Text::ActionFullScreen));
  actionThemeDark_->setText(localized(Text::ThemeDark));
  actionThemeLight_->setText(localized(Text::ThemeLight));
  actionWelcome_->setText(localized(Text::ActionWelcome));
  actionAbout_->setText(localized(Text::ActionAbout));
  actionAboutQt_->setText(localized(Text::ActionAboutQt));

  if (consoleDock_ != nullptr)
  {
    consoleDock_->setWindowTitle(localized(Text::ConsoleTitle));
  }
  if (fileBrowserDock_ != nullptr)
  {
    fileBrowserDock_->retranslateUi();
  }

  const int welcomeIndex = tabs_->indexOf(welcomePage_);
  if (welcomeIndex >= 0)
  {
    tabs_->setTabText(welcomeIndex, localized(Text::WelcomeTab));
  }
  for (int index = 0; index < tabs_->count(); ++index)
  {
    if (auto* editor = qobject_cast<Editor*>(tabs_->widget(index)))
    {
      updateTabTitle(editor);
    }
  }

  readyLabel_->setText(localized(Text::StatusReady));
  if (currentRunName_.isEmpty())
  {
    lastRunLabel_->setText(localized(Text::StatusLastRun));
  }
  else
  {
    lastRunLabel_->setText(localized(Text::StatusRunFinishedFmt)
                               .arg(currentRunName_)
                               .arg(runner_ != nullptr ? runner_->lastExitCode() : 0));
  }

  updateRecentFilesMenu();
  updateWindowTitle();
  updateHotkeyStatus();
}

void MainWindow::updateWindowTitle()
{
  QString title = localized(Text::AppTitle);
  if (auto* editor = currentEditor())
  {
    QString name = editorName(editor);
    if (editor->document()->isModified())
    {
      name += QLatin1Char('*');
    }
    title = localized(Text::WindowTitleFmt).arg(name);
  }
  setWindowTitle(title);
}

void MainWindow::updateThemeActions()
{
  actionThemeDark_->setChecked(theme_ == Theme::Dark);
  actionThemeLight_->setChecked(theme_ == Theme::Light);
}

void MainWindow::updateEditorActions()
{
  const bool hasEditor = currentEditor() != nullptr;
  const bool running = runner_ != nullptr && runner_->isRunning();
  actionSave_->setEnabled(hasEditor);
  actionSaveAs_->setEnabled(hasEditor);
  actionUndo_->setEnabled(hasEditor);
  actionRedo_->setEnabled(hasEditor);
  actionCut_->setEnabled(hasEditor);
  actionCopy_->setEnabled(hasEditor);
  actionPaste_->setEnabled(hasEditor);
  actionInsertImage_->setEnabled(true);
  actionRun_->setEnabled(!running);
  actionStop_->setEnabled(running);
}

void MainWindow::updateRecentFilesMenu()
{
  if (welcomePage_) welcomePage_->updateContent(recentFiles_);
  recentMenu_->clear();
  if (recentFiles_.isEmpty())
  {
    auto* empty = recentMenu_->addAction(localized(Text::NoRecentFiles));
    empty->setEnabled(false);
    return;
  }

  for (int index = 0; index < recentFiles_.size(); ++index)
  {
    const QString path = recentFiles_.at(index);
    auto* action = recentMenu_->addAction(
        QStringLiteral("&%1  %2").arg(index + 1).arg(QFileInfo(path).fileName()));
    action->setToolTip(QDir::toNativeSeparators(path));
    connect(action, &QAction::triggered, this, [this, path] { openRecentFile(path); });
  }
  recentMenu_->addSeparator();
  auto* clear = recentMenu_->addAction(localized(Text::ClearRecentFiles));
  connect(clear, &QAction::triggered, this,
          [this]
          {
            recentFiles_.clear();
            QSettings settings;
            settings.setValue(settingKey(settings_key::kRecentFiles), recentFiles_);
            updateRecentFilesMenu();
          });
}

void MainWindow::loadRecentFiles()
{
  QSettings settings;
  recentFiles_ = settings.value(settingKey(settings_key::kRecentFiles)).toStringList();
  updateRecentFilesMenu();
}

void MainWindow::addRecentFile(const QString& path)
{
  const QString absolute = QFileInfo(path).absoluteFilePath();
  recentFiles_.removeAll(absolute);
  recentFiles_.prepend(absolute);
  while (recentFiles_.size() > kMaxRecentFiles)
  {
    recentFiles_.removeLast();
  }
  QSettings settings;
  settings.setValue(settingKey(settings_key::kRecentFiles), recentFiles_);
  updateRecentFilesMenu();
}

void MainWindow::newScript()
{
  addEditor(QString(), QString());
}

void MainWindow::newProject()
{
  const QString parent = QFileDialog::getExistingDirectory(
      this, localized(Text::NewProjectTitle), QDir::homePath());
  if (parent.isEmpty())
  {
    return;
  }
  bool ok = false;
  const QString name = QInputDialog::getText(this, localized(Text::NewProjectTitle),
                                             localized(Text::NewProjectName), QLineEdit::Normal,
                                             QStringLiteral("MyProject"), &ok)
                           .trimmed();
  if (!ok || name.isEmpty())
  {
    return;
  }

  QStringList ids;
  QStringList labels;
  for (const IdeProjectTemplate& item : kProjectTemplates)
  {
    ids.push_back(QString::fromLatin1(item.id));
    labels.push_back(QString::fromLatin1(item.title));
  }
  const QString label = QInputDialog::getItem(this, localized(Text::NewProjectTitle),
                                              localized(Text::NewProjectTemplate), labels, 0, false,
                                              &ok);
  if (!ok)
  {
    return;
  }
  const QString id = ids.value(labels.indexOf(label), QStringLiteral("blank"));
  QString error;
  if (!createProject(parent, name, id, &error))
  {
    QMessageBox::warning(this, localized(Text::NewProjectTitle), error);
  }
}

bool MainWindow::createProject(const QString& parent, const QString& name, const QString& templateId,
                               QString* error)
{
  const bool hasSuffix = name.endsWith(QLatin1String(".vpt"), Qt::CaseInsensitive);
  const QString stem = hasSuffix ? name.chopped(4) : name;
  if (stem.trimmed().isEmpty() || stem == QStringLiteral(".") || stem == QStringLiteral("..") ||
      QFileInfo(QDir::fromNativeSeparators(name)).fileName() != name || name.contains(QLatin1Char(':')))
  {
    *error = localized(Text::ProjectNameInvalid);
    return false;
  }
  const QString directory = QDir(parent).filePath(hasSuffix ? name : name + QStringLiteral(".vpt"));
  if (!createProjectScaffold(directory, stem, templateId, error))
  {
    return false;
  }
  const QString entry = QDir(directory).filePath(QStringLiteral("main.py"));
  openScriptFile(entry);
  if (fileBrowserDock_ != nullptr)
  {
    fileBrowserDock_->setRootPath(directory);
  }
  return true;
}

void MainWindow::openScript()
{
  const QString path = QFileDialog::getOpenFileName(this, localized(Text::OpenScriptTitle),
                                                    lastScriptDir(), localized(Text::ScriptFilter));
  if (!path.isEmpty())
  {
    openScriptFile(path);
  }
}

void MainWindow::openProjectFolder()
{
  const QString path =
      QFileDialog::getExistingDirectory(this, localized(Text::OpenProjectFolderTitle), lastScriptDir());
  if (!path.isEmpty())
  {
    openProjectFolderPath(path);
  }
}

void MainWindow::openProjectFolderPath(const QString& path)
{
  const QDir directory(path);
  if (!directory.exists())
  {
    QMessageBox::warning(this, localized(Text::ErrorTitle),
                         localized(Text::FileMissing).arg(QDir::toNativeSeparators(path)));
    return;
  }

  const QFileInfo folder(directory.absolutePath());
  if (folder.suffix().compare("vpt", Qt::CaseInsensitive) != 0)
  {
    statusBar()->showMessage(localized(Text::OpenProjectFolderTitle), 6000);
    return;
  }
  QStringList entries{folder.completeBaseName() + ".py", QStringLiteral("main.py")};
  QFile manifest(directory.filePath("visipilot.json"));
  if (manifest.exists() || QFileInfo(manifest).isSymLink())
  {
    entries.clear();
    if (insideProject(directory, QFileInfo(manifest)) && manifest.open(QIODevice::ReadOnly))
      entries << QJsonDocument::fromJson(manifest.readAll()).object().value("entry").toString();
  }
  QString entryPath;
  for (const auto& name : entries)
  {
    const QString relative = QDir::fromNativeSeparators(name);
    const QFileInfo file(directory.filePath(relative));
    if (!QDir::isAbsolutePath(relative) && !relative.contains(':') && !relative.split('/').contains("..") &&
        relative.endsWith(".py", Qt::CaseInsensitive) && file.isFile() && insideProject(directory, file))
    {
      entryPath = file.absoluteFilePath();
      break;
    }
  }
  if (entryPath.isEmpty())
  {
    QMessageBox::warning(this, localized(Text::OpenProjectFolderTitle), localized(Text::ProjectEntryMissing));
    return;
  }
  openScriptFile(entryPath, false);
  QSettings settings;
  settings.setValue(settingKey(settings_key::kLastScriptDir), directory.absolutePath());
  addRecentFile(directory.absolutePath());
  if (!fileBrowserRootPinned_)
  {
    setFileBrowserRoot(directory.absolutePath(), false);
  }
  statusBar()->showMessage(localized(Text::StatusOpened).arg(directory.dirName()), 4000);
}

void MainWindow::openScriptFile(const QString& path, bool addToRecent)
{
  if (QFileInfo(path).isDir())
  {
    openProjectFolderPath(path);
    return;
  }

  if (Editor* existing = findOpenEditor(path))
  {
    tabs_->setCurrentWidget(existing);
    if (addToRecent)
    {
      addRecentFile(path);
    }
    if (!fileBrowserRootPinned_)
    {
      setFileBrowserRoot(projectRootFor(path).isEmpty() ? QFileInfo(path).absolutePath() : projectRootFor(path), false);
    }
    return;
  }

  auto* editor = addEditor(path, QString());
  QString error;
  if (!editor->loadFromFile(path, &error))
  {
    tabs_->removeTab(tabs_->indexOf(editor));
    editor->deleteLater();
    QMessageBox::warning(this, localized(Text::ErrorTitle), error);
    return;
  }
  QSettings settings;
  settings.setValue(settingKey(settings_key::kLastScriptDir), QFileInfo(path).absolutePath());
  if (addToRecent)
  {
    addRecentFile(path);
  }
  if (!fileBrowserRootPinned_)
  {
    setFileBrowserRoot(projectRootFor(path).isEmpty() ? QFileInfo(path).absolutePath() : projectRootFor(path), false);
  }
  statusBar()->showMessage(localized(Text::StatusOpened).arg(QFileInfo(path).fileName()), 4000);
}

void MainWindow::openRecentFile(const QString& path)
{
  if (!QFileInfo::exists(path))
  {
    QMessageBox::warning(this, localized(Text::ErrorTitle),
                         localized(Text::FileMissing).arg(QDir::toNativeSeparators(path)));
    recentFiles_.removeAll(path);
    QSettings settings;
    settings.setValue(settingKey(settings_key::kRecentFiles), recentFiles_);
    updateRecentFilesMenu();
    return;
  }
  openScriptFile(path);
}

void MainWindow::saveScript()
{
  if (auto* editor = currentEditor())
  {
    saveEditor(editor, false);
  }
}

void MainWindow::saveScriptAs()
{
  if (auto* editor = currentEditor())
  {
    saveEditor(editor, true);
  }
}

void MainWindow::closeTab(int index)
{
  if (index < 0 || index >= tabs_->count())
  {
    return;
  }

  QWidget* page = tabs_->widget(index);
  if (page == welcomePage_)
  {
    // Keep the welcome page object: Help -> Welcome re-inserts it.
    tabs_->removeTab(index);
    updateWindowTitle();
    updateEditorActions();
    return;
  }

  auto* editor = qobject_cast<Editor*>(page);
  if (editor == nullptr || !maybeSaveEditor(editor))
  {
    return;
  }
  tabs_->removeTab(index);
  editor->deleteLater();
  updateWindowTitle();
  updateEditorActions();
}

void MainWindow::showPreferences()
{
  PreferencesDialog dialog(this);
  // Live preview while the dialog is open. The dialog only writes QSettings on
  // accept(), so applyPreferences() below restores the stored values on cancel.
  connect(&dialog, &PreferencesDialog::previewTheme, this, &MainWindow::applyTheme);
  connect(&dialog, &PreferencesDialog::previewLanguage, this,
          [](Lang language) { Translator::instance().setLanguage(language); });
  dialog.exec();
  applyPreferences();
}

void MainWindow::showWelcomeTab()
{
  if (welcomePage_ == nullptr)
  {
    return;
  }
  int index = tabs_->indexOf(welcomePage_);
  if (index < 0)
  {
    index = tabs_->insertTab(0, welcomePage_, localized(Text::WelcomeTab));
  }
  tabs_->setCurrentIndex(index);
}

void MainWindow::showAbout()
{
  QMessageBox::about(this, localized(Text::AboutTitle),
                     localized(Text::AboutText).arg(QString::fromLatin1(qVersion())));
}

void MainWindow::toggleFullScreen()
{
  if (isFullScreen())
  {
    showNormal();
  }
  else
  {
    showFullScreen();
  }
}

void MainWindow::runScript()
{
  Editor* editor = currentEditor();
  if (editor == nullptr)
  {
    QMessageBox::information(this, localized(Text::ErrorTitle),
                             localized(Text::RunNoScriptMessage));
    return;
  }
  if (runner_->isRunning())
  {
    return;
  }
  if (!ensureSavedForRun(editor))
  {
    return;
  }

  const QString path = editor->filePath();
  const QString python = configuredPythonExecutable();
  const QString pythonPath = configuredPythonPath();

  currentRunName_ = QFileInfo(path).fileName();
  consoleDock_->show();
  consoleDock_->raise();
  console_->setRunning();
  lastRunLabel_->setText(localized(Text::StatusRunStartedFmt).arg(currentRunName_));
  statusBar()->showMessage(localized(Text::StatusRunStartedFmt).arg(currentRunName_), 5000);

  if (pythonPath.isEmpty())
  {
    console_->appendNotice(localized(Text::StatusPythonPathMissing) + QLatin1Char('\n'));
  }

  // Minimize before the child process starts: the first click must not hit the
  // IDE window that is still covering the target. processEvents lets the window
  // manager remove it before Python executes the script.
  if (!isMinimized())
  {
    minimizedForRun_ = true;
    showMinimized();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 100);
  }

  if (!runner_->start(path, python, pythonPath, QFileInfo(path).absolutePath()))
  {
    console_->setIdle();
    lastRunLabel_->setText(localized(Text::StatusLastRun));
    restoreAfterRun();
  }
  updateEditorActions();
}

void MainWindow::restoreAfterRun()
{
  if (!minimizedForRun_)
  {
    return;
  }
  minimizedForRun_ = false;
  setWindowState(windowState() & ~Qt::WindowMinimized);
  show();
  raise();
  activateWindow();
}

void MainWindow::stopScript()
{
  if (runner_ == nullptr || !runner_->isRunning())
  {
    return;
  }
  console_->setStopping();
  statusBar()->showMessage(localized(Text::ConsoleStopping), 4000);
  runner_->stop();
  updateEditorActions();
}

bool MainWindow::ensureSavedForRun(Editor* editor)
{
  if (!editor->document()->isModified() && !editor->filePath().isEmpty())
  {
    return true;
  }
  const bool saved = saveEditor(editor, editor->filePath().isEmpty());
  if (!saved)
  {
    statusBar()->showMessage(localized(Text::StatusRunStopped), 3000);
  }
  return saved;
}

void MainWindow::insertImage()
{
  const QString path = QFileDialog::getOpenFileName(this, localized(Text::InsertImageTitle),
                                                    lastScriptDir(), localized(Text::ImageFilter));
  if (path.isEmpty())
  {
    return;
  }

  Editor* editor = currentEditor();
  if (editor == nullptr)
  {
    editor = addEditor(QString(), QString());
  }
  if (!editor->insertImageFile(path))
  {
    QMessageBox::warning(this, localized(Text::ErrorTitle),
                         localized(Text::ErrorImageFailed).arg(QDir::toNativeSeparators(path)));
    return;
  }
  statusBar()->showMessage(localized(Text::StatusImageInserted).arg(QFileInfo(path).fileName()),
                           4000);
}

void MainWindow::showAppWindows()
{
  AppWindowDialog dialog(this);
  dialog.exec();
}

void MainWindow::startCapture(CaptureSource source)
{
  if (overlay_ != nullptr)
  {
    return;
  }

  captureSource_ = source;
  auto* overlay = new CaptureOverlay(nullptr);
  overlay_ = overlay;
  connect(overlay, &CaptureOverlay::captured, this, &MainWindow::handleCaptured);
  connect(overlay, &CaptureOverlay::canceled, this, &MainWindow::handleCaptureCanceled);
  connect(overlay, &CaptureOverlay::captureFailed, this, &MainWindow::handleCaptureFailed);
  overlay->setOutputDirectory(captureDirectory());

  if (source == CaptureSource::Hotkey)
  {
    // Freeze the desktop before changing visibility or focus: either can
    // dismiss another application's popup menu.
    overlay->beginCapture();
    return;
  }

  statusBar()->showMessage(localized(Text::StatusCaptureStarted), 6000);
  hide();
  // Let the compositor remove the IDE when capture was requested from its menu.
  QTimer::singleShot(150, overlay, &CaptureOverlay::beginCapture);
}

void MainWindow::restoreAfterCapture()
{
  // showNormal() would drop a maximized/fullscreen state; only clear the
  // minimized flag and show the window again.
  setWindowState(windowState() & ~Qt::WindowMinimized);
  show();
  raise();
  activateWindow();
}

void MainWindow::handleCaptured(const QImage& image, const QString& filePath)
{
  Q_UNUSED(image);
  restoreAfterCapture();
  QApplication::alert(this);

  if (filePath.isEmpty())
  {
    handleCaptureFailed(QStringLiteral("empty screenshot file path"));
    return;
  }

  Editor* editor = currentEditor();
  if (editor == nullptr)
  {
    QMessageBox::information(
        this, localized(Text::InsertImageTitle),
        localized(Text::ScreenshotNoEditor).arg(QDir::toNativeSeparators(filePath)));
    finishCapture();
    return;
  }

  if (!editor->insertImageFile(filePath))
  {
    QMessageBox::warning(this, localized(Text::ErrorTitle),
                         localized(Text::ErrorImageFailed).arg(QDir::toNativeSeparators(filePath)));
    finishCapture();
    return;
  }

  const QString name = QFileInfo(filePath).fileName();
  statusBar()->showMessage(localized(Text::ScreenshotInserted).arg(name), 6000);
  if (console_ != nullptr)
  {
    console_->appendNotice(localized(Text::ScreenshotInserted).arg(name) + QLatin1Char('\n'));
  }
  finishCapture();
}

void MainWindow::handleCaptureCanceled()
{
  if (captureSource_ == CaptureSource::Menu)
  {
    restoreAfterCapture();
  }
  statusBar()->showMessage(localized(Text::ScreenshotCanceled), 4000);
  finishCapture();
}

void MainWindow::handleCaptureFailed(const QString& reason)
{
  if (captureSource_ == CaptureSource::Menu)
  {
    restoreAfterCapture();
  }
  statusBar()->showMessage(localized(Text::ScreenshotFailed).arg(reason), 8000);
  if (console_ != nullptr)
  {
    console_->appendNotice(localized(Text::ScreenshotFailed).arg(reason) + QLatin1Char('\n'));
  }
  finishCapture();
}

void MainWindow::finishCapture()
{
  if (overlay_ != nullptr)
  {
    overlay_->deleteLater();
    overlay_ = nullptr;
  }
}

QString MainWindow::captureDirectory() const
{
  if (const Editor* editor = currentEditor(); editor != nullptr && !editor->filePath().isEmpty())
  {
    const QString root = projectRootFor(editor->filePath());
    return root.isEmpty() ? QFileInfo(editor->filePath()).absolutePath() : QDir(root).filePath("images");
  }
  return QDir::tempPath();
}

void MainWindow::applyHotkeys(bool interactive)
{
  if (hotkeys_ == nullptr)
  {
    return;
  }

  QList<HotkeyFailure> failures;
  hotkeys_->applyConfiguredHotkeys(&failures);

  QStringList messages;
  for (const HotkeyFailure& failure : failures)
  {
    const QString message =
        localized(Text::StatusHotkeyFailedFmt).arg(hotkeyLabel(failure.action), failure.message);
    messages.append(message);
    if (console_ != nullptr)
    {
      console_->appendNotice(message + QLatin1Char('\n'));
    }
    // A rejected re-bind keeps the old, working sequence active. Persist that
    // old value again so the next start does not retry the conflicting one.
    if (interactive && hotkeys_->isRegistered(failure.action))
    {
      QSettings settings;
      settings.setValue(hotkeySettingKey(failure.action),
                        hotkeys_->sequence(failure.action).toString(QKeySequence::PortableText));
      settings.sync();
    }
  }
  if (!messages.isEmpty())
  {
    statusBar()->showMessage(messages.join(QStringLiteral(" | ")), 10000);
  }
  if (interactive && !messages.isEmpty())
  {
    QMessageBox::warning(this, localized(Text::ErrorTitle), messages.join(QStringLiteral("\n\n")));
  }
  updateHotkeyStatus();
}

void MainWindow::updateHotkeyStatus()
{
  if (hotkeyLabel_ == nullptr)
  {
    return;
  }
  if (hotkeys_ == nullptr)
  {
    hotkeyLabel_->clear();
    return;
  }

  const auto display = [this](HotkeyAction action)
  {
    return hotkeys_->isRegistered(action)
               ? hotkeys_->effectiveSequence(action).toString(QKeySequence::NativeText)
               : QStringLiteral("—");
  };
  hotkeyLabel_->setText(localized(Text::StatusHotkeysFmt)
                            .arg(display(HotkeyAction::Screenshot), display(HotkeyAction::Stop)));

  QStringList errors;
  for (const HotkeyAction action : {HotkeyAction::Screenshot, HotkeyAction::Stop})
  {
    if (!hotkeys_->error(action).isEmpty())
    {
      errors.append(hotkeys_->error(action));
    }
  }
  hotkeyLabel_->setToolTip(errors.join(QLatin1Char('\n')));
}

void MainWindow::setTheme(Theme theme)
{
  QSettings settings;
  settings.setValue(settingKey(settings_key::kTheme), toKey(theme));
  applyTheme(theme);
  statusBar()->showMessage(localized(Text::StatusThemeChanged), 2500);
}

void MainWindow::applyTheme(Theme theme)
{
  theme_ = theme;
  visipilot::ide::applyTheme(*qApp, theme);
  for (int index = 0; index < tabs_->count(); ++index)
  {
    if (auto* editor = qobject_cast<Editor*>(tabs_->widget(index)))
    {
      editor->setDarkTheme(theme == Theme::Dark);
    }
  }
  updateThemeActions();
}

void MainWindow::applyPreferences()
{
  QSettings settings;
  const Theme theme = themeFromKey(
      settings.value(settingKey(settings_key::kTheme), QString::fromLatin1(defaults::kTheme))
          .toString());
  applyTheme(theme);

  const Lang language = languageFromKey(
      settings.value(settingKey(settings_key::kLanguage), QString::fromLatin1(defaults::kLanguage))
          .toString());
  Translator::instance().setLanguage(language);
  QFont uiFont = QApplication::font();
  if (uiFont.pointSize() != configuredFontSize())
  {
    uiFont.setPointSize(configuredFontSize());
    QApplication::setFont(uiFont);
  }
  const int tabWidth = configuredTabWidth();
  for (int index = 0; index < tabs_->count(); ++index)
  {
    if (auto* editor = qobject_cast<Editor*>(tabs_->widget(index)))
    {
      editor->setTabWidth(tabWidth);
    }
  }
  applyShortcuts();
  applyHotkeys(true);
}

Editor* MainWindow::currentEditor() const
{
  return qobject_cast<Editor*>(tabs_->currentWidget());
}

Editor* MainWindow::findOpenEditor(const QString& path) const
{
  const QString absolute = QFileInfo(path).absoluteFilePath();
  for (int index = 0; index < tabs_->count(); ++index)
  {
    auto* editor = qobject_cast<Editor*>(tabs_->widget(index));
    if (editor != nullptr && !editor->filePath().isEmpty() &&
        QFileInfo(editor->filePath()).absoluteFilePath().compare(absolute, Qt::CaseInsensitive) ==
            0)
    {
      return editor;
    }
  }
  return nullptr;
}

Editor* MainWindow::addEditor(const QString& filePath, const QString& contents)
{
  if (!filePath.isEmpty())
  {
    if (Editor* existing = findOpenEditor(filePath))
    {
      tabs_->setCurrentWidget(existing);
      return existing;
    }
  }

  auto* editor = new Editor(tabs_);
  editor->setDarkTheme(theme_ == Theme::Dark);
  editor->setTabWidth(configuredTabWidth());
  if (filePath.isEmpty())
  {
    editor->setProperty("untitledIndex", ++untitledCounter_);
  }
  editor->setFilePath(filePath);
  editor->setScriptText(contents);
  const int index = tabs_->addTab(editor, QString());
  connect(editor->document(), &QTextDocument::modificationChanged, this,
          [this, editor](bool)
          {
            updateTabTitle(editor);
            updateWindowTitle();
          });

  tabs_->setCurrentIndex(index);
  updateTabTitle(editor);
  updateWindowTitle();
  updateEditorActions();
  editor->setFocus();
  return editor;
}

void MainWindow::updateTabTitle(Editor* editor)
{
  const int index = tabs_->indexOf(editor);
  if (index < 0)
  {
    return;
  }
  QString name = editorName(editor);
  if (editor->document()->isModified())
  {
    name += QLatin1Char('*');
  }
  tabs_->setTabText(index, name);
  tabs_->setTabToolTip(index, QDir::toNativeSeparators(editor->filePath()));
}

QString MainWindow::editorName(const Editor* editor) const
{
  if (!editor->filePath().isEmpty())
  {
    return QFileInfo(editor->filePath()).fileName();
  }
  const int untitledIndex = editor->property("untitledIndex").toInt();
  return localized(Text::UntitledScript).arg(untitledIndex);
}

bool MainWindow::saveEditor(Editor* editor, bool saveAs)
{
  QString path = editor->filePath();
  if (saveAs || path.isEmpty())
  {
    QString suggested = path;
    if (suggested.isEmpty())
    {
      const int untitledIndex = editor->property("untitledIndex").toInt();
      suggested = QDir(lastScriptDir()).filePath(QStringLiteral("script%1.py").arg(untitledIndex));
    }
    path = QFileDialog::getSaveFileName(this, localized(Text::SaveScriptTitle), suggested,
                                        localized(Text::ScriptFilter));
    if (path.isEmpty())
    {
      return false;
    }
    if (QFileInfo(path).suffix().isEmpty())
    {
      path += QStringLiteral(".py");
    }
  }

  QString error;
  if (!editor->saveToFile(path, &error))
  {
    QMessageBox::warning(
        this, localized(Text::ErrorTitle),
        localized(Text::ErrorSaveFailed).arg(QDir::toNativeSeparators(path), error));
    return false;
  }

  updateTabTitle(editor);
  updateWindowTitle();

  QSettings settings;
  settings.setValue(settingKey(settings_key::kLastScriptDir), QFileInfo(path).absolutePath());
  addRecentFile(path);
  if (!fileBrowserRootPinned_)
  {
    setFileBrowserRoot(projectRootFor(path).isEmpty() ? QFileInfo(path).absolutePath() : projectRootFor(path), false);
  }
  statusBar()->showMessage(localized(Text::StatusSaved).arg(QFileInfo(path).fileName()), 4000);
  return true;
}

bool MainWindow::maybeSaveEditor(Editor* editor)
{
  if (!editor->document()->isModified())
  {
    return true;
  }

  QMessageBox box(QMessageBox::Warning, localized(Text::SaveChangesTitle),
                  localized(Text::SaveChangesMessage).arg(editorName(editor)),
                  QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
  box.setDefaultButton(QMessageBox::Save);
  if (auto* save = box.button(QMessageBox::Save))
  {
    save->setText(localized(Text::SaveButton));
  }
  if (auto* discard = box.button(QMessageBox::Discard))
  {
    discard->setText(localized(Text::DiscardButton));
  }
  if (auto* cancel = box.button(QMessageBox::Cancel))
  {
    cancel->setText(localized(Text::CancelButton));
  }

  const int result = box.exec();
  if (result == QMessageBox::Save)
  {
    return saveEditor(editor, false);
  }
  return result == QMessageBox::Discard;
}

bool MainWindow::maybeSaveAll()
{
  for (int index = 0; index < tabs_->count(); ++index)
  {
    auto* editor = qobject_cast<Editor*>(tabs_->widget(index));
    if (editor != nullptr && !maybeSaveEditor(editor))
    {
      return false;
    }
  }
  return true;
}

QString MainWindow::lastScriptDir() const
{
  QSettings settings;
  const QString stored = settings.value(settingKey(settings_key::kLastScriptDir)).toString();
  if (!stored.isEmpty() && QDir(stored).exists())
  {
    return stored;
  }
  return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
  if (!maybeSaveAll())
  {
    event->ignore();
    return;
  }

  if (exitConfirmationEnabled_)
  {
    QMessageBox box(QMessageBox::Question, localized(Text::CloseTitle),
                    localized(Text::CloseMessage), QMessageBox::Yes | QMessageBox::No, this);
    box.setDefaultButton(QMessageBox::No);
    if (auto* yes = box.button(QMessageBox::Yes))
    {
      yes->setText(localized(Text::Yes));
    }
    if (auto* no = box.button(QMessageBox::No))
    {
      no->setText(localized(Text::No));
    }
    if (box.exec() != QMessageBox::Yes)
    {
      event->ignore();
      return;
    }

    QSettings settings;
    settings.setValue(settingKey(settings_key::kWindowGeometry), saveGeometry());
    settings.setValue(settingKey(settings_key::kWindowState), saveState());
  }

  if (fileBrowserDock_ != nullptr)
  {
    QSettings settings;
    if (!fileBrowserDock_->rootPath().isEmpty())
    {
      settings.setValue(settingKey(kFileBrowserRootKey), fileBrowserDock_->rootPath());
    }
  }

  if (runner_ != nullptr)
  {
    runner_->shutdown();
  }
  if (hotkeys_ != nullptr)
  {
    hotkeys_->unregisterAll();
  }
  event->accept();
}

} // namespace visipilot::ide
