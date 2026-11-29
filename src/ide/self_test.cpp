#include "self_test.h"

#include "app_window.h"
#include "capture_overlay.h"
#include "console.h"
#include "editor/editor.h"
#include "editor/inline_image.h"
#include "hotkey.h"
#include "i18n.h"
#include "mainwindow.h"
#include "preferences.h"
#include "script_runner.h"

#include <QAbstractButton>
#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSlider>
#include <QShortcut>
#include <QSpinBox>
#include <QStringList>
#include <QTabBar>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextStream>
#include <QStringConverter>
#include <QTabWidget>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace visipilot::ide
{
namespace
{

class Checker
{
public:
  void check(bool condition, const QString& label)
  {
    if (condition)
    {
      qInfo("  ok   %s", qUtf8Printable(label));
      return;
    }
    ++failures_;
    qCritical("  FAIL %s", qUtf8Printable(label));
  }

  int finish(const char* name) const
  {
    if (failures_ == 0)
    {
      qInfo("%s self-test: PASS", name);
      return 0;
    }
    qCritical("%s self-test: FAILED (%d check(s))", name, failures_);
    return 1;
  }

private:
  int failures_ = 0;
};

bool writeTextFile(const QString& path, const QString& text)
{
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly))
  {
    return false;
  }
  const QByteArray bytes = text.toUtf8();
  const bool written = file.write(bytes) == bytes.size();
  file.close();
  return written;
}

QString readTextFile(const QString& path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
  {
    return {};
  }
  QTextStream stream(&file);
  stream.setEncoding(QStringConverter::Utf8);
  return stream.readAll();
}

bool drawSampleImage(const QString& path, const QColor& accent)
{
  QImage image(320, 200, QImage::Format_ARGB32_Premultiplied);
  image.fill(QColor(QStringLiteral("#f5f7fa")));

  QPainter painter(&image);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.fillRect(QRect(0, 0, 320, 44), accent);
  painter.fillRect(QRect(24, 74, 180, 22), QColor(QStringLiteral("#9fb3c8")));
  painter.fillRect(QRect(24, 112, 240, 16), QColor(QStringLiteral("#cbd5e1")));
  painter.fillRect(QRect(24, 140, 140, 16), QColor(QStringLiteral("#cbd5e1")));

  QFont font = painter.font();
  font.setBold(true);
  font.setPointSize(14);
  painter.setFont(font);
  painter.setPen(Qt::white);
  painter.drawText(QRect(16, 0, 288, 44), Qt::AlignVCenter | Qt::AlignLeft,
                   QStringLiteral("VisiPilot 截图"));
  painter.end();
  return image.save(path, "PNG");
}

// Large/portrait/ultra-wide sample used by the two-line inline-image checks.
bool drawSizedSampleImage(const QString& path, const QSize& size, const QColor& accent)
{
  if (!size.isValid() || size.isEmpty())
  {
    return false;
  }
  QImage image(size, QImage::Format_ARGB32_Premultiplied);
  image.fill(QColor(QStringLiteral("#f5f7fa")));

  QPainter painter(&image);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.fillRect(QRect(0, 0, size.width(), qMax(8, size.height() / 12)), accent);
  painter.fillRect(
      QRect(size.width() / 10, size.height() / 3, size.width() / 2, qMax(4, size.height() / 20)),
      QColor(QStringLiteral("#9fb3c8")));
  painter.fillRect(
      QRect(size.width() / 10, size.height() / 2, size.width() / 3, qMax(4, size.height() / 24)),
      QColor(QStringLiteral("#cbd5e1")));
  painter.end();
  return image.save(path, "PNG");
}

QRectF firstImageBlockRect(const Editor& editor)
{
  const int position = editor.firstImagePosition();
  if (position < 0)
  {
    return {};
  }
  const QTextBlock block = editor.document()->findBlock(position);
  if (!block.isValid())
  {
    return {};
  }
  return editor.document()->documentLayout()->blockBoundingRect(block);
}

QString pythonPathForTests()
{
  const QString fromEnvironment = qEnvironmentVariable("VISIPILOT_PYTHONPATH").trimmed();
  if (!fromEnvironment.isEmpty())
  {
    return fromEnvironment;
  }
  return configuredPythonPath();
}

QString pythonExecutableForTests()
{
  const QString fromEnvironment = qEnvironmentVariable("VISIPILOT_TEST_PYTHON").trimmed();
  if (!fromEnvironment.isEmpty())
  {
    return fromEnvironment;
  }
  return configuredPythonExecutable();
}

QKeySequence registerFallbackHotkey(HotkeyManager& manager, HotkeyAction action,
                                    const QStringList& candidates)
{
  for (const QString& text : candidates)
  {
    const QKeySequence sequence(text, QKeySequence::PortableText);
    if (manager.registerHotkey(action, sequence, nullptr))
    {
      return sequence;
    }
  }
  return {};
}

} // namespace

int runEditorSelfTest(const QString& screenshotPath)
{
  Checker checks;
  QTemporaryDir temporary;
  checks.check(temporary.isValid(), QStringLiteral("temporary directory created"));
  if (!temporary.isValid())
  {
    return checks.finish("ide.editor");
  }

  const QDir root(temporary.path());
  const QString imageDirectory = QStringLiteral("图片 目录");
  checks.check(root.mkpath(imageDirectory), QStringLiteral("image directory created"));

  const QString firstImage = root.filePath(imageDirectory + QStringLiteral("/截图 01.png"));
  const QString secondImage = root.filePath(imageDirectory + QStringLiteral("/重命名 图片.png"));
  checks.check(drawSampleImage(firstImage, QColor(QStringLiteral("#1f6feb"))),
               QStringLiteral("first sample PNG saved"));
  checks.check(drawSampleImage(secondImage, QColor(QStringLiteral("#d98b3f"))),
               QStringLiteral("second sample PNG saved"));

  const QString scriptPath = root.filePath(QStringLiteral("script.py"));
  const QString script = QStringLiteral("# Step 18 editor self-test\n"
                                        "from visipilot import *\n"
                                        "\n"
                                        "click(\"图片 目录/截图 01.png\")\n"
                                        "print(\"hello 世界\")\n");
  checks.check(writeTextFile(scriptPath, script), QStringLiteral("script file written"));

  QWidget window;
  auto* layout = new QVBoxLayout(&window);
  layout->setContentsMargins(0, 0, 0, 0);
  auto* editor = new Editor(&window);
  layout->addWidget(editor);
  window.resize(1000, 720);

  editor->setFilePath(scriptPath);
  editor->setScriptText(script);
  window.show();
  QApplication::processEvents();

  checks.check(editor->imageObjectCount() == 1, QStringLiteral("one inline image parsed"));
  checks.check(!editor->accessibleName().isEmpty(),
               QStringLiteral("script editor has an accessible name"));
  checks.check(editor->scriptText() == script, QStringLiteral("serialized text equals the source"));
  checks.check(!editor->document()->isModified(),
               QStringLiteral("loaded document is not modified"));

  {
    Editor tabEditor(&window);
    tabEditor.setTabWidth(4);
    tabEditor.setScriptText(QString());
    QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
    QApplication::sendEvent(&tabEditor, &tab);
    checks.check(tabEditor.toPlainText() == QStringLiteral("    "),
                 QStringLiteral("Tab inserts four spaces by default"));

    tabEditor.setScriptText(QString());
    tabEditor.setTabWidth(2);
    QApplication::sendEvent(&tabEditor, &tab);
    checks.check(tabEditor.toPlainText() == QStringLiteral("  "),
                 QStringLiteral("Tab width is configurable (2 spaces)"));

    Editor editing;
    const auto sendKey = [&editing](int key, Qt::KeyboardModifiers modifiers)
    {
      QKeyEvent event(QEvent::KeyPress, key, modifiers);
      QApplication::sendEvent(&editing, &event);
    };

    editing.setPlainText(QStringLiteral("alpha\nbeta"));
    QTextCursor cursor = editing.textCursor();
    cursor.movePosition(QTextCursor::Start);
    editing.setTextCursor(cursor);
    sendKey(Qt::Key_D, Qt::ControlModifier);
    checks.check(editing.toPlainText() == QStringLiteral("alpha\nalpha\nbeta"),
                 QStringLiteral("Ctrl+D duplicates the current line"));

    editing.setPlainText(QStringLiteral("alpha\nbeta"));
    cursor = editing.textCursor();
    cursor.movePosition(QTextCursor::Start);
    editing.setTextCursor(cursor);
    sendKey(Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
    checks.check(editing.toPlainText() == QStringLiteral("beta"),
                 QStringLiteral("Ctrl+Shift+K deletes the current line"));

    editing.setPlainText(QStringLiteral("one\ntwo"));
    cursor = editing.textCursor();
    cursor.movePosition(QTextCursor::Start);
    editing.setTextCursor(cursor);
    sendKey(Qt::Key_Down, Qt::AltModifier);
    checks.check(editing.toPlainText() == QStringLiteral("two\none"),
                 QStringLiteral("Alt+Down moves the current line"));

    editing.setPlainText(QStringLiteral("print(1)\nprint(2)"));
    editing.selectAll();
    sendKey(Qt::Key_Slash, Qt::ControlModifier);
    checks.check(editing.toPlainText() == QStringLiteral("# print(1)\n# print(2)"),
                 QStringLiteral("Ctrl+/ comments selected lines"));
    sendKey(Qt::Key_Slash, Qt::ControlModifier);
    checks.check(editing.toPlainText() == QStringLiteral("print(1)\nprint(2)"),
                 QStringLiteral("Ctrl+/ toggles comments back off"));

    editing.setPlainText(QStringLiteral("if x:"));
    cursor = editing.textCursor();
    cursor.movePosition(QTextCursor::End);
    editing.setTextCursor(cursor);
    sendKey(Qt::Key_Return, Qt::NoModifier);
    checks.check(editing.toPlainText() == QStringLiteral("if x:\n    "),
                 QStringLiteral("Enter keeps Python indentation"));

    editing.setScriptText(QStringLiteral("  alpha  \n\tbeta\t"));
    QTextCursor wordCursor = editing.textCursor();
    wordCursor.setPosition(3);
    editing.setTextCursor(wordCursor);
    sendKey(Qt::Key_Space, Qt::ControlModifier | Qt::ShiftModifier);
    checks.check(editing.textCursor().selectedText() == QStringLiteral("alpha"),
                 QStringLiteral("Ctrl+Shift+Space selects the word under the cursor"));
    editing.setScriptText(editing.scriptText());
    checks.check(editing.textCursor().selectedText() == "alpha", QStringLiteral("refresh keeps the selected word"));
    editing.trimTrailingWhitespace();
    checks.check(editing.scriptText() == QStringLiteral("  alpha\n\tbeta"),
                 QStringLiteral("trimTrailingWhitespace removes only line-end spaces"));
    editing.setScriptText(QStringLiteral("    nested"));
    QTextCursor homeCursor = editing.textCursor();
    homeCursor.movePosition(QTextCursor::End);
    editing.setTextCursor(homeCursor);
    QKeyEvent home(QEvent::KeyPress, Qt::Key_Home, Qt::NoModifier);
    QApplication::sendEvent(&editing, &home);
    checks.check(editing.textCursor().positionInBlock() == 4,
                 QStringLiteral("Home jumps to the first non-space column"));
    QApplication::clipboard()->setText(QStringLiteral("plain clipboard text"));
    editing.setScriptText(QString());
    editing.paste();
    checks.check(editing.toPlainText() == QStringLiteral("plain clipboard text"),
                 QStringLiteral("paste accepts ordinary text clipboard data"));


    const int fontBefore = editing.font().pointSize();
    sendKey(Qt::Key_Equal, Qt::ControlModifier);
    checks.check(editing.font().pointSize() > fontBefore,
                 QStringLiteral("Ctrl+= zooms the editor in"));

    const auto placeCursor = [&editing](int anchor, int position)
    {
      QTextCursor selected(editing.document());
      selected.setPosition(anchor);
      selected.setPosition(position, QTextCursor::KeepAnchor);
      editing.setTextCursor(selected);
    };
    editing.setScriptText(QStringLiteral("click(\"icon.png\")\nnext"));
    placeCursor(3, 3);
    sendKey(Qt::Key_D, Qt::ControlModifier);
    checks.check(editing.imageObjectCount() == 2 &&
                     editing.scriptText() == QStringLiteral("click(\"icon.png\")\nclick(\"icon.png\")\nnext"),
                 QStringLiteral("duplicating a screenshot line retains both image objects"));
    editing.undo();
    placeCursor(3, 3);
    sendKey(Qt::Key_Down, Qt::AltModifier);
    sendKey(Qt::Key_Up, Qt::AltModifier);
    checks.check(editing.imageObjectCount() == 1 && editing.textCursor().position() == 3 &&
                     editing.scriptText() == QStringLiteral("click(\"icon.png\")\nnext"),
                 QStringLiteral("moving a screenshot line down then up keeps its asset and column"));
    editing.setScriptText(QStringLiteral("one\ntwo"));
    placeCursor(7, 7);
    sendKey(Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
    checks.check(editing.scriptText() == QStringLiteral("one"),
                 QStringLiteral("deleting the final line also removes its preceding newline"));
    editing.setScriptText(QStringLiteral("a\nb\nc"));
    placeCursor(4, 0);
    sendKey(Qt::Key_Tab, Qt::NoModifier);
    checks.check(editing.scriptText() == QStringLiteral("    a\n    b\nc"),
                 QStringLiteral("indent excludes the following unselected line"));
    sendKey(Qt::Key_Backtab, Qt::ShiftModifier);
    checks.check(editing.scriptText() == QStringLiteral("a\nb\nc") &&
                     editing.textCursor().anchor() > editing.textCursor().position(),
                 QStringLiteral("outdent preserves the reversed selection for repeated edits"));
    placeCursor(0, 4);
    sendKey(Qt::Key_Slash, Qt::ControlModifier);
    checks.check(editing.scriptText() == QStringLiteral("# a\n# b\nc"),
                 QStringLiteral("comment excludes the following unselected line"));
    editing.setScriptText(QStringLiteral("x"));
    placeCursor(1, 1);
    sendKey(Qt::Key_Tab, Qt::NoModifier);
    checks.check(editing.scriptText() == QStringLiteral("x   "),
                 QStringLiteral("Tab advances to the next configured tab stop"));
    editing.setScriptText(QStringLiteral("    if ready:"));
    placeCursor(2, 2);
    sendKey(Qt::Key_Return, Qt::NoModifier);
    checks.check(editing.scriptText() == QStringLiteral("  \n    if ready:"),
                 QStringLiteral("splitting indentation only copies whitespace left of the caret"));

    const QList<QByteArray> formats = {
        QByteArray("print(1)\r\nprint(2)\r\n"), QByteArray("\xef\xbb\xbfprint(1)\n"),
        QByteArray::fromHex("fffe78000d000a00"), QByteArray("x\ry"), QByteArray("x\ny")};
    for (const QByteArray& bytes : formats)
    {
      QFile original(root.filePath(QStringLiteral("format.py")));
      const bool opened = original.open(QIODevice::WriteOnly | QIODevice::Truncate);
      const bool written = opened && original.write(bytes) == bytes.size();
      original.close();
      const bool saved = written && editing.loadFromFile(original.fileName()) &&
                         editing.saveToFile(original.fileName());
      checks.check(saved && original.open(QIODevice::ReadOnly) && original.readAll() == bytes,
                   QStringLiteral("file format byte round trip %1").arg(QString::fromLatin1(bytes.toHex())));
    }

    PreferencesDialog preferences(&window);
    checks.check(preferences.tabWidthSpin() != nullptr &&
                     preferences.tabWidthSpin()->minimum() == 1 &&
                     preferences.tabWidthSpin()->maximum() == 16,
                 QStringLiteral("preferences expose a 1–16 Tab width setting"));
    auto* fontSize = preferences.findChild<QSpinBox*>(QStringLiteral("fontSizeSpin"));
    checks.check(fontSize != nullptr && fontSize->minimum() == 8 && fontSize->maximum() == 16 &&
                     fontSize->suffix() == QStringLiteral(" pt"),
                 QStringLiteral("preferences expose an 8–16 pt UI font size"));
    auto* apiStyle = preferences.findChild<QComboBox*>(QStringLiteral("apiStyleCombo"));
    checks.check(apiStyle != nullptr && apiStyle->count() == 3,
                 QStringLiteral("preferences expose native/compat/both API style"));

    // Step 25: the mouse/keyboard timing page (third tab, eight 0–5000 ms spin boxes).
    auto* preferencesTabs =
        preferences.findChild<QTabWidget*>(QStringLiteral("preferencesTabs"));
    checks.check(preferencesTabs != nullptr && preferencesTabs->count() == 3,
                 QStringLiteral("preferences expose three tabs"));
    checks.check(preferencesTabs != nullptr &&
                     preferencesTabs->tabText(2) == localized(Text::PrefsTabInput) &&
                     !preferencesTabs->tabText(2).isEmpty(),
                 QStringLiteral("third preferences tab is the mouse/keyboard page"));

    bool allTimingSpins = true;
    for (int index = 0; index < 8; ++index)
    {
      QSpinBox* spin = preferences.inputTimingSpin(index);
      allTimingSpins = allTimingSpins && spin != nullptr && spin->minimum() == 0 &&
                       spin->maximum() == 5000 && spin->suffix() == QStringLiteral(" ms");
    }
    checks.check(allTimingSpins,
                 QStringLiteral("mouse/keyboard page has eight 0–5000 ms spin boxes"));
    checks.check(preferences.inputTimingSpin(8) == nullptr,
                 QStringLiteral("input timing spin accessor rejects out-of-range indexes"));
  }

  const int firstPosition = editor->firstImagePosition();
  checks.check(firstPosition >= 0, QStringLiteral("image position found"));
  checks.check(editor->imagePathAt(firstPosition) == QStringLiteral("图片 目录/截图 01.png"),
               QStringLiteral("image path stored relative to the script"));

  {
    const QString tunedScript =
        QStringLiteral("click(Pattern(\"图片 目录/截图 01.png\").similar(0.90)"
                       ".target_offset(5, -3).exact())\n");
    Editor copyEditor(&window);
    copyEditor.setFilePath(scriptPath);
    copyEditor.setScriptText(tunedScript);
    QTextCursor selection(copyEditor.document());
    selection.setPosition(copyEditor.firstImagePosition());
    selection.setPosition(copyEditor.firstImagePosition() + 1, QTextCursor::KeepAnchor);
    copyEditor.setTextCursor(selection);
    copyEditor.copy();
    const QMimeData* mime = QApplication::clipboard()->mimeData();
    checks.check(mime != nullptr &&
                     mime->hasFormat(QStringLiteral("application/x-visipilot-editor-selection")),
                 QStringLiteral("copying an image publishes the editor selection format"));

    Editor pasteTarget(&window);
    pasteTarget.setFilePath(scriptPath);
    pasteTarget.setScriptText(QString());
    pasteTarget.paste();
    checks.check(pasteTarget.imageObjectCount() == 1,
                 QStringLiteral("pasting an image into another editor keeps the image object"));
    const ImageSettings pasted = pasteTarget.imageSettingsAt(pasteTarget.firstImagePosition());
    checks.check(pasted.path == QStringLiteral("图片 目录/截图 01.png") &&
                     qAbs(pasted.similarity - 0.90) < 1e-9 && pasted.offsetX == 5 &&
                     pasted.offsetY == -3 && pasted.exact,
                 QStringLiteral("paste preserves the Pattern path, similarity and offset"));
    checks.check(pasteTarget.scriptText().trimmed() == InlineImageObject::expressionFor(pasted),
                 QStringLiteral("pasted image serializes back to the same Pattern expression"));
  }

  QString error;
  checks.check(editor->saveToFile(scriptPath, &error),
               QStringLiteral("saveToFile succeeded (%1)").arg(error));
  const QString savedText = readTextFile(scriptPath);
  checks.check(savedText == script, QStringLiteral("saved bytes equal the source"));
  checks.check(!savedText.contains(QChar::ObjectReplacementCharacter),
               QStringLiteral("saved bytes contain no object replacement character"));

  Editor reopened(&window);
  reopened.setFilePath(scriptPath);
  checks.check(reopened.loadFromFile(scriptPath, &error),
               QStringLiteral("loadFromFile succeeded (%1)").arg(error));
  checks.check(reopened.imageObjectCount() == 1,
               QStringLiteral("reopened document has one image object"));
  checks.check(reopened.scriptText() == script, QStringLiteral("reopened text equals the source"));
  checks.check(!reopened.document()->isModified(),
               QStringLiteral("reopened document is not modified"));

  {
    QKeyEvent search(QEvent::KeyPress, Qt::Key_H, Qt::ControlModifier);
    QApplication::sendEvent(&reopened, &search);
    auto* query = reopened.findChild<QLineEdit*>("searchQuery");
    auto* replacement = reopened.findChild<QLineEdit*>("replacementText");
    auto* all = reopened.findChild<QPushButton*>("replaceAll");
    checks.check(query && replacement && all, QStringLiteral("replace opens a single search dialog"));
    if (query && replacement && all)
    {
      const auto original = reopened.scriptText();
      query->setText("click"); replacement->setText("doubleClick"); all->click();
      checks.check(original != reopened.scriptText() && reopened.imageObjectCount() == 1,
                   QStringLiteral("replace all changes text and preserves inline images"));
      reopened.undo();
      checks.check(reopened.scriptText() == original, QStringLiteral("replace all undoes in one operation"));
    }
  }
  {
    Editor exactSource;
    const auto source = QStringLiteral("click(Pattern( '图.png' ).similar(0.843))\nprint('a.png', 'b.png')\n");
    exactSource.setScriptText(source);
    const auto path = root.filePath(QStringLiteral("preserved.py"));
    checks.check(exactSource.saveToFile(path, &error) && readTextFile(path) == source,
                 QStringLiteral("saving inline previews preserves quotes, spaces and threshold precision"));
    exactSource.setScriptText(QString());
    exactSource.insertImageFile(secondImage);
    exactSource.insertImageFile(secondImage);
    const QString two = exactSource.scriptText();
    checks.check(exactSource.imageObjectCount() == 2 && two.count(QFileInfo(secondImage).fileName()) == 2,
                 QStringLiteral("adjacent identical screenshots both survive serialization"));
  }
  const int renamePosition = reopened.firstImagePosition();
  checks.check(
      reopened.renameImageObject(renamePosition, QStringLiteral("图片 目录/重命名 图片.png")),
      QStringLiteral("renameImageObject succeeded"));
  checks.check(reopened.imagePathAt(reopened.firstImagePosition()) ==
                   QStringLiteral("图片 目录/重命名 图片.png"),
               QStringLiteral("renamed path is active"));
  checks.check(reopened.imageObjectCount() == 1,
               QStringLiteral("rename keeps a single image object"));
  checks.check(reopened.scriptText().contains(QStringLiteral("\"图片 目录/重命名 图片.png\"")),
               QStringLiteral("rename serializes the new quoted path"));
  checks.check(!reopened.scriptText().contains(QStringLiteral("截图 01.png")),
               QStringLiteral("rename removed the old path"));

  reopened.moveCursor(QTextCursor::End);
  checks.check(reopened.insertImageFile(secondImage),
               QStringLiteral("insertImageFile at the cursor"));
  checks.check(reopened.imageObjectCount() == 2,
               QStringLiteral("insert adds a second image object"));
  const QString twoImageText = reopened.scriptText();
  checks.check(twoImageText.contains(QStringLiteral("\"图片 目录/重命名 图片.png\"")),
               QStringLiteral("inserted image serializes as a quoted path"));

  checks.check(reopened.saveToFile(scriptPath, &error),
               QStringLiteral("second save succeeded (%1)").arg(error));
  Editor roundTrip(&window);
  roundTrip.setFilePath(scriptPath);
  checks.check(roundTrip.loadFromFile(scriptPath, &error),
               QStringLiteral("second load succeeded (%1)").arg(error));
  checks.check(roundTrip.imageObjectCount() == 2,
               QStringLiteral("both images survive the round trip"));
  checks.check(roundTrip.scriptText() == twoImageText,
               QStringLiteral("two-image serialization is stable"));

  const QString missing = QStringLiteral("click(\"缺失 图片.png\")\nprint(\"ok\")\n");
  roundTrip.setScriptText(missing);
  checks.check(roundTrip.imageObjectCount() == 1,
               QStringLiteral("missing image is still parsed as an object"));
  checks.check(roundTrip.scriptText() == missing,
               QStringLiteral("missing image reference round trips as text"));
  checks.check(roundTrip.document()->documentLayout()->documentSize().height() > 0.0,
               QStringLiteral("document lays out with a placeholder image"));

  // Comments, docstrings and raw-string prefixes must stay plain text so the
  // serializer never rewrites code that was not an image reference.
  const QString scoped = QStringLiteral("# click(\"注释 图片.png\")\n"
                                        "\"\"\"docstring \"图片.png\" \"\"\"\n"
                                        "print(\"代码 图片.png\")\n"
                                        "print(r\"原始 图片.png\")\n");
  roundTrip.setScriptText(scoped);
  checks.check(roundTrip.imageObjectCount() == 1,
               QStringLiteral("only the code string becomes an image object"));
  checks.check(roundTrip.scriptText() == scoped,
               QStringLiteral("comments, docstrings and raw strings round trip"));

  // --- Step 22: inline images never exceed one code line ------------------
  const QFontMetricsF imageMetrics(editor->document()->defaultFont());
  const qreal imageLineSpacing = qMax(1.0, imageMetrics.lineSpacing());
  const qreal maxImageBlockHeight = 1.0 * imageLineSpacing + InlineImageObject::kObjectPadding;

  const QList<QPair<QString, QSize>> imageCases = {
      {QStringLiteral("4k.png"), QSize(3840, 2160)},
      {QStringLiteral("portrait.png"), QSize(1080, 3840)},
      {QStringLiteral("ultrawide.png"), QSize(3840, 200)},
  };
  for (const auto& imageCase : imageCases)
  {
    const QString imagePath = root.filePath(imageCase.first);
    checks.check(
        drawSizedSampleImage(imagePath, imageCase.second, QColor(QStringLiteral("#1f6feb"))),
        QStringLiteral("%1 sample PNG saved").arg(imageCase.first));

    editor->setScriptText(QString());
    editor->moveCursor(QTextCursor::End);
    checks.check(editor->insertImageFile(imagePath),
                 QStringLiteral("%1 inserted").arg(imageCase.first));
    QApplication::processEvents();

    const QRectF blockRect = firstImageBlockRect(*editor);
    checks.check(blockRect.height() > 0.0 && blockRect.height() <= maxImageBlockHeight,
                 QStringLiteral("%1 image block height %2 <= %3")
                     .arg(imageCase.first)
                     .arg(blockRect.height())
                     .arg(maxImageBlockHeight));

    QTextCursor imageCursor(editor->document());
    const int imagePosition = editor->firstImagePosition();
    imageCursor.setPosition(imagePosition);
    imageCursor.setPosition(imagePosition + 1, QTextCursor::KeepAnchor);
    const QSizeF intrinsic = InlineImageObject::instance()->intrinsicSize(
        editor->document(), imagePosition, imageCursor.charFormat());
    checks.check(intrinsic.height() <= 1.0 * imageLineSpacing + 0.01,
                 QStringLiteral("%1 intrinsic height %2 <= one line %3")
                     .arg(imageCase.first)
                     .arg(intrinsic.height())
                     .arg(imageLineSpacing));
    checks.check(intrinsic.width() <= InlineImageObject::kMaxImageWidth + 0.01,
                 QStringLiteral("%1 intrinsic width %2 <= %3")
                     .arg(imageCase.first)
                     .arg(intrinsic.width())
                     .arg(InlineImageObject::kMaxImageWidth));
  }

  editor->setScriptText(QStringLiteral("click(\"缺失 大图.png\")\n"));
  QApplication::processEvents();
  const QRectF missingBlockRect = firstImageBlockRect(*editor);
  checks.check(missingBlockRect.height() > 0.0 && missingBlockRect.height() <= maxImageBlockHeight,
               QStringLiteral("missing image placeholder height %1 <= %2")
                   .arg(missingBlockRect.height())
                   .arg(maxImageBlockHeight));

  // --- Step 22: Pattern settings serialization ---------------------------
  const QString settingsPath = root.filePath(QStringLiteral("settings.py"));
  const QString baseScript = QStringLiteral("click(\"图片 目录/截图 01.png\")\n");
  Editor settingsEditor(&window);
  settingsEditor.setFilePath(settingsPath);
  settingsEditor.setScriptText(baseScript);
  QApplication::processEvents();

  const int settingsPosition = settingsEditor.firstImagePosition();
  checks.check(settingsPosition >= 0, QStringLiteral("settings test image parsed"));
  const ImageSettings defaultSettings = settingsEditor.imageSettingsAt(settingsPosition);
  checks.check(defaultSettings.path == QStringLiteral("图片 目录/截图 01.png"),
               QStringLiteral("default image settings keep the path"));
  checks.check(qAbs(defaultSettings.similarity - 0.70) < 1e-9,
               QStringLiteral("default similarity is 0.70"));
  checks.check(defaultSettings.offsetX == 0 && defaultSettings.offsetY == 0,
               QStringLiteral("default target offset is 0/0"));
  checks.check(!defaultSettings.exact, QStringLiteral("default image is not exact"));
  checks.check(settingsEditor.scriptText() == baseScript,
               QStringLiteral("default settings serialize as a bare string"));

  ImageSettings tuned = defaultSettings;
  tuned.similarity = 0.90;
  tuned.offsetX = 5;
  tuned.offsetY = -3;
  checks.check(settingsEditor.setImageSettings(settingsPosition, tuned),
               QStringLiteral("setImageSettings accepts similarity and offset"));
  const QString tunedExpression =
      QStringLiteral("Pattern(\"图片 目录/截图 01.png\").similar(0.90).target_offset(5, -3)");
  checks.check(settingsEditor.scriptText() ==
                   QStringLiteral("click(") + tunedExpression + QStringLiteral(")\n"),
               QStringLiteral("tuned settings serialize as a Pattern expression"));
  checks.check(settingsEditor.imageSettingsAt(settingsEditor.firstImagePosition()) == tuned,
               QStringLiteral("imageSettingsAt returns the tuned settings"));

  ImageSettings exactSettings = tuned;
  exactSettings.exact = true;
  checks.check(settingsEditor.setImageSettings(settingsEditor.firstImagePosition(), exactSettings),
               QStringLiteral("setImageSettings accepts exact"));
  const QString exactExpression = tunedExpression + QStringLiteral(".exact()");
  checks.check(settingsEditor.scriptText().contains(exactExpression),
               QStringLiteral("exact settings append .exact()"));
  checks.check(settingsEditor.imageSettingsAt(settingsEditor.firstImagePosition()).exact,
               QStringLiteral("exact flag round trips through the char format"));

  checks.check(settingsEditor.saveToFile(settingsPath, &error),
               QStringLiteral("tuned script saved (%1)").arg(error));
  const QString tunedBytes = readTextFile(settingsPath);
  checks.check(tunedBytes.contains(exactExpression),
               QStringLiteral("saved bytes contain the Pattern expression"));
  Editor settingsReopened(&window);
  settingsReopened.setFilePath(settingsPath);
  checks.check(settingsReopened.loadFromFile(settingsPath, &error),
               QStringLiteral("tuned script reopened (%1)").arg(error));
  checks.check(settingsReopened.imageSettingsAt(settingsReopened.firstImagePosition()) ==
                   exactSettings,
               QStringLiteral("reopened metadata equals the tuned settings"));
  checks.check(settingsReopened.scriptText() == tunedBytes,
               QStringLiteral("reopened Pattern bytes equal the saved file"));
  checks.check(settingsReopened.saveToFile(settingsPath, &error) &&
                   readTextFile(settingsPath) == tunedBytes,
               QStringLiteral("save/reopen/save is byte-identical"));

  ImageSettings backToDefault;
  backToDefault.path = tuned.path;
  checks.check(settingsEditor.setImageSettings(settingsEditor.firstImagePosition(), backToDefault),
               QStringLiteral("resetting the image settings succeeds"));
  checks.check(settingsEditor.scriptText() == baseScript,
               QStringLiteral("default settings return to the bare quoted path"));

  Editor parserEditor(&window);
  parserEditor.setFilePath(settingsPath);
  const QString parsedExpression = QStringLiteral(
      "click(Pattern(\"图片 目录/截图 01.png\").similar(0.90).target_offset(5, -3))\n");
  parserEditor.setScriptText(parsedExpression);
  checks.check(parserEditor.imageObjectCount() == 1,
               QStringLiteral("Pattern expression becomes one image object"));
  const ImageSettings parsedSettings =
      parserEditor.imageSettingsAt(parserEditor.firstImagePosition());
  checks.check(qAbs(parsedSettings.similarity - 0.90) < 1e-9,
               QStringLiteral("Pattern similarity is parsed"));
  checks.check(parsedSettings.offsetX == 5 && parsedSettings.offsetY == -3,
               QStringLiteral("Pattern target offset is parsed"));
  checks.check(parserEditor.scriptText() == parsedExpression,
               QStringLiteral("parsed Pattern serializes back to the same bytes"));

  const QString parsedExact = QStringLiteral("Pattern(\"图片 目录/截图 01.png\").exact()\n");
  parserEditor.setScriptText(parsedExact);
  checks.check(parserEditor.imageSettingsAt(parserEditor.firstImagePosition()).exact,
               QStringLiteral("Pattern .exact() is parsed"));
  checks.check(parserEditor.scriptText() == parsedExact,
               QStringLiteral("exact Pattern round trips byte-identically"));

  const QString parsedDefault = QStringLiteral("Pattern(\"图片 目录/截图 01.png\")\n");
  parserEditor.setScriptText(parsedDefault);
  checks.check(parserEditor.imageSettingsAt(parserEditor.firstImagePosition()).isDefault(),
               QStringLiteral("Pattern with defaults is parsed as defaults"));
  checks.check(parserEditor.scriptText() == parsedDefault,
               QStringLiteral("unmodified explicit Pattern constructor survives saving"));

  // Pattern mentions inside comments, docstrings and plain strings stay text.
  const QString ignoredPatterns = QStringLiteral("# Pattern(\"注释.png\").similar(0.9)\n"
                                                 "\"\"\"Pattern(\"文档.png\").exact()\"\"\"\n"
                                                 "print(\"Pattern(\\\"字符串.png\\\")\")\n");
  parserEditor.setScriptText(ignoredPatterns);
  const QString ignoredSerialized = parserEditor.scriptText();
  checks.check(parserEditor.toPlainText() == ignoredPatterns,
               QStringLiteral("ignored source text is stored verbatim"));
  checks.check(parserEditor.imageObjectCount() == 0,
               QStringLiteral("Pattern inside comments and strings is ignored (count=%1)")
                   .arg(parserEditor.imageObjectCount()));
  checks.check(ignoredSerialized == ignoredPatterns,
               QStringLiteral("ignored Pattern text round trips"));

  // --- Step 22: image settings dialog ------------------------------------
  {
    const Lang previousLanguage = Translator::instance().language();
    Translator::instance().setLanguage(Lang::Chinese);
    const QString chineseTitle = localized(Text::ImageSettingsTitle);
    Translator::instance().setLanguage(Lang::English);
    const QString englishTitle = localized(Text::ImageSettingsTitle);
    checks.check(!chineseTitle.isEmpty() && !englishTitle.isEmpty() && chineseTitle != englishTitle,
                 QStringLiteral("image settings strings are localized"));
    Translator::instance().setLanguage(previousLanguage);

    ImageSettingsDialog dialog(tuned, &window);
    checks.check(dialog.pathEdit() != nullptr && dialog.pathEdit()->text() == tuned.path,
                 QStringLiteral("dialog shows the image path"));
    checks.check(
        dialog.similaritySlider() != nullptr && dialog.similaritySlider()->minimum() == 10 &&
            dialog.similaritySlider()->maximum() == 100 &&
            dialog.similaritySlider()->singleStep() == 1 &&
            dialog.similaritySlider()->value() == 90 && qAbs(dialog.similarity() - 0.90) < 1e-9,
        QStringLiteral("dialog similarity uses a 10–100 slider at the saved value"));
    checks.check(dialog.findChild<QLabel*>(QStringLiteral("imageSimilarityValue")) != nullptr &&
                     dialog.findChild<QLabel*>(QStringLiteral("imageSimilarityValue"))->text() ==
                         QStringLiteral("0.90"),
                 QStringLiteral("dialog shows the slider value as a read-only label"));
    checks.check(dialog.offsetXLabel() != nullptr &&
                     dialog.offsetXLabel()->text() == QStringLiteral("5"),
                 QStringLiteral("dialog offset X is a read-only label with the saved value"));
    checks.check(dialog.offsetYLabel() != nullptr &&
                     dialog.offsetYLabel()->text() == QStringLiteral("-3"),
                 QStringLiteral("dialog offset Y is a read-only label with the saved value"));
    const QList<QSpinBox*> offsetSpins = dialog.findChildren<QSpinBox*>();
    checks.check(offsetSpins.size() == 2,
                 QStringLiteral("dialog exposes X/Y target-offset spin boxes"));
    checks.check(dialog.findChildren<QDoubleSpinBox*>().isEmpty(),
                 QStringLiteral("dialog has no double spin box"));
    checks.check(dialog.offsetXSpin() != nullptr && dialog.offsetXSpin()->value() == 5,
                 QStringLiteral("dialog offset X spin box has the saved value"));
    checks.check(dialog.offsetYSpin() != nullptr && dialog.offsetYSpin()->value() == -3,
                 QStringLiteral("dialog offset Y spin box has the saved value"));
    checks.check(dialog.tabs() != nullptr && dialog.tabs()->count() == 2,
                 QStringLiteral("dialog has match-preview and target-offset tabs"));
    checks.check(dialog.tabs() != nullptr &&
                     dialog.tabs()->tabText(0) == localized(Text::ImageSettingsMatchTab) &&
                     dialog.tabs()->tabText(1) == localized(Text::ImageSettingsOffsetTab),
                 QStringLiteral("dialog tab labels are localized"));
    checks.check(dialog.findChild<QLabel*>(QStringLiteral("imageSettingsHint")) == nullptr,
                 QStringLiteral("dialog no longer shows the explanatory hint paragraph"));
    checks.check(dialog.exactCheck() != nullptr && !dialog.exactCheck()->isChecked(),
                 QStringLiteral("dialog exact checkbox reflects the settings"));
    checks.check(dialog.algorithmCombo() != nullptr && dialog.algorithmCombo()->count() == 6 &&
                     dialog.algorithm() == QStringLiteral("sqdiff"),
                 QStringLiteral("six explicit engine algorithms, pixel difference by default"));
    checks.check(dialog.previewStatusLabel() != nullptr &&
                     !dialog.previewStatusLabel()->text().isEmpty(),
                 QStringLiteral("dialog starts with a preview status message"));
    dialog.algorithmCombo()->setCurrentIndex(dialog.algorithmCombo()->findData("edge"));
    auto configured = dialog.settings();
    configured.exact = true;
    Editor roundTrip(&window);
    roundTrip.setScriptText(InlineImageObject::expressionFor(configured));
    checks.check(roundTrip.imageObjectCount() == 1 && roundTrip.imageSettingsAt(roundTrip.firstImagePosition()) == configured,
                 QStringLiteral("algorithm, threshold, offset and exact survive Python round trip"));
    dialog.algorithmCombo()->setCurrentIndex(0);
    auto expected = tuned;
    expected.algorithm = "sqdiff";
    checks.check(dialog.settings() == expected, QStringLiteral("dialog returns the initial settings"));
  }

  // --- Step 24: desktop preview mapping, threshold colours and offset ------
  QImage previewImage(640, 480, QImage::Format_ARGB32_Premultiplied);
  previewImage.fill(QColor(QStringLiteral("#101820")));
  {
    QPainter painter(&previewImage);
    painter.fillRect(QRect(100, 80, 40, 30), QColor(QStringLiteral("#2ea043")));
    painter.fillRect(QRect(0, 0, 640, 8), QColor(QStringLiteral("#1f6feb")));
  }
  const QRect previewMatch(100, 80, 40, 30);
  {
    ImageSettings previewSettings;
    previewSettings.path = QStringLiteral("图片 目录/截图 01.png");
    previewSettings.similarity = 0.70;
    ImageSettingsDialog previewDialog(previewSettings, &window);
    previewDialog.setPreviewForTest(previewImage, previewMatch, 0.93);
    previewDialog.resize(668, 562);
    previewDialog.show();
    QApplication::processEvents();

    const auto* apply = previewDialog.findChild<QPushButton*>("imageApply");
    const auto* ok = previewDialog.findChild<QPushButton*>("imageOk");
    const auto* cancel = previewDialog.findChild<QPushButton*>("imageCancel");
    checks.check(!apply && ok && cancel && ok->x() < cancel->x(),
                 QStringLiteral("image settings footer is OK, Cancel"));
    checks.check(!previewDialog.findChild<QLabel*>("imageOffsetHint"), QStringLiteral("no redundant offset hint"));
    checks.check(qAbs(previewDialog.algorithmCombo()->geometry().center().y() - previewDialog.exactCheck()->geometry().center().y()) < 3,
                 QStringLiteral("algorithm and exact setting share one row"));
    checks.check(previewDialog.previewWidget() != nullptr,
                 QStringLiteral("image dialog has a preview widget"));
    checks.check(!previewDialog.previewImageRect().isEmpty(),
                 QStringLiteral("preview lays out the screenshot"));
    checks.check(previewDialog.matchRect() == previewMatch,
                 QStringLiteral("preview keeps the known match rectangle"));
    checks.check(previewDialog.matchAboveThreshold(),
                 QStringLiteral("score 0.93 is above the default 0.70 threshold"));
    checks.check(previewDialog.matchRectColor() == QColor(46, 160, 67),
                 QStringLiteral("match rectangle is green above the threshold"));

    const auto clickPreview = [&previewDialog](const QPoint& desktopPoint)
    {
      const QPoint widgetPoint = previewDialog.previewPointForDesktop(desktopPoint);
      QMouseEvent press(QEvent::MouseButtonPress, QPointF(widgetPoint),
                        QPointF(previewDialog.previewWidget()->mapToGlobal(widgetPoint)),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
      QApplication::sendEvent(previewDialog.previewWidget(), &press);
      QApplication::processEvents();
    };

    const QPoint desiredTarget(150, 95);
    clickPreview(desiredTarget);
    const ImageSettings clicked = previewDialog.settings();
    const QPoint geometricCenter(previewMatch.x() + previewMatch.width() / 2,
                                 previewMatch.y() + previewMatch.height() / 2);
    checks.check(clicked.offsetX == previewDialog.targetPoint().x() - geometricCenter.x() &&
                     clicked.offsetY == previewDialog.targetPoint().y() - geometricCenter.y(),
                 QStringLiteral("preview click stores offset = target - match center"));
    checks.check((previewDialog.targetPoint() - desiredTarget).manhattanLength() <= 2,
                 QStringLiteral("preview click maps back to the desktop pixel (%1,%2)")
                     .arg(previewDialog.targetPoint().x())
                     .arg(previewDialog.targetPoint().y()));
    const QPoint expectedOffset = desiredTarget - geometricCenter;
    checks.check(qAbs(clicked.offsetX - expectedOffset.x()) <= 2 &&
                     qAbs(clicked.offsetY - expectedOffset.y()) <= 2,
                 QStringLiteral("preview click offset matches (clicked point - match center): "
                                "(%1,%2), expected (%3,%4)")
                     .arg(clicked.offsetX)
                     .arg(clicked.offsetY)
                     .arg(expectedOffset.x())
                     .arg(expectedOffset.y()));
    checks.check(previewDialog.clickInfoLabel() != nullptr &&
                     previewDialog.clickInfoLabel()->text().contains(QStringLiteral("偏移")),
                 QStringLiteral("preview click info shows the offset"));
    if (!screenshotPath.isEmpty())
    {
      const QString previewShot =
          QFileInfo(screenshotPath).absolutePath() + QStringLiteral("/image-settings-preview.png");
      const bool saved = previewDialog.grab().save(previewShot);
      qInfo("ide.editor image-settings screenshot %s: %s", saved ? "saved" : "not saved",
            qUtf8Printable(previewShot));
    }

    // Raising the threshold only repaints: the already computed score stays and
    // clicking becomes disabled until the threshold drops again.
    previewDialog.similaritySlider()->setValue(95);
    QApplication::processEvents();
    checks.check(!previewDialog.matchAboveThreshold(),
                 QStringLiteral("score 0.93 is below a 0.95 threshold"));
    checks.check(previewDialog.matchRectColor() == QColor(218, 54, 51),
                 QStringLiteral("match rectangle is red below the threshold"));
    checks.check(!previewDialog.previewWidget()->clickEnabled(),
                 QStringLiteral("preview click is disabled below the threshold"));
    const int keptOffsetX = previewDialog.settings().offsetX;
    const int keptOffsetY = previewDialog.settings().offsetY;
    clickPreview(QPoint(110, 90));
    checks.check(previewDialog.settings().offsetX == keptOffsetX &&
                     previewDialog.settings().offsetY == keptOffsetY,
                 QStringLiteral("below-threshold clicks do not change the offset"));
    checks.check(previewDialog.clickInfoLabel()->text().contains(QStringLiteral("降低")),
                 QStringLiteral("below-threshold hint asks to lower the similarity"));
    if (!screenshotPath.isEmpty())
    {
      const QString belowShot = QFileInfo(screenshotPath).absolutePath() +
                                QStringLiteral("/image-settings-below-threshold.png");
      const bool saved = previewDialog.grab().save(belowShot);
      qInfo("ide.editor below-threshold screenshot %s: %s", saved ? "saved" : "not saved",
            qUtf8Printable(belowShot));
    }

    previewDialog.similaritySlider()->setValue(93);
    QApplication::processEvents();
    checks.check(previewDialog.matchAboveThreshold(),
                 QStringLiteral("a score equal to the threshold still hits"));
    previewDialog.similaritySlider()->setValue(94);
    QApplication::processEvents();
    checks.check(!previewDialog.matchAboveThreshold(),
                 QStringLiteral("a score just below the threshold misses"));

    previewDialog.setPreviewForTest(previewImage, QRect(), 0.0);
    QApplication::processEvents();
    checks.check(previewDialog.matchRect().isEmpty() && !previewDialog.matchAboveThreshold() &&
                     !previewDialog.previewWidget()->clickEnabled(),
                 QStringLiteral("no match disables clicking"));
    checks.check(previewDialog.clickInfoLabel()->text().contains(QStringLiteral("降低")),
                 QStringLiteral("no-match hint asks to lower the similarity first"));
    checks.check(
        previewDialog.previewStatusLabel()->text().contains(localized(Text::PreviewNoMatch)) &&
            !previewDialog.previewStatusLabel()->text().contains(QStringLiteral("0.00")),
        QStringLiteral("no match shows the localized not-found text without duplicating the score"));

    // Algorithm changes re-run the CLI. A missing engine must degrade to an
    // error message instead of crashing or closing the dialog.
    previewDialog.setPreviewForTest(previewImage, previewMatch, 0.93);
    previewDialog.setPreviewContext(firstImage, previewDialog.pathEdit()->text(),
                                    QStringLiteral("C:/visipilot-missing/visipilot.exe"));
    previewDialog.algorithmCombo()->setCurrentIndex(previewDialog.algorithmCombo()->findData("edge"));
    QApplication::processEvents();
    checks.check(previewDialog.algorithm() == QStringLiteral("edge"),
                 QStringLiteral("algorithm combo switches to edge"));
    checks.check(
        previewDialog.previewStatusLabel()->text().contains(QStringLiteral("VISIPILOT_ENGINE")),
        QStringLiteral("algorithm switch reports the missing engine"));
    previewDialog.close();
  }

  // Optional real-CLI integration: when an engine binary is discoverable, ask
  // it for the known synthetic match. This exercises the exact argument list,
  // JSON parsing and desktop-rectangle conversion without touching the desktop.
  {
    const QString engine = locateEngineExecutable();
    if (!engine.isEmpty())
    {
      const QString targetCrop = root.filePath(QStringLiteral("preview-target.png"));
      const bool cropSaved = previewImage.copy(previewMatch).save(targetCrop, "PNG");
      checks.check(cropSaved, QStringLiteral("synthetic match crop saved"));
      const DesktopPreview shot = previewFromImage(previewImage, QRect(0, 0, 640, 480));
      checks.check(shot.isValid() && QFileInfo::exists(shot.filePath),
                   QStringLiteral("synthetic desktop screenshot saved for the CLI"));
      QString findError;
      const EngineMatch realMatch = runEngineFind(engine, targetCrop, shot.filePath,
                                                  QStringLiteral("auto"), 5000, &findError);
      checks.check(realMatch.found && realMatch.rect == previewMatch && realMatch.score > 0.99,
                   QStringLiteral("engine CLI finds the known match at (100,80,40,30), score %1")
                       .arg(realMatch.score));
      QFile::remove(targetCrop);
      QFile::remove(shot.filePath);
    }
    else
    {
      qInfo("ide.editor: engine CLI not found; skipping the real-CLI integration check");
    }
  }

  // --- Step 24: double click hides the IDE, engine failure restores it -----
  {
    const QByteArray previousEngine = qgetenv("VISIPILOT_ENGINE");
    qputenv("VISIPILOT_ENGINE", QByteArray("C:/visipilot-missing/visipilot.exe"));

    QWidget previewHost;
    auto* previewLayout = new QVBoxLayout(&previewHost);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    auto* previewEditor = new Editor(&previewHost);
    previewLayout->addWidget(previewEditor);
    previewHost.resize(900, 600);
    previewHost.show();
    previewEditor->setFilePath(scriptPath);
    previewEditor->setScriptText(QStringLiteral("click(\"图片 目录/截图 01.png\")\n"));
    QApplication::processEvents();
    previewEditor->setPreviewCaptureForTest(previewImage, QRect(0, 0, 640, 480));

    QTextCursor imageCursor(previewEditor->document());
    imageCursor.setPosition(previewEditor->firstImagePosition());
    const QPoint localPosition = previewEditor->cursorRect(imageCursor).center();
    const QPoint globalPosition = previewEditor->viewport()->mapToGlobal(localPosition);

    bool imageDialogSeen = false;
    bool hostWasHidden = false;
    bool fieldsEditable = false;
    QString engineStatus;
    QTimer poll;
    poll.setInterval(20);
    QObject::connect(&poll, &QTimer::timeout, &poll,
                     [&]
                     {
                       for (QWidget* widget : QApplication::topLevelWidgets())
                       {
                         auto* imageDialog = qobject_cast<ImageSettingsDialog*>(widget);
                         if (imageDialog == nullptr || !imageDialog->isVisible())
                         {
                           continue;
                         }
                         imageDialogSeen = true;
                         hostWasHidden = !previewHost.isVisible();
                         fieldsEditable = imageDialog->pathEdit()->isEnabled() &&
                                          imageDialog->similaritySlider()->isEnabled() &&
                                          imageDialog->previewWidget() != nullptr;
                         engineStatus = imageDialog->previewStatusLabel()->text();
                          imageDialog->offsetXSpin()->setValue(12);
                          if (auto* apply = imageDialog->findChild<QPushButton*>("imageApply")) apply->click();
                          imageDialog->offsetXSpin()->setValue(27);
                         poll.stop();
                         imageDialog->reject();
                         return;
                       }
                     });
    QTimer::singleShot(6000, &poll,
                       [&]
                       {
                         for (QWidget* widget : QApplication::topLevelWidgets())
                         {
                           if (auto* imageDialog = qobject_cast<ImageSettingsDialog*>(widget))
                           {
                             imageDialog->reject();
                           }
                         }
                       });
    poll.start();
    QMouseEvent doubleClick(QEvent::MouseButtonDblClick, QPointF(localPosition),
                            QPointF(globalPosition), Qt::LeftButton, Qt::LeftButton,
                            Qt::NoModifier);
    QApplication::sendEvent(previewEditor->viewport(), &doubleClick);
    QApplication::processEvents();
    poll.stop();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    checks.check(imageDialogSeen,
                 QStringLiteral("double click opens the image settings dialog without an engine"));
    checks.check(previewEditor->imageSettingsAt(previewEditor->firstImagePosition()).offsetX == 0,
                 QStringLiteral("cancel discards draft offset"));
    checks.check(hostWasHidden,
                 QStringLiteral("double click hides the top-level window while previewing"));
    checks.check(fieldsEditable,
                 QStringLiteral("engine failure keeps path and similarity editable"));
    checks.check(engineStatus.contains(QStringLiteral("VISIPILOT_ENGINE")),
                 QStringLiteral("engine failure is shown in the preview status"));
    checks.check(previewHost.isVisible(),
                 QStringLiteral("closing the preview dialog restores the main window"));

    if (previousEngine.isNull())
    {
      qunsetenv("VISIPILOT_ENGINE");
    }
    else
    {
      qputenv("VISIPILOT_ENGINE", previousEngine);
    }
  }

  // --- Step 24: localized editor context menu ------------------------------
  {
    const Lang previousLanguage = Translator::instance().language();
    Translator::instance().setLanguage(Lang::Chinese);
    QTextCursor imageCursor(editor->document());
    imageCursor.setPosition(editor->firstImagePosition());
    QMenu* menu = editor->createContextMenu(editor->cursorRect(imageCursor).center());
    checks.check(menu != nullptr, QStringLiteral("editor creates a context menu"));
    QStringList texts;
    if (menu != nullptr)
    {
      for (QAction* action : menu->actions())
      {
        if (!action->isSeparator())
        {
          texts.append(action->text());
        }
      }
    }
    const QStringList expectedTexts = {
        localized(Text::ActionUndo),        localized(Text::ActionRedo),
        localized(Text::ActionCut),         localized(Text::ActionCopy),
        localized(Text::ActionPaste),       localized(Text::ActionSelectAll),
        localized(Text::ActionInsertImage), localized(Text::ActionImageSettings)};
    checks.check(texts == expectedTexts,
                 QStringLiteral("editor context menu actions use the Chinese i18n texts"));
    checks.check(menu != nullptr && !menu->actions().isEmpty() &&
                     menu->actions().constLast()->isEnabled(),
                 QStringLiteral("image settings menu action is enabled on an image object"));
    delete menu;
    Translator::instance().setLanguage(previousLanguage);
  }

  // --- Step 22: welcome tab, file explorer, capture window hiding --------
  const QString previousApplicationName = QCoreApplication::applicationName();
  QCoreApplication::setApplicationName(QStringLiteral("VisiPilot Native Editor Self Test"));
  {
    QSettings settings;
    settings.clear();
    settings.sync();
  }
  {
    // --- Step 25: mouse/keyboard timing page persistence + environment bridge ----
    // Native QSettings writes the registry; some CI/sandboxed runs deny that even
    // though the IDE works. Use an INI-backed QSettings under the test temp dir so
    // this check exercises the same save/load code without depending on registry
    // permissions, then restore the process default.
    const QSettings::Format previousFormat = QSettings::defaultFormat();
    const QString settingsDirectory = temporary.path() + QStringLiteral("/qsettings");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory);
    {
      QSettings settings;
      settings.clear();
      settings.sync();
    }

    InputTimingValues custom;
    custom.mouse_move_delay_ms = 111;
    custom.mouse_click_hold_ms = 222;
    custom.mouse_double_click_interval_ms = 333;
    custom.mouse_post_click_delay_ms = 444;
    custom.key_press_duration_ms = 555;
    custom.key_interval_ms = 666;
    custom.text_typing_interval_ms = 777;
    custom.scroll_delay_ms = 888;
    saveInputTiming(custom);
    checks.check(configuredInputTiming() == custom,
                 QStringLiteral("saveInputTiming/configuredInputTiming round-trip"));

    const Lang previousTimingLanguage = Translator::instance().language();
    Translator::instance().setLanguage(Lang::Chinese);
    const QString timingTabChinese = localized(Text::PrefsTabInput);
    Translator::instance().setLanguage(Lang::English);
    const QString timingTabEnglish = localized(Text::PrefsTabInput);
    Translator::instance().setLanguage(previousTimingLanguage);
    checks.check(!timingTabChinese.isEmpty() && !timingTabEnglish.isEmpty() &&
                     timingTabChinese != timingTabEnglish,
                 QStringLiteral("mouse/keyboard page strings are localized (zh/en)"));

    PreferencesDialog timingDialog(&window);
    checks.check(timingDialog.inputTiming() == custom,
                 QStringLiteral("preferences load the stored mouse/keyboard timing values"));

    timingDialog.inputTimingSpin(0)->setValue(1);
    timingDialog.inputTimingSpin(7)->setValue(4999);
    timingDialog.accept();
    const InputTimingValues saved = configuredInputTiming();
    checks.check(saved.mouse_move_delay_ms == 1 && saved.scroll_delay_ms == 4999,
                 QStringLiteral("accepting the dialog writes the timing values to QSettings"));
    checks.check(qgetenv("VISIPILOT_MOUSE_MOVE_DELAY_MS").toInt() == 1 &&
                     qgetenv("VISIPILOT_SCROLL_DELAY_MS").toInt() == 4999,
                 QStringLiteral("accepting the dialog exports VISIPILOT_*_MS for child scripts"));

    {
      QSettings settings;
      settings.clear();
      settings.sync();
    }
    QSettings::setDefaultFormat(previousFormat);
  }
  {
    MainWindow mainWindow;
    mainWindow.setExitConfirmationEnabled(false);
    mainWindow.show();
    QApplication::processEvents();

    auto* tabs = mainWindow.findChild<QTabWidget*>(QStringLiteral("mainTabs"));
    checks.check(tabs != nullptr, QStringLiteral("main window has the tab widget"));
    checks.check(mainWindow.findChildren<QToolBar*>().isEmpty(),
                 QStringLiteral("main window has no action toolbar row"));
    checks.check(tabs != nullptr && tabs->count() == 1,
                 QStringLiteral("main window starts with the welcome tab only"));
    QWidget* welcome = tabs != nullptr ? tabs->widget(0) : nullptr;
    checks.check(welcome != nullptr, QStringLiteral("welcome page exists"));
    checks.check(tabs != nullptr && tabs->tabBar()->tabButton(0, QTabBar::RightSide) != nullptr,
                 QStringLiteral("welcome tab exposes a close button"));

    if (tabs != nullptr)
    {
      auto* closeButton =
          qobject_cast<QAbstractButton*>(tabs->tabBar()->tabButton(0, QTabBar::RightSide));
      checks.check(closeButton != nullptr, QStringLiteral("welcome close button is clickable"));
      if (closeButton != nullptr)
      {
        closeButton->click();
      }
      QApplication::processEvents();
      checks.check(tabs->count() == 0, QStringLiteral("closing the welcome tab removes it"));
      checks.check(tabs->indexOf(welcome) < 0,
                   QStringLiteral("welcome page left the tab bar but stays alive"));

      auto* newAction = mainWindow.findChild<QAction*>(QStringLiteral("actionNew"));
      checks.check(newAction != nullptr, QStringLiteral("New action exists in the menu"));
      auto* newProjectAction =
          mainWindow.findChild<QAction*>(QStringLiteral("actionNewProject"));
      checks.check(newProjectAction != nullptr,
                   QStringLiteral("New Project action exists in the menu"));
      if (newAction != nullptr)
      {
        newAction->trigger();
      }
      QApplication::processEvents();
      checks.check(tabs->count() == 1,
                   QStringLiteral("new script works after closing the welcome tab"));

      const QString browserScript = root.filePath(QStringLiteral("browser-open.py"));
      checks.check(writeTextFile(browserScript, QStringLiteral("print(\"browser open\")\n")),
                   QStringLiteral("file-browser script written"));
      mainWindow.openPath(browserScript);
      QApplication::processEvents();
      checks.check(tabs->count() >= 2,
                   QStringLiteral("opening a file works after closing the welcome tab"));
    }

    auto* welcomeAction = mainWindow.findChild<QAction*>(QStringLiteral("actionWelcome"));
    checks.check(welcomeAction != nullptr, QStringLiteral("Welcome action exists in Help"));
    if (welcomeAction != nullptr)
    {
      welcomeAction->trigger();
    }
    QApplication::processEvents();
    checks.check(tabs != nullptr && tabs->indexOf(welcome) == 0,
                 QStringLiteral("Help -> Welcome re-inserts the welcome tab"));
    checks.check(tabs != nullptr && tabs->currentWidget() == welcome,
                 QStringLiteral("Help -> Welcome activates the welcome tab"));

    // File explorer dock: model, root label, view toggle and double-click open.
    auto* fileBrowserDock = mainWindow.findChild<QDockWidget*>(QStringLiteral("fileBrowserDock"));
    checks.check(fileBrowserDock != nullptr, QStringLiteral("file explorer dock exists"));
    checks.check(fileBrowserDock != nullptr && fileBrowserDock->isVisible(),
                 QStringLiteral("file explorer dock is visible by default"));
    checks.check(fileBrowserDock != nullptr &&
                     mainWindow.dockWidgetArea(fileBrowserDock) == Qt::LeftDockWidgetArea,
                 QStringLiteral("file explorer dock sits on the left"));
    auto* pathEdit = mainWindow.findChild<QLineEdit*>(QStringLiteral("fileBrowserPath"));
    checks.check(pathEdit != nullptr && !pathEdit->text().isEmpty(),
                 QStringLiteral("file explorer shows the root path"));
    checks.check(
        mainWindow.findChild<QLineEdit*>(QStringLiteral("fileBrowserFilter")) != nullptr &&
            mainWindow.findChild<QToolButton*>(QStringLiteral("fileBrowserRefresh")) != nullptr &&
            mainWindow.findChild<QToolButton*>(QStringLiteral("fileBrowserCollapse")) != nullptr,
        QStringLiteral("file explorer exposes filter and view actions"));

    auto* fileBrowserAction = mainWindow.findChild<QAction*>(QStringLiteral("actionFileBrowser"));
    checks.check(fileBrowserAction != nullptr && fileBrowserAction->isCheckable(),
                 QStringLiteral("View menu has the file explorer toggle"));
    if (fileBrowserAction != nullptr)
    {
      fileBrowserAction->setChecked(false);
      QApplication::processEvents();
      checks.check(fileBrowserDock != nullptr && !fileBrowserDock->isVisible(),
                   QStringLiteral("file explorer toggle hides the dock"));
      fileBrowserAction->setChecked(true);
      QApplication::processEvents();
      checks.check(fileBrowserDock != nullptr && fileBrowserDock->isVisible(),
                   QStringLiteral("file explorer toggle shows the dock"));
    }

    auto* tree = mainWindow.findChild<QTreeView*>(QStringLiteral("fileBrowserTree"));
    checks.check(tree != nullptr, QStringLiteral("file explorer tree exists"));
    checks.check(tree != nullptr && !tree->accessibleName().isEmpty(),
                 QStringLiteral("file explorer tree has an accessible name"));
    checks.check(mainWindow.findChild<QShortcut*>(QStringLiteral("fileBrowserRefreshShortcut")) !=
                         nullptr &&
                     mainWindow.findChild<QShortcut*>(QStringLiteral("fileBrowserParentShortcut")) !=
                         nullptr,
                 QStringLiteral("file explorer exposes refresh/parent keyboard shortcuts"));
    if (tree != nullptr)
    {
      auto* model = qobject_cast<QFileSystemModel*>(tree->model());
      checks.check(model != nullptr, QStringLiteral("file explorer uses QFileSystemModel"));
      if (model != nullptr)
      {
        const QString browserScript = root.filePath(QStringLiteral("browser-open.py"));
        model->setRootPath(root.path());
        tree->setRootIndex(model->index(root.path()));
        QApplication::processEvents();

        const auto waitForIndex = [model](const QString& path)
        {
          QModelIndex index = model->index(path);
          QElapsedTimer timer;
          timer.start();
          while (!index.isValid() && timer.elapsed() < 3000)
          {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(10);
            index = model->index(path);
          }
          return index;
        };

        const int beforeExisting = tabs != nullptr ? tabs->count() : 0;
        const QModelIndex existingIndex = waitForIndex(browserScript);
        checks.check(existingIndex.isValid(),
                     QStringLiteral("file explorer indexes the open script"));
        if (existingIndex.isValid())
        {
          QMetaObject::invokeMethod(tree, "doubleClicked", Qt::DirectConnection,
                                    Q_ARG(QModelIndex, existingIndex));
        }
        QApplication::processEvents();
        checks.check(tabs != nullptr && tabs->count() == beforeExisting,
                     QStringLiteral("double-clicking an open script focuses its tab"));

        const QString secondScript = root.filePath(QStringLiteral("browser-new.py"));
        checks.check(writeTextFile(secondScript, QStringLiteral("print(\"second\")\n")),
                     QStringLiteral("second file-browser script written"));
        const int beforeSecond = tabs != nullptr ? tabs->count() : 0;
        const QModelIndex secondIndex = waitForIndex(secondScript);
        checks.check(secondIndex.isValid(), QStringLiteral("file explorer indexes the new script"));
        if (secondIndex.isValid())
        {
          QMetaObject::invokeMethod(tree, "doubleClicked", Qt::DirectConnection,
                                    Q_ARG(QModelIndex, secondIndex));
        }
        QApplication::processEvents();
        checks.check(tabs != nullptr && tabs->count() == beforeSecond + 1,
                     QStringLiteral("double-clicking a .py file opens it in the editor"));
      }
    }

    // File-tree and console context menus must not expose Qt's English defaults.
    {
      const Lang previousLanguage = Translator::instance().language();
      Translator::instance().setLanguage(Lang::Chinese);
      auto* dock = qobject_cast<FileBrowserDock*>(fileBrowserDock);
      if (dock != nullptr && tree != nullptr && tree->rootIndex().isValid())
      {
        QMenu* browserMenu = dock->createContextMenu(tree->rootIndex());
        QStringList browserTexts;
        if (browserMenu != nullptr)
        {
          for (QAction* action : browserMenu->actions())
          {
            if (!action->isSeparator())
            {
              browserTexts.append(action->text());
            }
          }
        }
        checks.check(browserTexts == QStringList{localized(Text::FileBrowserOpen),
                                                 localized(Text::FileBrowserReveal)},
                     QStringLiteral("file-tree context menu actions are Chinese"));
        delete browserMenu;
      }

      auto* consoleOutput = mainWindow.findChild<QPlainTextEdit*>(QStringLiteral("consoleOutput"));
      checks.check(consoleOutput != nullptr &&
                       consoleOutput->contextMenuPolicy() == Qt::CustomContextMenu,
                   QStringLiteral("console output uses a custom localized context menu"));
      Translator::instance().setLanguage(previousLanguage);
    }

    // Capture hides the IDE itself; every completion path restores it.
    if (tabs != nullptr && qobject_cast<Editor*>(tabs->currentWidget()) == nullptr)
    {
      // Capturing inserts into the current editor; make sure one is active.
      mainWindow.openPath(root.filePath(QStringLiteral("browser-open.py")));
      QApplication::processEvents();
    }
    auto* captureAction = mainWindow.findChild<QAction*>(QStringLiteral("actionCapture"));
    checks.check(captureAction != nullptr, QStringLiteral("Capture action exists in Tools"));
    const auto visibleOverlay = []() -> CaptureOverlay*
    {
      QElapsedTimer timeout;
      timeout.start();
      do
      {
        QApplication::processEvents();
        for (QWidget* widget : QApplication::topLevelWidgets())
        {
          if (auto* candidate = qobject_cast<CaptureOverlay*>(widget);
              candidate != nullptr && candidate->isVisible())
          {
            return candidate;
          }
        }
        QThread::msleep(5);
      } while (timeout.elapsed() < 2000);
      return nullptr;
    };

    if (captureAction != nullptr)
    {
      captureAction->trigger();
      QApplication::processEvents();
      checks.check(!mainWindow.isVisible(), QStringLiteral("capture hides the IDE window"));
      CaptureOverlay* overlay = visibleOverlay();
      checks.check(overlay != nullptr, QStringLiteral("capture overlay is a top-level window"));
      checks.check(overlay != nullptr && overlay->parentWidget() == nullptr,
                   QStringLiteral("capture overlay is parentless and survives the hidden IDE"));
      if (overlay != nullptr)
      {
        overlay->cancel();
      }
      QApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      checks.check(mainWindow.isVisible(), QStringLiteral("canceled capture restores the IDE"));

      captureAction->trigger();
      QApplication::processEvents();
      checks.check(!mainWindow.isVisible(), QStringLiteral("capture hides the IDE again"));
      overlay = visibleOverlay();
      if (overlay != nullptr)
      {
        overlay->releaseKeyboard();
        overlay->hide();
        QMetaObject::invokeMethod(overlay, "captureFailed", Qt::DirectConnection,
                                  Q_ARG(QString, QStringLiteral("self-test failure")));
      }
      QApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      checks.check(mainWindow.isVisible(), QStringLiteral("failed capture restores the IDE"));

      captureAction->trigger();
      QApplication::processEvents();
      checks.check(!mainWindow.isVisible(),
                   QStringLiteral("capture hides the IDE before a successful grab"));
      overlay = visibleOverlay();
      if (overlay != nullptr)
      {
        ScreenGrab grab;
        grab.geometry = QRect(0, 0, 64, 48);
        grab.image = QImage(64, 48, QImage::Format_ARGB32_Premultiplied);
        grab.image.fill(QColor(QStringLiteral("#336699")));
        grab.devicePixelRatio = 1.0;
        overlay->setScreenGrabs({grab});
        overlay->setSelection(QRect(0, 0, 64, 48));
        checks.check(overlay->confirmSelection(),
                     QStringLiteral("capture overlay accepts a synthetic selection"));
      }
      QApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      checks.check(mainWindow.isVisible(), QStringLiteral("completed capture restores the IDE"));
    }

    // Capturing inserts an image object into the current editor; discard that
    // modification so closing the window does not raise the save prompt.
    if (tabs != nullptr)
    {
      for (int index = 0; index < tabs->count(); ++index)
      {
        if (auto* editor = qobject_cast<Editor*>(tabs->widget(index)))
        {
          editor->document()->setModified(false);
        }
      }
    }
    mainWindow.close();
  }
  QCoreApplication::setApplicationName(previousApplicationName);

  if (!screenshotPath.isEmpty())
  {
    editor->setScriptText(script);
    window.resize(1000, 720);
    window.show();
    QApplication::processEvents();
    const bool saved = window.grab().save(screenshotPath);
    qInfo("ide.editor screenshot %s: %s", saved ? "saved" : "not saved",
          qUtf8Printable(screenshotPath));
  }

  return checks.finish("ide.editor");
}

int runRunnerSelfTest(const QString& screenshotPath)
{
  Checker checks;
  QTemporaryDir temporary;
  checks.check(temporary.isValid(), QStringLiteral("temporary directory created"));
  if (!temporary.isValid())
  {
    return checks.finish("ide.run");
  }

  const QDir root(temporary.path());
  const QString python = pythonExecutableForTests();
  const QString pythonPath = pythonPathForTests();
  qInfo("ide.run self-test: python=%s PYTHONPATH=%s", qUtf8Printable(python),
        qUtf8Printable(pythonPath));

  QWidget window;
  auto* layout = new QVBoxLayout(&window);
  layout->setContentsMargins(0, 0, 0, 0);
  auto* console = new Console(&window);
  layout->addWidget(console);
  window.resize(920, 460);

  ScriptRunner runner;
  QObject::connect(&runner, &ScriptRunner::outputReceived, console, &Console::appendStdout);
  QObject::connect(&runner, &ScriptRunner::errorReceived, console, &Console::appendStderr);
  QObject::connect(&runner, &ScriptRunner::launchFailed, console, [console](const QString& message)
                   { console->appendStderr(message + QLatin1Char('\n')); });
  QObject::connect(&runner, &ScriptRunner::finished, console,
                   [console](int exitCode, QProcess::ExitStatus status)
                   { console->setFinished(exitCode, status == QProcess::CrashExit); });

  const auto waitForFinished = [&runner](int timeoutMs, int* exitCode)
  {
    QEventLoop loop;
    bool done = false;
    int code = -1;
    const QMetaObject::Connection connection =
        QObject::connect(&runner, &ScriptRunner::finished, &loop,
                         [&](int exitCodeValue, QProcess::ExitStatus)
                         {
                           code = exitCodeValue;
                           done = true;
                           loop.quit();
                         });
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    QObject::disconnect(connection);
    if (exitCode != nullptr)
    {
      *exitCode = code;
    }
    return done;
  };

  const QString helloScript = root.filePath(QStringLiteral("hello.py"));
  checks.check(writeTextFile(helloScript, QStringLiteral("print(\"hello\")\n")),
               QStringLiteral("hello.py written"));
  console->clearOutput();
  console->setRunning();
  checks.check(runner.start(helloScript, python, pythonPath, root.path()),
               QStringLiteral("hello.py started"));
  int exitCode = -1;
  const bool helloDone = waitForFinished(20000, &exitCode);
  checks.check(helloDone, QStringLiteral("hello.py finished"));
  checks.check(exitCode == 0, QStringLiteral("hello.py exit code is 0 (%1)").arg(exitCode));
  checks.check(console->outputText().contains(QStringLiteral("hello")),
               QStringLiteral("console captured hello"));
  checks.check(console->statusText().contains(QStringLiteral("0")),
               QStringLiteral("console status shows exit code 0"));

  const QString errorScript = root.filePath(QStringLiteral("error.py"));
  checks.check(writeTextFile(errorScript, QStringLiteral("raise RuntimeError(\"boom\")\n")),
               QStringLiteral("error.py written"));
  console->setRunning();
  checks.check(runner.start(errorScript, python, pythonPath, root.path()),
               QStringLiteral("error.py started"));
  exitCode = -1;
  const bool errorDone = waitForFinished(20000, &exitCode);
  checks.check(errorDone, QStringLiteral("error.py finished"));
  checks.check(exitCode == 1, QStringLiteral("error.py exit code is 1 (%1)").arg(exitCode));
  checks.check(console->outputText().contains(QStringLiteral("RuntimeError")),
               QStringLiteral("console shows the traceback"));
  checks.check(console->outputText().contains(QStringLiteral("boom")),
               QStringLiteral("console shows the exception message"));
  checks.check(console->statusText().contains(QStringLiteral("1")),
               QStringLiteral("console status shows exit code 1"));

  const QString sleepScript = root.filePath(QStringLiteral("sleep.py"));
  checks.check(
      writeTextFile(sleepScript, QStringLiteral("import time\nprint(\"waiting\", flush=True)\n"
                                                "time.sleep(30)\n")),
      QStringLiteral("sleep.py written"));
  console->setRunning();
  checks.check(runner.start(sleepScript, python, pythonPath, root.path()),
               QStringLiteral("sleep.py started"));

  QElapsedTimer timer;
  timer.start();
  while (!console->outputText().contains(QStringLiteral("waiting")) && timer.elapsed() < 5000)
  {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QThread::msleep(20);
  }
  checks.check(console->outputText().contains(QStringLiteral("waiting")),
               QStringLiteral("sleep.py produced output before stop"));

  const qint64 stopStarted = timer.elapsed();
  runner.stop();
  exitCode = -1;
  const bool stopped = waitForFinished(8000, &exitCode);
  const qint64 stopElapsed = timer.elapsed() - stopStarted;
  checks.check(stopped, QStringLiteral("stop finished the process"));
  checks.check(stopElapsed < 8000,
               QStringLiteral("stop completed inside 8 s (%1 ms)").arg(stopElapsed));
  checks.check(runner.state() == ScriptRunner::State::Idle,
               QStringLiteral("runner is idle after stop"));
  checks.check(!console->statusText().isEmpty(),
               QStringLiteral("console status is set after stop"));

  if (!screenshotPath.isEmpty())
  {
    window.show();
    QApplication::processEvents();
    const bool saved = window.grab().save(screenshotPath);
    qInfo("ide.run screenshot %s: %s", saved ? "saved" : "not saved",
          qUtf8Printable(screenshotPath));
  }

  return checks.finish("ide.run");
}

int runWindowSelfTest()
{
  Checker checks;
  QTemporaryDir temporary;
  checks.check(temporary.isValid(), QStringLiteral("temporary directory created"));
  if (!temporary.isValid())
  {
    return checks.finish("ide.window");
  }

  const QString scriptPath = QDir(temporary.path()).filePath(QStringLiteral("window.py"));
  checks.check(writeTextFile(scriptPath, QStringLiteral("print(\"hello window\")\n")),
               QStringLiteral("window.py written"));

  // Keep the smoke run away from the user's real recent-file list and
  // preferences: a separate application name gives QSettings its own key.
  const QString previousApplicationName = QCoreApplication::applicationName();
  QCoreApplication::setApplicationName(QStringLiteral("VisiPilot Native Self Test"));
  {
    MainWindow window;
    window.setExitConfirmationEnabled(false);
    window.openPath(scriptPath);
    window.show();
    QApplication::processEvents();

    auto* runAction = window.findChild<QAction*>(QStringLiteral("actionRun"));
    auto* console = window.findChild<Console*>(QStringLiteral("consolePanel"));
    checks.check(runAction != nullptr, QStringLiteral("Run action exists"));
    checks.check(console != nullptr, QStringLiteral("Console dock exists"));
    if (runAction != nullptr && console != nullptr)
    {
      checks.check(runAction->isEnabled(), QStringLiteral("Run action is enabled"));
      runAction->trigger();

      QElapsedTimer timer;
      timer.start();
      while (timer.elapsed() < 20000 &&
             !(console->outputText().contains(QStringLiteral("hello window")) &&
               console->statusText().contains(QStringLiteral("0"))))
      {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(20);
      }
      checks.check(console->outputText().contains(QStringLiteral("hello window")),
                   QStringLiteral("Run action produced console output"));
      checks.check(console->statusText().contains(QStringLiteral("0")),
                   QStringLiteral("Console shows exit code 0"));

      // A running script must not be hidden by the IDE window: minimize the
      // IDE while the child process runs, then restore it when it finishes.
      const QString slowScript = QDir(temporary.path()).filePath(QStringLiteral("slow.py"));
      checks.check(writeTextFile(slowScript, QStringLiteral("import time\n"
                                                            "print(\"slow start\", flush=True)\n"
                                                            "time.sleep(1.5)\n")),
                   QStringLiteral("slow.py written"));
      window.openPath(slowScript);
      QApplication::processEvents();
      runAction->trigger();
      QElapsedTimer slowTimer;
      slowTimer.start();
      while (slowTimer.elapsed() < 5000 &&
             !console->outputText().contains(QStringLiteral("slow start")))
      {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(20);
      }
      checks.check(window.isMinimized(), QStringLiteral("running a script minimizes the IDE"));
      while (slowTimer.elapsed() < 20000 && !console->statusText().contains(QStringLiteral("0")))
      {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(20);
      }
      checks.check(!window.isMinimized() && window.isVisible(),
                   QStringLiteral("finishing a script restores the IDE"));
    }

    const QDir projectRoot(temporary.path());
    auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("mainTabs"));
    const auto activeFile = [tabs]() -> QString
    {
      auto* editor = tabs != nullptr ? qobject_cast<Editor*>(tabs->currentWidget()) : nullptr;
      return editor != nullptr ? editor->filePath() : QString();
    };
    QString projectError;
    const QString name = QStringLiteral("演示.tools");
    const QDir native(projectRoot.filePath(name + QStringLiteral(".vpt")));
    checks.check(window.createProject(projectRoot.path(), name, QStringLiteral("blank"), &projectError),
                 QStringLiteral("new projects default to a .vpt folder"));
    const QString mainPath = native.filePath(QStringLiteral("main.py"));
    const QString namedPath = native.filePath(name + QStringLiteral(".py"));
    checks.check(QFileInfo(mainPath).isFile() && activeFile() == mainPath,
                 QStringLiteral("new .vpt project opens its generated main.py"));
    checks.check(writeTextFile(native.filePath(QStringLiteral("a_helper.py")), QStringLiteral("pass\n")),
                 QStringLiteral(".vpt helper created"));
    window.openPath(native.path());
    checks.check(activeFile() == mainPath, QStringLiteral(".vpt falls back to main.py before helpers"));
    checks.check(writeTextFile(namedPath, QStringLiteral("pass\n")),
                 QStringLiteral(".vpt named entry created"));
    window.openPath(native.path());
    checks.check(activeFile() == mainPath, QStringLiteral("manifest entry wins over folder-named script"));
    checks.check(window.createProject(projectRoot.path(), QStringLiteral("Explicit.VPT"),
                                      QStringLiteral("blank"), &projectError) &&
                     activeFile() == projectRoot.filePath(QStringLiteral("Explicit.VPT/main.py")),
                 QStringLiteral("explicit .vpt suffix is accepted without duplication"));
    auto* checkAction = window.findChild<QAction*>("actionCheckProject");
    checks.check(checkAction != nullptr, QStringLiteral("native project exposes diagnostics action"));
    if (checkAction)
    {
      const auto fixture = projectRoot.filePath("Explicit.VPT/broken.py");
      checks.check(writeTextFile(fixture, "if :\n"), QStringLiteral("diagnostic fixture saved"));
      checkAction->trigger();
      auto* results = window.findChild<QTreeWidget*>("diagnosticsResults");
      auto* filter = window.findChild<QLineEdit*>("diagnosticsFilter");
      auto* rerun = window.findChild<QPushButton*>("diagnosticsRerun");
      QElapsedTimer timer;
      timer.start();
      while (rerun && !rerun->isEnabled() && timer.elapsed() < 10000)
      {
        QApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(5);
      }
      checks.check(results && results->topLevelItemCount() > 0 && rerun && rerun->isEnabled(),
                   QStringLiteral("diagnostic subprocess completes with rows"));
      if (results && results->topLevelItemCount() && filter)
      {
        auto* row = results->topLevelItem(0);
        checks.check(row->text(0) == "error" && row->text(1).contains("broken.py:1"),
                     QStringLiteral("issues display severity and source coordinates"));
        filter->setText("irrelevant");
        checks.check(row->isHidden(), QStringLiteral("filter hides unrelated issues"));
        filter->setText("BROKEN.PY");
        checks.check(!row->isHidden(), QStringLiteral("filter matches a source filename case-insensitively"));
      }
    }
    window.close();
  }
  QCoreApplication::setApplicationName(previousApplicationName);

  return checks.finish("ide.window");
}

int runHotkeySelfTest()
{
  Checker checks;
  const QString previousApplicationName = QCoreApplication::applicationName();
  QCoreApplication::setApplicationName(QStringLiteral("VisiPilot Native Hotkey Self Test"));
  {
    QSettings settings;
    settings.clear();
    settings.sync();
  }

  {
    HotkeyManager manager;
    const QKeySequence defaultScreenshot = HotkeyManager::defaultHotkey(HotkeyAction::Screenshot);
    const QKeySequence defaultStop = HotkeyManager::defaultHotkey(HotkeyAction::Stop);
    checks.check(defaultScreenshot.toString(QKeySequence::PortableText) ==
                     QStringLiteral("Alt+Shift+2"),
                 QStringLiteral("default screenshot hotkey is Alt+Shift+2"));
    checks.check(defaultStop.toString(QKeySequence::PortableText) == QStringLiteral("Alt+Shift+C"),
                 QStringLiteral("default stop hotkey is Alt+Shift+C"));
    checks.check(HotkeyManager::configuredHotkey(HotkeyAction::Screenshot) == defaultScreenshot,
                 QStringLiteral("configured screenshot hotkey falls back to the default"));
    checks.check(HotkeyManager::configuredHotkey(HotkeyAction::Stop) == defaultStop,
                 QStringLiteral("configured stop hotkey falls back to the default"));

    QList<HotkeyFailure> failures;
    const bool applied = manager.applyConfiguredHotkeys(&failures);
    qInfo("ide.hotkey: configured registration %s (%lld failure(s))", applied ? "ok" : "partial",
          static_cast<long long>(failures.size()));
    checks.check(manager.sequence(HotkeyAction::Screenshot) == defaultScreenshot,
                 QStringLiteral("screenshot sequence is the configured default"));
    checks.check(manager.sequence(HotkeyAction::Stop) == defaultStop,
                 QStringLiteral("stop sequence is the configured default"));

    // Alt+Shift+C can be owned by another desktop application. The shipped
    // default stays documented, but the self-test falls back to a free
    // combination so registration/conflict/cleanup logic is still exercised.
    if (!manager.isRegistered(HotkeyAction::Screenshot))
    {
      const QKeySequence fallback = registerFallbackHotkey(manager, HotkeyAction::Screenshot,
                                                           {QStringLiteral("Ctrl+Alt+Shift+F9"),
                                                            QStringLiteral("Ctrl+Alt+Shift+F11"),
                                                            QStringLiteral("Ctrl+Alt+Shift+F12")});
      checks.check(!fallback.isEmpty(), QStringLiteral("fallback screenshot hotkey registered"));
    }
    else
    {
      checks.check(true, QStringLiteral("default screenshot hotkey registered"));
    }

    if (!manager.isRegistered(HotkeyAction::Stop))
    {
      const QKeySequence fallback = registerFallbackHotkey(manager, HotkeyAction::Stop,
                                                           {QStringLiteral("Ctrl+Alt+Shift+F10"),
                                                            QStringLiteral("Ctrl+Alt+Shift+F8"),
                                                            QStringLiteral("Ctrl+Alt+Shift+8")});
      checks.check(!fallback.isEmpty(), QStringLiteral("fallback stop hotkey registered"));
      qInfo("ide.hotkey: default stop hotkey unavailable, using %s",
            fallback.isEmpty() ? "none"
                               : qUtf8Printable(fallback.toString(QKeySequence::NativeText)));
    }
    else
    {
      checks.check(true, QStringLiteral("default stop hotkey registered"));
    }

    checks.check(manager.isRegistered(HotkeyAction::Screenshot),
                 QStringLiteral("screenshot hotkey is registered"));
    checks.check(manager.isRegistered(HotkeyAction::Stop),
                 QStringLiteral("stop hotkey is registered"));

#ifdef Q_OS_WIN
    // RegisterHotKey posts WM_HOTKEY as a thread message (hWnd == NULL). Post
    // the same messages Qt will receive and verify the native event filter turns
    // them into the screenshot/stop signals; this is the path used while the IDE
    // is in the background.
    bool screenshotMessageSeen = false;
    bool stopMessageSeen = false;
    QObject::connect(&manager, &HotkeyManager::screenshotRequested, &manager,
                     [&] { screenshotMessageSeen = true; });
    QObject::connect(&manager, &HotkeyManager::stopRequested, &manager,
                     [&] { stopMessageSeen = true; });

    const auto pumpUntil = [](bool& flag)
    {
      QElapsedTimer timer;
      timer.start();
      while (!flag && timer.elapsed() < 1000)
      {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
      }
    };

    PostThreadMessageW(
        GetCurrentThreadId(), WM_HOTKEY,
        static_cast<WPARAM>(HotkeyManager::nativeIdForTest(HotkeyAction::Screenshot)), 0);
    pumpUntil(screenshotMessageSeen);
    checks.check(screenshotMessageSeen,
                 QStringLiteral("WM_HOTKEY screenshot message reaches the native event filter"));

    PostThreadMessageW(GetCurrentThreadId(), WM_HOTKEY,
                       static_cast<WPARAM>(HotkeyManager::nativeIdForTest(HotkeyAction::Stop)), 0);
    pumpUntil(stopMessageSeen);
    checks.check(stopMessageSeen,
                 QStringLiteral("WM_HOTKEY stop message reaches the native event filter"));
#endif

    // Registering the same sequence a second time must fail: this is the
    // conflict reported to Preferences and to the application menus.
    HotkeyManager duplicate;
    QString conflictError;
    checks.check(!duplicate.registerHotkey(HotkeyAction::Screenshot,
                                           manager.sequence(HotkeyAction::Screenshot),
                                           &conflictError),
                 QStringLiteral("a second registration of the same hotkey fails"));
    checks.check(!conflictError.isEmpty(),
                 QStringLiteral("conflict registration reports an error"));

    // A rejected re-bind keeps the old binding active and unchanged.
    const QKeySequence stopBefore = manager.sequence(HotkeyAction::Stop);
    QString rebindError;
    checks.check(!manager.rebindHotkey(HotkeyAction::Stop,
                                       manager.sequence(HotkeyAction::Screenshot), &rebindError),
                 QStringLiteral("rebinding stop to the screenshot hotkey fails"));
    checks.check(manager.isRegistered(HotkeyAction::Stop),
                 QStringLiteral("old stop binding survives the conflict"));
    checks.check(manager.sequence(HotkeyAction::Stop) == stopBefore,
                 QStringLiteral("old stop sequence survives the conflict"));

    QString emptyError;
    checks.check(!manager.registerHotkey(HotkeyAction::Stop, QKeySequence(), &emptyError),
                 QStringLiteral("an empty hotkey sequence is rejected"));
    checks.check(!emptyError.isEmpty(), QStringLiteral("empty sequence reports an error"));
    checks.check(manager.isRegistered(HotkeyAction::Stop),
                 QStringLiteral("old stop binding survives an empty sequence"));

    manager.unregisterHotkey(HotkeyAction::Stop);
    checks.check(!manager.isRegistered(HotkeyAction::Stop),
                 QStringLiteral("stop hotkey unregisters"));
    checks.check(manager.registerHotkey(HotkeyAction::Stop, stopBefore),
                 QStringLiteral("stop hotkey registers again after unregister"));

    manager.unregisterAll();
    checks.check(!manager.isRegistered(HotkeyAction::Screenshot),
                 QStringLiteral("screenshot hotkey is cleaned up"));
    checks.check(!manager.isRegistered(HotkeyAction::Stop),
                 QStringLiteral("stop hotkey is cleaned up"));
    duplicate.unregisterAll();
  }

  {
    QSettings settings;
    settings.clear();
    settings.sync();
  }
  QCoreApplication::setApplicationName(previousApplicationName);
  return checks.finish("ide.hotkey");
}

int runOverlaySelfTest()
{
  Checker checks;
  QTemporaryDir temporary;
  checks.check(temporary.isValid(), QStringLiteral("temporary directory created"));
  if (!temporary.isValid())
  {
    return checks.finish("ide.overlay");
  }

  const QList<QRect> geometries = {
      QRect(-1280, 0, 1280, 1024),
      QRect(0, 0, 1920, 1080),
      QRect(0, 1080, 1920, 200),
  };
  const QRect united = CaptureOverlay::unionOfGeometries(geometries);
  checks.check(united == QRect(-1280, 0, 3200, 1280),
               QStringLiteral("synthetic virtual desktop includes negative coordinates"));

  const QRect actualDesktop = CaptureOverlay::virtualDesktopRect();
  checks.check(!actualDesktop.isEmpty(), QStringLiteral("real virtual desktop is non-empty"));
  bool coversAllScreens = true;
  for (const QScreen* screen : QGuiApplication::screens())
  {
    if (screen != nullptr && !actualDesktop.contains(screen->geometry()))
    {
      coversAllScreens = false;
    }
  }
  checks.check(coversAllScreens, QStringLiteral("real virtual desktop covers every screen"));

  ScreenGrab leftGrab;
  leftGrab.geometry = geometries.at(0);
  leftGrab.image = QImage(1280, 1024, QImage::Format_ARGB32_Premultiplied);
  leftGrab.image.fill(QColor(QStringLiteral("#d02020")));
  leftGrab.devicePixelRatio = 1.0;
  {
    QPainter painter(&leftGrab.image);
    painter.fillRect(QRect(1080, 200, 5, 5), QColor(QStringLiteral("#2020d0")));
  }

  ScreenGrab rightGrab;
  rightGrab.geometry = geometries.at(1);
  rightGrab.image = QImage(1920, 1080, QImage::Format_ARGB32_Premultiplied);
  rightGrab.image.fill(QColor(QStringLiteral("#20c020")));
  rightGrab.devicePixelRatio = 1.0;

  const QList<ScreenGrab> grabs = {leftGrab, rightGrab};

  const QImage composed = CaptureOverlay::composeSelection(QRect(-100, 100, 300, 100), grabs);
  checks.check(composed.size() == QSize(300, 100),
               QStringLiteral("cross-screen selection uses virtual-desktop size"));
  checks.check(composed.pixelColor(50, 50) == QColor(QStringLiteral("#d02020")),
               QStringLiteral("left part of a cross-screen stitch comes from screen A"));
  checks.check(composed.pixelColor(250, 50) == QColor(QStringLiteral("#20c020")),
               QStringLiteral("right part of a cross-screen stitch comes from screen B"));

  const QImage cropped = CaptureOverlay::composeSelection(QRect(-200, 200, 64, 32), grabs);
  checks.check(cropped.size() == QSize(64, 32),
               QStringLiteral("negative-coordinate crop has the requested size"));
  checks.check(cropped.pixelColor(0, 0) == QColor(QStringLiteral("#2020d0")),
               QStringLiteral("negative-coordinate crop hits the source marker"));
  checks.check(cropped.pixelColor(20, 10) == QColor(QStringLiteral("#d02020")),
               QStringLiteral("negative-coordinate crop keeps the surrounding pixels"));

  checks.check(CaptureOverlay::composeSelection(QRect(5000, 5000, 10, 10), grabs).isNull(),
               QStringLiteral("selection outside every screen produces no image"));

  CaptureOverlay overlay;
  overlay.setScreenGrabs(grabs);
  overlay.setOutputDirectory(temporary.path());
  overlay.setSelection(QRect(-2000, -50, 4000, 2000));
  checks.check(overlay.selection() == QRect(-1280, 0, 3200, 1080),
               QStringLiteral("overlay clamps the selection to the negative-origin union"));
  overlay.setSelection(QRect(-100, 100, 300, 100));

  {
    const QRect original = overlay.selection();
    QKeyEvent move(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
    QApplication::sendEvent(&overlay, &move);
    checks.check(overlay.selection() == original.translated(1, 0), QStringLiteral("arrow nudges frozen selection"));
    QKeyEvent resize(QEvent::KeyPress, Qt::Key_Down, Qt::ShiftModifier | Qt::ControlModifier);
    QApplication::sendEvent(&overlay, &resize);
    checks.check(overlay.selection().height() == original.height() + 10, QStringLiteral("coarse keyboard resize"));
    overlay.setSelection(original);
  }
  overlay.resize(CaptureOverlay::unionOfGeometries({leftGrab.geometry, rightGrab.geometry}).size());
  const QImage preview = overlay.grab().toImage();
  const qreal previewScale = preview.devicePixelRatio();
  const QColor menuPixel =
      preview.pixelColor(qRound(1200 * previewScale), qRound(120 * previewScale));
  checks.check(menuPixel == leftGrab.image.pixelColor(1200, 120),
               QStringLiteral("selection preview shows the frozen desktop inside the mask"));

  bool captured = false;
  bool captureFailed = false;
  QImage capturedImage;
  QString capturedPath;
  QObject::connect(&overlay, &CaptureOverlay::captured, &overlay,
                   [&](const QImage& image, const QString& filePath)
                   {
                     captured = true;
                     capturedImage = image;
                     capturedPath = filePath;
                   });
  QObject::connect(&overlay, &CaptureOverlay::captureFailed, &overlay,
                   [&](const QString&) { captureFailed = true; });
  checks.check(overlay.confirmSelection(), QStringLiteral("overlay accepts a valid selection"));
  checks.check(captured && !captureFailed, QStringLiteral("overlay emits the captured image"));
  checks.check(capturedImage.size() == QSize(300, 100),
               QStringLiteral("overlay capture has the selection size"));
  checks.check(capturedImage.pixelColor(20, 20) == menuPixel,
               QStringLiteral("inserted crop matches the frame displayed while selecting"));
  checks.check(!capturedPath.isEmpty() && QFileInfo::exists(capturedPath),
               QStringLiteral("overlay writes a PNG file"));
  checks.check(QFileInfo(capturedPath).fileName().startsWith(QStringLiteral("screenshot-")),
               QStringLiteral("screenshot filename has the timestamp prefix"));
  checks.check(QFileInfo(capturedPath).fileName().endsWith(QStringLiteral(".png")),
               QStringLiteral("screenshot filename ends in .png"));
  QImage reloaded;
  checks.check(reloaded.load(capturedPath) && reloaded.size() == capturedImage.size(),
               QStringLiteral("saved screenshot reloads with the same size"));

  // A 125% screen produces 375x125 pixels for a 300x100 selection; the saved
  // PNG must say 120 dpi so the engine does not scale the template twice.
  {
    ScreenGrab scaled;
    scaled.geometry = QRect(0, 0, 300, 100);
    scaled.image = QImage(375, 125, QImage::Format_ARGB32_Premultiplied);
    scaled.image.fill(QColor(QStringLiteral("#336699")));
    scaled.devicePixelRatio = 1.25;
    CaptureOverlay hidpi;
    hidpi.setScreenGrabs({scaled});
    hidpi.setOutputDirectory(temporary.path());
    hidpi.setSelection(QRect(0, 0, 300, 100));
    QString hidpiPath;
    QObject::connect(&hidpi, &CaptureOverlay::captured, &hidpi,
                     [&hidpiPath](const QImage&, const QString& filePath)
                     { hidpiPath = filePath; });
    checks.check(hidpi.confirmSelection(),
                 QStringLiteral("125% capture overlay accepts a synthetic selection"));
    QImage hidpiImage;
    const bool hidpiLoaded = hidpiImage.load(hidpiPath);
    const int hidpiDpi = qRound(hidpiImage.dotsPerMeterX() * 0.0254);
    checks.check(
        hidpiLoaded && hidpiDpi == 120,
        QStringLiteral("saved 125% screenshot carries 120 dpi metadata (%1)").arg(hidpiDpi));
  }

  CaptureOverlay tiny;
  tiny.setScreenGrabs(grabs);
  tiny.setSelection(QRect(0, 0, 3, 3));
  bool tinyCaptured = false;
  QObject::connect(&tiny, &CaptureOverlay::captured, &tiny,
                   [&](const QImage&, const QString&) { tinyCaptured = true; });
  checks.check(!tiny.confirmSelection(), QStringLiteral("selection below 4x4 is rejected"));
  checks.check(!tinyCaptured, QStringLiteral("rejected selection emits no image"));

  CaptureOverlay canceledOverlay;
  bool canceled = false;
  QObject::connect(&canceledOverlay, &CaptureOverlay::canceled, &canceledOverlay,
                   [&] { canceled = true; });
  QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
  QApplication::sendEvent(&canceledOverlay, &escape);
  checks.check(canceled, QStringLiteral("Escape cancels the overlay"));

  return checks.finish("ide.overlay");
}

int runAppWindowSelfTest()
{
  Checker checks;
  const QList<AppWindowEntry> windows = enumerateAppWindows();
  qInfo("ide.app: enumerated %lld visible top-level window(s)",
        static_cast<long long>(windows.size()));
  checks.check(true, QStringLiteral("EnumWindows completed without crashing"));

  bool handlesValid = true;
  bool titlesValid = true;
  bool processNameFound = false;
  for (const AppWindowEntry& entry : windows)
  {
    if (entry.handle == 0)
    {
      handlesValid = false;
    }
    if (entry.title.trimmed().isEmpty())
    {
      titlesValid = false;
    }
    if (!entry.processName.isEmpty())
    {
      processNameFound = true;
    }
  }
  checks.check(handlesValid, QStringLiteral("every enumerated window has a handle"));
  checks.check(titlesValid, QStringLiteral("every enumerated window has a title"));
  checks.check(windows.isEmpty() || processNameFound,
               QStringLiteral("at least one window reports a process name"));
  for (int index = 0; index < qMin(3, windows.size()); ++index)
  {
    const AppWindowEntry& entry = windows.at(index);
    qInfo("ide.app: [%s] %s", qUtf8Printable(entry.processName), qUtf8Printable(entry.title));
  }

  AppWindowDialog dialog;
  checks.check(true, QStringLiteral("application-window dialog constructed"));
  QTableWidget* table = dialog.table();
  checks.check(table != nullptr, QStringLiteral("window table exists"));
  checks.check(table != nullptr && table->columnCount() == 2,
               QStringLiteral("window table has title and process columns"));
  checks.check(table != nullptr && dialog.windowCount() == table->rowCount(),
               QStringLiteral("window count matches the table rows"));
  if (table != nullptr && dialog.windowCount() > 0)
  {
    const QTableWidgetItem* item = table->item(0, 0);
    checks.check(item != nullptr && !item->text().isEmpty(),
                 QStringLiteral("first window row has a title"));
    checks.check(table->item(0, 1) != nullptr,
                 QStringLiteral("first window row has a process cell"));
  }

  dialog.refresh();
  checks.check(table != nullptr && dialog.windowCount() == table->rowCount(),
               QStringLiteral("refresh keeps the table consistent"));

  checks.check(!activateAppWindow(0), QStringLiteral("invalid window handle is not activated"));
  checks.check(!closeAppWindow(0), QStringLiteral("invalid window handle is not closed"));
  return checks.finish("ide.app");
}

} // namespace visipilot::ide
