// Script runner: system Python + `-m visipilot.runner`.
//
// The IDE never links the engine stack. A script runs in its own child process
// with the Python bindings directory on PYTHONPATH and the inherited
// VISIPILOT_BACKEND switch, so the fake backend used by tests keeps working.
//
// Stop is intentionally staged (docs/07 Step 18): write `abort\n` to stdin,
// wait two seconds, terminate(), wait one more second, then kill(). A script
// that ignores the abort channel still cannot keep the IDE hostage.

#pragma once

#include <QProcess>
#include <QString>
#include <QStringConverter>

class QTimer;

namespace visipilot::ide
{

class ScriptRunner final : public QObject
{
  Q_OBJECT

public:
  enum class State
  {
    Idle,
    Running,
    Stopping,
  };
  Q_ENUM(State)

  explicit ScriptRunner(QObject* parent = nullptr);
  ~ScriptRunner() override;

  State state() const;
  bool isRunning() const;
  int lastExitCode() const;
  QString scriptPath() const;

  // Returns false when a run is already active or the script is missing.
  // pythonPath is exported as PYTHONPATH (prepended to an existing value);
  // an empty workingDirectory uses the script's directory.
  bool start(const QString& scriptPath, const QString& pythonExecutable, const QString& pythonPath,
             const QString& workingDirectory = QString());

  void stop();
  // Synchronous best-effort termination for window close / object destruction.
  void shutdown();

signals:
  void started();
  void outputReceived(const QString& text);
  void errorReceived(const QString& text);
  void stateChanged(visipilot::ide::ScriptRunner::State state);
  void finished(int exitCode, QProcess::ExitStatus exitStatus);
  void launchFailed(const QString& message);

private:
  void setState(State state);
  void readStandardOutput();
  void readStandardError();
  void beginTermination();
  void handleFinished(int exitCode, QProcess::ExitStatus exitStatus);
  void handleProcessError(QProcess::ProcessError error);

  QProcess* process_ = nullptr;
  QTimer* terminateTimer_ = nullptr;
  QTimer* killTimer_ = nullptr;
  QStringDecoder stdoutDecoder_{QStringConverter::Utf8};
  QStringDecoder stderrDecoder_{QStringConverter::Utf8};
  State state_ = State::Idle;
  int lastExitCode_ = 0;
  QString scriptPath_;
  bool runActive_ = false;
  bool shuttingDown_ = false;
};

} // namespace visipilot::ide
