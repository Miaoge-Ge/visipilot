#include "hotkey.h"

#include "preferences.h"

#include <QCoreApplication>
#include <QDebug>
#include <QSettings>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

namespace visipilot::ide
{
namespace
{

#ifdef Q_OS_WIN
constexpr int kScreenshotId = 0x4F19;
constexpr int kStopId = 0x4F1A;
constexpr unsigned long kHotkeyAlreadyRegistered = 1409UL;
constexpr char kStopFallbackHotkey[] = "Ctrl+Alt+Shift+F10";

QString systemMessage(unsigned long code);

QString actionLabel(HotkeyAction action)
{
  return action == HotkeyAction::Stop ? QStringLiteral("停止脚本") : QStringLiteral("截图");
}

QString errorReason(unsigned long code)
{
  if (code == kHotkeyAlreadyRegistered)
  {
    return QStringLiteral("1409：已被其他程序占用");
  }
  const QString system = systemMessage(code);
  return system.isEmpty() ? QString::number(code) : QStringLiteral("%1：%2").arg(code).arg(system);
}

QString registrationFailureText(HotkeyAction action, const QKeySequence& sequence,
                                unsigned long code)
{
  return QStringLiteral("全局热键 %1：注册 %2 失败（%3）；可在偏好设置改绑")
      .arg(actionLabel(action), sequence.toString(QKeySequence::NativeText), errorReason(code));
}

QString fallbackNoticeText(HotkeyAction action, const QKeySequence& requested,
                           const QKeySequence& fallback, unsigned long code)
{
  return QStringLiteral("全局热键 %1：注册 %2 失败（%3），已临时改用 %4；可在偏好设置改绑")
      .arg(actionLabel(action), requested.toString(QKeySequence::NativeText), errorReason(code),
           fallback.toString(QKeySequence::NativeText));
}

QString fallbackFailureText(HotkeyAction action, const QKeySequence& requested,
                            const QKeySequence& fallback, unsigned long code,
                            unsigned long fallbackCode)
{
  return QStringLiteral(
             "全局热键 %1：注册 %2 失败（%3），备用热键 %4 也注册失败（%5）；可在偏好设置改绑")
      .arg(actionLabel(action), requested.toString(QKeySequence::NativeText), errorReason(code),
           fallback.toString(QKeySequence::NativeText), errorReason(fallbackCode));
}

QKeySequence stopFallbackSequence()
{
  return QKeySequence(QString::fromLatin1(kStopFallbackHotkey), QKeySequence::PortableText);
}

QString systemMessage(unsigned long code)
{
  wchar_t* buffer = nullptr;
  const unsigned long length = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
  QString message;
  if (length != 0 && buffer != nullptr)
  {
    message = QString::fromWCharArray(buffer, static_cast<int>(length)).trimmed();
  }
  if (buffer != nullptr)
  {
    LocalFree(buffer);
  }
  return message;
}

unsigned int virtualKeyFor(Qt::Key key)
{
  if (key >= Qt::Key_A && key <= Qt::Key_Z)
  {
    return static_cast<unsigned int>('A' + (key - Qt::Key_A));
  }
  if (key >= Qt::Key_0 && key <= Qt::Key_9)
  {
    return static_cast<unsigned int>('0' + (key - Qt::Key_0));
  }
  if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
  {
    return static_cast<unsigned int>(VK_F1 + (key - Qt::Key_F1));
  }

  switch (key)
  {
  case Qt::Key_Space:
    return VK_SPACE;
  case Qt::Key_Tab:
    return VK_TAB;
  case Qt::Key_Backspace:
    return VK_BACK;
  case Qt::Key_Return:
  case Qt::Key_Enter:
    return VK_RETURN;
  case Qt::Key_Escape:
    return VK_ESCAPE;
  case Qt::Key_Insert:
    return VK_INSERT;
  case Qt::Key_Delete:
    return VK_DELETE;
  case Qt::Key_Home:
    return VK_HOME;
  case Qt::Key_End:
    return VK_END;
  case Qt::Key_PageUp:
    return VK_PRIOR;
  case Qt::Key_PageDown:
    return VK_NEXT;
  case Qt::Key_Left:
    return VK_LEFT;
  case Qt::Key_Right:
    return VK_RIGHT;
  case Qt::Key_Up:
    return VK_UP;
  case Qt::Key_Down:
    return VK_DOWN;
  case Qt::Key_Print:
    return VK_SNAPSHOT;
  case Qt::Key_Pause:
    return VK_PAUSE;
  case Qt::Key_CapsLock:
    return VK_CAPITAL;
  case Qt::Key_NumLock:
    return VK_NUMLOCK;
  case Qt::Key_ScrollLock:
    return VK_SCROLL;
  case Qt::Key_Minus:
  case Qt::Key_Underscore:
    return VK_OEM_MINUS;
  case Qt::Key_Equal:
  case Qt::Key_Plus:
    return VK_OEM_PLUS;
  case Qt::Key_Comma:
    return VK_OEM_COMMA;
  case Qt::Key_Period:
    return VK_OEM_PERIOD;
  case Qt::Key_Slash:
    return VK_OEM_2;
  case Qt::Key_Backslash:
    return VK_OEM_5;
  case Qt::Key_Semicolon:
    return VK_OEM_1;
  case Qt::Key_Apostrophe:
    return VK_OEM_7;
  case Qt::Key_BracketLeft:
    return VK_OEM_4;
  case Qt::Key_BracketRight:
    return VK_OEM_6;
  case Qt::Key_QuoteLeft:
    return VK_OEM_3;
  default:
    return 0;
  }
}

bool toWin32(const QKeySequence& sequence, unsigned int* modifiers, unsigned int* virtualKey,
             QString* errorMessage)
{
  const auto fail = [errorMessage](const QString& message)
  {
    if (errorMessage != nullptr)
    {
      *errorMessage = message;
    }
    return false;
  };

  if (sequence.isEmpty() || sequence.count() != 1)
  {
    return fail(QStringLiteral("A global hotkey must be one key combination."));
  }

  const QKeyCombination combination = sequence[0];
  unsigned int winModifiers = 0;
  const Qt::KeyboardModifiers qtModifiers = combination.keyboardModifiers();
  if (qtModifiers.testFlag(Qt::ControlModifier))
  {
    winModifiers |= MOD_CONTROL;
  }
  if (qtModifiers.testFlag(Qt::AltModifier))
  {
    winModifiers |= MOD_ALT;
  }
  if (qtModifiers.testFlag(Qt::ShiftModifier))
  {
    winModifiers |= MOD_SHIFT;
  }
  if (qtModifiers.testFlag(Qt::MetaModifier))
  {
    winModifiers |= MOD_WIN;
  }

  const unsigned int key = virtualKeyFor(combination.key());
  if (key == 0)
  {
    return fail(QStringLiteral("Unsupported key for a global hotkey: %1")
                    .arg(sequence.toString(QKeySequence::NativeText)));
  }

  *modifiers = winModifiers;
  *virtualKey = key;
  return true;
}
#endif

} // namespace

HotkeyManager::HotkeyManager(QObject* parent) : QObject(parent)
{
#ifdef Q_OS_WIN
  screenshot_.id = kScreenshotId;
  stop_.id = kStopId;
#else
  screenshot_.id = 0x4F19;
  stop_.id = 0x4F1A;
#endif

  if (QCoreApplication* app = QCoreApplication::instance())
  {
    app->installNativeEventFilter(this);
    filterInstalled_ = true;
  }
}

HotkeyManager::~HotkeyManager()
{
  unregisterAll();
  if (filterInstalled_)
  {
    if (QCoreApplication* app = QCoreApplication::instance())
    {
      app->removeNativeEventFilter(this);
    }
    filterInstalled_ = false;
  }
}

HotkeyManager::Entry& HotkeyManager::entryFor(HotkeyAction action)
{
  return action == HotkeyAction::Screenshot ? screenshot_ : stop_;
}

const HotkeyManager::Entry& HotkeyManager::entryFor(HotkeyAction action) const
{
  return action == HotkeyAction::Screenshot ? screenshot_ : stop_;
}

QKeySequence HotkeyManager::defaultHotkey(HotkeyAction action)
{
  return action == HotkeyAction::Screenshot
             ? QKeySequence(QString::fromLatin1(defaults::kScreenshotHotkey),
                            QKeySequence::PortableText)
             : QKeySequence(QString::fromLatin1(defaults::kStopHotkey), QKeySequence::PortableText);
}

QKeySequence HotkeyManager::configuredHotkey(HotkeyAction action)
{
  const char* key = action == HotkeyAction::Screenshot ? settings_key::kHotkeyScreenshot
                                                       : settings_key::kHotkeyStop;
  const char* fallback =
      action == HotkeyAction::Screenshot ? defaults::kScreenshotHotkey : defaults::kStopHotkey;
  QSettings settings;
  return QKeySequence(
      settings.value(QString::fromLatin1(key), QString::fromLatin1(fallback)).toString(),
      QKeySequence::PortableText);
}

int HotkeyManager::nativeIdForTest(HotkeyAction action)
{
#ifdef Q_OS_WIN
  return action == HotkeyAction::Screenshot ? kScreenshotId : kStopId;
#else
  return action == HotkeyAction::Screenshot ? 0x4F19 : 0x4F1A;
#endif
}

bool HotkeyManager::applyConfiguredHotkeys(QList<HotkeyFailure>* failures)
{
  bool allRegistered = true;
  for (const HotkeyAction action : {HotkeyAction::Screenshot, HotkeyAction::Stop})
  {
    const bool wasRegistered = entryFor(action).registered;
    const QKeySequence sequence = configuredHotkey(action);
    QString message;
    if (!rebindHotkey(action, sequence, &message))
    {
      allRegistered = false;
      if (failures != nullptr)
      {
        HotkeyFailure failure;
        failure.action = action;
        failure.requested = sequence;
        failure.message = message;
        failures->append(failure);
      }
      continue;
    }

    // The default stop hotkey may have been replaced by the runtime fallback.
    // The binding is usable, but the caller still needs a Chinese notice so it
    // can show "已临时改用 Ctrl+Alt+Shift+F10" in the status bar / console.
    if (!wasRegistered && entryFor(action).fallbackActive && failures != nullptr)
    {
      HotkeyFailure failure;
      failure.action = action;
      failure.requested = sequence;
      failure.message = entryFor(action).fallbackNotice;
      failures->append(failure);
    }
  }
  return allRegistered;
}

bool HotkeyManager::registerHotkey(HotkeyAction action, const QKeySequence& sequence,
                                   QString* errorMessage)
{
  Entry& entry = entryFor(action);
  if (entry.registered)
  {
    return rebindHotkey(action, sequence, errorMessage);
  }

  if (errorMessage != nullptr)
  {
    errorMessage->clear();
  }

#ifdef Q_OS_WIN
  unsigned int modifiers = 0;
  unsigned int virtualKey = 0;
  QString parseError;
  if (!toWin32(sequence, &modifiers, &virtualKey, &parseError))
  {
    entry.sequence = sequence;
    entry.registered = false;
    entry.modifiers = 0;
    entry.virtualKey = 0;
    entry.error = parseError;
    if (errorMessage != nullptr)
    {
      *errorMessage = parseError;
    }
    emit registrationFailed(action, parseError);
    return false;
  }

  const unsigned int effectiveModifiers = modifiers | MOD_NOREPEAT;
  if (RegisterHotKey(nullptr, entry.id, effectiveModifiers, virtualKey) != FALSE)
  {
    entry.sequence = sequence;
    entry.registered = true;
    entry.modifiers = effectiveModifiers;
    entry.virtualKey = virtualKey;
    entry.error.clear();
    entry.fallbackActive = false;
    entry.fallbackSequence = QKeySequence();
    entry.fallbackNotice.clear();
    return true;
  }

  const QKeySequence requested = sequence;
  const unsigned long code = GetLastError();

  // Runtime-only fallback for the shipped stop default. Alt+Shift+C is a common
  // collision (1409); try Ctrl+Alt+Shift+F10 for this session without touching
  // the stored preference. The requested sequence is kept in Entry::sequence so
  // the Preferences dialog still edits the documented default; the effective
  // binding and its Chinese notice are exposed through error()/the signal.
  if (action == HotkeyAction::Stop && requested == defaultHotkey(HotkeyAction::Stop))
  {
    const QKeySequence fallback = stopFallbackSequence();
    unsigned int fallbackModifiers = 0;
    unsigned int fallbackKey = 0;
    QString fallbackParseError;
    if (toWin32(fallback, &fallbackModifiers, &fallbackKey, &fallbackParseError))
    {
      const unsigned int effectiveFallbackModifiers = fallbackModifiers | MOD_NOREPEAT;
      if (RegisterHotKey(nullptr, entry.id, effectiveFallbackModifiers, fallbackKey) != FALSE)
      {
        const QString message = fallbackNoticeText(action, requested, fallback, code);
        entry.sequence = requested;
        entry.registered = true;
        entry.modifiers = effectiveFallbackModifiers;
        entry.virtualKey = fallbackKey;
        entry.fallbackActive = true;
        entry.fallbackSequence = fallback;
        entry.error = message;
        entry.fallbackNotice =
            QStringLiteral("%1 失败（%2），已临时改用 %3；可在偏好设置改绑")
                .arg(requested.toString(QKeySequence::NativeText), errorReason(code),
                     fallback.toString(QKeySequence::NativeText));
        if (errorMessage != nullptr)
        {
          *errorMessage = message;
        }
        qWarning("visipilot-ide: %s", qUtf8Printable(message));
        emit registrationFailed(action, message);
        return true;
      }

      const unsigned long fallbackCode = GetLastError();
      const QString message = fallbackFailureText(action, requested, fallback, code, fallbackCode);
      entry.sequence = requested;
      entry.registered = false;
      entry.modifiers = 0;
      entry.virtualKey = 0;
      entry.fallbackActive = false;
      entry.fallbackSequence = QKeySequence();
      entry.fallbackNotice.clear();
      entry.error = message;
      if (errorMessage != nullptr)
      {
        *errorMessage = message;
      }
      qWarning("visipilot-ide: %s", qUtf8Printable(message));
      emit registrationFailed(action, message);
      return false;
    }
  }

  const QString message = registrationFailureText(action, requested, code);
  entry.sequence = requested;
  entry.registered = false;
  entry.modifiers = 0;
  entry.virtualKey = 0;
  entry.fallbackActive = false;
  entry.fallbackSequence = QKeySequence();
  entry.fallbackNotice.clear();
  entry.error = message;
  if (errorMessage != nullptr)
  {
    *errorMessage = message;
  }
  qWarning("visipilot-ide: %s", qUtf8Printable(message));
  emit registrationFailed(action, message);
  return false;
#else
  Q_UNUSED(sequence);
  const QString message = QStringLiteral("Global hotkeys are only supported on Windows.");
  entry.error = message;
  if (errorMessage != nullptr)
  {
    *errorMessage = message;
  }
  emit registrationFailed(action, message);
  return false;
#endif
}

bool HotkeyManager::rebindHotkey(HotkeyAction action, const QKeySequence& sequence,
                                 QString* errorMessage)
{
  Entry& entry = entryFor(action);
  if (!entry.registered)
  {
    return registerHotkey(action, sequence, errorMessage);
  }
  if (entry.sequence == sequence)
  {
    if (errorMessage != nullptr)
    {
      errorMessage->clear();
    }
    return true;
  }

#ifdef Q_OS_WIN
  Entry previous = entry;
  unsigned int modifiers = 0;
  unsigned int virtualKey = 0;
  QString parseError;
  if (!toWin32(sequence, &modifiers, &virtualKey, &parseError))
  {
    entry.error = parseError;
    if (errorMessage != nullptr)
    {
      *errorMessage = parseError;
    }
    emit registrationFailed(action, parseError);
    return false;
  }

  // Windows has no atomic "replace" call: free the old id first, then try the
  // new sequence. If the new sequence conflicts, re-register the old one so the
  // user keeps a working hotkey and the stored preference can be rolled back.
  UnregisterHotKey(nullptr, previous.id);
  entry.registered = false;

  const unsigned int effectiveModifiers = modifiers | MOD_NOREPEAT;
  if (RegisterHotKey(nullptr, entry.id, effectiveModifiers, virtualKey) != FALSE)
  {
    entry.sequence = sequence;
    entry.registered = true;
    entry.modifiers = effectiveModifiers;
    entry.virtualKey = virtualKey;
    entry.error.clear();
    entry.fallbackActive = false;
    entry.fallbackSequence = QKeySequence();
    entry.fallbackNotice.clear();
    return true;
  }

  const unsigned long code = GetLastError();
  const QString message = registrationFailureText(action, sequence, code);

  if (RegisterHotKey(nullptr, previous.id, previous.modifiers, previous.virtualKey) != FALSE)
  {
    entry = previous;
    entry.error = message;
  }
  else
  {
    const unsigned long restoreCode = GetLastError();
    entry = previous;
    entry.registered = false;
    entry.error = message + QStringLiteral("；恢复原热键 %1 失败（%2）")
                                .arg(previous.sequence.toString(QKeySequence::NativeText),
                                     errorReason(restoreCode));
  }

  if (errorMessage != nullptr)
  {
    *errorMessage = entry.error;
  }
  qWarning("visipilot-ide: %s", qUtf8Printable(entry.error));
  emit registrationFailed(action, entry.error);
  return false;
#else
  Q_UNUSED(sequence);
  const QString message = QStringLiteral("Global hotkeys are only supported on Windows.");
  entry.error = message;
  if (errorMessage != nullptr)
  {
    *errorMessage = message;
  }
  emit registrationFailed(action, message);
  return false;
#endif
}

void HotkeyManager::unregisterHotkey(HotkeyAction action)
{
  Entry& entry = entryFor(action);
#ifdef Q_OS_WIN
  if (entry.registered)
  {
    UnregisterHotKey(nullptr, entry.id);
  }
#endif
  entry.registered = false;
  entry.modifiers = 0;
  entry.virtualKey = 0;
  entry.error.clear();
  entry.fallbackActive = false;
  entry.fallbackSequence = QKeySequence();
  entry.fallbackNotice.clear();
}

void HotkeyManager::unregisterAll()
{
  unregisterHotkey(HotkeyAction::Screenshot);
  unregisterHotkey(HotkeyAction::Stop);
}

bool HotkeyManager::isRegistered(HotkeyAction action) const
{
  return entryFor(action).registered;
}

QKeySequence HotkeyManager::sequence(HotkeyAction action) const
{
  return entryFor(action).sequence;
}

QKeySequence HotkeyManager::effectiveSequence(HotkeyAction action) const
{
  const Entry& entry = entryFor(action);
  return entry.fallbackActive ? entry.fallbackSequence : entry.sequence;
}

QString HotkeyManager::error(HotkeyAction action) const
{
  return entryFor(action).error;
}

bool HotkeyManager::usesRuntimeFallback(HotkeyAction action) const
{
  return entryFor(action).fallbackActive;
}

bool HotkeyManager::nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result)
{
  Q_UNUSED(result);
#ifdef Q_OS_WIN
  if (eventType != QByteArrayLiteral("windows_generic_MSG") &&
      eventType != QByteArrayLiteral("windows_dispatcher_MSG"))
  {
    return false;
  }
  auto* msg = static_cast<MSG*>(message);
  if (msg == nullptr || msg->message != WM_HOTKEY)
  {
    return false;
  }
  if (screenshot_.registered && msg->wParam == static_cast<WPARAM>(screenshot_.id))
  {
    emit screenshotRequested();
    return true;
  }
  if (stop_.registered && msg->wParam == static_cast<WPARAM>(stop_.id))
  {
    emit stopRequested();
    return true;
  }
#else
  Q_UNUSED(eventType);
  Q_UNUSED(message);
#endif
  return false;
}

} // namespace visipilot::ide
