#include "highlighter.h"

#include <QColor>

#include <utility>

namespace visipilot::ide
{
namespace
{

QSet<QString> pythonKeywords()
{
  static const QSet<QString> words = {
      QStringLiteral("False"),  QStringLiteral("None"),     QStringLiteral("True"),
      QStringLiteral("and"),    QStringLiteral("as"),       QStringLiteral("assert"),
      QStringLiteral("async"),  QStringLiteral("await"),    QStringLiteral("break"),
      QStringLiteral("class"),  QStringLiteral("continue"), QStringLiteral("def"),
      QStringLiteral("del"),    QStringLiteral("elif"),     QStringLiteral("else"),
      QStringLiteral("except"), QStringLiteral("finally"),  QStringLiteral("for"),
      QStringLiteral("from"),   QStringLiteral("global"),   QStringLiteral("if"),
      QStringLiteral("import"), QStringLiteral("in"),       QStringLiteral("is"),
      QStringLiteral("lambda"), QStringLiteral("nonlocal"), QStringLiteral("not"),
      QStringLiteral("or"),     QStringLiteral("pass"),     QStringLiteral("raise"),
      QStringLiteral("return"), QStringLiteral("try"),      QStringLiteral("while"),
      QStringLiteral("with"),   QStringLiteral("yield"),    QStringLiteral("self"),
      QStringLiteral("cls"),
  };
  return words;
}

QSet<QString> pythonBuiltins()
{
  static const QSet<QString> words = {
      // Python builtins used by most scripts.
      QStringLiteral("abs"),
      QStringLiteral("bool"),
      QStringLiteral("dict"),
      QStringLiteral("enumerate"),
      QStringLiteral("float"),
      QStringLiteral("format"),
      QStringLiteral("input"),
      QStringLiteral("int"),
      QStringLiteral("isinstance"),
      QStringLiteral("len"),
      QStringLiteral("list"),
      QStringLiteral("max"),
      QStringLiteral("min"),
      QStringLiteral("open"),
      QStringLiteral("print"),
      QStringLiteral("range"),
      QStringLiteral("repr"),
      QStringLiteral("round"),
      QStringLiteral("set"),
      QStringLiteral("sorted"),
      QStringLiteral("str"),
      QStringLiteral("sum"),
      QStringLiteral("super"),
      QStringLiteral("tuple"),
      QStringLiteral("type"),
      QStringLiteral("zip"),
      // The visipilot / SikuliX API surface.
      QStringLiteral("capture"),
      QStringLiteral("click"),
      QStringLiteral("double_click"),
      QStringLiteral("exists"),
      QStringLiteral("find"),
      QStringLiteral("find_all"),
      QStringLiteral("find_text"),
      QStringLiteral("hover"),
      QStringLiteral("initialize"),
      QStringLiteral("paste"), QStringLiteral("setAutoWaitTimeout"), QStringLiteral("getAutoWaitTimeout"),
      QStringLiteral("wheel"), QStringLiteral("WHEEL"), QStringLiteral("hower"), QStringLiteral("exist"),
      QStringLiteral("read_text"),
      QStringLiteral("right_click"),
      QStringLiteral("type"),
      QStringLiteral("type_text"),
      QStringLiteral("wait"),
      QStringLiteral("wait_vanish"),
  };
  return words;
}

} // namespace

PythonHighlighter::PythonHighlighter(QTextDocument* document)
    : QSyntaxHighlighter(document), keywords_(pythonKeywords()), builtins_(pythonBuiltins())
{
  applyTheme();
}

void PythonHighlighter::setDarkTheme(bool dark)
{
  if (dark_ == dark)
  {
    return;
  }
  dark_ = dark;
  applyTheme();
  rehighlight();
}

void PythonHighlighter::applyTheme()
{
  const auto makeFormat = [](const char* color, bool bold, bool italic)
  {
    QTextCharFormat format;
    format.setForeground(QColor(QString::fromLatin1(color)));
    if (bold)
    {
      format.setFontWeight(QFont::DemiBold);
    }
    format.setFontItalic(italic);
    return format;
  };

  const bool dark = dark_;
  keywordFormat_ = makeFormat(dark ? "#7aa2f7" : "#1e5fbf", true, false);
  builtinFormat_ = makeFormat(dark ? "#7dcfff" : "#0b6e99", false, false);
  stringFormat_ = makeFormat(dark ? "#9ece6a" : "#2e7d32", false, false);
  commentFormat_ = makeFormat(dark ? "#8a8175" : "#7a8b99", false, true);
  numberFormat_ = makeFormat(dark ? "#e0af68" : "#b45309", false, false);
  decoratorFormat_ = makeFormat(dark ? "#bb9af7" : "#7b2d8e", false, false);
}

void PythonHighlighter::highlightBlock(const QString& text)
{
  int index = 0;
  int tripleState = previousBlockState();

  if (tripleState == TripleDouble || tripleState == TripleSingle)
  {
    const QString delimiter =
        tripleState == TripleDouble ? QStringLiteral("\"\"\"") : QStringLiteral("'''");
    const int end = text.indexOf(delimiter);
    if (end < 0)
    {
      setFormat(0, text.length(), stringFormat_);
      setCurrentBlockState(tripleState);
      return;
    }
    setFormat(0, end + 3, stringFormat_);
    index = end + 3;
    tripleState = Normal;
  }
  setCurrentBlockState(Normal);

  int commentStart = -1;
  while (index < text.size())
  {
    const QChar current = text.at(index);

    if (current == QLatin1Char('#'))
    {
      commentStart = index;
      break;
    }

    if (text.mid(index, 3) == QLatin1String("\"\"\"") || text.mid(index, 3) == QLatin1String("'''"))
    {
      const QString delimiter =
          current == QLatin1Char('"') ? QStringLiteral("\"\"\"") : QStringLiteral("'''");
      const int end = text.indexOf(delimiter, index + 3);
      if (end < 0)
      {
        setFormat(index, text.length() - index, stringFormat_);
        setCurrentBlockState(current == QLatin1Char('"') ? TripleDouble : TripleSingle);
        return;
      }
      setFormat(index, end + 3 - index, stringFormat_);
      index = end + 3;
      continue;
    }

    if (current == QLatin1Char('"') || current == QLatin1Char('\''))
    {
      const QChar quote = current;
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
          ++cursor;
          break;
        }
        ++cursor;
      }
      cursor = qMin(cursor, text.size());
      setFormat(index, cursor - index, stringFormat_);
      index = cursor;
      continue;
    }

    if (current == QLatin1Char('@'))
    {
      int cursor = index + 1;
      while (cursor < text.size() &&
             (text.at(cursor).isLetterOrNumber() || text.at(cursor) == QLatin1Char('_') ||
              text.at(cursor) == QLatin1Char('.')))
      {
        ++cursor;
      }
      setFormat(index, cursor - index, decoratorFormat_);
      index = cursor;
      continue;
    }

    if (current.isLetter() || current == QLatin1Char('_'))
    {
      int cursor = index + 1;
      while (cursor < text.size() &&
             (text.at(cursor).isLetterOrNumber() || text.at(cursor) == QLatin1Char('_')))
      {
        ++cursor;
      }
      const QString word = text.mid(index, cursor - index);
      if (keywords_.contains(word))
      {
        setFormat(index, word.size(), keywordFormat_);
      }
      else if (builtins_.contains(word))
      {
        setFormat(index, word.size(), builtinFormat_);
      }
      index = cursor;
      continue;
    }

    if (current.isDigit())
    {
      int cursor = index + 1;
      while (cursor < text.size() &&
             (text.at(cursor).isLetterOrNumber() || text.at(cursor) == QLatin1Char('.') ||
              text.at(cursor) == QLatin1Char('_')))
      {
        ++cursor;
      }
      setFormat(index, cursor - index, numberFormat_);
      index = cursor;
      continue;
    }

    ++index;
  }

  if (commentStart >= 0)
  {
    setFormat(commentStart, text.length() - commentStart, commentFormat_);
  }
}

} // namespace visipilot::ide
