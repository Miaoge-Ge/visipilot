#include "project_diagnostics.h"
#include "i18n.h"
#include "project_paths.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace visipilot::ide
{
namespace
{
QString words(const char* zh, const char* en)
{
  return QString::fromUtf8(Translator::instance().language() == Lang::Chinese ? zh : en);
}

class ProjectDiagnostics final : public QDialog
{
public:
  ProjectDiagnostics(QWidget* parent, QString root, QString python, const QString& pythonPath,
                     const std::function<void(const QString&, int)>& openSource)
      : QDialog(parent), root_(std::move(root)), python_(std::move(python))
  {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(words("工程检查", "Project checks"));
    resize(820, 430);
    auto* layout = new QVBoxLayout(this);
    auto* rootLabel = new QLabel(QDir::toNativeSeparators(root_), this);
    rootLabel->setTextFormat(Qt::PlainText);
    rootLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(rootLabel);
    results_ = new QTreeWidget(this);
    results_->setRootIsDecorated(false);
    results_->setHeaderLabels({words("检查项", "Check"), words("文件位置", "Location"), words("结果", "Result")});
    results_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    layout->addWidget(results_);
    connect(results_, &QTreeWidget::itemActivated, this, [this, openSource](QTreeWidgetItem* row) {
      const auto path = row->data(1, Qt::UserRole).toString();
      const QFileInfo file(QDir(root_).filePath(path));
      if (file.suffix().compare("py", Qt::CaseInsensitive) == 0 && file.isFile() && insideProject(QDir(root_), file))
      {
        openSource(file.absoluteFilePath(), row->data(2, Qt::UserRole).toInt());
        accept();
      }
    });
    status_ = new QLabel(this);
    layout->addWidget(status_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    auto* copy = buttons->addButton(words("复制结果", "Copy results"), QDialogButtonBox::ActionRole);
    rerun_ = buttons->addButton(words("重新检查", "Check again"), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    connect(copy, &QPushButton::clicked, this, [this] {
      QStringList lines{root_};
      for (int i = 0; i < results_->topLevelItemCount(); ++i)
      {
        const auto* row = results_->topLevelItem(i);
        lines << QStringList{row->text(0), row->text(1), row->text(2)}.join('\t');
      }
      QApplication::clipboard()->setText(lines.join('\n'));
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(rerun_, &QPushButton::clicked, this, [this] { start(); });
    env_ = QProcessEnvironment::systemEnvironment();
    if (!pythonPath.isEmpty())
    {
      const auto previous = env_.value("PYTHONPATH");
      env_.insert("PYTHONPATH", previous.isEmpty() ? pythonPath : pythonPath + QDir::listSeparator() + previous);
    }
    env_.insert("PYTHONUTF8", "1");
    env_.insert("PYTHONIOENCODING", "utf-8");
    start();
  }

private:
  void start()
  {
    results_->clear();
    rerun_->setEnabled(false);
    pending_ = 1;
    status_->setText(words("正在检查已保存的工程文件…", "Checking saved project files…"));
    const QDir app(QCoreApplication::applicationDirPath());
    QString helper = app.absoluteFilePath("../visipilot/assets.py");
    if (!QFileInfo::exists(helper)) helper = app.absoluteFilePath("../py/visipilot/assets.py");
    launch(words("工程检查", "Project checks"), python_.isEmpty() ? QStringLiteral("python") : python_,
           {helper, root_, "--json"}, true);
  }

  void add(const QString& check, const QString& location, const QString& message)
  {
    auto* row = new QTreeWidgetItem(results_, {check, location, message});
    row->setToolTip(1, location);
    row->setToolTip(2, message);
  }

  void finishedOne()
  {
    if (--pending_ == 0)
    {
      status_->setText(words("检查完成", "Checks finished"));
      rerun_->setEnabled(true);
    }
  }

  void launch(const QString& label, const QString& program, const QStringList& args, bool assets)
  {
    auto* process = new QProcess(this);
    process->setWorkingDirectory(QCoreApplication::applicationDirPath());
    process->setProcessEnvironment(env_);
    connect(this, &QDialog::finished, process, [process] { process->kill(); });
    connect(process, &QProcess::errorOccurred, this, [this, process, label](QProcess::ProcessError error) {
      if (error == QProcess::FailedToStart)
      {
        add(label, {}, process->errorString());
        finishedOne();
        process->deleteLater();
      }
    });
    connect(process, &QProcess::finished, this, [this, process, label, assets](int code, QProcess::ExitStatus exitStatus) {
      const auto output = process->readAllStandardOutput();
      const auto errors = QString::fromUtf8(process->readAllStandardError()).trimmed();
      const auto parsed = QJsonDocument::fromJson(output);
      if (exitStatus == QProcess::CrashExit || !parsed.isObject())
        add(label, {}, errors.isEmpty() ? words("无法读取诊断输出", "Cannot read diagnostics") : errors);
      else
        report(label, parsed.object(), code, assets);
      finishedOne();
      process->deleteLater();
    });
    process->start(program, args);
  }

  void report(const QString& label, const QJsonObject& obj, int code, bool assets)
  {
    const int before = results_->topLevelItemCount();
    for (const auto& value : obj.value("diagnostics").toArray())
    {
      const auto item = value.toObject();
      QString location = item.value("file").toString();
      const int line = item.value("line").toInt();
      if (line > 0) location += ':' + QString::number(line);
      const int column = item.value("column").toInt();
      if (line > 0 && column > 0) location += ':' + QString::number(column);
      add(label, location, item.value("message").toString());
      auto* row = results_->topLevelItem(results_->topLevelItemCount() - 1);
      row->setData(1, Qt::UserRole, item.value("file").toString());
      row->setData(2, Qt::UserRole, line);
    }
    if (assets)
    {
      for (const auto& value : obj.value("unused").toArray())
        add(label, value.toString(), words("未发现静态引用", "No static reference found"));
    }
    if (before == results_->topLevelItemCount())
      add(label, {}, code == 0 ? words("通过", "Passed") : QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
  }

  QString root_;
  QString python_;
  QProcessEnvironment env_;
  QTreeWidget* results_;
  QLabel* status_;
  QPushButton* rerun_;
  int pending_ = 0;
};
}

void showProjectDiagnostics(QWidget* parent, const QString& projectRoot, const QString& python,
                            const QString& pythonPath,
                            const std::function<void(const QString&, int)>& openSource)
{
  (new ProjectDiagnostics(parent, projectRoot, python, pythonPath, openSource))->open();
}
}
