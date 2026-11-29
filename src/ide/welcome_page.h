#pragma once

#include <QScrollArea>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace visipilot::ide
{
class WelcomePage final : public QScrollArea
{
  Q_OBJECT
public:
  explicit WelcomePage(QWidget* parent = nullptr);
  void updateContent(const QStringList& recent);

signals:
  void createRequested();
  void projectRequested();
  void scriptRequested();
  void recentRequested(const QString& path);

private:
  QLabel* title_;
  QLabel* description_;
  QLabel* recentTitle_;
  QPushButton* create_;
  QPushButton* open_;
  QPushButton* script_;
  QVBoxLayout* recent_;
};
}
