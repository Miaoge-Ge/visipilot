// Entry point of the Qt IDE shell.
//
// High-DPI is configured before QApplication exists. Settings are loaded once
// here (theme/language) so the very first paint uses the user's preferences;
// --self-test is the headless CTest entry point and takes the same code path as
// a normal launch apart from quitting after 100 ms.

#include "i18n.h"
#include "mainwindow.h"
#include "preferences.h"
#include "self_test.h"
#include "theme.h"
#include "visipilot/core/version.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QSettings>
#include <QTimer>

#include <string>

#if defined(Q_OS_WIN)
#include <windows.h>
#endif

using namespace visipilot::ide;

int main(int argc, char* argv[])
{
#if defined(Q_OS_WIN)
  // Chinese diagnostics are written as UTF-8. Without this an attached
  // Windows console (code page 936 by default) shows mojibake.
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleCP(CP_UTF8);
#endif

  QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
      Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName(QStringLiteral("VisiPilot"));
  QCoreApplication::setOrganizationDomain(QStringLiteral("visipilot.local"));
  QCoreApplication::setApplicationName(QStringLiteral("VisiPilot Native"));
  QCoreApplication::setApplicationVersion(QString::fromLatin1(VISIPILOT_VERSION));
  app.setApplicationDisplayName(QStringLiteral("VisiPilot"));

  QFont uiFont = app.font();
  uiFont.setPointSize(configuredFontSize());
  app.setFont(uiFont);

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("VisiPilot Native IDE"));
  parser.addHelpOption();
  parser.addVersionOption();

  QCommandLineOption selfTestOption(
      QStringLiteral("self-test"),
      QStringLiteral("Create the main window, run a 100 ms event loop and exit."));
  parser.addOption(selfTestOption);

  QCommandLineOption editorSelfTestOption(
      QStringLiteral("self-test-editor"),
      QStringLiteral("Run the editor round-trip self-test and exit (CTest: ide.editor)."));
  parser.addOption(editorSelfTestOption);

  QCommandLineOption runnerSelfTestOption(
      QStringLiteral("self-test-run"),
      QStringLiteral("Run scripts through the script runner and exit (CTest: ide.run)."));
  parser.addOption(runnerSelfTestOption);

  QCommandLineOption windowSelfTestOption(
      QStringLiteral("self-test-window"),
      QStringLiteral("Trigger the main-window Run action and exit (CTest: ide.window)."));
  parser.addOption(windowSelfTestOption);

  QCommandLineOption hotkeySelfTestOption(
      QStringLiteral("self-test-hotkey"),
      QStringLiteral(
          "Register/unregister global hotkeys and test conflict handling (CTest: ide.hotkey)."));
  parser.addOption(hotkeySelfTestOption);

  QCommandLineOption overlaySelfTestOption(
      QStringLiteral("self-test-overlay"),
      QStringLiteral(
          "Exercise capture-overlay geometry, crop and stitching (CTest: ide.overlay)."));
  parser.addOption(overlaySelfTestOption);

  QCommandLineOption appWindowSelfTestOption(
      QStringLiteral("self-test-app"),
      QStringLiteral("Enumerate windows and construct the application-window dialog "
                     "(CTest: ide.app)."));
  parser.addOption(appWindowSelfTestOption);

  QCommandLineOption screenshotOption(
      QStringLiteral("screenshot"),
      QStringLiteral("Save a PNG of the main window and exit (development aid)."),
      QStringLiteral("file"));
  parser.addOption(screenshotOption);

  QCommandLineOption dialogScreenshotOption(
      QStringLiteral("screenshot-preferences"),
      QStringLiteral("Save a PNG of the preferences dialog and exit (development aid)."),
      QStringLiteral("file"));
  parser.addOption(dialogScreenshotOption);

  QCommandLineOption themeOption(
      QStringLiteral("theme"),
      QStringLiteral("Override the theme for this run: dark or light (development aid)."),
      QStringLiteral("theme"));
  parser.addOption(themeOption);

  QCommandLineOption languageOption(
      QStringLiteral("language"),
      QStringLiteral("Override the UI language for this run: zh_CN or en (development aid)."),
      QStringLiteral("language"));
  parser.addOption(languageOption);

  parser.addPositionalArgument(QStringLiteral("script"),
                               QStringLiteral("Script (.py) or VisiPilot project folder (.vpt) to open."));

  parser.process(app);

  QSettings settings;
  const Theme theme = parser.isSet(themeOption)
                          ? themeFromKey(parser.value(themeOption), Theme::Dark)
                          : themeFromKey(settings
                                             .value(QString::fromLatin1(settings_key::kTheme),
                                                    QString::fromLatin1(defaults::kTheme))
                                             .toString());
  const Lang language =
      parser.isSet(languageOption)
          ? languageFromKey(parser.value(languageOption), Lang::Chinese)
          : languageFromKey(settings
                                .value(QString::fromLatin1(settings_key::kLanguage),
                                       QString::fromLatin1(defaults::kLanguage))
                                .toString());

  Translator::instance().setLanguage(language);
  applyTheme(app, theme);

  QString screenshotPath;
  if (parser.isSet(screenshotOption))
  {
    screenshotPath = QFileInfo(parser.value(screenshotOption)).absoluteFilePath();
  }

  // Headless self-tests exercise the real editor, runner and Qt shell and
  // return a CTest-friendly exit code without creating the full main window.
  if (parser.isSet(editorSelfTestOption))
  {
    return runEditorSelfTest(screenshotPath);
  }
  if (parser.isSet(runnerSelfTestOption))
  {
    return runRunnerSelfTest(screenshotPath);
  }
  if (parser.isSet(windowSelfTestOption))
  {
    return runWindowSelfTest();
  }
  if (parser.isSet(hotkeySelfTestOption))
  {
    return runHotkeySelfTest();
  }
  if (parser.isSet(overlaySelfTestOption))
  {
    return runOverlaySelfTest();
  }
  if (parser.isSet(appWindowSelfTestOption))
  {
    return runAppWindowSelfTest();
  }

  MainWindow window;
  const bool selfTest = parser.isSet(selfTestOption);
  QString dialogScreenshotPath;
  if (parser.isSet(dialogScreenshotOption))
  {
    dialogScreenshotPath = QFileInfo(parser.value(dialogScreenshotOption)).absoluteFilePath();
  }
  const bool headless = selfTest || !screenshotPath.isEmpty() || !dialogScreenshotPath.isEmpty();
  window.setExitConfirmationEnabled(!headless);
  window.show();

  const QStringList arguments = parser.positionalArguments();
  if (!arguments.isEmpty())
  {
    window.openPath(arguments.constFirst());
  }

  if (selfTest)
  {
    QTimer::singleShot(100, &app,
                       [&app, &window, screenshotPath]
                       {
                         // Touch the runtime switches without opening modal dialogs so the
                         // smoke test covers retranslation, QSS re-polish and the preferences
                         // widget construction.
                         applyTheme(app, Theme::Light);
                         Translator::instance().setLanguage(Lang::English);
                         applyTheme(app, Theme::Dark);
                         Translator::instance().setLanguage(Lang::Chinese);
                         {
                           PreferencesDialog dialog(&window);
                           dialog.show();
                           dialog.hide();
                         }
                         if (!screenshotPath.isEmpty())
                         {
                           const bool saved = window.grab().save(screenshotPath);
                           qInfo("visipilot-ide: screenshot %s",
                                 saved ? qUtf8Printable(screenshotPath) : "not saved");
                         }
                         qInfo("visipilot-ide self-test: window created, theme/language switched, "
                               "preferences dialog constructed");
                         app.quit();
                       });
  }
  else if (!screenshotPath.isEmpty())
  {
    QTimer::singleShot(200, &app,
                       [&app, &window, screenshotPath]
                       {
                         const bool saved = window.grab().save(screenshotPath);
                         qInfo("visipilot-ide: screenshot %s",
                               saved ? qUtf8Printable(screenshotPath) : "not saved");
                         app.quit();
                       });
  }
  else if (!dialogScreenshotPath.isEmpty())
  {
    auto* dialog = new PreferencesDialog(&window);
    dialog->show();
    QTimer::singleShot(250, &app,
                       [&app, dialog, dialogScreenshotPath]
                       {
                         const bool saved = dialog->grab().save(dialogScreenshotPath);
                         qInfo("visipilot-ide: preferences screenshot %s",
                               saved ? qUtf8Printable(dialogScreenshotPath) : "not saved");
                         dialog->close();
                         app.quit();
                       });
  }

  return app.exec();
}
