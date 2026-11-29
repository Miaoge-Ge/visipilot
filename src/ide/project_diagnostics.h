#pragma once

#include <functional>

class QWidget;
class QString;

namespace visipilot::ide
{
void showProjectDiagnostics(QWidget* parent, const QString& projectRoot, const QString& python,
                            const QString& pythonPath,
                            const std::function<void(const QString&, int)>& openSource);
}
