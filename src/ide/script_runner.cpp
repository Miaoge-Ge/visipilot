#include "script_runner.h"

#include <QDir>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QTimer>

namespace visipilot::ide
{

ScriptRunner::ScriptRunner(QObject* parent) : QObject(parent)
{
  process_ = new QProcess(this);
  process_->setProcessChannelMode(QProcess::SeparateChannels);
  process_->setReadChannel(QProcess::StandardOutput);

  connect(process_, &QProcess::started, this,
          [this]
          {
            if (state_ == State::Running)
            {
              emit started();
            }
          });
  connect(process_, &QProcess::readyReadStandardOutput, this, &ScriptRunner::readStandardOutput);
  connect(process_, &QProcess::readyReadStandardError, this, &ScriptRunner::readStandardError);
  connect(process_, &QProcess::errorOccurred, this, &ScriptRunner::handleProcessError);
  connect(process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          &ScriptRunner::handleFinished);

  terminateTimer_ = new QTimer(this);
  terminateTimer_->setSingleShot(true);
  connect(terminateTimer_, &QTimer::timeout, this, &ScriptRunner::beginTermination);

  killTimer_ = new QTimer(this);
  killTimer_->setSingleShot(true);
  connect(killTimer_, &QTimer::timeout, this,
          [this]
          {
            if (process_->state() != QProcess::NotRunning)
            {
              process_->kill();
            }
          });
}

ScriptRunner::~ScriptRunner()
{
  shutdown();
}

ScriptRunner::State ScriptRunner::state() const
{
  return state_;
}

bool ScriptRunner::isRunning() const
{
  return state_ == State::Running || state_ == State::Stopping;
}

int ScriptRunner::lastExitCode() const
{
  return lastExitCode_;
}

QString ScriptRunner::scriptPath() const
{
  return scriptPath_;
}

bool ScriptRunner::start(const QString& scriptPath, const QString& pythonExecutable,
                         const QString& pythonPath, const QString& workingDirectory)
{
  if (isRunning())
  {
    return false;
  }

  const QFileInfo script(scriptPath);
  if (!script.isFile())
  {
    emit launchFailed(tr("Script not found: %1").arg(scriptPath));
    return false;
  }

  scriptPath_ = script.absoluteFilePath();
  lastExitCode_ = 0;
  runActive_ = true;
  stdoutDecoder_ = QStringDecoder(QStringConverter::Utf8);
  stderrDecoder_ = QStringDecoder(QStringConverter::Utf8);

  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  if (!pythonPath.isEmpty())
  {
    const QString existing = environment.value(QStringLiteral("PYTHONPATH"));
    environment.insert(QStringLiteral("PYTHONPATH"),
                       existing.isEmpty() ? pythonPath
                                          : pythonPath + QDir::listSeparator() + existing);
  }
  // UTF-8 and unbuffered output: the console must show Chinese text and the
  // `[visipilot] running` marker before the script starts producing output.
  environment.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
  environment.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
  environment.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
  // VISIPILOT_BACKEND (and any other VISIPILOT_* value) is inherited from the IDE's
  // environment, which is what keeps the fake backend of the tests working.

  process_->setProcessEnvironment(environment);
  process_->setWorkingDirectory(workingDirectory.isEmpty() ? script.absolutePath()
                                                           : workingDirectory);
  process_->setProgram(pythonExecutable.isEmpty() ? QStringLiteral("python") : pythonExecutable);
  process_->setArguments(
      {QStringLiteral("-m"), QStringLiteral("visipilot.runner"), script.absoluteFilePath()});

  setState(State::Running);
  process_->start();
  return true;
}

void ScriptRunner::stop()
{
  if (state_ != State::Running)
  {
    return;
  }

  setState(State::Stopping);
  if (process_->state() == QProcess::Running)
  {
    // The runner does not read stdin today; a later abort-aware runner can.
    process_->write("abort\n");
    process_->waitForBytesWritten(100);
  }
  terminateTimer_->start(2000);
}

void ScriptRunner::beginTermination()
{
  if (state_ != State::Stopping)
  {
    return;
  }
  if (process_->state() != QProcess::NotRunning)
  {
    process_->terminate();
    killTimer_->start(1500);
  }
}

void ScriptRunner::shutdown()
{
  shuttingDown_ = true;
  terminateTimer_->stop();
  killTimer_->stop();
  if (process_->state() != QProcess::NotRunning)
  {
    process_->write("abort\n");
    process_->waitForBytesWritten(100);
    process_->terminate();
    if (!process_->waitForFinished(1500))
    {
      process_->kill();
      process_->waitForFinished(1000);
    }
  }
  runActive_ = false;
  setState(State::Idle);
}

void ScriptRunner::setState(State state)
{
  if (state_ == state)
  {
    return;
  }
  state_ = state;
  emit stateChanged(state_);
}

void ScriptRunner::readStandardOutput()
{
  const QString text = stdoutDecoder_.decode(process_->readAllStandardOutput());
  if (!text.isEmpty())
  {
    emit outputReceived(text);
  }
}

void ScriptRunner::readStandardError()
{
  const QString text = stderrDecoder_.decode(process_->readAllStandardError());
  if (!text.isEmpty())
  {
    emit errorReceived(text);
  }
}

void ScriptRunner::handleFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
  if (!runActive_)
  {
    return;
  }
  runActive_ = false;
  terminateTimer_->stop();
  killTimer_->stop();

  // Drain whatever the child wrote between the last readyRead and exit.
  readStandardOutput();
  readStandardError();

  lastExitCode_ = exitCode;
  setState(State::Idle);
  if (!shuttingDown_)
  {
    emit finished(exitCode, exitStatus);
  }
}

void ScriptRunner::handleProcessError(QProcess::ProcessError error)
{
  if (error != QProcess::FailedToStart || !runActive_)
  {
    return;
  }
  runActive_ = false;
  const QString message = process_->errorString();
  setState(State::Idle);
  emit launchFailed(message);
  if (!shuttingDown_)
  {
    emit finished(-1, QProcess::CrashExit);
  }
}

} // namespace visipilot::ide
