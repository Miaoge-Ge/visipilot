// Step 19 IDE-side application-window control.
//
// This is deliberately *not* the engine-side `App` class described in docs/07
// Step 19 (`CreateProcess`/`ShellExecuteW`, process handle lifetime, isRunning).
// The IDE only needs a lightweight dialog over windows that are already open:
// enumerate visible top-level windows, focus one and post WM_CLOSE. No visipilot
// API is added, nothing is linked from core/platform, and no process is started.
//
// Focus uses SetForegroundWindow first; when Windows denies the foreground
// change the dialog attaches its input thread to the foreground/target threads
// and retries, which is the standard AttachThreadInput fallback.

#pragma once

#include <QDialog>
#include <QList>
#include <QString>

class QLabel;
class QPushButton;
class QTableWidget;

namespace visipilot::ide
{

struct AppWindowEntry
{
  quintptr handle = 0;
  QString title;
  QString processName;
  unsigned long processId = 0;
};

// Visible top-level windows (IsWindowVisible + non-empty caption), sorted by
// title. Uses EnumWindows/GetWindowTextW; process names come from
// QueryFullProcessImageNameW and stay empty when Windows denies the query.
QList<AppWindowEntry> enumerateAppWindows();

bool activateAppWindow(quintptr handle);
bool closeAppWindow(quintptr handle);

class AppWindowDialog final : public QDialog
{
  Q_OBJECT

public:
  explicit AppWindowDialog(QWidget* parent = nullptr);

  int windowCount() const;
  QTableWidget* table() const;

public slots:
  void refresh();

private:
  void retranslateUi();
  void activateSelected();
  void closeSelected();
  void handleDoubleClick(int row, int column);
  quintptr selectedHandle() const;

  QTableWidget* table_ = nullptr;
  QPushButton* refreshButton_ = nullptr;
  QPushButton* activateButton_ = nullptr;
  QPushButton* closeButton_ = nullptr;
  QLabel* hint_ = nullptr;
  QList<AppWindowEntry> entries_;
};

} // namespace visipilot::ide
