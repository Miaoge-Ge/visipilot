#include "console.h"

#include "i18n.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>

namespace visipilot::ide
{
namespace
{

QColor errorColor()
{
  return QColor(0xd0, 0x4c, 0x4c);
}

} // namespace

Console::Console(QWidget* parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("consolePanel"));
  setAccessibleName(localized(Text::A11yConsole));
  setAccessibleDescription(QStringLiteral("Script output and error messages"));

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto* header = new QWidget(this);
  header->setObjectName(QStringLiteral("consoleHeader"));
  auto* headerLayout = new QHBoxLayout(header);
  headerLayout->setContentsMargins(10, 5, 8, 5);
  headerLayout->setSpacing(8);

  statusLabel_ = new QLabel(header);
  statusLabel_->setObjectName(QStringLiteral("consoleStatus"));

  clearButton_ = new QToolButton(header);
  clearButton_->setObjectName(QStringLiteral("consoleToolButton"));
  clearButton_->setAutoRaise(true);

  copyButton_ = new QToolButton(header);
  copyButton_->setObjectName(QStringLiteral("consoleToolButton"));
  copyButton_->setAutoRaise(true);

  headerLayout->addWidget(statusLabel_);
  headerLayout->addStretch(1);
  headerLayout->addWidget(clearButton_);
  headerLayout->addWidget(copyButton_);

  output_ = new QPlainTextEdit(this);
  output_->setObjectName(QStringLiteral("consoleOutput"));
  output_->setReadOnly(true);
  output_->setUndoRedoEnabled(false);
  output_->setLineWrapMode(QPlainTextEdit::NoWrap);
  output_->setMaximumBlockCount(20000);
  output_->setPlaceholderText(QStringLiteral("—"));

  layout->addWidget(header);
  layout->addWidget(output_, 1);

  connect(clearButton_, &QToolButton::clicked, this, &Console::clearOutput);
  connect(copyButton_, &QToolButton::clicked, this, &Console::copySelectionOrAll);
  connect(&Translator::instance(), &Translator::languageChanged, this,
          [this](Lang) { retranslateUi(); });

  retranslateUi();
}

void Console::appendStdout(const QString& text)
{
  // No explicit foreground: stdout follows the palette, so it stays readable
  // after a light/dark theme switch.
  appendChunk(text, QColor());
}

void Console::appendStderr(const QString& text)
{
  appendChunk(text, errorColor());
}

void Console::appendNotice(const QString& text)
{
  appendChunk(text, palette().color(QPalette::PlaceholderText));
}

void Console::appendChunk(const QString& text, const QColor& color)
{
  if (text.isEmpty())
  {
    return;
  }

  QString normalized = text;
  normalized.replace(QLatin1String("\r\n"), QLatin1String("\n"));
  normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));

  QScrollBar* scrollBar = output_->verticalScrollBar();
  const bool atBottom = scrollBar->value() >= scrollBar->maximum() - 2;

  QTextCharFormat format;
  if (color.isValid())
  {
    format.setForeground(color);
  }
  QTextCursor cursor(output_->document());
  cursor.movePosition(QTextCursor::End);
  cursor.insertText(normalized, format);

  if (atBottom)
  {
    scrollBar->setValue(scrollBar->maximum());
  }
}

void Console::clearOutput()
{
  output_->clear();
}

void Console::copySelectionOrAll()
{
  QTextCursor cursor = output_->textCursor();
  if (!cursor.hasSelection())
  {
    cursor.select(QTextCursor::Document);
  }
  QString text = cursor.selectedText();
  text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
  QApplication::clipboard()->setText(text);
}

QString Console::outputText() const
{
  return output_->toPlainText();
}

QString Console::statusText() const
{
  return statusLabel_->text();
}

void Console::setIdle()
{
  state_ = RunState::Idle;
  updateStatusLabel();
}

void Console::setRunning()
{
  state_ = RunState::Running;
  updateStatusLabel();
}

void Console::setStopping()
{
  state_ = RunState::Stopping;
  updateStatusLabel();
}

void Console::setFinished(int exitCode, bool crashed)
{
  state_ = RunState::Finished;
  lastExitCode_ = exitCode;
  lastCrashed_ = crashed;
  updateStatusLabel();
}

void Console::updateStatusLabel()
{
  QString text;
  switch (state_)
  {
  case RunState::Idle:
    text = localized(Text::ConsoleIdle);
    break;
  case RunState::Running:
    text = localized(Text::ConsoleRunning);
    break;
  case RunState::Stopping:
    text = localized(Text::ConsoleStopping);
    break;
  case RunState::Finished:
    text = lastCrashed_ ? localized(Text::ConsoleStoppedFmt).arg(lastExitCode_)
                        : localized(Text::ConsoleFinishedFmt).arg(lastExitCode_);
    break;
  }
  statusLabel_->setText(text);
}

void Console::retranslateUi()
{
  clearButton_->setText(localized(Text::ConsoleClear));
  copyButton_->setText(localized(Text::ConsoleCopy));
  clearButton_->setToolTip(localized(Text::ConsoleClearHint));
  copyButton_->setToolTip(localized(Text::ConsoleCopyHint));
  updateStatusLabel();
}

} // namespace visipilot::ide
