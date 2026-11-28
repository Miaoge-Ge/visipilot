// Dark (warm) and light (cool) Qt Style Sheets for the IDE shell.
//
// The styles are applied to QApplication so every dialog, menu and dock follows
// the same palette. Fusion is used as the base style because it honours QSS
// consistently on Windows; all colours below come from our own palette, so this
// is not the default Fusion look.

#pragma once

#include <QString>

class QApplication;

namespace visipilot::ide
{

enum class Theme
{
  Dark,
  Light,
};

QString toKey(Theme theme);
Theme themeFromKey(const QString& key, Theme fallback = Theme::Dark);

QString styleSheet(Theme theme);
void applyTheme(QApplication& app, Theme theme);

} // namespace visipilot::ide
