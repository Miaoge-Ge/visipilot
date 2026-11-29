#include "editor.h"

#include "highlighter.h"
#include "project_paths.h"
#include "i18n.h"
#include "inline_image.h"
#include "preferences.h"

#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QContextMenuEvent>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QSaveFile>
#include <QScrollBar>
#include <QStringConverter>
#include <QInputDialog>
#include <QDialog>
#include <QPushButton>
#include <QCheckBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QLabel>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextFragment>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <array>
#include <utility>

namespace visipilot::ide
{
namespace
{

// Qt's standard clipboard formats (HTML/plain/ODF) do not carry the custom
// inline-image char format, so a copy from one editor and paste into another
// would drop the image. This private format carries the exact segment list.
constexpr int kSourceLiteral = QTextFormat::UserProperty + 0x0C07;
constexpr char kEditorSelectionMime[] = "application/x-visipilot-editor-selection";

struct ImageSpan
{
  int start = 0;
  int length = 0;
  ImageSettings settings;
};

QString normalizedLineEndings(QString text)
{
  if (!text.contains(QLatin1Char('\r')))
  {
    return text;
  }
  text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
  text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  return text;
}

// Only the two escapes the writer emits are decoded. Anything else means the
// literal is not one of our written references, so it is left as plain text
// (and the save/reopen round trip stays byte-identical).
bool decodeQuotedPath(const QString& escaped, QString* path)
{
  QString decoded;
  decoded.reserve(escaped.size());
  for (int index = 0; index < escaped.size(); ++index)
  {
    const QChar current = escaped.at(index);
    if (current != QLatin1Char('\\'))
    {
      decoded.append(current);
      continue;
    }
    if (index + 1 >= escaped.size())
    {
      return false;
    }
    const QChar next = escaped.at(index + 1);
    if (next == QLatin1Char('\\') || next == QLatin1Char('"'))
    {
      decoded.append(next);
      ++index;
      continue;
    }
    return false;
  }
  *path = decoded;
  return true;
}

bool isIdentifierCharacter(QChar character)
{
  return character.isLetterOrNumber() || character == QLatin1Char('_');
}

int skipInlineSpaces(const QString& text, int index)
{
  while (index < text.size() &&
         (text.at(index) == QLatin1Char(' ') || text.at(index) == QLatin1Char('\t')))
  {
    ++index;
  }
  return index;
}

// Parses one Python string literal. Only the escapes the writer emits are
// accepted, so arbitrary code strings stay untouched.
bool parseStringLiteral(const QString& text, int index, int* end, QString* value)
{
  if (index < 0 || index >= text.size())
  {
    return false;
  }
  const QChar quote = text.at(index);
  if (quote != QLatin1Char('"') && quote != QLatin1Char('\''))
  {
    return false;
  }
  const QString triple =
      quote == QLatin1Char('"') ? QStringLiteral("\"\"\"") : QStringLiteral("'''");
  if (text.mid(index, 3) == triple)
  {
    return false;
  }

  int cursor = index + 1;
  while (cursor < text.size())
  {
    const QChar character = text.at(cursor);
    if (character == QLatin1Char('\\'))
    {
      cursor += 2;
      continue;
    }
    if (character == quote)
    {
      QString decoded;
      if (!decodeQuotedPath(text.mid(index + 1, cursor - index - 1), &decoded))
      {
        return false;
      }
      *value = decoded;
      *end = cursor + 1;
      return true;
    }
    if (character == QLatin1Char('\n'))
    {
      return false;
    }
    ++cursor;
  }
  return false;
}

bool parseNumber(const QString& text, int* index, double* value)
{
  int cursor = skipInlineSpaces(text, *index);
  const int start = cursor;
  if (cursor < text.size() &&
      (text.at(cursor) == QLatin1Char('-') || text.at(cursor) == QLatin1Char('+')))
  {
    ++cursor;
  }
  int digits = 0;
  while (cursor < text.size() && text.at(cursor).isDigit())
  {
    ++cursor;
    ++digits;
  }
  if (cursor < text.size() && text.at(cursor) == QLatin1Char('.'))
  {
    ++cursor;
    while (cursor < text.size() && text.at(cursor).isDigit())
    {
      ++cursor;
      ++digits;
    }
  }
  if (digits == 0)
  {
    return false;
  }
  bool ok = false;
  const double parsed = text.mid(start, cursor - start).toDouble(&ok);
  if (!ok)
  {
    return false;
  }
  *index = cursor;
  *value = parsed;
  return true;
}

bool parseInteger(const QString& text, int* index, int* value)
{
  int cursor = skipInlineSpaces(text, *index);
  const int start = cursor;
  if (cursor < text.size() &&
      (text.at(cursor) == QLatin1Char('-') || text.at(cursor) == QLatin1Char('+')))
  {
    ++cursor;
  }
  const int digitsStart = cursor;
  while (cursor < text.size() && text.at(cursor).isDigit())
  {
    ++cursor;
  }
  if (cursor == digitsStart)
  {
    return false;
  }
  bool ok = false;
  const int parsed = text.mid(start, cursor - start).toInt(&ok);
  if (!ok)
  {
    return false;
  }
  *index = cursor;
  *value = parsed;
  return true;
}

// Recognizes Pattern("path") followed by any number of .similar(number),
// .target_offset(x, y) and .exact() calls. Unknown chained methods reject the
// whole candidate so no code is ever rewritten partially.
bool parsePatternExpression(const QString& text, int index, ImageSpan* span)
{
  const QString keyword = QStringLiteral("Pattern");
  if (text.mid(index, keyword.size()) != keyword)
  {
    return false;
  }
  if (index > 0)
  {
    const QChar previous = text.at(index - 1);
    if (isIdentifierCharacter(previous) || previous == QLatin1Char('.'))
    {
      return false;
    }
  }

  int cursor = skipInlineSpaces(text, index + keyword.size());
  if (cursor >= text.size() || text.at(cursor) != QLatin1Char('('))
  {
    return false;
  }
  ++cursor;
  QString path;
  if (!parseStringLiteral(text, skipInlineSpaces(text, cursor), &cursor, &path))
  {
    return false;
  }
  if (!InlineImageObject::isImagePath(path))
  {
    return false;
  }
  cursor = skipInlineSpaces(text, cursor);
  if (cursor >= text.size() || text.at(cursor) != QLatin1Char(')'))
  {
    return false;
  }
  ++cursor;

  ImageSettings settings;
  settings.path = path;

  while (true)
  {
    const int dot = skipInlineSpaces(text, cursor);
    if (dot >= text.size() || text.at(dot) != QLatin1Char('.'))
    {
      break;
    }

    const int nameStart = dot + 1;
    int nameEnd = nameStart;
    while (nameEnd < text.size() && isIdentifierCharacter(text.at(nameEnd)))
    {
      ++nameEnd;
    }
    const QString method = text.mid(nameStart, nameEnd - nameStart);
    int call = skipInlineSpaces(text, nameEnd);
    if (method.isEmpty() || call >= text.size() || text.at(call) != QLatin1Char('('))
    {
      return false;
    }
    ++call;
    call = skipInlineSpaces(text, call);

    if (method == QLatin1String("algorithm"))
    {
      QString name;
      if (!parseStringLiteral(text, call, &call, &name) || !engineAlgorithms().contains(name)) return false;
      call = skipInlineSpaces(text, call);
      if (call >= text.size() || text.at(call) != QLatin1Char(')')) return false;
      settings.algorithm = name;
      cursor = call + 1;
      continue;
    }

    if (method == QLatin1String("exact"))
    {
      if (call >= text.size() || text.at(call) != QLatin1Char(')'))
      {
        return false;
      }
      settings.exact = true;
      cursor = call + 1;
      continue;
    }

    if (method == QLatin1String("similar"))
    {
      double value = 0.0;
      if (!parseNumber(text, &call, &value))
      {
        return false;
      }
      call = skipInlineSpaces(text, call);
      if (call >= text.size() || text.at(call) != QLatin1Char(')'))
      {
        return false;
      }
      settings.similarity = value;
      cursor = call + 1;
      continue;
    }

    if (method == QLatin1String("target_offset"))
    {
      int offsetX = 0;
      int offsetY = 0;
      if (!parseInteger(text, &call, &offsetX))
      {
        return false;
      }
      call = skipInlineSpaces(text, call);
      if (call >= text.size() || text.at(call) != QLatin1Char(','))
      {
        return false;
      }
      ++call;
      if (!parseInteger(text, &call, &offsetY))
      {
        return false;
      }
      call = skipInlineSpaces(text, call);
      if (call >= text.size() || text.at(call) != QLatin1Char(')'))
      {
        return false;
      }
      settings.offsetX = offsetX;
      settings.offsetY = offsetY;
      cursor = call + 1;
      continue;
    }

    return false;
  }

  span->start = index;
  span->length = cursor - index;
  span->settings = settings;
  return true;
}

QVector<ImageSpan> findImageSpans(const QString& text)
{
  // A small lexer instead of a regex: only quoted strings and Pattern(...)
  // expressions in code context are image references. Comments, triple-quoted
  // docstrings and r""/f"" literals stay plain text, which keeps the
  // save/reopen round trip exact.
  QVector<ImageSpan> spans;
  const int size = text.size();
  int index = 0;
  while (index < size)
  {
    const QChar current = text.at(index);

    if (current == QLatin1Char('#'))
    {
      const int newline = text.indexOf(QLatin1Char('\n'), index);
      index = newline < 0 ? size : newline + 1;
      continue;
    }

    if (current == QLatin1Char('"') || current == QLatin1Char('\''))
    {
      const QString triple =
          current == QLatin1Char('"') ? QStringLiteral("\"\"\"") : QStringLiteral("'''");
      if (text.mid(index, 3) == triple)
      {
        const int closing = text.indexOf(triple, index + 3);
        index = closing < 0 ? size : closing + 3;
        continue;
      }

      int end = index;
      QString path;
      if (parseStringLiteral(text, index, &end, &path))
      {
        const bool prefixed = index > 0 && isIdentifierCharacter(text.at(index - 1));
        if (!prefixed && InlineImageObject::isImagePath(path))
        {
          ImageSpan span;
          span.start = index;
          span.length = end - index;
          span.settings.path = path;
          spans.append(span);
        }
        index = end;
        continue;
      }

      // Unterminated literal (or an escape we do not write): leave it alone.
      int cursor = index + 1;
      while (cursor < size)
      {
        const QChar character = text.at(cursor);
        if (character == QLatin1Char('\\'))
        {
          cursor += 2;
          continue;
        }
        if (character == current)
        {
          ++cursor;
          break;
        }
        if (character == QLatin1Char('\n'))
        {
          break;
        }
        ++cursor;
      }
      index = qMin(cursor, size);
      continue;
    }

    if (current == QLatin1Char('P') &&
        text.mid(index, QStringLiteral("Pattern").size()) == QStringLiteral("Pattern"))
    {
      ImageSpan span;
      if (parsePatternExpression(text, index, &span))
      {
        spans.append(span);
        index = span.start + span.length;
        continue;
      }
    }

    ++index;
  }
  return spans;
}

QString trimmedBom(QString text)
{
  if (text.startsWith(QChar(0xFEFF)))
  {
    text.remove(0, 1);
  }
  return text;
}

// Hides the top-level window for the duration of the preview capture and puts
// it back on every exit path (accepted, rejected, capture failure, engine
// failure).
class WindowVisibilityGuard final
{
public:
  explicit WindowVisibilityGuard(QWidget* widget)
      : widget_(widget), wasVisible_(widget != nullptr && widget->isVisible())
  {
    if (wasVisible_)
    {
      widget_->hide();
    }
  }

  ~WindowVisibilityGuard()
  {
    if (!wasVisible_ || widget_ == nullptr)
    {
      return;
    }
    // showNormal() would drop a maximized/fullscreen state.
    widget_->setWindowState(widget_->windowState() & ~Qt::WindowMinimized);
    widget_->show();
    widget_->raise();
    widget_->activateWindow();
  }

  WindowVisibilityGuard(const WindowVisibilityGuard&) = delete;
  WindowVisibilityGuard& operator=(const WindowVisibilityGuard&) = delete;

  bool hidWindow() const
  {
    return wasVisible_;
  }

private:
  QWidget* widget_ = nullptr;
  bool wasVisible_ = false;
};

// Lets the compositor remove the IDE from the desktop before grabWindow(0).
void waitForCompositor(int milliseconds)
{
  QEventLoop loop;
  QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
  loop.exec();
}

} // namespace

// ---------------------------------------------------------------------------
// LineNumberArea (docs/07 Step 18 allows the editorExtraArea approach; this is
// the same idea one level down: a child widget painted through the editor).
// ---------------------------------------------------------------------------

class LineNumberArea final : public QWidget
{
public:
  explicit LineNumberArea(Editor* editor) : QWidget(editor), editor_(editor)
  {
    setObjectName(QStringLiteral("lineNumberArea"));
  }

  QSize sizeHint() const override
  {
    return QSize(editor_->lineNumberAreaWidth(), 0);
  }

protected:
  void paintEvent(QPaintEvent* event) override
  {
    editor_->paintLineNumberArea(event);
  }

private:
  Editor* editor_;
};

// ---------------------------------------------------------------------------
// Editor
// ---------------------------------------------------------------------------

Editor::Editor(QWidget* parent) : QTextEdit(parent)
{
  setObjectName(QStringLiteral("scriptEditor"));
  setAccessibleName(localized(Text::A11yScriptEditor));
  setAccessibleDescription(QStringLiteral("Python script editor with inline image objects"));
  setAcceptRichText(false);
  setLineWrapMode(QTextEdit::NoWrap);
  setTabChangesFocus(false);

  InlineImageObject::instance(); // registers the process-wide handler
  setupDocument();
  setTabWidth(configuredTabWidth());
  baseFont_ = font();

  lineNumberArea_ = new LineNumberArea(this);

  connect(document(), &QTextDocument::blockCountChanged, this,
          [this](int) { updateLineNumberAreaWidth(); });
  connect(verticalScrollBar(), &QScrollBar::valueChanged, this,
          [this](int) { updateLineNumberArea(); });
  connect(document(), &QTextDocument::contentsChanged, this, [this] { updateLineNumberArea(); });
  connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
          [this](const QSizeF&) { updateLineNumberAreaWidth(); });
  connect(this, &QTextEdit::cursorPositionChanged, this,
          [this]
          {
            highlightCurrentLine();
            updateLineNumberArea();
          });

  updateLineNumberAreaWidth();
  highlightCurrentLine();
}

Editor::~Editor() = default;

void Editor::setupDocument()
{
  document()->setDocumentMargin(6.0);
  // QAbstractTextDocumentLayout::registerHandler() is per layout, so every
  // editor's document registers the shared handler object.
  document()->documentLayout()->registerHandler(kInlineImageObjectType,
                                                InlineImageObject::instance());
  highlighter_ = new PythonHighlighter(document());
  highlighter_->setDarkTheme(dark_);
}

QString Editor::filePath() const
{
  return filePath_;
}

void Editor::setFilePath(const QString& path)
{
  filePath_ = path.isEmpty() ? QString() : QFileInfo(path).absoluteFilePath();
  if (filePath_.isEmpty())
  {
    document()->setBaseUrl(QUrl());
    return;
  }
  QDir directory(scriptDirectory());
  document()->setBaseUrl(QUrl::fromLocalFile(directory.absolutePath() + QLatin1Char('/')));
}

QString Editor::scriptDirectory() const
{
  if (filePath_.isEmpty())
  {
    return {};
  }
  const auto root = projectRootFor(filePath_);
  return root.isEmpty() ? QFileInfo(filePath_).absolutePath() : root;
}

bool Editor::loadFromFile(const QString& path, QString* errorMessage)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
  {
    if (errorMessage != nullptr)
    {
      *errorMessage = file.errorString();
    }
    return false;
  }

  const QByteArray prefix = file.peek(4);
  QTextStream stream(&file);
  const auto detectedEncoding = QStringConverter::encodingForData(prefix);
  stream.setEncoding(detectedEncoding.value_or(QStringConverter::Utf8));
  QString contents = trimmedBom(stream.readAll());
  const bool readOk = stream.status() == QTextStream::Ok;
  file.close();
  if (!readOk)
  {
    if (errorMessage != nullptr)
    {
      *errorMessage = QStringLiteral("read failed");
    }
    return false;
  }

  sourceEncoding_ = stream.encoding();
  writeBom_ = QStringConverter::encodingForData(prefix).has_value();
  lineEnding_ = QStringLiteral("\n");
  for (qsizetype index = 0; index < contents.size(); ++index)
  {
    if (contents.at(index) == QLatin1Char('\n'))
    {
      break;
    }
    if (contents.at(index) == QLatin1Char('\r'))
    {
      lineEnding_ = contents.mid(index, 2) == QStringLiteral("\r\n") ? QStringLiteral("\r\n")
                                                                      : QStringLiteral("\r");
      break;
    }
  }
  setFilePath(QFileInfo(path).absoluteFilePath());
  setScriptText(contents);
  document()->setModified(false);
  return true;
}

bool Editor::saveToFile(const QString& path, QString* errorMessage)
{
  QSaveFile file(path);
  const QFileInfo targetInfo(path);
  if (targetInfo.fileName().isEmpty())
  {
    if (errorMessage != nullptr)
    {
      *errorMessage = QStringLiteral("save path is empty");
    }
    return false;
  }
  if (!QDir().mkpath(targetInfo.absolutePath()))
  {
    if (errorMessage != nullptr)
    {
      *errorMessage = QStringLiteral("cannot create save directory: %1").arg(targetInfo.absolutePath());
    }
    return false;
  }
  if (!file.open(QIODevice::WriteOnly))
  {
    if (errorMessage != nullptr)
    {
      *errorMessage = file.errorString();
    }
    return false;
  }

  QTextStream stream(&file);
  stream.setEncoding(sourceEncoding_);
  stream.setGenerateByteOrderMark(writeBom_);
  QString source = scriptText();
  if (lineEnding_ != QStringLiteral("\n"))
  {
    source.replace(QLatin1Char('\n'), lineEnding_);
  }
  stream << source;
  stream.flush();
  if (stream.status() != QTextStream::Ok || !file.commit())
  {
    if (errorMessage != nullptr)
    {
      *errorMessage = file.errorString();
    }
    return false;
  }

  setFilePath(QFileInfo(path).absoluteFilePath());
  document()->setModified(false);
  return true;
}

QString Editor::scriptText() const
{
  QString text;
  bool firstBlock = true;
  for (QTextBlock block = document()->begin(); block.isValid(); block = block.next())
  {
    if (!firstBlock)
    {
      text += QLatin1Char('\n');
    }
    firstBlock = false;

    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
    {
      const QTextFragment fragment = it.fragment();
      if (!fragment.isValid())
      {
        continue;
      }
      const QTextCharFormat format = fragment.charFormat();
      if (format.objectType() == kInlineImageObjectType)
      {
        const QString literal = format.hasProperty(kSourceLiteral)
                                    ? format.property(kSourceLiteral).toString()
                                    : InlineImageObject::expressionFor(InlineImageObject::settingsFromFormat(format));
        // Qt can coalesce identical adjacent objects and ordinary typed characters
        // into one fragment. Only the replacement characters represent images.
        for (const auto ch : fragment.text())
        {
          if (ch == QChar::ObjectReplacementCharacter) text += literal;
          else text += ch;
        }
      }
      else
      {
        text += fragment.text();
      }
    }
  }
  return text;
}

void Editor::setScriptText(const QString& text)
{
  const QTextCursor oldCursor = textCursor();
  const int oldPosition = oldCursor.position();
  const int oldAnchor = oldCursor.anchor();
  const QString normalized = normalizedLineEndings(text);
  const QVector<ImageSpan> spans = findImageSpans(normalized);

  // Do not let the object char format of the previous document leak into the
  // plain-text replacement (a cursor moved onto an image adopts that format).
  setCurrentCharFormat(QTextCharFormat());
  document()->setUndoRedoEnabled(false);
  setPlainText(normalized);
  document()->setModified(false);

  QTextCursor cursor(document());
  cursor.beginEditBlock();
  for (int index = spans.size() - 1; index >= 0; --index)
  {
    const ImageSpan& span = spans.at(index);
    cursor.setPosition(span.start);
    cursor.setPosition(span.start + span.length, QTextCursor::KeepAnchor);
    QTextCharFormat format;
    InlineImageObject::applyToFormat(format, span.settings);
    format.setProperty(kSourceLiteral, normalized.mid(span.start, span.length));
    cursor.insertText(QString(QChar::ObjectReplacementCharacter), format);
  }
  cursor.endEditBlock();

  document()->setUndoRedoEnabled(true);
  document()->clearUndoRedoStacks();
  document()->setModified(false);

  setCurrentCharFormat(QTextCharFormat());
  QTextCursor restored(document());
  const int last = document()->characterCount() - 1;
  restored.setPosition(qMin(oldAnchor, last));
  restored.setPosition(qMin(oldPosition, last), QTextCursor::KeepAnchor);
  setTextCursor(restored);
  lineNumberArea_->update();
  highlightCurrentLine();
}

int Editor::imageObjectCount() const
{
  int count = 0;
  for (QTextBlock block = document()->begin(); block.isValid(); block = block.next())
  {
    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
    {
      if (it.fragment().charFormat().objectType() == kInlineImageObjectType)
      {
        count += it.fragment().text().count(QChar::ObjectReplacementCharacter);
      }
    }
  }
  return count;
}

int Editor::firstImagePosition() const
{
  for (QTextBlock block = document()->begin(); block.isValid(); block = block.next())
  {
    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
    {
      const QTextFragment fragment = it.fragment();
      if (fragment.charFormat().objectType() == kInlineImageObjectType)
      {
        return fragment.position();
      }
    }
  }
  return -1;
}

QTextCharFormat Editor::charFormatAt(int position) const
{
  if (position < 0 || position >= document()->characterCount())
  {
    return {};
  }
  QTextCursor cursor(document());
  cursor.setPosition(position);
  cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
  return cursor.charFormat();
}

int Editor::objectPositionNear(int position) const
{
  const std::array<int, 2> candidates = {position, position - 1};
  for (const int candidate : candidates)
  {
    if (charFormatAt(candidate).objectType() == kInlineImageObjectType)
    {
      return candidate;
    }
  }
  return -1;
}

QString Editor::imagePathAt(int position) const
{
  const int objectPosition = objectPositionNear(position);
  if (objectPosition < 0)
  {
    return {};
  }
  return InlineImageObject::formatPath(charFormatAt(objectPosition));
}

ImageSettings Editor::imageSettingsAt(int position) const
{
  const int objectPosition = objectPositionNear(position);
  if (objectPosition < 0)
  {
    return {};
  }
  return InlineImageObject::settingsFromFormat(charFormatAt(objectPosition));
}

bool Editor::setImageSettings(int position, const ImageSettings& settings)
{
  const int objectPosition = objectPositionNear(position);
  if (objectPosition < 0)
  {
    return false;
  }

  ImageSettings sanitized = settings;
  sanitized.path = QDir::fromNativeSeparators(settings.path.trimmed());
  if (sanitized.path.isEmpty())
  {
    return false;
  }
  if (QFileInfo(sanitized.path).isAbsolute())
  {
    sanitized.path = storedPathFor(sanitized.path);
  }
  sanitized.similarity = qBound(kMinImageSimilarity, settings.similarity, kMaxImageSimilarity);
  sanitized.offsetX = qBound(kMinImageOffset, settings.offsetX, kMaxImageOffset);
  sanitized.offsetY = qBound(kMinImageOffset, settings.offsetY, kMaxImageOffset);

  QTextCursor cursor(document());
  cursor.setPosition(objectPosition);
  cursor.setPosition(objectPosition + 1, QTextCursor::KeepAnchor);
  insertImageObject(cursor, sanitized);
  cursor.setCharFormat(QTextCharFormat());
  setTextCursor(cursor);
  setCurrentCharFormat(QTextCharFormat());
  document()->setModified(true);
  emit imagePathChanged(sanitized.path);
  return true;
}

void Editor::editImageSettings(int position)
{
  const int objectPosition = objectPositionNear(position);
  if (objectPosition < 0)
  {
    return;
  }

  const ImageSettings current = imageSettingsAt(objectPosition);

  // The captured desktop must not contain the IDE, so hide the top-level window
  // first and give the compositor a moment to remove it. The guard restores it
  // after the dialog (or after any failure), which keeps the editor usable even
  // when the screen grab or the engine CLI fails.
  WindowVisibilityGuard windowGuard(window());
  if (windowGuard.hidWindow())
  {
    waitForCompositor(150);
  }

  DesktopPreview preview;
  if (hasPreviewCaptureForTest_)
  {
    preview = previewFromImage(previewCaptureForTest_, previewDesktopRectForTest_);
  }
  else
  {
    preview = captureDesktopPreview();
  }

  const QString targetPath = InlineImageObject::absolutePathFor(document(), current.path);
  const QString engine = locateEngineExecutable();

  ImageSettingsDialog dialog(current, this);
  dialog.setPreviewContext(targetPath, preview.filePath, engine);
  if (!preview.isValid())
  {
    dialog.setPreview(QImage(), QRect(), QRect(), false, 0.0,
                      preview.error.isEmpty() ? localized(Text::PreviewNoImage) : preview.error);
  }
  else
  {
    EngineMatch match;
    QString error;
    if (targetPath.isEmpty() || !QFileInfo::exists(targetPath))
    {
      error = localized(Text::PreviewTargetMissingFmt).arg(QDir::toNativeSeparators(targetPath));
    }
    else if (engine.isEmpty())
    {
      error = localized(Text::PreviewEngineMissing);
    }
    else
    {
      match =
          runEngineFind(engine, targetPath, preview.filePath, dialog.algorithm(), 5000, &error, current.exact || current.similarity >= 0.99);
    }
    dialog.setPreview(preview.image, preview.desktopRect, match.rect, match.found, match.score,
                      error);
  }

  const int result = dialog.exec();
  if (!preview.filePath.isEmpty())
  {
    QFile::remove(preview.filePath);
  }
  if (result != QDialog::Accepted)
  {
    return;
  }
  const ImageSettings updated = dialog.settings();
  if (updated == current)
  {
    return;
  }
  setImageSettings(objectPosition, updated);
}

void Editor::setPreviewCaptureForTest(const QImage& image, const QRect& desktopRect)
{
  previewCaptureForTest_ = image;
  previewDesktopRectForTest_ = desktopRect;
  hasPreviewCaptureForTest_ = !image.isNull() && !desktopRect.isEmpty();
}

QMenu* Editor::createContextMenu(const QPoint& viewportPosition)
{
  auto* menu = new QMenu(this);
  const QTextCursor cursor = textCursor();
  const bool hasSelection = cursor.hasSelection();
  const bool editable = !isReadOnly();

  auto addAction = [menu](const QString& text, const QKeySequence& shortcut, bool enabled)
  {
    QAction* action = menu->addAction(text);
    if (!shortcut.isEmpty())
    {
      action->setShortcut(shortcut);
    }
    action->setEnabled(enabled);
    return action;
  };

  QAction* undo = addAction(localized(Text::ActionUndo), QKeySequence::Undo,
                            editable && document()->isUndoAvailable());
  QAction* redo = addAction(localized(Text::ActionRedo), QKeySequence::Redo,
                            editable && document()->isRedoAvailable());
  menu->addSeparator();
  QAction* cut = addAction(localized(Text::ActionCut), QKeySequence::Cut, editable && hasSelection);
  QAction* copy = addAction(localized(Text::ActionCopy), QKeySequence::Copy, hasSelection);
  QAction* paste = addAction(localized(Text::ActionPaste), QKeySequence::Paste,
                             editable && QApplication::clipboard()->mimeData() != nullptr &&
                                 QApplication::clipboard()->mimeData()->hasText());
  QAction* selectAll = addAction(localized(Text::ActionSelectAll), QKeySequence::SelectAll, true);
  menu->addSeparator();
  QAction* insertImage = addAction(localized(Text::ActionInsertImage), QKeySequence(), true);
  const int imagePosition = objectPositionNear(cursorForPosition(viewportPosition).position());
  QAction* imageSettings =
      addAction(localized(Text::ActionImageSettings), QKeySequence(), imagePosition >= 0);

  connect(undo, &QAction::triggered, this, &QTextEdit::undo);
  connect(redo, &QAction::triggered, this, &QTextEdit::redo);
  connect(cut, &QAction::triggered, this, &Editor::cut);
  connect(copy, &QAction::triggered, this, &Editor::copy);
  connect(paste, &QAction::triggered, this, &Editor::paste);
  connect(selectAll, &QAction::triggered, this, &QTextEdit::selectAll);
  connect(insertImage, &QAction::triggered, this,
          [this]
          {
            const QString path =
                QFileDialog::getOpenFileName(this, localized(Text::InsertImageTitle),
                                             scriptDirectory(), localized(Text::ImageFilter));
            if (!path.isEmpty())
            {
              insertImageFile(path);
            }
          });
  connect(imageSettings, &QAction::triggered, this,
          [this, imagePosition]
          {
            if (imagePosition >= 0)
            {
              editImageSettings(imagePosition);
            }
          });
  return menu;
}

void Editor::contextMenuEvent(QContextMenuEvent* event)
{
  // Deliberately do not call QTextEdit::contextMenuEvent(): its standard menu
  // is English and would bypass the i18n table.
  QMenu* menu = createContextMenu(event->pos());
  menu->exec(event->globalPos());
  menu->deleteLater();
  event->accept();
}

void Editor::insertImageObject(QTextCursor& cursor, const QString& path)
{
  ImageSettings settings;
  settings.path = path;
  insertImageObject(cursor, settings);
}

void Editor::insertImageObject(QTextCursor& cursor, const ImageSettings& settings)
{
  QTextCharFormat format;
  InlineImageObject::applyToFormat(format, settings);
  cursor.insertText(QString(QChar::ObjectReplacementCharacter), format);
}

QString Editor::storedPathFor(const QString& absolutePath) const
{
  const QString directory = scriptDirectory();
  if (!directory.isEmpty())
  {
    const QString relative = QDir(directory).relativeFilePath(absolutePath);
    if (!relative.startsWith(QLatin1String("..")) && !QDir::isAbsolutePath(relative))
    {
      return QDir::fromNativeSeparators(relative);
    }
  }
  return QDir::fromNativeSeparators(QFileInfo(absolutePath).absoluteFilePath());
}

bool Editor::insertImageFile(const QString& path)
{
  if (path.isEmpty())
  {
    return false;
  }
  const QString absolute = QFileInfo(path).isAbsolute() ? QFileInfo(path).absoluteFilePath()
                                                        : QDir(scriptDirectory()).filePath(path);
  if (!QFileInfo::exists(absolute))
  {
    return false;
  }

  QTextCursor cursor = textCursor();
  if (cursor.hasSelection())
  {
    cursor.removeSelectedText();
  }
  insertImageObject(cursor, storedPathFor(absolute));
  cursor.setCharFormat(QTextCharFormat());
  setTextCursor(cursor);
  setCurrentCharFormat(QTextCharFormat());
  setFocus();
  return true;
}

bool Editor::renameImageObject(int position, const QString& newPath)
{
  const QString trimmed = newPath.trimmed();
  if (trimmed.isEmpty())
  {
    return false;
  }

  position = objectPositionNear(position);
  if (position < 0)
  {
    return false;
  }

  const QString stored = QFileInfo(trimmed).isAbsolute() ? storedPathFor(trimmed)
                                                         : QDir::fromNativeSeparators(trimmed);

  // Keep the Pattern tuning when only the path is renamed.
  ImageSettings settings = InlineImageObject::settingsFromFormat(charFormatAt(position));
  settings.path = stored;

  QTextCursor cursor(document());
  cursor.setPosition(position);
  cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
  insertImageObject(cursor, settings);
  cursor.setCharFormat(QTextCharFormat());
  setTextCursor(cursor);
  setCurrentCharFormat(QTextCharFormat());
  document()->setModified(true);
  emit imagePathChanged(stored);
  return true;
}

void Editor::goToLine(int line)
{
  const QTextBlock block = document()->findBlockByNumber(qMax(0, line - 1));
  if (!block.isValid())
  {
    return;
  }
  QTextCursor cursor(block);
  cursor.movePosition(QTextCursor::StartOfBlock);
  setTextCursor(cursor);
  ensureCursorVisible();
  const QRect rectangle = cursorRect();
  QScrollBar* bar = verticalScrollBar();
  bar->setValue(bar->value() + rectangle.top() - viewport()->height() / 2);
  setFocus();
}

void Editor::setTabWidth(int spaces)
{
  tabWidth_ = qBound(1, spaces, 16);
  applyTabStop();
}

int Editor::tabWidth() const
{
  return tabWidth_;
}

void Editor::applyTabStop()
{
  const qreal spaceWidth = QFontMetricsF(font()).horizontalAdvance(QLatin1Char(' '));
  setTabStopDistance(spaceWidth * tabWidth_);
}

void Editor::indentSelectedLines(bool outdent)
{
  QTextCursor selection = textCursor();
  if (!selection.hasSelection())
  {
    const int positionInBlock = selection.positionInBlock();
    const QString lineText = selection.block().text();
    if (!outdent)
    {
      int column = 0;
      for (const QChar ch : QStringView(lineText).left(positionInBlock))
      {
        column += ch == QLatin1Char('\t') ? tabWidth_ - column % tabWidth_ : 1;
      }
      selection.insertText(QString(tabWidth_ - column % tabWidth_, QLatin1Char(' ')));
      setTextCursor(selection);
      return;
    }
    int remove = 0;
    while (remove < tabWidth_ && positionInBlock - remove - 1 >= 0 &&
           lineText.at(positionInBlock - remove - 1) == QLatin1Char(' '))
    {
      ++remove;
    }
    if (remove > 0)
    {
      QTextCursor edit(selection);
      edit.setPosition(selection.position() - remove);
      edit.setPosition(selection.position(), QTextCursor::KeepAnchor);
      edit.removeSelectedText();
    }
    return;
  }

  const int start = selection.selectionStart();
  const int end = selection.selectionEnd();
  QTextBlock block = document()->findBlock(start);
  const QTextBlock lastBlock = document()->findBlock(end - 1);
  QTextCursor edit(document());
  edit.beginEditBlock();
  while (block.isValid())
  {
    QTextCursor line(block);
    line.movePosition(QTextCursor::StartOfBlock);
    if (outdent)
    {
      const QString text = block.text();
      int remove = 0;
      while (remove < tabWidth_ && remove < text.size() && text.at(remove) == QLatin1Char(' '))
      {
        ++remove;
      }
      if (remove > 0)
      {
        line.setPosition(line.position() + remove, QTextCursor::KeepAnchor);
        line.removeSelectedText();
      }
    }
    else
    {
      line.insertText(QString(tabWidth_, QLatin1Char(' ')));
    }
    if (block == lastBlock)
    {
      break;
    }
    block = block.next();
  }
  edit.endEditBlock();

  setTextCursor(selection);
}

void Editor::duplicateSelectionOrLine()
{
  QTextCursor cursor = textCursor();
  cursor.beginEditBlock();
  const bool wholeLine = !cursor.hasSelection();
  if (wholeLine)
  {
    cursor.movePosition(QTextCursor::StartOfBlock);
    cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
  }
  const QTextDocumentFragment copy(cursor);
  cursor.setPosition(cursor.selectionEnd());
  if (wholeLine)
  {
    cursor.insertBlock();
  }
  cursor.insertFragment(copy);
  cursor.endEditBlock();
  setTextCursor(cursor);
}

void Editor::deleteCurrentLine()
{
  QTextCursor cursor = textCursor();
  const QTextBlock block = cursor.block();
  int start = block.position();
  const int end = qMin(start + block.length(), document()->characterCount() - 1);
  if (!block.next().isValid())
  {
    start = qMax(0, start - 1);
  }
  QTextCursor edit(document());
  edit.setPosition(start);
  edit.setPosition(end, QTextCursor::KeepAnchor);
  edit.removeSelectedText();
  setTextCursor(edit);
}

void Editor::moveCurrentLine(int delta)
{
  if (delta == 0)
  {
    return;
  }
  QTextCursor cursor = textCursor();
  const QTextBlock block = cursor.block();
  const QTextBlock other = delta < 0 ? block.previous() : block.next();
  if (!other.isValid())
  {
    return;
  }
  const int start = qMin(block.position(), other.position());
  const int end = qMax(block.position() + block.length() - 1,
                       other.position() + other.length() - 1);
  const auto fragment = [](const QTextBlock& line)
  {
    QTextCursor text(line);
    text.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    return QTextDocumentFragment(text);
  };
  const QTextDocumentFragment currentText = fragment(block);
  const QTextDocumentFragment otherText = fragment(other);
  const int currentOffset = cursor.positionInBlock();
  const int movedStart = delta < 0 ? start : start + other.length();
  QTextCursor edit(document());
  edit.beginEditBlock();
  edit.setPosition(start);
  edit.setPosition(end, QTextCursor::KeepAnchor);
  edit.removeSelectedText();
  edit.insertFragment(delta < 0 ? currentText : otherText);
  edit.insertBlock();
  edit.insertFragment(delta < 0 ? otherText : currentText);
  edit.endEditBlock();
  QTextCursor restored(document());
  restored.setPosition(movedStart + currentOffset);
  setTextCursor(restored);
}

void Editor::toggleComment()
{
  QTextCursor selection = textCursor();
  QTextBlock block = document()->findBlock(selection.selectionStart());
  const QTextBlock last = document()->findBlock(qMax(selection.selectionStart(), selection.selectionEnd() - 1));
  QVector<QTextBlock> blocks;
  bool allCommented = true;
  while (block.isValid())
  {
    blocks.push_back(block);
    const QString trimmed = block.text().trimmed();
    if (!trimmed.isEmpty() && !trimmed.startsWith(QLatin1Char('#')))
    {
      allCommented = false;
    }
    if (block == last)
    {
      break;
    }
    block = block.next();
  }

  QTextCursor edit(document());
  edit.beginEditBlock();
  for (const QTextBlock& current : blocks)
  {
    const QString text = current.text();
    if (text.trimmed().isEmpty())
    {
      continue;
    }
    int indent = 0;
    while (indent < text.size() &&
           (text.at(indent) == QLatin1Char(' ') || text.at(indent) == QLatin1Char('\t')))
    {
      ++indent;
    }
    QTextCursor line(current);
    if (allCommented)
    {
      const int hash = text.indexOf(QLatin1Char('#'), indent);
      if (hash >= 0)
      {
        line.setPosition(current.position() + hash);
        line.setPosition(current.position() + hash + 1, QTextCursor::KeepAnchor);
        line.removeSelectedText();
        if (current.position() + hash < current.position() + current.length() &&
            document()->characterAt(current.position() + hash) == QLatin1Char(' '))
        {
          QTextCursor space(document());
          space.setPosition(current.position() + hash);
          space.setPosition(current.position() + hash + 1, QTextCursor::KeepAnchor);
          space.removeSelectedText();
        }
      }
    }
    else
    {
      line.setPosition(current.position() + indent);
      line.insertText(QStringLiteral("# "));
    }
  }
  edit.endEditBlock();
}

void Editor::zoomEditor(int delta)
{
  if (delta == 0)
  {
    resetZoom();
    return;
  }
  zoomIn(delta);
}

void Editor::resetZoom()
{
  setFont(baseFont_);
}

void Editor::goToLine()
{
  bool ok = false;
  const int current = textCursor().blockNumber() + 1;
  const int line = QInputDialog::getInt(this, QStringLiteral("Go to line"),
                                        QStringLiteral("Line:"), current, 1,
                                        document()->blockCount(), 1, &ok);
  if (!ok)
  {
    return;
  }
  const QTextBlock block = document()->findBlockByNumber(line - 1);
  if (block.isValid())
  {
    QTextCursor cursor(block);
    setTextCursor(cursor);
    ensureCursorVisible();
  }
}

void Editor::findText()
{
  showSearch(false);
}

void Editor::replaceText()
{
  showSearch(true);
}

void Editor::showSearch(bool replace)
{
  const bool zh = Translator::instance().language() == Lang::Chinese;
  auto* dialog = findChild<QDialog*>("searchDialog");
  if (dialog) { dialog->close(); dialog->setObjectName(QString()); }
  dialog = new QDialog(this);
  dialog->setObjectName("searchDialog");
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(replace ? (zh ? "查找和替换" : "Find and replace") : (zh ? "查找" : "Find"));
  auto* form = new QFormLayout(dialog);
  const QString selection = textCursor().selectedText();
  auto* query = new QLineEdit(selection.isEmpty() || selection.contains(QChar::ObjectReplacementCharacter) ? lastSearch_ : selection, dialog);
  query->setObjectName("searchQuery");
  form->addRow(zh ? "查找" : "Find", query);
  auto* value = new QLineEdit(dialog);
  value->setObjectName("replacementText");
  if (replace) form->addRow(zh ? "替换为" : "Replace with", value); else value->hide();
  auto* exact = new QCheckBox(zh ? "区分大小写" : "Match case", dialog);
  form->addRow(exact);
  auto* previous = new QPushButton(zh ? "上一个" : "Previous", dialog);
  auto* next = new QPushButton(zh ? "下一个" : "Next", dialog);
  next->setDefault(true);
  form->addRow(previous, next);
  auto* message = new QLabel(dialog);
  auto flags = [exact] { return exact->isChecked() ? QTextDocument::FindFlags(QTextDocument::FindCaseSensitively) : QTextDocument::FindFlags(); };
  auto seek = [this, query, message, zh, flags](bool backwards) {
    lastSearch_ = query->text();
    if (lastSearch_.isEmpty() || lastSearch_.contains(QChar::ObjectReplacementCharacter)) return false;
    auto options = flags();
    if (backwards) options |= QTextDocument::FindBackward;
    auto match = document()->find(lastSearch_, textCursor(), options);
    if (match.isNull())
      match = document()->find(lastSearch_, backwards ? document()->characterCount()-1 : 0, options);
    if (match.isNull()) { message->setText(zh ? "没有匹配项" : "No matches"); return false; }
    setTextCursor(match);
    ensureCursorVisible();
    message->setText((zh ? QStringLiteral("第 %1 行") : QStringLiteral("Line %1")).arg(match.blockNumber()+1));
    return true;
  };
  connect(next, &QPushButton::clicked, dialog, [seek] { seek(false); });
  connect(previous, &QPushButton::clicked, dialog, [seek] { seek(true); });
  if (replace)
  {
    auto* one = new QPushButton(zh ? "替换当前" : "Replace current", dialog);
    auto* all = new QPushButton(zh ? "全部替换" : "Replace all", dialog);
    all->setObjectName("replaceAll");
    form->addRow(one, all);
    connect(one, &QPushButton::clicked, dialog, [=, this] {
      if (query->text().isEmpty() || query->text().contains(QChar::ObjectReplacementCharacter)) return;
      auto cursor = textCursor();
      if (!cursor.hasSelection() || cursor.selectedText().compare(query->text(), exact->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive) != 0)
      { seek(false); return; }
      cursor.insertText(value->text(), QTextCharFormat());
      setTextCursor(cursor);
      seek(false);
    });
    connect(all, &QPushButton::clicked, dialog, [=, this] {
      const auto needle = query->text();
      if (needle.isEmpty() || needle.contains(QChar::ObjectReplacementCharacter)) return;
      QTextCursor edit(document());
      edit.beginEditBlock();
      int count = 0;
      for (auto match = document()->find(needle, 0, flags()); !match.isNull(); match = document()->find(needle, match, flags()))
      {
        match.insertText(value->text(), QTextCharFormat());
        ++count;
      }
      edit.endEditBlock();
      message->setText((zh ? QStringLiteral("已替换 %1 处") : QStringLiteral("Replaced %1 matches")).arg(count));
    });
  }
  form->addRow(message);
  dialog->show();
  query->setFocus();
  query->selectAll();
}

void Editor::selectCurrentLine()
{
  QTextCursor cursor = textCursor();
  cursor.movePosition(QTextCursor::StartOfBlock);
  cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
  setTextCursor(cursor);
}

void Editor::autoIndentNewline()
{
  QTextCursor cursor = textCursor();
  if (cursor.hasSelection())
  {
    cursor.removeSelectedText();
  }
  const QString text = cursor.block().text().left(cursor.positionInBlock());
  QString indent;
  for (const QChar ch : text)
  {
    if (ch == QLatin1Char(' ') || ch == QLatin1Char('\t'))
    {
      indent += ch;
    }
    else
    {
      break;
    }
  }
  if (text.trimmed().endsWith(QLatin1Char(':')))
  {
    indent += QString(tabWidth_, QLatin1Char(' '));
  }
  cursor.insertText(QLatin1Char('\n') + indent);
  setTextCursor(cursor);
}

void Editor::keyPressEvent(QKeyEvent* event)
{
  if (event->matches(QKeySequence::Copy))
  {
    copy();
    event->accept();
    return;
  }
  if (event->matches(QKeySequence::Cut))
  {
    cut();
    event->accept();
    return;
  }
  if (event->matches(QKeySequence::Paste))
  {
    paste();
    event->accept();
    return;
  }

  const Qt::KeyboardModifiers modifiers = event->modifiers();
  const bool control = modifiers.testFlag(Qt::ControlModifier);
  const bool shift = modifiers.testFlag(Qt::ShiftModifier);
  const bool alt = modifiers.testFlag(Qt::AltModifier);
  if (!control && !alt && event->key() == Qt::Key_Home)
  {
    smartHome(shift);
    event->accept();
    return;
  }
  if (control && shift && event->key() == Qt::Key_K)
  {
    deleteCurrentLine();
    event->accept();
    return;
  }
  if (control && !shift && !alt && event->key() == Qt::Key_D)
  {
    duplicateSelectionOrLine();
    event->accept();
    return;
  }
  if (alt && !control && (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down))
  {
    moveCurrentLine(event->key() == Qt::Key_Up ? -1 : 1);
    event->accept();
    return;
  }
  if (control && !alt && event->key() == Qt::Key_Slash)
  {
    toggleComment();
    event->accept();
    return;
  }
  if (control && !alt && (event->key() == Qt::Key_Equal || event->key() == Qt::Key_Plus))
  {
    zoomEditor(1);
    event->accept();
    return;
  }
  if (control && !alt && event->key() == Qt::Key_Minus)
  {
    zoomEditor(-1);
    event->accept();
    return;
  }
  if (control && !alt && event->key() == Qt::Key_0)
  {
    resetZoom();
    event->accept();
    return;
  }
  if (control && !alt && event->key() == Qt::Key_G)
  {
    goToLine();
    event->accept();
    return;
  }
  if (control && !alt && event->key() == Qt::Key_F)
  {
    findText();
    event->accept();
    return;
  }
  if (control && !alt && event->key() == Qt::Key_H)
  {
    replaceText();
    event->accept();
    return;
  }
  if (control && !alt && event->key() == Qt::Key_L)
  {
    selectCurrentLine();
    event->accept();
    return;
  }
  if (control && shift && !alt && event->key() == Qt::Key_Space)
  {
    selectWordAtCursor();
    event->accept();
    return;
  }
  if (control && alt && event->key() == Qt::Key_W)
  {
    trimTrailingWhitespace();
    event->accept();
    return;
  }
  if (!control && !alt && !shift &&
      (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter))
  {
    autoIndentNewline();
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Tab && !modifiers.testFlag(Qt::ControlModifier) &&
      !modifiers.testFlag(Qt::AltModifier))
  {
    indentSelectedLines(false);
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Backtab)
  {
    indentSelectedLines(true);
    event->accept();
    return;
  }
  QTextEdit::keyPressEvent(event);
}

void Editor::smartHome(bool extendSelection)
{
  QTextCursor cursor = textCursor();
  const int start = cursor.block().position();
  const QString line = cursor.block().text();
  int first = 0;
  while (first < line.size() && (line.at(first) == QLatin1Char(' ') || line.at(first) == QLatin1Char('\t')))
  {
    ++first;
  }
  const int target = cursor.positionInBlock() == first ? 0 : first;
  cursor.setPosition(start + target, extendSelection ? QTextCursor::KeepAnchor : QTextCursor::MoveAnchor);
  setTextCursor(cursor);
}

void Editor::selectWordAtCursor()
{
  QTextCursor cursor = textCursor();
  cursor.select(QTextCursor::WordUnderCursor);
  setTextCursor(cursor);
}

void Editor::trimTrailingWhitespace()
{
  if (isReadOnly()) return;
  QTextCursor cursor(document());
  cursor.beginEditBlock();
  for (QTextBlock block = document()->begin(); block.isValid(); block = block.next())
  {
    const QString text = block.text();
    int end = text.size();
    while (end > 0 && (text.at(end - 1) == QLatin1Char(' ') || text.at(end - 1) == QLatin1Char('\t')))
    {
      --end;
    }
    if (end < text.size())
    {
      cursor.setPosition(block.position() + end);
      cursor.setPosition(block.position() + text.size(), QTextCursor::KeepAnchor);
      cursor.removeSelectedText();
    }
  }
  cursor.endEditBlock();
}

void Editor::copy()
{
  const QTextCursor original = textCursor();
  if (!original.hasSelection())
  {
    selectCurrentLine();
  }
  if (QMimeData* data = createMimeDataFromSelection())
  {
    QApplication::clipboard()->setMimeData(data);
  }
  setTextCursor(original);
}

void Editor::cut()
{
  if (isReadOnly())
  {
    return;
  }
  copy();
  QTextCursor cursor = textCursor();
  if (cursor.hasSelection())
  {
    cursor.removeSelectedText();
  }
}

void Editor::paste()
{
  const QMimeData* data = QApplication::clipboard()->mimeData();
  if (data != nullptr && canInsertFromMimeData(data))
  {
    insertFromMimeData(data);
    return;
  }
  if (data != nullptr && data->hasText())
  {
    insertPlainText(data->text());
  }
}

QMimeData* Editor::createMimeDataFromSelection() const
{
  // QTextEdit returns an internal lazy QMimeData that ignores setData() for
  // custom formats, so copy its standard formats into a plain QMimeData first.
  QMimeData* data = new QMimeData();
  if (QMimeData* standard = QTextEdit::createMimeDataFromSelection())
  {
    const QStringList formats = standard->formats();
    for (const QString& format : formats)
    {
      data->setData(format, standard->data(format));
    }
    delete standard;
  }

  const QTextCursor selection = textCursor();
  if (!selection.hasSelection())
  {
    return data;
  }

  const int start = selection.selectionStart();
  const int end = selection.selectionEnd();
  QJsonArray items;
  QString text;
  bool hasImage = false;
  const auto flushText = [&items, &text]
  {
    if (!text.isEmpty())
    {
      QJsonObject item;
      item.insert(QStringLiteral("t"), QStringLiteral("text"));
      item.insert(QStringLiteral("s"), text);
      items.append(item);
      text.clear();
    }
  };

  for (int position = start; position < end; ++position)
  {
    const QTextCharFormat format = charFormatAt(position);
    if (format.objectType() == kInlineImageObjectType)
    {
      flushText();
      hasImage = true;
      ImageSettings settings = InlineImageObject::settingsFromFormat(format);
      settings.path = InlineImageObject::absolutePathFor(document(), settings.path);
      QJsonObject item;
      item.insert(QStringLiteral("t"), QStringLiteral("image"));
      item.insert(QStringLiteral("path"), settings.path);
      item.insert(QStringLiteral("similarity"), settings.similarity);
      item.insert(QStringLiteral("offsetX"), settings.offsetX);
      item.insert(QStringLiteral("offsetY"), settings.offsetY);
      item.insert(QStringLiteral("algorithm"), settings.algorithm);
      item.insert(QStringLiteral("exact"), settings.exact);
      items.append(item);
      continue;
    }

    const QChar character = document()->characterAt(position);
    text.append(character == QChar::ParagraphSeparator ? QLatin1Char('\n') : character);
  }
  flushText();

  if (!hasImage)
  {
    return data;
  }

  QJsonObject root;
  root.insert(QStringLiteral("v"), 1);
  root.insert(QStringLiteral("items"), items);
  data->setData(QString::fromLatin1(kEditorSelectionMime),
                QJsonDocument(root).toJson(QJsonDocument::Compact));
  return data;
}

bool Editor::canInsertFromMimeData(const QMimeData* source) const
{
  if (source != nullptr && source->hasFormat(QString::fromLatin1(kEditorSelectionMime)))
  {
    return true;
  }
  return QTextEdit::canInsertFromMimeData(source);
}

void Editor::insertFromMimeData(const QMimeData* source)
{
  if (source == nullptr || !source->hasFormat(QString::fromLatin1(kEditorSelectionMime)))
  {
    QTextEdit::insertFromMimeData(source);
    return;
  }

  const QJsonDocument documentData =
      QJsonDocument::fromJson(source->data(QString::fromLatin1(kEditorSelectionMime)));
  const QJsonArray items = documentData.object().value(QStringLiteral("items")).toArray();
  if (!documentData.isObject() || items.isEmpty())
  {
    QTextEdit::insertFromMimeData(source);
    return;
  }

  QTextCursor cursor = textCursor();
  cursor.beginEditBlock();
  if (cursor.hasSelection())
  {
    cursor.removeSelectedText();
  }
  cursor.setCharFormat(QTextCharFormat());

  for (const QJsonValue& value : items)
  {
    const QJsonObject item = value.toObject();
    if (item.value(QStringLiteral("t")).toString() == QLatin1String("image"))
    {
      ImageSettings settings;
      settings.path = item.value(QStringLiteral("path")).toString();
      settings.similarity =
          item.value(QStringLiteral("similarity")).toDouble(kDefaultImageSimilarity);
      settings.offsetX = item.value(QStringLiteral("offsetX")).toInt();
      settings.offsetY = item.value(QStringLiteral("offsetY")).toInt();
      const auto algorithm = item.value(QStringLiteral("algorithm")).toString();
      if (engineAlgorithms().contains(algorithm)) settings.algorithm = algorithm;
      settings.exact = item.value(QStringLiteral("exact")).toBool();
      settings.similarity = qBound(kMinImageSimilarity, settings.similarity, kMaxImageSimilarity);
      settings.offsetX = qBound(kMinImageOffset, settings.offsetX, kMaxImageOffset);
      settings.offsetY = qBound(kMinImageOffset, settings.offsetY, kMaxImageOffset);
      if (QFileInfo(settings.path).isAbsolute())
      {
        settings.path = storedPathFor(settings.path);
      }
      insertImageObject(cursor, settings);
      cursor.setCharFormat(QTextCharFormat());
    }
    else
    {
      cursor.insertText(item.value(QStringLiteral("s")).toString());
    }
  }

  cursor.endEditBlock();
  setTextCursor(cursor);
  setCurrentCharFormat(QTextCharFormat());
  document()->setModified(true);
}

void Editor::mousePressEvent(QMouseEvent* event)
{
  QTextEdit::mousePressEvent(event);
  if (event->button() != Qt::LeftButton)
  {
    return;
  }
  if (event->modifiers().testFlag(Qt::ShiftModifier) ||
      event->modifiers().testFlag(Qt::ControlModifier))
  {
    return;
  }

  const int position =
      objectPositionNear(cursorForPosition(event->position().toPoint()).position());
  if (position < 0)
  {
    return;
  }

  // A single click only selects the image object; double click edits it.
  QTextCursor selection(document());
  selection.setPosition(position);
  selection.setPosition(position + 1, QTextCursor::KeepAnchor);
  setTextCursor(selection);
}

void Editor::mouseDoubleClickEvent(QMouseEvent* event)
{
  QTextEdit::mouseDoubleClickEvent(event);
  if (event->button() != Qt::LeftButton)
  {
    return;
  }

  const int position =
      objectPositionNear(cursorForPosition(event->position().toPoint()).position());
  if (position < 0)
  {
    return;
  }
  // editImageSettings() hides window() first, waits for the compositor, grabs
  // the virtual desktop and runs the engine CLI before it opens the modal
  // preview dialog. The same path is reachable from the "image settings"
  // context-menu entry.
  editImageSettings(position);
}

void Editor::resizeEvent(QResizeEvent* event)
{
  QTextEdit::resizeEvent(event);
  updateLineNumberAreaWidth();
}

void Editor::changeEvent(QEvent* event)
{
  QTextEdit::changeEvent(event);
  switch (event->type())
  {
  case QEvent::StyleChange:
  case QEvent::FontChange:
  case QEvent::PaletteChange:
    updateLineNumberAreaWidth();
    applyTabStop();
    lineNumberArea_->update();
    highlightCurrentLine();
    break;
  default:
    break;
  }
}

int Editor::lineNumberAreaWidth() const
{
  const int digits = QString::number(qMax(1, document()->blockCount())).size();
  const int digitWidth = QFontMetricsF(font()).horizontalAdvance(QLatin1Char('9'));
  return qMax(44, static_cast<int>(digitWidth * qMax(2, digits)) + 18);
}

void Editor::updateLineNumberAreaWidth()
{
  const int width = lineNumberAreaWidth();
  setViewportMargins(width, 0, 0, 0);
  if (lineNumberArea_ != nullptr)
  {
    const QRect contents = contentsRect();
    lineNumberArea_->setGeometry(QRect(contents.left(), contents.top(), width, contents.height()));
    lineNumberArea_->update();
  }
}

void Editor::updateLineNumberArea()
{
  if (lineNumberArea_ == nullptr)
  {
    return;
  }
  lineNumberArea_->update();
}

void Editor::paintLineNumberArea(QPaintEvent* event)
{
  QPainter painter(lineNumberArea_);
  painter.fillRect(event->rect(), palette().color(QPalette::Base));

  // The gutter and the viewport are siblings inside the editor; map both to the
  // editor instead of calling mapFrom() with a non-ancestor viewport.
  const QPoint viewportOrigin = viewport()->mapTo(this, QPoint(0, 0));
  const QPoint gutterOrigin = lineNumberArea_->mapTo(this, QPoint(0, 0));
  const QPoint origin = viewportOrigin - gutterOrigin;

  // Calibrate document coordinates to gutter coordinates once: cursorRect()
  // gives viewport coordinates while blockBoundingRect() gives document ones.
  // The block top (not the text cursor top) is what a line number marks, which
  // matters for lines containing a tall inline screenshot.
  const QTextBlock firstBlock = document()->begin();
  const QRectF firstBlockRect = document()->documentLayout()->blockBoundingRect(firstBlock);
  const QRect firstCursorRect = cursorRect(QTextCursor(firstBlock));
  const qreal documentToGutter = firstCursorRect.top() + origin.y() - firstBlockRect.top();

  const QPalette::ColorRole normalRole = QPalette::PlaceholderText;
  QTextBlock block = cursorForPosition(QPoint(2, 0)).block();
  const QTextCursor current = textCursor();

  while (block.isValid())
  {
    const QRectF blockRect = document()->documentLayout()->blockBoundingRect(block);
    const int top = qRound(blockRect.top() + documentToGutter);
    if (top > lineNumberArea_->height())
    {
      break;
    }
    if (top + qRound(blockRect.height()) >= 0)
    {
      const bool currentLine = block.contains(current.position());
      painter.setPen(currentLine ? palette().color(QPalette::Text) : palette().color(normalRole));
      painter.drawText(QRect(0, top, lineNumberArea_->width() - 9, fontMetrics().height()),
                       Qt::AlignRight | Qt::AlignTop, QString::number(block.blockNumber() + 1));
    }
    block = block.next();
  }

  painter.setPen(palette().color(QPalette::Mid));
  painter.drawLine(lineNumberArea_->width() - 1, event->rect().top(), lineNumberArea_->width() - 1,
                   event->rect().bottom());
}

void Editor::highlightCurrentLine()
{
  QList<QTextEdit::ExtraSelection> selections;
  if (!isReadOnly())
  {
    QTextEdit::ExtraSelection selection;
    selection.format.setBackground(dark_ ? QColor(255, 255, 255, 14) : QColor(0, 0, 0, 12));
    selection.format.setProperty(QTextFormat::FullWidthSelection, true);
    selection.cursor = textCursor();
    selection.cursor.clearSelection();
    selections.append(selection);
  }
  setExtraSelections(selections);
}

void Editor::setDarkTheme(bool dark)
{
  if (dark_ == dark)
  {
    return;
  }
  dark_ = dark;
  if (highlighter_ != nullptr)
  {
    highlighter_->setDarkTheme(dark);
  }
  highlightCurrentLine();
  if (lineNumberArea_ != nullptr)
  {
    lineNumberArea_->update();
  }
}

} // namespace visipilot::ide
