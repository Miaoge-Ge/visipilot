// Read-only output console for script runs and engine diagnostics.
//
// stdout is appended with the normal editor text colour, stderr in red. The
// widget owns the clear/copy buttons and a small run-state label so MainWindow
// only has to forward ScriptRunner signals.

#pragma once

#include <QColor>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QToolButton;

namespace visipilot::ide
{

class Console final : public QWidget
{
  Q_OBJECT

public:
  explicit Console(QWidget* parent = nullptr);

  void appendStdout(const QString& text);
  void appendStderr(const QString& text);
  // Muted diagnostics (engine stderr, "no Python module path" warnings).
  void appendNotice(const QString& text);

  void clearOutput();
  void copySelectionOrAll();

  QString outputText() const;
  QString statusText() const;

  void setIdle();
  void setRunning();
  void setStopping();
  void setFinished(int exitCode, bool crashed);

  void retranslateUi();

private:
  enum class RunState
  {
    Idle,
    Running,
    Stopping,
    Finished,
  };

  void appendChunk(const QString& text, const QColor& color);
  void updateStatusLabel();

  QPlainTextEdit* output_ = nullptr;
  QLabel* statusLabel_ = nullptr;
  QToolButton* clearButton_ = nullptr;
  QToolButton* copyButton_ = nullptr;
  RunState state_ = RunState::Idle;
  int lastExitCode_ = 0;
  bool lastCrashed_ = false;
};

} // namespace visipilot::ide
