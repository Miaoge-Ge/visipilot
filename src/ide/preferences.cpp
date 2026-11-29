#include "preferences.h"

#include <cstddef>

#include <QByteArray>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

namespace visipilot::ide
{

namespace
{

bool looksLikeBindingsDirectory(const QString& directory)
{
  const QDir dir(directory);
  if (!QFileInfo(dir.filePath(QStringLiteral("visipilot/runner.py"))).isFile())
  {
    return false;
  }
  return !dir.entryList({QStringLiteral("_visipilot*.pyd")}, QDir::Files).isEmpty();
}

/// 一个鼠标/键盘时序设置项：QSettings 键、结构体字段、i18n 文案、控件名、环境变量。
struct TimingUiEntry
{
  const char* key;
  int InputTimingValues::* member;
  Text label;
  const char* objectName;
  const char* environment;
};

constexpr TimingUiEntry kTimingUiEntries[] = {
    {settings_key::kMouseMoveDelayMs, &InputTimingValues::mouse_move_delay_ms,
     Text::PrefsMouseMoveDelay, "mouseMoveDelaySpin", "VISIPILOT_MOUSE_MOVE_DELAY_MS"},
    {settings_key::kMouseClickHoldMs, &InputTimingValues::mouse_click_hold_ms,
     Text::PrefsMouseClickHold, "mouseClickHoldSpin", "VISIPILOT_MOUSE_CLICK_HOLD_MS"},
    {settings_key::kMouseDoubleClickIntervalMs,
     &InputTimingValues::mouse_double_click_interval_ms,
     Text::PrefsMouseDoubleClickInterval, "mouseDoubleClickIntervalSpin",
     "VISIPILOT_MOUSE_DOUBLE_CLICK_INTERVAL_MS"},
    {settings_key::kMousePostClickDelayMs, &InputTimingValues::mouse_post_click_delay_ms,
     Text::PrefsMousePostClickDelay, "mousePostClickDelaySpin",
     "VISIPILOT_MOUSE_POST_CLICK_DELAY_MS"},
    {settings_key::kKeyPressDurationMs, &InputTimingValues::key_press_duration_ms,
     Text::PrefsKeyPressDuration, "keyPressDurationSpin", "VISIPILOT_KEY_PRESS_DURATION_MS"},
    {settings_key::kKeyIntervalMs, &InputTimingValues::key_interval_ms, Text::PrefsKeyInterval,
     "keyIntervalSpin", "VISIPILOT_KEY_INTERVAL_MS"},
    {settings_key::kTextTypingIntervalMs, &InputTimingValues::text_typing_interval_ms,
     Text::PrefsTextTypingInterval, "textTypingIntervalSpin",
     "VISIPILOT_TEXT_TYPING_INTERVAL_MS"},
    {settings_key::kScrollDelayMs, &InputTimingValues::scroll_delay_ms, Text::PrefsScrollDelay,
     "scrollDelaySpin", "VISIPILOT_SCROLL_DELAY_MS"},
};

/// 默认值表（与 kTimingUiEntries 的字段一一对应）。
constexpr InputTimingValues kTimingDefaults{};

/// 合法区间；越界的存储值按边界钳制（与 settings.json 的 clamp 策略一致）。
constexpr int kMinTimingMs = 0;
constexpr int kMaxTimingMs = 5000;

QString detectPythonPath()
{
  const QString fromEnvironment = qEnvironmentVariable("VISIPILOT_PYTHONPATH").trimmed();
  if (!fromEnvironment.isEmpty())
  {
    return QDir::cleanPath(fromEnvironment);
  }

  // The IDE runs from build/<step>/src/ide, so the built bindings usually sit a
  // few levels up at build/mingw-debug/src/py. Search both shapes from every
  // ancestor before giving up; an installed layout can point at it explicitly.
  QDir directory(QCoreApplication::applicationDirPath());
  for (int depth = 0; depth < 7; ++depth)
  {
    const QStringList candidates = {
        directory.filePath(QStringLiteral("mingw1310-debug/src/py")),
        directory.filePath(QStringLiteral("build/mingw1310-debug/src/py")),
        directory.filePath(QStringLiteral("mingw1310-release/src/py")),
        directory.filePath(QStringLiteral("build/mingw1310-release/src/py")),
        directory.filePath(QStringLiteral("mingw-debug/src/py")),
        directory.filePath(QStringLiteral("build/mingw-debug/src/py")),
        directory.filePath(QStringLiteral("src/py")),
        // Portable release layout: visipilot/, sikuli.py and _visipilot.pyd sit at
        // the package root (bin/visipilot-ide.exe -> ..), with older packages
        // keeping them under python/.
        directory.filePath(QStringLiteral("..")),
        directory.filePath(QStringLiteral(".")),
        directory.filePath(QStringLiteral("python")),
        directory.filePath(QStringLiteral("../python")),
    };
    for (const QString& candidate : candidates)
    {
      if (looksLikeBindingsDirectory(candidate))
      {
        return QDir::cleanPath(QDir(candidate).absolutePath());
      }
    }
    if (!directory.cdUp())
    {
      break;
    }
  }
  return {};
}

} // namespace

QString configuredApiStyle()
{
  QSettings settings;
  const QString stored =
      settings.value(QString::fromLatin1(settings_key::kApiStyle),
                     QString::fromLatin1(defaults::kApiStyle))
          .toString()
          .trimmed()
          .toLower();
  if (stored == QStringLiteral("native") || stored == QStringLiteral("compat") ||
      stored == QStringLiteral("both"))
  {
    return stored;
  }
  return QString::fromLatin1(defaults::kApiStyle);
}

void exportApiStyleEnvironment(const QString& style)
{
  qputenv("VISIPILOT_API", style.toUtf8());
}

QString configuredPythonExecutable()
{
  QSettings settings;
  const QString stored =
      settings.value(QString::fromLatin1(settings_key::kPythonExecutable)).toString().trimmed();

  // MainWindow 在每次启动 ScriptRunner 之前都会调用本函数：顺便把鼠标/键盘时序
  // 导出成 VISIPILOT_*_MS，让子进程的 Python Runtime 在 initialize() 时读到最新
  // 偏好（包括上一次 IDE 会话保存的值）。值来自 QSettings，不依赖对话框是否打开。
  exportInputTimingEnvironment(configuredInputTiming());
  // 脚本运行时选择 Python 命名面（native/compat/both），同样来自 QSettings。
  exportApiStyleEnvironment(configuredApiStyle());

  if (!stored.isEmpty())
  {
    return stored;
  }
  const QString fromEnvironment = qEnvironmentVariable("VISIPILOT_PYTHON_EXE").trimmed();
  return fromEnvironment.isEmpty() ? QString::fromLatin1(defaults::kPythonExecutable)
                                   : fromEnvironment;
}

QString configuredPythonPath()
{
  QSettings settings;
  const QString stored =
      settings.value(QString::fromLatin1(settings_key::kPythonPath)).toString().trimmed();
  // A path saved by an older build/toolchain may not contain the VisiPilot
  // bindings. Ignore it and auto-detect rather than launching Python with a
  // stale PYTHONPATH.
  if (!stored.isEmpty() && looksLikeBindingsDirectory(stored))
  {
    return stored;
  }
  return detectPythonPath();
}

int configuredTabWidth()
{
  QSettings settings;
  const int stored =
      settings.value(QString::fromLatin1(settings_key::kTabWidth), defaults::kTabWidth).toInt();
  return qBound(1, stored, 16);
}

int configuredFontSize()
{
  QSettings settings;
  const int stored =
      settings.value(QString::fromLatin1(settings_key::kFontSize), defaults::kFontSize).toInt();
  return qBound(8, stored, 16);
}

InputTimingValues configuredInputTiming()
{
  QSettings settings;
  InputTimingValues values;
  for (const TimingUiEntry& entry : kTimingUiEntries)
  {
    const int fallback = kTimingDefaults.*(entry.member);
    const int stored =
        settings.value(QString::fromLatin1(entry.key), fallback).toInt();
    values.*(entry.member) = qBound(kMinTimingMs, stored, kMaxTimingMs);
  }
  return values;
}

void saveInputTiming(const InputTimingValues& timing)
{
  QSettings settings;
  for (const TimingUiEntry& entry : kTimingUiEntries)
  {
    settings.setValue(QString::fromLatin1(entry.key), timing.*(entry.member));
  }
  settings.sync();
}

void exportInputTimingEnvironment(const InputTimingValues& timing)
{
  // ScriptRunner 启动的子进程继承 IDE 的环境变量；Python Runtime 在 initialize()
  // 里读取这些值并覆盖 settings.json，因此偏好改完后的下一次运行立即生效。
  for (const TimingUiEntry& entry : kTimingUiEntries)
  {
    qputenv(entry.environment, QByteArray::number(timing.*(entry.member)));
  }
}

PreferencesDialog::PreferencesDialog(QWidget* parent) : QDialog(parent)
{
  setObjectName(QStringLiteral("preferencesDialog"));
  setModal(true);
  setSizeGripEnabled(false);
  resize(760, 620);

  buildUi();
  loadSettings();
  retranslateUi();

  connect(&Translator::instance(), &Translator::languageChanged, this,
          &PreferencesDialog::retranslateUi);
}

QSpinBox* PreferencesDialog::tabWidthSpin() const
{
  return tabWidthSpin_;
}

QSpinBox* PreferencesDialog::inputTimingSpin(int index) const
{
  if (index < 0 || index >= static_cast<int>(inputTimingSpins_.size()))
  {
    return nullptr;
  }
  return inputTimingSpins_[static_cast<std::size_t>(index)];
}

InputTimingValues PreferencesDialog::inputTiming() const
{
  InputTimingValues values;
  for (std::size_t index = 0; index < inputTimingSpins_.size(); ++index)
  {
    values.*(kTimingUiEntries[index].member) = inputTimingSpins_[index]->value();
  }
  return values;
}

void PreferencesDialog::buildUi()
{
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(18, 18, 18, 14);
  layout->setSpacing(14);

  tabs_ = new QTabWidget(this);
  tabs_->setObjectName(QStringLiteral("preferencesTabs"));
  tabs_->setAccessibleName(QStringLiteral("Preferences sections"));
  tabs_->addTab(createGeneralTab(), QString());
  tabs_->addTab(createHotkeysTab(), QString());
  tabs_->addTab(createInputTimingTab(), QString());
  layout->addWidget(tabs_, 1);

  buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  connect(buttons_, &QDialogButtonBox::accepted, this, &PreferencesDialog::accept);
  connect(buttons_, &QDialogButtonBox::rejected, this, &PreferencesDialog::reject);
  layout->addWidget(buttons_);

  connect(themeCombo_, &QComboBox::currentIndexChanged, this,
          [this](int index)
          {
            if (!loading_)
            {
              emit previewTheme(index == 1 ? Theme::Light : Theme::Dark);
            }
          });
  connect(languageCombo_, &QComboBox::currentIndexChanged, this,
          [this](int index)
          {
            if (!loading_)
            {
              emit previewLanguage(index == 1 ? Lang::English : Lang::Chinese);
            }
          });
}

QWidget* PreferencesDialog::createGeneralTab()
{
  auto* page = new QWidget(this);
  auto* pageLayout = new QVBoxLayout(page);
  pageLayout->setContentsMargins(16, 16, 16, 12);
  pageLayout->setSpacing(10);

  auto* form = new QFormLayout;
  form->setSpacing(12);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

  themeLabel_ = new QLabel(page);
  themeCombo_ = new QComboBox(page);
  themeCombo_->addItem(QString());
  themeCombo_->addItem(QString());
  form->addRow(themeLabel_, themeCombo_);

  languageLabel_ = new QLabel(page);
  languageCombo_ = new QComboBox(page);
  languageCombo_->addItem(QString());
  languageCombo_->addItem(QString());
  form->addRow(languageLabel_, languageCombo_);

  tabWidthLabel_ = new QLabel(page);
  tabWidthSpin_ = new QSpinBox(page);
  tabWidthSpin_->setRange(1, 16);
  tabWidthSpin_->setValue(defaults::kTabWidth);
  form->addRow(tabWidthLabel_, tabWidthSpin_);

  fontSizeLabel_ = new QLabel(page);
  fontSizeSpin_ = new QSpinBox(page);
  fontSizeSpin_->setObjectName(QStringLiteral("fontSizeSpin"));
  fontSizeSpin_->setRange(8, 16);
  fontSizeSpin_->setSuffix(QStringLiteral(" pt"));
  fontSizeSpin_->setValue(defaults::kFontSize);
  form->addRow(fontSizeLabel_, fontSizeSpin_);

  apiStyleLabel_ = new QLabel(page);
  apiStyleCombo_ = new QComboBox(page);
  apiStyleCombo_->setObjectName(QStringLiteral("apiStyleCombo"));
  apiStyleCombo_->addItem(QString(), QStringLiteral("native"));
  apiStyleCombo_->addItem(QString(), QStringLiteral("compat"));
  apiStyleCombo_->addItem(QString(), QStringLiteral("both"));
  form->addRow(apiStyleLabel_, apiStyleCombo_);

  pythonLabel_ = new QLabel(page);
  auto* pythonRow = new QWidget(page);
  auto* pythonLayout = new QHBoxLayout(pythonRow);
  pythonLayout->setContentsMargins(0, 0, 0, 0);
  pythonLayout->setSpacing(8);
  pythonExecutableEdit_ = new QLineEdit(pythonRow);
  pythonBrowseButton_ = new QPushButton(pythonRow);
  pythonLayout->addWidget(pythonExecutableEdit_, 1);
  pythonLayout->addWidget(pythonBrowseButton_);
  form->addRow(pythonLabel_, pythonRow);

  pythonPathLabel_ = new QLabel(page);
  auto* pythonPathRow = new QWidget(page);
  auto* pythonPathLayout = new QHBoxLayout(pythonPathRow);
  pythonPathLayout->setContentsMargins(0, 0, 0, 0);
  pythonPathLayout->setSpacing(8);
  pythonPathEdit_ = new QLineEdit(pythonPathRow);
  pythonPathBrowseButton_ = new QPushButton(pythonPathRow);
  pythonPathLayout->addWidget(pythonPathEdit_, 1);
  pythonPathLayout->addWidget(pythonPathBrowseButton_);
  form->addRow(pythonPathLabel_, pythonPathRow);

  pythonHint_ = new QLabel(page);
  pythonHint_->setObjectName(QStringLiteral("hintLabel"));
  pythonHint_->setWordWrap(true);

  pageLayout->addLayout(form);
  pageLayout->addWidget(pythonHint_);
  pageLayout->addStretch(1);

  setTabOrder(themeCombo_, languageCombo_);
  setTabOrder(languageCombo_, tabWidthSpin_);
  setTabOrder(tabWidthSpin_, fontSizeSpin_);
  setTabOrder(fontSizeSpin_, apiStyleCombo_);
  setTabOrder(apiStyleCombo_, pythonExecutableEdit_);
  setTabOrder(pythonExecutableEdit_, pythonPathEdit_);

  connect(pythonBrowseButton_, &QPushButton::clicked, this,
          &PreferencesDialog::choosePythonExecutable);
  connect(pythonPathBrowseButton_, &QPushButton::clicked, this,
          &PreferencesDialog::choosePythonPath);
  return page;
}

QWidget* PreferencesDialog::createHotkeysTab()
{
  auto* page = new QWidget(this);
  auto* pageLayout = new QVBoxLayout(page);
  pageLayout->setContentsMargins(16, 16, 16, 12);
  pageLayout->setSpacing(10);

  auto* form = new QFormLayout;
  form->setSpacing(12);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

  runHotkeyLabel_ = new QLabel(page);
  runHotkeyEdit_ = new QKeySequenceEdit(page);
  runHotkeyEdit_->setMaximumSequenceLength(1);
  form->addRow(runHotkeyLabel_, runHotkeyEdit_);

  stopHotkeyLabel_ = new QLabel(page);
  stopHotkeyEdit_ = new QKeySequenceEdit(page);
  stopHotkeyEdit_->setMaximumSequenceLength(1);
  form->addRow(stopHotkeyLabel_, stopHotkeyEdit_);

  screenshotHotkeyLabel_ = new QLabel(page);
  screenshotHotkeyEdit_ = new QKeySequenceEdit(page);
  screenshotHotkeyEdit_->setMaximumSequenceLength(1);
  form->addRow(screenshotHotkeyLabel_, screenshotHotkeyEdit_);

  hotkeyHint_ = new QLabel(page);
  hotkeyHint_->setObjectName(QStringLiteral("hintLabel"));
  hotkeyHint_->setWordWrap(true);

  pageLayout->addLayout(form);
  pageLayout->addWidget(hotkeyHint_);
  pageLayout->addStretch(1);
  return page;
}

QWidget* PreferencesDialog::createInputTimingTab()
{
  auto* page = new QWidget(this);
  auto* pageLayout = new QVBoxLayout(page);
  pageLayout->setContentsMargins(16, 16, 16, 12);
  pageLayout->setSpacing(10);

  auto* form = new QFormLayout;
  form->setSpacing(12);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

  for (std::size_t index = 0; index < inputTimingSpins_.size(); ++index)
  {
    auto* label = new QLabel(page);
    auto* spin = new QSpinBox(page);
    spin->setRange(kMinTimingMs, kMaxTimingMs);
    spin->setSingleStep(10);
    spin->setSuffix(QStringLiteral(" ms"));
    spin->setObjectName(QString::fromLatin1(kTimingUiEntries[index].objectName));
    inputTimingLabels_[index] = label;
    inputTimingSpins_[index] = spin;
    form->addRow(label, spin);
  }

  inputTimingHint_ = new QLabel(page);
  inputTimingHint_->setObjectName(QStringLiteral("hintLabel"));
  inputTimingHint_->setWordWrap(true);

  pageLayout->addLayout(form);
  pageLayout->addWidget(inputTimingHint_);
  pageLayout->addStretch(1);
  return page;
}

void PreferencesDialog::loadSettings()
{
  loading_ = true;
  QSettings settings;

  const Theme theme =
      themeFromKey(settings.value(QString::fromLatin1(settings_key::kTheme)).toString());
  themeCombo_->setCurrentIndex(theme == Theme::Light ? 1 : 0);

  const Lang language =
      languageFromKey(settings.value(QString::fromLatin1(settings_key::kLanguage)).toString());
  languageCombo_->setCurrentIndex(language == Lang::English ? 1 : 0);

  tabWidthSpin_->setValue(
      settings.value(QString::fromLatin1(settings_key::kTabWidth), defaults::kTabWidth).toInt());
  fontSizeSpin_->setValue(configuredFontSize());

  const int apiIndex = apiStyleCombo_->findData(configuredApiStyle());
  apiStyleCombo_->setCurrentIndex(apiIndex >= 0 ? apiIndex : 2);

  pythonExecutableEdit_->setText(settings
                                     .value(QString::fromLatin1(settings_key::kPythonExecutable),
                                            QString::fromLatin1(defaults::kPythonExecutable))
                                     .toString()
                                     .trimmed());
  pythonPathEdit_->setText(
      settings.value(QString::fromLatin1(settings_key::kPythonPath)).toString().trimmed());
  pythonPathEdit_->setPlaceholderText(detectPythonPath());

  runHotkeyEdit_->setKeySequence(
      QKeySequence(settings
                       .value(QString::fromLatin1(settings_key::kHotkeyRun),
                              QString::fromLatin1(defaults::kRunHotkey))
                       .toString(),
                   QKeySequence::PortableText));
  stopHotkeyEdit_->setKeySequence(
      QKeySequence(settings
                       .value(QString::fromLatin1(settings_key::kHotkeyStop),
                              QString::fromLatin1(defaults::kStopHotkey))
                       .toString(),
                   QKeySequence::PortableText));
  screenshotHotkeyEdit_->setKeySequence(
      QKeySequence(settings
                       .value(QString::fromLatin1(settings_key::kHotkeyScreenshot),
                              QString::fromLatin1(defaults::kScreenshotHotkey))
                       .toString(),
                   QKeySequence::PortableText));

  const InputTimingValues timing = configuredInputTiming();
  for (std::size_t index = 0; index < inputTimingSpins_.size(); ++index)
  {
    inputTimingSpins_[index]->setValue(timing.*(kTimingUiEntries[index].member));
  }

  loading_ = false;
}

void PreferencesDialog::saveSettings()
{
  QSettings settings;
  settings.setValue(QString::fromLatin1(settings_key::kTheme),
                    toKey(themeCombo_->currentIndex() == 1 ? Theme::Light : Theme::Dark));
  settings.setValue(
      QString::fromLatin1(settings_key::kLanguage),
      languageKey(languageCombo_->currentIndex() == 1 ? Lang::English : Lang::Chinese));
  settings.setValue(QString::fromLatin1(settings_key::kTabWidth), tabWidthSpin_->value());
  settings.setValue(QString::fromLatin1(settings_key::kFontSize), fontSizeSpin_->value());
  const QString apiStyle = apiStyleCombo_->currentData().toString();
  settings.setValue(QString::fromLatin1(settings_key::kApiStyle), apiStyle);
  exportApiStyleEnvironment(apiStyle);
  settings.setValue(QString::fromLatin1(settings_key::kPythonExecutable),
                    pythonExecutableEdit_->text().trimmed());
  settings.setValue(QString::fromLatin1(settings_key::kPythonPath),
                    pythonPathEdit_->text().trimmed());
  settings.setValue(QString::fromLatin1(settings_key::kHotkeyRun),
                    runHotkeyEdit_->keySequence().toString(QKeySequence::PortableText));
  settings.setValue(QString::fromLatin1(settings_key::kHotkeyStop),
                    stopHotkeyEdit_->keySequence().toString(QKeySequence::PortableText));
  settings.setValue(QString::fromLatin1(settings_key::kHotkeyScreenshot),
                    screenshotHotkeyEdit_->keySequence().toString(QKeySequence::PortableText));
  settings.sync();

  // 鼠标/键盘时序：写 QSettings（持久化）+ 导出环境变量（下一次 ScriptRunner 运行
  // 由 Python Runtime 读取，无需重启 IDE）。
  const InputTimingValues timing = inputTiming();
  saveInputTiming(timing);
  exportInputTimingEnvironment(timing);
}

void PreferencesDialog::retranslateUi()
{
  setWindowTitle(localized(Text::PrefsTitle));
  tabs_->setTabText(0, localized(Text::PrefsTabGeneral));
  tabs_->setTabText(1, localized(Text::PrefsTabHotkeys));
  tabs_->setTabText(2, localized(Text::PrefsTabInput));

  themeLabel_->setText(localized(Text::PrefsTheme));
  languageLabel_->setText(localized(Text::PrefsLanguage));
  tabWidthLabel_->setText(localized(Text::PrefsTabWidth));
  fontSizeLabel_->setText(localized(Text::PrefsFontSize));
  apiStyleLabel_->setText(localized(Text::PrefsApiStyle));
  retranslateCombo(apiStyleCombo_, {localized(Text::PrefsApiNative),
                                    localized(Text::PrefsApiCompat),
                                    localized(Text::PrefsApiBoth)});

  pythonLabel_->setText(localized(Text::PrefsPythonExecutable));
  pythonBrowseButton_->setText(localized(Text::PrefsBrowse));
  pythonPathLabel_->setText(localized(Text::PrefsPythonPath));
  pythonPathBrowseButton_->setText(localized(Text::PrefsBrowse));
  pythonHint_->setText(localized(Text::PrefsPythonHint));

  runHotkeyLabel_->setText(localized(Text::PrefsHotkeysRun));
  stopHotkeyLabel_->setText(localized(Text::PrefsHotkeysStop));
  screenshotHotkeyLabel_->setText(localized(Text::PrefsHotkeysScreenshot));
  hotkeyHint_->setText(localized(Text::PrefsHotkeysHint));

  for (std::size_t index = 0; index < inputTimingLabels_.size(); ++index)
  {
    inputTimingLabels_[index]->setText(localized(kTimingUiEntries[index].label));
  }
  inputTimingHint_->setText(localized(Text::PrefsInputTimingHint));

  retranslateCombo(themeCombo_, {localized(Text::ThemeDark), localized(Text::ThemeLight)});
  retranslateCombo(languageCombo_,
                   {localized(Text::PrefsLanguageChinese), localized(Text::PrefsLanguageEnglish)});

  if (auto* ok = buttons_->button(QDialogButtonBox::Ok))
  {
    ok->setText(localized(Text::PrefsOk));
  }
  if (auto* cancel = buttons_->button(QDialogButtonBox::Cancel))
  {
    cancel->setText(localized(Text::PrefsCancel));
  }
}

void PreferencesDialog::retranslateCombo(QComboBox* combo, const QStringList& texts)
{
  const int index = combo->currentIndex();
  const QSignalBlocker blocker(combo);
  combo->clear();
  combo->addItems(texts);
  combo->setCurrentIndex(index < 0 ? 0 : index);
}

void PreferencesDialog::choosePythonExecutable()
{
  const QString path =
      QFileDialog::getOpenFileName(this, localized(Text::PrefsPythonExecutable),
                                   pythonExecutableEdit_->text(), localized(Text::ExeFilter));
  if (!path.isEmpty())
  {
    pythonExecutableEdit_->setText(QDir::toNativeSeparators(path));
  }
}

void PreferencesDialog::choosePythonPath()
{
  const QString path = QFileDialog::getExistingDirectory(
      this, localized(Text::PrefsPythonPath),
      pythonPathEdit_->text().isEmpty() ? detectPythonPath() : pythonPathEdit_->text());
  if (!path.isEmpty())
  {
    pythonPathEdit_->setText(QDir::toNativeSeparators(path));
  }
}

void PreferencesDialog::accept()
{
  saveSettings();
  QDialog::accept();
}

} // namespace visipilot::ide
