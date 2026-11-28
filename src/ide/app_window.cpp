#include "app_window.h"

#include "i18n.h"

#include <QAbstractItemView>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariant>

#include <algorithm>
#include <iterator>
#include <string>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace visipilot::ide
{
namespace
{

#ifdef Q_OS_WIN
QString processNameFor(unsigned long processId)
{
  const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
  if (process == nullptr)
  {
    return {};
  }

  wchar_t path[32768] = {};
  DWORD length = static_cast<DWORD>(std::size(path));
  QString name;
  if (QueryFullProcessImageNameW(process, 0, path, &length) != FALSE)
  {
    name = QFileInfo(QString::fromWCharArray(path, static_cast<int>(length))).fileName();
  }
  CloseHandle(process);
  return name;
}

BOOL CALLBACK collectWindow(HWND window, LPARAM parameter)
{
  auto* entries = reinterpret_cast<QList<AppWindowEntry>*>(parameter);
  if (entries == nullptr || IsWindowVisible(window) == FALSE)
  {
    return TRUE;
  }

  const int length = GetWindowTextLengthW(window);
  if (length <= 0)
  {
    return TRUE;
  }

  std::wstring buffer(static_cast<size_t>(length) + 1, L'\0');
  const int copied = GetWindowTextW(window, buffer.data(), length + 1);
  const QString title = QString::fromWCharArray(buffer.data(), qMax(0, copied)).trimmed();
  if (title.isEmpty())
  {
    return TRUE;
  }

  unsigned long processId = 0;
  GetWindowThreadProcessId(window, &processId);

  AppWindowEntry entry;
  entry.handle = reinterpret_cast<quintptr>(window);
  entry.title = title;
  entry.processId = processId;
  entry.processName = processNameFor(processId);
  entries->append(entry);
  return TRUE;
}
#endif

} // namespace

QList<AppWindowEntry> enumerateAppWindows()
{
  QList<AppWindowEntry> entries;
#ifdef Q_OS_WIN
  EnumWindows(&collectWindow, reinterpret_cast<LPARAM>(&entries));
#endif
  std::sort(entries.begin(), entries.end(),
            [](const AppWindowEntry& left, const AppWindowEntry& right)
            { return left.title.localeAwareCompare(right.title) < 0; });
  return entries;
}

bool activateAppWindow(quintptr handle)
{
#ifdef Q_OS_WIN
  HWND window = reinterpret_cast<HWND>(handle);
  if (window == nullptr || IsWindow(window) == FALSE)
  {
    return false;
  }
  if (IsIconic(window) != FALSE)
  {
    ShowWindow(window, SW_RESTORE);
  }
  if (SetForegroundWindow(window) != FALSE)
  {
    return true;
  }

  // SetForegroundWindow fails when the caller does not own the foreground.
  // Attach to both the foreground and the target thread, then retry from the
  // resulting shared input queue (the classic Win32 fallback).
  const HWND foreground = GetForegroundWindow();
  const DWORD foregroundThread =
      foreground != nullptr ? GetWindowThreadProcessId(foreground, nullptr) : 0;
  const DWORD targetThread = GetWindowThreadProcessId(window, nullptr);
  const DWORD currentThread = GetCurrentThreadId();

  bool attachedForeground = false;
  bool attachedTarget = false;
  if (foregroundThread != 0 && foregroundThread != currentThread)
  {
    attachedForeground = AttachThreadInput(currentThread, foregroundThread, TRUE) != FALSE;
  }
  if (targetThread != 0 && targetThread != currentThread && targetThread != foregroundThread)
  {
    attachedTarget = AttachThreadInput(currentThread, targetThread, TRUE) != FALSE;
  }

  ShowWindow(window, SW_RESTORE);
  BringWindowToTop(window);
  SetForegroundWindow(window);
  SetFocus(window);

  if (attachedTarget)
  {
    AttachThreadInput(currentThread, targetThread, FALSE);
  }
  if (attachedForeground)
  {
    AttachThreadInput(currentThread, foregroundThread, FALSE);
  }
  return GetForegroundWindow() == window;
#else
  Q_UNUSED(handle);
  return false;
#endif
}

bool closeAppWindow(quintptr handle)
{
#ifdef Q_OS_WIN
  HWND window = reinterpret_cast<HWND>(handle);
  if (window == nullptr || IsWindow(window) == FALSE)
  {
    return false;
  }
  DWORD_PTR result = 0;
  const LRESULT sent =
      SendMessageTimeoutW(window, WM_CLOSE, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &result);
  return sent != 0;
#else
  Q_UNUSED(handle);
  return false;
#endif
}

AppWindowDialog::AppWindowDialog(QWidget* parent) : QDialog(parent)
{
  setObjectName(QStringLiteral("appWindowDialog"));
  setModal(true);
  setSizeGripEnabled(true);
  resize(760, 500);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(14, 14, 14, 12);
  layout->setSpacing(10);

  table_ = new QTableWidget(this);
  table_->setObjectName(QStringLiteral("appWindowTable"));
  table_->setColumnCount(2);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->setAlternatingRowColors(true);
  table_->verticalHeader()->setVisible(false);
  table_->horizontalHeader()->setStretchLastSection(false);
  table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  layout->addWidget(table_, 1);

  hint_ = new QLabel(this);
  hint_->setObjectName(QStringLiteral("hintLabel"));
  hint_->setWordWrap(true);
  layout->addWidget(hint_);

  auto* buttons = new QHBoxLayout;
  buttons->setSpacing(8);
  refreshButton_ = new QPushButton(this);
  activateButton_ = new QPushButton(this);
  closeButton_ = new QPushButton(this);
  buttons->addWidget(refreshButton_);
  buttons->addStretch(1);
  buttons->addWidget(activateButton_);
  buttons->addWidget(closeButton_);
  layout->addLayout(buttons);

  connect(refreshButton_, &QPushButton::clicked, this, &AppWindowDialog::refresh);
  connect(activateButton_, &QPushButton::clicked, this, &AppWindowDialog::activateSelected);
  connect(closeButton_, &QPushButton::clicked, this, &AppWindowDialog::closeSelected);
  connect(table_, &QTableWidget::cellDoubleClicked, this, &AppWindowDialog::handleDoubleClick);
  connect(&Translator::instance(), &Translator::languageChanged, this,
          &AppWindowDialog::retranslateUi);

  refresh();
  retranslateUi();
}

int AppWindowDialog::windowCount() const
{
  return table_ != nullptr ? table_->rowCount() : 0;
}

QTableWidget* AppWindowDialog::table() const
{
  return table_;
}

void AppWindowDialog::refresh()
{
  if (table_ == nullptr)
  {
    return;
  }
  entries_ = enumerateAppWindows();
  table_->setRowCount(0);
  for (const AppWindowEntry& entry : entries_)
  {
    const int row = table_->rowCount();
    table_->insertRow(row);

    auto* titleItem = new QTableWidgetItem(entry.title);
    titleItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.handle));
    titleItem->setToolTip(QStringLiteral("%1 (PID %2)").arg(entry.title).arg(entry.processId));
    table_->setItem(row, 0, titleItem);

    auto* processItem =
        new QTableWidgetItem(entry.processName.isEmpty() ? QStringLiteral("—") : entry.processName);
    processItem->setToolTip(entry.processName);
    table_->setItem(row, 1, processItem);
  }
  if (hint_ != nullptr)
  {
    hint_->setText(localized(Text::AppWindowHint).arg(windowCount()));
  }
}

void AppWindowDialog::retranslateUi()
{
  setWindowTitle(localized(Text::AppWindowTitle));
  table_->setHorizontalHeaderLabels(
      {localized(Text::AppWindowTitleColumn), localized(Text::AppWindowProcessColumn)});
  refreshButton_->setText(localized(Text::AppWindowRefresh));
  activateButton_->setText(localized(Text::AppWindowActivate));
  closeButton_->setText(localized(Text::AppWindowClose));
  hint_->setText(localized(Text::AppWindowHint).arg(windowCount()));
}

quintptr AppWindowDialog::selectedHandle() const
{
  if (table_ == nullptr)
  {
    return 0;
  }
  const int row = table_->currentRow();
  if (row < 0)
  {
    return 0;
  }
  const QTableWidgetItem* item = table_->item(row, 0);
  return item != nullptr ? static_cast<quintptr>(item->data(Qt::UserRole).toULongLong()) : 0;
}

void AppWindowDialog::activateSelected()
{
  const quintptr handle = selectedHandle();
  if (handle == 0)
  {
    return;
  }
  if (!activateAppWindow(handle))
  {
    const int row = table_->currentRow();
    const QString title =
        row >= 0 && table_->item(row, 0) != nullptr ? table_->item(row, 0)->text() : QString();
    QMessageBox::warning(this, localized(Text::ErrorTitle),
                         localized(Text::AppWindowFocusFailedFmt).arg(title));
  }
}

void AppWindowDialog::closeSelected()
{
  const quintptr handle = selectedHandle();
  if (handle == 0)
  {
    return;
  }
  if (!closeAppWindow(handle))
  {
    const int row = table_->currentRow();
    const QString title =
        row >= 0 && table_->item(row, 0) != nullptr ? table_->item(row, 0)->text() : QString();
    QMessageBox::warning(this, localized(Text::ErrorTitle),
                         localized(Text::AppWindowCloseFailedFmt).arg(title));
    return;
  }
  // The target may still be running its close handler; refresh after a short
  // delay so it usually disappears from the list without blocking the dialog.
  QTimer::singleShot(200, this, &AppWindowDialog::refresh);
}

void AppWindowDialog::handleDoubleClick(int row, int column)
{
  Q_UNUSED(column);
  if (row >= 0)
  {
    table_->setCurrentCell(row, 0);
  }
  activateSelected();
}

} // namespace visipilot::ide
