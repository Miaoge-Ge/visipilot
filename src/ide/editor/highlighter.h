// Python syntax highlighting for the Step 18 editor.
//
// A small hand-written scanner (keywords, builtins, numbers, single/double/
// triple-quoted strings, comments and decorators) keeps the state of a
// multi-line triple-quoted string in the block state, so docstrings stay green
// across lines. It never touches characters inside an inline-image object: the
// U+FFFC replacement character is not word/quote/comment syntax, and the object
// format keeps its own properties.

#pragma once

#include <QSet>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>

class QTextDocument;

namespace visipilot::ide
{

class PythonHighlighter final : public QSyntaxHighlighter
{
  Q_OBJECT

public:
  explicit PythonHighlighter(QTextDocument* document);

  // Re-colours for the current IDE theme (the editor calls this on every theme
  // switch so text stays readable in both the warm-dark and cool-light QSS).
  void setDarkTheme(bool dark);

protected:
  void highlightBlock(const QString& text) override;

private:
  enum BlockState
  {
    Normal = 0,
    TripleDouble = 1,
    TripleSingle = 2,
  };

  void applyTheme();

  QTextCharFormat keywordFormat_;
  QTextCharFormat builtinFormat_;
  QTextCharFormat stringFormat_;
  QTextCharFormat commentFormat_;
  QTextCharFormat numberFormat_;
  QTextCharFormat decoratorFormat_;
  QSet<QString> keywords_;
  QSet<QString> builtins_;
  bool dark_ = true;
};

} // namespace visipilot::ide
