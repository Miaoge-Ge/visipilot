#include "theme.h"

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QStyleFactory>

namespace visipilot::ide
{
namespace
{

struct Colors
{
  QString bg;
  QString surface;
  QString editor;
  QString text;
  QString muted;
  QString accent;
  QString accentText;
  QString border;
  QString hover;
  QString pressed;
  QString selection;
  QString selectionText;
  QString scroll;
};

Colors colorsFor(Theme theme)
{
  if (theme == Theme::Light)
  {
    return Colors{
        QStringLiteral("#f6f8fa"), // bg
        QStringLiteral("#ffffff"), // surface
        QStringLiteral("#ffffff"), // editor
        QStringLiteral("#1f2328"), // text
        QStringLiteral("#656d76"), // muted
        QStringLiteral("#0969da"), // accent
        QStringLiteral("#ffffff"), // accentText
        QStringLiteral("#d0d7de"), // border
        QStringLiteral("#eaeef2"), // hover
        QStringLiteral("#d8dee4"), // pressed
        QStringLiteral("#0969da"), // selection
        QStringLiteral("#ffffff"), // selectionText
        QStringLiteral("#8c959f"), // scroll
    };
  }
  return Colors{
      QStringLiteral("#0d1117"), // bg
      QStringLiteral("#161b22"), // surface
      QStringLiteral("#0d1117"), // editor
      QStringLiteral("#e6edf3"), // text
      QStringLiteral("#8b949e"), // muted
      QStringLiteral("#2f81f7"), // accent
      QStringLiteral("#ffffff"), // accentText
      QStringLiteral("#30363d"), // border
      QStringLiteral("#21262d"), // hover
      QStringLiteral("#30363d"), // pressed
      QStringLiteral("#1f6feb"), // selection
      QStringLiteral("#ffffff"), // selectionText
      QStringLiteral("#484f58"), // scroll
  };
}

const char* kStyleSheet = R"QSS(
QWidget {
  color: @text;
  font-family: "Segoe UI", "Microsoft YaHei UI", "微软雅黑", sans-serif;
}

QMainWindow, QDialog {
  background-color: @bg;
}

QMainWindow::separator {
  background: @border;
  width: 1px;
  height: 1px;
}

QMenuBar {
  background-color: @surface;
  border-bottom: 1px solid @border;
  padding: 3px 6px;
}

QMenuBar::item {
  background: transparent;
  padding: 6px 10px;
  border-radius: 6px;
}

QMenuBar::item:selected {
  background-color: @hover;
}

QMenuBar::item:pressed {
  background-color: @accent;
  color: @accentText;
}

QMenu {
  background-color: @surface;
  border: 1px solid @border;
  border-radius: 8px;
  padding: 6px;
}

QMenu::item {
  padding: 7px 28px 7px 20px;
  border-radius: 5px;
}

QMenu::item:selected {
  background-color: @accent;
  color: @accentText;
}

QMenu::item:disabled {
  color: @muted;
}

QMenu::separator {
  height: 1px;
  background-color: @border;
  margin: 5px 8px;
}

QDockWidget {
  color: @muted;
  border: none;
}

QDockWidget::title {
  background-color: @surface;
  color: @muted;
  padding: 7px 10px;
  border-bottom: 1px solid @border;
  text-align: left;
  font-size: 9pt;
  font-weight: 600;
}

QDockWidget::close-button, QDockWidget::float-button {
  background: transparent;
  border: none;
  padding: 2px;
}

QDockWidget::close-button:hover, QDockWidget::float-button:hover {
  background-color: @hover;
  border-radius: 4px;
}

QWidget#fileBrowserBody {
  background-color: @surface;
}

QTabWidget::pane {
  border: 1px solid @border;
  border-radius: 8px;
  background-color: @surface;
  top: -1px;
}

QTabBar::tab {
  background-color: transparent;
  color: @muted;
  padding: 8px 16px;
  margin: 2px 3px 0 0;
  border: 1px solid transparent;
  border-top-left-radius: 7px;
  border-top-right-radius: 7px;
}

QTabBar::tab:hover {
  background-color: @hover;
  color: @text;
}

QTabBar::tab:selected {
  background-color: @surface;
  color: @text;
  border-color: @border;
  border-bottom-color: @surface;
}

QTabBar::close-button {
  background: transparent;
  border-radius: 4px;
  padding: 2px;
}

QTabBar::close-button:hover {
  background-color: @pressed;
}

QTextEdit, QPlainTextEdit {
  background-color: @editor;
  color: @text;
  border: 1px solid @border;
  border-radius: 8px;
  padding: 10px;
  selection-background-color: @selection;
  selection-color: @selectionText;
  font-family: "Cascadia Mono", "Consolas", "Microsoft YaHei UI", monospace;
  font-size: 10.5pt;
}

QWidget#lineNumberArea {
  background-color: @editor;
  border: none;
}

QTreeView, QListView, QTableView {
  background-color: @surface;
  color: @text;
  border: none;
  outline: 0;
  show-decoration-selected: 1;
  selection-background-color: @selection;
  selection-color: @selectionText;
}

QTreeView::item, QListView::item {
  padding: 4px 2px;
  border-radius: 5px;
}

QTreeView::item:hover, QListView::item:hover {
  background-color: @hover;
}

QTreeView::item:selected, QListView::item:selected {
  background-color: @selection;
  color: @selectionText;
}

QHeaderView::section {
  background-color: @surface;
  color: @muted;
  padding: 5px 8px;
  border: none;
  border-bottom: 1px solid @border;
}

QLineEdit, QKeySequenceEdit, QComboBox, QSpinBox, QDoubleSpinBox {
  background-color: @surface;
  color: @text;
  border: 1px solid @border;
  border-radius: 6px;
  padding: 5px 8px;
  min-height: 20px;
  selection-background-color: @selection;
  selection-color: @selectionText;
}

QLineEdit:focus, QKeySequenceEdit:focus, QComboBox:focus, QSpinBox:focus,
QDoubleSpinBox:focus {
  border-color: @accent;
}

QLineEdit#fileBrowserPath {
  background: transparent;
  border: none;
  padding: 2px 0;
  color: @muted;
  font-size: 9pt;
}

QLineEdit#fileBrowserFilter {
  min-height: 22px;
  padding: 4px 8px;
}

QComboBox QAbstractItemView {
  background-color: @surface;
  color: @text;
  border: 1px solid @border;
  padding: 4px;
  selection-background-color: @accent;
  selection-color: @accentText;
}

QPushButton {
  background-color: @surface;
  color: @text;
  border: 1px solid @border;
  border-radius: 6px;
  padding: 6px 16px;
  min-width: 76px;
}

QPushButton:hover {
  background-color: @hover;
  border-color: @accent;
}

QPushButton:pressed {
  background-color: @pressed;
}

QPushButton:default {
  background-color: @accent;
  color: @accentText;
  border-color: @accent;
}

QPushButton:default:hover {
  background-color: @selection;
}

QPushButton:disabled {
  color: @muted;
  border-color: @border;
}

QToolButton {
  background: transparent;
  border: 1px solid transparent;
  border-radius: 6px;
  padding: 4px 8px;
  color: @text;
}

QToolButton:hover {
  background-color: @hover;
  border-color: @border;
}

QToolButton:pressed, QToolButton:checked {
  background-color: @accent;
  color: @accentText;
}

QToolButton#fileBrowserRefresh, QToolButton#fileBrowserReveal,
QToolButton#fileBrowserCollapse {
  padding: 3px;
  border-radius: 5px;
}

QWidget#consolePanel {
  background-color: @surface;
}

QWidget#consoleHeader {
  background-color: @surface;
  border-top: 1px solid @border;
}

QLabel#consoleStatus {
  color: @muted;
  padding: 0 4px;
}

QToolButton#consoleToolButton {
  background: transparent;
  border: 1px solid transparent;
  border-radius: 5px;
  padding: 3px 9px;
  min-width: 0;
  color: @muted;
}

QToolButton#consoleToolButton:hover {
  background-color: @hover;
  border-color: @border;
  color: @text;
}

QPlainTextEdit#consoleOutput {
  background-color: @editor;
  color: @text;
  border: none;
  border-top: 1px solid @border;
  border-radius: 0;
  padding: 8px 10px;
  font-size: 9.5pt;
}

QStatusBar {
  background-color: @surface;
  color: @muted;
  border-top: 1px solid @border;
}

QStatusBar::item {
  border: none;
}

QStatusBar QLabel {
  background: transparent;
  color: @muted;
  padding: 0 8px;
}

QLabel {
  background: transparent;
}

QLabel#welcomeTitle {
  font-size: 22pt;
  font-weight: 700;
  color: @text;
}

QLabel#welcomeBody {
  font-size: 11pt;
  color: @text;
}

QLabel#welcomeHint {
  font-size: 9.5pt;
  color: @muted;
}

QLabel#hintLabel, QLabel#imagePreviewStatus, QLabel#imageClickInfo {
  color: @muted;
  font-size: 9pt;
}

QLabel#imageSimilarityValue {
  color: @text;
  font-weight: 600;
  padding-left: 8px;
}

QGroupBox {
  border: 1px solid @border;
  border-radius: 8px;
  margin-top: 12px;
  padding-top: 10px;
  font-weight: 600;
}

QGroupBox::title {
  subcontrol-origin: margin;
  left: 10px;
  padding: 0 4px;
  color: @muted;
}

QDialogButtonBox {
  background: transparent;
}

QSlider::groove:horizontal {
  height: 6px;
  background: @border;
  border-radius: 3px;
}

QSlider::sub-page:horizontal {
  background: @accent;
  border-radius: 3px;
}

QSlider::add-page:horizontal {
  background: @border;
  border-radius: 3px;
}

QSlider::handle:horizontal {
  width: 16px;
  height: 16px;
  margin: -6px 0;
  border-radius: 8px;
  background: @surface;
  border: 2px solid @accent;
}

QSlider::handle:horizontal:hover {
  background: @accent;
  border-color: @accent;
}

QSlider::handle:horizontal:pressed {
  background: @selection;
  border-color: @selection;
}

QScrollBar:vertical {
  background: transparent;
  width: 10px;
  margin: 2px;
}

QScrollBar::handle:vertical {
  background: @scroll;
  border-radius: 3px;
  min-height: 28px;
}

QScrollBar::handle:vertical:hover {
  background: @accent;
}

QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
  height: 0;
}

QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
  background: transparent;
}

QScrollBar:horizontal {
  background: transparent;
  height: 10px;
  margin: 2px;
}

QScrollBar::handle:horizontal {
  background: @scroll;
  border-radius: 3px;
  min-width: 28px;
}

QScrollBar::handle:horizontal:hover {
  background: @accent;
}

QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {
  width: 0;
}

QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
  background: transparent;
}

QToolTip {
  background-color: @surface;
  color: @text;
  border: 1px solid @border;
  border-radius: 4px;
  padding: 5px 7px;
}

QCheckBox, QRadioButton {
  spacing: 7px;
  background: transparent;
}
)QSS";

QPalette paletteFor(const Colors& colors)
{
  QPalette palette;
  palette.setColor(QPalette::Window, QColor(colors.bg));
  palette.setColor(QPalette::WindowText, QColor(colors.text));
  palette.setColor(QPalette::Base, QColor(colors.editor));
  palette.setColor(QPalette::AlternateBase, QColor(colors.surface));
  palette.setColor(QPalette::Text, QColor(colors.text));
  palette.setColor(QPalette::Button, QColor(colors.surface));
  palette.setColor(QPalette::ButtonText, QColor(colors.text));
  palette.setColor(QPalette::BrightText, QColor(colors.accentText));
  palette.setColor(QPalette::Highlight, QColor(colors.accent));
  palette.setColor(QPalette::HighlightedText, QColor(colors.accentText));
  palette.setColor(QPalette::ToolTipBase, QColor(colors.surface));
  palette.setColor(QPalette::ToolTipText, QColor(colors.text));
  palette.setColor(QPalette::PlaceholderText, QColor(colors.muted));
  palette.setColor(QPalette::Link, QColor(colors.accent));
  palette.setColor(QPalette::Mid, QColor(colors.border));
  palette.setColor(QPalette::Dark, QColor(colors.border));
  palette.setColor(QPalette::Light, QColor(colors.surface));

  palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor(colors.muted));
  palette.setColor(QPalette::Disabled, QPalette::Text, QColor(colors.muted));
  palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(colors.muted));
  palette.setColor(QPalette::Disabled, QPalette::Highlight, QColor(colors.pressed));
  palette.setColor(QPalette::Disabled, QPalette::HighlightedText, QColor(colors.text));
  return palette;
}

} // namespace

QString toKey(Theme theme)
{
  return theme == Theme::Light ? QStringLiteral("light") : QStringLiteral("dark");
}

Theme themeFromKey(const QString& key, Theme fallback)
{
  const QString normalized = key.trimmed().toLower();
  if (normalized == QLatin1String("light"))
  {
    return Theme::Light;
  }
  if (normalized == QLatin1String("dark"))
  {
    return Theme::Dark;
  }
  return fallback;
}

QString styleSheet(Theme theme)
{
  const Colors colors = colorsFor(theme);
  QString qss = QString::fromUtf8(kStyleSheet);
  // Longer tokens first: "@accentText" must not be cut down to "@accent" + "Text".
  qss.replace(QStringLiteral("@selectionText"), colors.selectionText);
  qss.replace(QStringLiteral("@accentText"), colors.accentText);
  qss.replace(QStringLiteral("@selection"), colors.selection);
  qss.replace(QStringLiteral("@accent"), colors.accent);
  qss.replace(QStringLiteral("@surface"), colors.surface);
  qss.replace(QStringLiteral("@editor"), colors.editor);
  qss.replace(QStringLiteral("@scroll"), colors.scroll);
  qss.replace(QStringLiteral("@border"), colors.border);
  qss.replace(QStringLiteral("@hover"), colors.hover);
  qss.replace(QStringLiteral("@pressed"), colors.pressed);
  qss.replace(QStringLiteral("@muted"), colors.muted);
  qss.replace(QStringLiteral("@text"), colors.text);
  qss.replace(QStringLiteral("@bg"), colors.bg);
  qss += QStringLiteral(
             "QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QPushButton:focus, "
             "QToolButton:focus, QTreeView:focus, QTextEdit:focus, QTabBar::tab:focus { "
             "border: 2px solid %1; }\n")
             .arg(colors.accent);
  return qss;
}

void applyTheme(QApplication& app, Theme theme)
{
  const Colors colors = colorsFor(theme);
  app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
  app.setPalette(paletteFor(colors));
  app.setStyleSheet(styleSheet(theme));
}

} // namespace visipilot::ide
