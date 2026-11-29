// Step 18 script editor: QTextEdit with inline image objects, line numbers and
// Python highlighting.
//
// Serialization contract (tests/ide.editor depends on it):
//   * Editor::scriptText() walks the document fragments and writes every
//     inline image object back to source text. Default image settings become a
//     double-quoted path (quotes and backslashes escaped); tuned settings
//     become a Pattern("path").similar(...).target_offset(...).exact()
//     expression, so the bytes on disk are ordinary Python/SikuliX source.
//   * Editor::setScriptText() stores the text verbatim and then replaces every
//     quoted image-suffixed literal or Pattern(...) expression with an inline
//     object carrying the same metadata. Reopening a saved file therefore
//     yields an identical string and the same image objects.
//   * Relative paths are resolved against the script's directory (stored as
//     the document base URL), which is also how visipilot.runner resolves them.
//
// Interaction: a single click selects the image object (no dialog anymore); a
// double click hides the IDE, waits for the compositor, grabs the virtual
// desktop, asks the engine CLI for the actual match and opens
// ImageSettingsDialog with that preview.

#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QStringConverter>
#include <QTextCharFormat>
#include <QTextEdit>

#include "inline_image.h"

class QContextMenuEvent;
class QEvent;
class QKeyEvent;
class QMenu;
class QMimeData;
class QMouseEvent;
class QPaintEvent;
class QResizeEvent;

namespace visipilot::ide
{

class LineNumberArea;
class PythonHighlighter;

class Editor final : public QTextEdit
{
  Q_OBJECT

public:
  explicit Editor(QWidget* parent = nullptr);
  ~Editor() override;

  QString filePath() const;
  void setFilePath(const QString& path);

  bool loadFromFile(const QString& path, QString* errorMessage = nullptr);
  bool saveToFile(const QString& path, QString* errorMessage = nullptr);

  // Serialized source, with inline image objects restored as quoted paths or
  // Pattern(...) expressions.
  QString scriptText() const;
  // Replaces the document with source text and parses image references.
  void setScriptText(const QString& text);

  int imageObjectCount() const;
  int firstImagePosition() const;

  // Inserts an image at the cursor. The stored path is made relative to the
  // script directory when the file lives inside it.
  bool insertImageFile(const QString& path);
  // Updates the path of the image object at (or next to) position.
  bool renameImageObject(int position, const QString& newPath);
  QString imagePathAt(int position) const;

  // Metadata of the image object at (or next to) position. A default-constructed
  // record (empty path) means "no image object there".
  ImageSettings imageSettingsAt(int position) const;
  // Replaces the object at (or next to) position with the given settings.
  bool setImageSettings(int position, const ImageSettings& settings);

  void setDarkTheme(bool dark);
  void goToLine(int line);

  // Builds the localized editor context menu for a viewport position. The
  // caller owns the returned menu; contextMenuEvent() deletes it after exec().
  QMenu* createContextMenu(const QPoint& viewportPosition);

  // Test hook: replaces the live QScreen::grabWindow() capture for the
  // double-click preview. The temporary PNG for the engine CLI is still saved.
  void setPreviewCaptureForTest(const QImage& image, const QRect& desktopRect);

  // Tab indentation width in spaces (1..16), loaded from preferences.
  void setTabWidth(int spaces);
  int tabWidth() const;

  // Clipboard slots are reimplemented (not virtual in QTextEdit) so the custom
  // inline-image format is used for both the shortcuts and the context menu.
  void copy();
  void cut();
  void paste();

  // Editing helpers used by keyboard shortcuts and headless editor checks.
  void trimTrailingWhitespace();
  void selectWordAtCursor();
  void smartHome(bool extendSelection = false);

signals:
  void imagePathChanged(const QString& path);

protected:
  void mousePressEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  QMimeData* createMimeDataFromSelection() const override;
  bool canInsertFromMimeData(const QMimeData* source) const override;
  void insertFromMimeData(const QMimeData* source) override;
  void resizeEvent(QResizeEvent* event) override;
  void changeEvent(QEvent* event) override;

private:
  friend class LineNumberArea;

  void setupDocument();
  void updateLineNumberAreaWidth();
  void updateLineNumberArea();
  void highlightCurrentLine();
  void applyTabStop();
  void indentSelectedLines(bool outdent);
  void duplicateSelectionOrLine();
  void deleteCurrentLine();
  void moveCurrentLine(int delta);
  void toggleComment();
  void zoomEditor(int delta);
  void resetZoom();
  void goToLine();
  void showSearch(bool replace);
  void findText();
  void replaceText();
  void selectCurrentLine();
  void autoIndentNewline();
  int lineNumberAreaWidth() const;
  void paintLineNumberArea(QPaintEvent* event);

  QTextCharFormat charFormatAt(int position) const;
  int objectPositionNear(int position) const;
  void insertImageObject(QTextCursor& cursor, const QString& path);
  void insertImageObject(QTextCursor& cursor, const ImageSettings& settings);
  void editImageSettings(int position);
  QString storedPathFor(const QString& absolutePath) const;
  QString scriptDirectory() const;

  LineNumberArea* lineNumberArea_ = nullptr;
  PythonHighlighter* highlighter_ = nullptr;
  QString filePath_;
  QString lineEnding_ = QStringLiteral("\n");
  QStringConverter::Encoding sourceEncoding_ = QStringConverter::Utf8;
  bool writeBom_ = false;
  QImage previewCaptureForTest_;
  QRect previewDesktopRectForTest_;
  bool hasPreviewCaptureForTest_ = false;
  int tabWidth_ = 4;
  bool dark_ = true;
  QFont baseFont_;
  QString lastSearch_;
};

} // namespace visipilot::ide
