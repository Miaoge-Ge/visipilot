// Preferences dialog and the QSettings keys shared with MainWindow.
//
// Settings live under HKCU\Software\VisiPilot\VisiPilot Native (organisation "VisiPilot",
// application "VisiPilot Native"), which is what a bare QSettings() resolves to
// once main() has set the application metadata.

#pragma once

#include <array>

#include <QDialog>
#include <QStringList>

#include "i18n.h"
#include "theme.h"

class QComboBox;
class QDialogButtonBox;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;

namespace visipilot::ide
{

namespace settings_key
{
inline constexpr char kTheme[] = "general/theme";
inline constexpr char kLanguage[] = "general/language";
inline constexpr char kPythonExecutable[] = "general/pythonExecutable";
inline constexpr char kPythonPath[] = "general/pythonPath";
inline constexpr char kTabWidth[] = "general/tabWidth";
inline constexpr char kApiStyle[] = "general/apiStyle";
inline constexpr char kFontSize[] = "general/fontSize";
inline constexpr char kHotkeyRun[] = "hotkeys/run";
inline constexpr char kHotkeyStop[] = "hotkeys/stop";
inline constexpr char kHotkeyScreenshot[] = "hotkeys/screenshot";
inline constexpr char kMouseMoveDelayMs[] = "timing/mouseMoveDelayMs";
inline constexpr char kMouseClickHoldMs[] = "timing/mouseClickHoldMs";
inline constexpr char kMouseDoubleClickIntervalMs[] = "timing/mouseDoubleClickIntervalMs";
inline constexpr char kMousePostClickDelayMs[] = "timing/mousePostClickDelayMs";
inline constexpr char kKeyPressDurationMs[] = "timing/keyPressDurationMs";
inline constexpr char kKeyIntervalMs[] = "timing/keyIntervalMs";
inline constexpr char kTextTypingIntervalMs[] = "timing/textTypingIntervalMs";
inline constexpr char kScrollDelayMs[] = "timing/scrollDelayMs";
inline constexpr char kRecentFiles[] = "recentFiles";
inline constexpr char kLastScriptDir[] = "lastScriptDir";
inline constexpr char kWindowGeometry[] = "ui/geometry";
inline constexpr char kWindowState[] = "ui/state";
} // namespace settings_key

namespace defaults
{
inline constexpr char kTheme[] = "dark";
inline constexpr char kLanguage[] = "zh_CN";
inline constexpr char kPythonExecutable[] = "python";
inline constexpr char kRunHotkey[] = "Ctrl+F5";
inline constexpr char kStopHotkey[] = "Alt+Shift+C";
inline constexpr char kScreenshotHotkey[] = "Alt+Shift+2";
inline constexpr int kTabWidth = 4;
inline constexpr char kApiStyle[] = "both";
inline constexpr int kFontSize = 10;

// 鼠标/键盘时序默认值，与 src/core/settings.h 的 Settings 默认值保持一致。
inline constexpr int kMouseMoveDelayMs = 250;
inline constexpr int kMouseClickHoldMs = 40;
inline constexpr int kMouseDoubleClickIntervalMs = 120;
inline constexpr int kMousePostClickDelayMs = 20;
inline constexpr int kKeyPressDurationMs = 30;
inline constexpr int kKeyIntervalMs = 20;
inline constexpr int kTextTypingIntervalMs = 10;
inline constexpr int kScrollDelayMs = 50;
} // namespace defaults

/// 偏好页里八个毫秒时序的值（结构体成员顺序与 Settings 的 *Ms 字段一致）。
struct InputTimingValues
{
  int mouse_move_delay_ms = defaults::kMouseMoveDelayMs;
  int mouse_click_hold_ms = defaults::kMouseClickHoldMs;
  int mouse_double_click_interval_ms = defaults::kMouseDoubleClickIntervalMs;
  int mouse_post_click_delay_ms = defaults::kMousePostClickDelayMs;
  int key_press_duration_ms = defaults::kKeyPressDurationMs;
  int key_interval_ms = defaults::kKeyIntervalMs;
  int text_typing_interval_ms = defaults::kTextTypingIntervalMs;
  int scroll_delay_ms = defaults::kScrollDelayMs;

  bool operator==(const InputTimingValues&) const = default;
};

// The eight timing values stored in QSettings (0..5000; missing keys use defaults).
InputTimingValues configuredInputTiming();

// Persist the eight values to QSettings and sync.
void saveInputTiming(const InputTimingValues& timing);

// Export the values as VISIPILOT_*_MS so the next ScriptRunner child (Python
// Runtime) picks them up without restarting the IDE.
void exportInputTimingEnvironment(const InputTimingValues& timing);

// Python used by ScriptRunner (stored value, VISIPILOT_PYTHON_EXE, then "python").
// Also refreshes the VISIPILOT_*_MS environment variables from QSettings: MainWindow
// calls this right before starting a ScriptRunner, so the child Python Runtime picks
// up the current mouse/keyboard timing without an IDE restart.
QString configuredPythonExecutable();

// Width of one Tab indent, in spaces (defaults::kTabWidth, clamped 1..16).
int configuredTabWidth();

// UI font point size (defaults::kFontSize, clamped 8..16).
int configuredFontSize();

// Python API naming surface: "native", "compat" or "both" (default both).
QString configuredApiStyle();
void exportApiStyleEnvironment(const QString& style);

// Folder containing the visipilot package + _visipilot.pyd. Stored value first, then
// VISIPILOT_PYTHONPATH, then an upward search from the IDE executable for
// <ancestor>/{,build/}mingw-debug/src/py.
QString configuredPythonPath();

class PreferencesDialog final : public QDialog
{
  Q_OBJECT

public:
  explicit PreferencesDialog(QWidget* parent = nullptr);

  QSpinBox* tabWidthSpin() const;

  /// 鼠标/键盘页的第 index 个 QSpinBox（0..7，顺序同 InputTimingValues）；越界返回 nullptr。
  QSpinBox* inputTimingSpin(int index) const;

  /// @brief 八个时序 SpinBox 的当前值（测试/诊断用）。
  InputTimingValues inputTiming() const;

signals:
  // Live preview while the dialog is open; MainWindow persists the values only
  // when the dialog is accepted, and restores the stored ones on cancel.
  void previewTheme(Theme theme);
  void previewLanguage(Lang language);

public slots:
  void accept() override;

private:
  void buildUi();
  QWidget* createGeneralTab();
  QWidget* createHotkeysTab();
  QWidget* createInputTimingTab();
  void loadSettings();
  void saveSettings();
  void retranslateUi();
  void retranslateCombo(QComboBox* combo, const QStringList& texts);
  void choosePythonExecutable();
  void choosePythonPath();

  QTabWidget* tabs_ = nullptr;
  QLabel* themeLabel_ = nullptr;
  QLabel* languageLabel_ = nullptr;
  QComboBox* themeCombo_ = nullptr;
  QComboBox* languageCombo_ = nullptr;
  QLabel* tabWidthLabel_ = nullptr;
  QSpinBox* tabWidthSpin_ = nullptr;
  QLabel* fontSizeLabel_ = nullptr;
  QSpinBox* fontSizeSpin_ = nullptr;
  QLabel* apiStyleLabel_ = nullptr;
  QComboBox* apiStyleCombo_ = nullptr;
  QLabel* pythonLabel_ = nullptr;
  QLineEdit* pythonExecutableEdit_ = nullptr;
  QPushButton* pythonBrowseButton_ = nullptr;
  QLabel* pythonPathLabel_ = nullptr;
  QLineEdit* pythonPathEdit_ = nullptr;
  QPushButton* pythonPathBrowseButton_ = nullptr;
  QLabel* pythonHint_ = nullptr;
  QLabel* runHotkeyLabel_ = nullptr;
  QLabel* stopHotkeyLabel_ = nullptr;
  QLabel* screenshotHotkeyLabel_ = nullptr;
  QKeySequenceEdit* runHotkeyEdit_ = nullptr;
  QKeySequenceEdit* stopHotkeyEdit_ = nullptr;
  QKeySequenceEdit* screenshotHotkeyEdit_ = nullptr;
  QLabel* hotkeyHint_ = nullptr;
  std::array<QLabel*, 8> inputTimingLabels_{};
  std::array<QSpinBox*, 8> inputTimingSpins_{};
  QLabel* inputTimingHint_ = nullptr;
  QDialogButtonBox* buttons_ = nullptr;
  bool loading_ = false;
};

} // namespace visipilot::ide
