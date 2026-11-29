#include "welcome_page.h"
#include "i18n.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>
#include <cmath>

namespace visipilot::ide
{
namespace
{
// A registration mark sits over a sampled contour field, drawn in logical pixels.
class CaptureField final : public QWidget
{
public:
  using QWidget::QWidget;
protected:
  void paintEvent(QPaintEvent*) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    clip.addRoundedRect(rect(), 14, 14);
    p.setClipPath(clip);
    QLinearGradient sky(0, height(), width(), 0);
    sky.setColorAt(0, QColor("#22344e"));
    sky.setColorAt(1, QColor("#3f6876"));
    p.fillRect(rect(), sky);
    if (width() < 475) return;
    p.setClipRect(QRectF(width() * .57, 0, width() * .43, height()), Qt::IntersectClip);
    const QPointF focus(width() * .82, height() * .48);
    p.translate(focus);
    for (int band = 0; band < 27; ++band)
    {
      QPainterPath path;
      const double r = 10 + band * 8;
      for (int j = 0; j <= 160; ++j)
      {
        const double t = j * 6.283185307 / 160;
        const double envelope = r * (1 + .16 * std::sin(3*t + r/95) + .09 * std::cos(5*t - r/75));
        const QPointF pt(envelope * 1.20 * std::cos(t), envelope * .78 * std::sin(t));
        if (j == 0) path.moveTo(pt); else path.lineTo(pt);
      }
      p.setPen(QPen(QColor(164, 216, 218, 90 - band*2), 1.1));
      p.drawPath(path);
    }
    p.setPen(QPen(QColor("#ffb295"), 2.8, Qt::SolidLine, Qt::SquareCap));
    for (const int x : {-1,1}) for (const int y : {-1,1})
    {
      const QPointF corner(x*48,y*33);
      p.drawLine(corner,corner+QPointF(-x*13,0));
      p.drawLine(corner,corner+QPointF(0,-y*13));
    }
    p.drawLine(-6,0,6,0); p.drawLine(0,-6,0,6);
  }
};
}

WelcomePage::WelcomePage(QWidget* parent) : QScrollArea(parent)
{
  setFrameShape(QFrame::NoFrame);
  setWidgetResizable(true);
  auto* page = new QWidget();
  setWidget(page);
  auto* layout = new QVBoxLayout(page);
  layout->setContentsMargins(24,20,24,20);
  layout->setSpacing(14);
  auto* field = new CaptureField(page);
  field->setMinimumHeight(190);
  auto* hero = new QVBoxLayout(field);
  hero->setContentsMargins(26,20,22,20);
  hero->setSpacing(8);
  title_ = new QLabel(QStringLiteral("VisiPilot"), field);
  title_->setStyleSheet("background:transparent;color:#ffffff;font-size:36pt;font-weight:700;");
  description_ = new QLabel(field);
  description_->setStyleSheet("background:transparent;color:#d6e9ec;font-size:11pt;");
  hero->addWidget(title_); hero->addWidget(description_); hero->addSpacing(6);
  auto* actions = new QHBoxLayout();
  create_ = new QPushButton(field);
  create_->setObjectName("welcomeCreate");
  open_ = new QPushButton(field);
  open_->setObjectName("welcomeOpenProject");
  for (auto* button : {create_,open_})
  {
    button->setCursor(Qt::PointingHandCursor);
    actions->addWidget(button);
  }
  field->setStyleSheet("QPushButton{background:#314b60;color:#ffffff;border:1px solid #86a4b3;border-radius:5px;padding:7px 14px;}"
                       "QPushButton:hover{background:#426379;} QPushButton#welcomeCreate{background:#ffd1bd;color:#29374a;border-color:#ffd1bd;font-weight:bold;}"
                       "QPushButton#welcomeCreate:hover{background:#ffe0d2;} QPushButton:focus,QPushButton#welcomeCreate:focus{border:2px solid #ffffff;}");
  actions->addStretch(); hero->addLayout(actions); layout->addWidget(field);
  auto* heading = new QHBoxLayout();
  recentTitle_ = new QLabel(page);
  QFont headingFont = recentTitle_->font(); headingFont.setBold(true); headingFont.setPointSizeF(headingFont.pointSizeF()+2); recentTitle_->setFont(headingFont);
  heading->addWidget(recentTitle_); heading->addStretch();
  script_ = new QPushButton(page); script_->setObjectName("welcomeOpenScript");
  heading->addWidget(script_); layout->addLayout(heading);
  recent_ = new QVBoxLayout(); recent_->setSpacing(4);
  layout->addLayout(recent_); layout->addStretch();
  connect(create_, &QPushButton::clicked, this, &WelcomePage::createRequested);
  connect(open_, &QPushButton::clicked, this, &WelcomePage::projectRequested);
  connect(script_, &QPushButton::clicked, this, &WelcomePage::scriptRequested);
}

void WelcomePage::updateContent(const QStringList& recent)
{
  const bool zh = Translator::instance().language() == Lang::Chinese;
  description_->setText(zh ? "视觉自动化工作台" : "Visual automation workspace");
  create_->setText(zh ? "新建工程" : "New project"); open_->setText(zh ? "打开工程…" : "Open project…");
  script_->setText(zh ? "打开脚本…" : "Open script…"); recentTitle_->setText(zh ? "最近打开" : "Recently opened");
  while (auto* item = recent_->takeAt(0)) { item->widget()->hide(); item->widget()->deleteLater(); delete item; }
  if (recent.isEmpty())
  {
    recent_->addWidget(new QLabel(zh ? "打开工程或脚本后，可以从这里继续。" : "Open a project or script to find it here next time.", widget()));
  }
  for (const auto& path : recent.mid(0,5))
  {
    const QFileInfo info(path);
    auto* row = new QPushButton(widget());
    row->setObjectName("welcomeRecent");
    row->setStyleSheet("QPushButton{text-align:left;padding:8px 12px;}");
    row->setText(info.fileName().replace('&',"&&") + "     " + QDir::toNativeSeparators(info.absolutePath()).replace('&',"&&"));
    row->setToolTip(QDir::toNativeSeparators(path));
    row->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    recent_->addWidget(row);
    connect(row, &QPushButton::clicked, this, [this,path] { emit recentRequested(path); });
  }
}
}
