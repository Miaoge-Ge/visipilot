// Step 19 global hotkeys (Win32 RegisterHotKey).
//
// The IDE owns two system-wide hotkeys: screenshot (default Alt+Shift+2) and
// stop (default Alt+Shift+C). They are registered on the GUI thread with a NULL
// window handle, so WM_HOTKEY arrives as a thread message and is picked up by a
// QAbstractNativeEventFilter installed on QCoreApplication. Because RegisterHotKey
// is process-wide rather than window-wide, the hotkeys keep working while the IDE
// is in the background.
//
// Re-binding is transactional: a conflicting sequence is rejected and the
// previously registered sequence stays active, so a failed Preferences edit
// cannot leave the user without a working hotkey.
//
// Runtime fallback (Step 21): the shipped stop default Alt+Shift+C is a common
// collision. When the *default* stop sequence cannot be registered, the manager
// also tries Ctrl+Alt+Shift+F10 for the current session only (the preference is
// never rewritten) and reports the substitution in Chinese through the error
// text / registrationFailed signal. Screenshot conflicts are reported the same
// way, without an automatic fallback.

#pragma once

#include <QAbstractNativeEventFilter>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QString>

namespace visipilot::ide
{

enum class HotkeyAction
{
  Screenshot,
  Stop,
};

struct HotkeyFailure
{
  HotkeyAction action = HotkeyAction::Screenshot;
  QKeySequence requested;
  QString message;
};

class HotkeyManager final : public QObject, public QAbstractNativeEventFilter
{
  Q_OBJECT

public:
  explicit HotkeyManager(QObject* parent = nullptr);
  ~HotkeyManager() override;

  // Binds hotkeys/screenshot and hotkeys/stop from QSettings. On a conflict the
  // previous binding is kept; every failure is appended to failures (when given)
  // so the caller can show a status-bar message or a modal warning.
  bool applyConfiguredHotkeys(QList<HotkeyFailure>* failures = nullptr);

  // Registers one action. Returns false and fills errorMessage when another
  // process/action already owns the sequence; an existing binding of this
  // action is preserved in that case.
  bool registerHotkey(HotkeyAction action, const QKeySequence& sequence,
                      QString* errorMessage = nullptr);
  bool rebindHotkey(HotkeyAction action, const QKeySequence& sequence,
                    QString* errorMessage = nullptr);

  void unregisterHotkey(HotkeyAction action);
  // Central cleanup used by the destructor and application shutdown.
  void unregisterAll();

  bool isRegistered(HotkeyAction action) const;
  // Requested/configured sequence, even when the runtime fallback is active.
  QKeySequence sequence(HotkeyAction action) const;
  // Sequence actually registered: the runtime fallback when active, otherwise
  // the requested sequence. Status labels should use this one.
  QKeySequence effectiveSequence(HotkeyAction action) const;
  QString error(HotkeyAction action) const;
  // True when the default stop hotkey was temporarily replaced by
  // Ctrl+Alt+Shift+F10 for this session (never persisted).
  bool usesRuntimeFallback(HotkeyAction action) const;

  static QKeySequence defaultHotkey(HotkeyAction action);
  // Stored value from QSettings, falling back to defaultHotkey().
  static QKeySequence configuredHotkey(HotkeyAction action);
  // Test hook: WM_HOTKEY identifier used for an action.
  static int nativeIdForTest(HotkeyAction action);

  bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

signals:
  void screenshotRequested();
  void stopRequested();
  void registrationFailed(visipilot::ide::HotkeyAction action, const QString& message);

private:
  struct Entry
  {
    QKeySequence sequence;
    bool registered = false;
    unsigned int modifiers = 0;
    unsigned int virtualKey = 0;
    int id = 0;
    QString error;
    // Runtime-only substitution for the default stop hotkey.
    bool fallbackActive = false;
    QKeySequence fallbackSequence;
    // Short Chinese notice shown when the fallback is applied at startup.
    QString fallbackNotice;
  };

  Entry& entryFor(HotkeyAction action);
  const Entry& entryFor(HotkeyAction action) const;

  Entry screenshot_;
  Entry stop_;
  bool filterInstalled_ = false;
};

} // namespace visipilot::ide
