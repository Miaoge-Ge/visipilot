// Headless self-tests behind --self-test-editor / --self-test-run /
// --self-test-hotkey / --self-test-overlay / --self-test-app.
//
// Each entry point builds the real widgets and processes (not mocks), prints a
// single PASS/FAIL summary plus per-check diagnostics, and returns a process
// exit code suitable for CTest. They run under QT_QPA_PLATFORM=offscreen; the
// optional screenshot path makes the same run double as visual evidence.

#pragma once

#include <QString>

namespace visipilot::ide
{

int runEditorSelfTest(const QString& screenshotPath = QString());
int runRunnerSelfTest(const QString& screenshotPath = QString());
int runWindowSelfTest();
int runHotkeySelfTest();
int runOverlaySelfTest();
int runAppWindowSelfTest();

} // namespace visipilot::ide
