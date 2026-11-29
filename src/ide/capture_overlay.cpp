#include "capture_overlay.h"

#include "i18n.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QScreen>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace visipilot::ide
{
namespace
{

constexpr int kMinimumSelection = 4;

const QColor kMaskColor(8, 12, 18, 122);
const QColor kBorderColor(76, 194, 255);
const QColor kTextColor(241, 245, 249);

// QImage::save() writes the DPI metadata it finds on the image. A raw screen
// grab is in physical pixels, so stamp the effective screen scale (1.25 on a
// 125% display) onto the PNG; otherwise the engine later "corrects" a 120-dpi
// screenshot as if it were 96 dpi and scales the template a second time.
QImage withScreenDpi(QImage image, qreal scale)
{
  if (scale <= 0.0)
  {
    return image;
  }
  const int dots_per_meter = static_cast<int>(96.0 * scale / 0.0254 + 0.5);
  image.setDotsPerMeterX(dots_per_meter);
  image.setDotsPerMeterY(dots_per_meter);
  return image;
}

} // namespace

CaptureOverlay::CaptureOverlay(QWidget* parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("captureOverlay"));
  setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
                 Qt::NoDropShadowWindowHint);
  setAttribute(Qt::WA_OpaquePaintEvent);
  setAttribute(Qt::WA_DeleteOnClose, false);
  setMouseTracking(true);
  setCursor(Qt::CrossCursor);
  setFocusPolicy(Qt::StrongFocus);
}

CaptureOverlay::~CaptureOverlay()
{
  if (grabbing_)
  {
    releaseKeyboard();
  }
}

void CaptureOverlay::beginCapture()
{
  selection_ = QRect();
  anchor_ = QPoint();
  dragging_ = false;
  finished_ = false;
  setScreenGrabs(grabScreens());
  if (desktopRect_.isEmpty())
  {
    fail(localized(Text::OverlayNoScreens));
    return;
  }

  setGeometry(desktopRect_);
  update();
  show();
  raise();
  activateWindow();

#ifdef Q_OS_WIN
  // A WM_HOTKEY wakeup gives the process foreground rights; make the frameless
  // overlay take them explicitly so keyboard input still reaches it when the
  // IDE was in the background.
  const HWND handle = reinterpret_cast<HWND>(winId());
  SetForegroundWindow(handle);
#endif

  setFocus(Qt::ActiveWindowFocusReason);
  grabKeyboard();
  grabbing_ = true;
}

void CaptureOverlay::setOutputDirectory(const QString& directory)
{
  outputDirectory_ = directory;
}

QString CaptureOverlay::outputDirectory() const
{
  return outputDirectory_;
}

QRect CaptureOverlay::selection() const
{
  return selection_;
}

void CaptureOverlay::setSelection(const QRect& selection)
{
  QRect normalized = selection.normalized();
  if (!desktopRect_.isEmpty())
  {
    normalized = normalized.intersected(desktopRect_);
  }
  selection_ = normalized;
  update();
}

bool CaptureOverlay::confirmSelection()
{
  if (finished_)
  {
    return false;
  }
  if (selection_.width() < kMinimumSelection || selection_.height() < kMinimumSelection)
  {
    return false;
  }

  finished_ = true;
  if (grabbing_)
  {
    releaseKeyboard();
    grabbing_ = false;
  }
  hide();

  completeCapture(screenGrabs_);
  return true;
}

void CaptureOverlay::cancel()
{
  if (finished_)
  {
    return;
  }
  finished_ = true;
  if (grabbing_)
  {
    releaseKeyboard();
    grabbing_ = false;
  }
  hide();
  emit canceled();
}

void CaptureOverlay::setScreenGrabs(const QList<ScreenGrab>& grabs)
{
  screenGrabs_ = grabs;
  QList<QRect> geometries;
  for (const ScreenGrab& grab : grabs)
  {
    geometries.append(grab.geometry);
  }
  desktopRect_ = unionOfGeometries(geometries);
}

QRect CaptureOverlay::virtualDesktopRect()
{
  QList<QRect> geometries;
  const QList<QScreen*> screens = QGuiApplication::screens();
  for (const QScreen* screen : screens)
  {
    if (screen != nullptr)
    {
      geometries.append(screen->geometry());
    }
  }
  return unionOfGeometries(geometries);
}

QRect CaptureOverlay::unionOfGeometries(const QList<QRect>& geometries)
{
  QRect united;
  bool first = true;
  for (const QRect& geometry : geometries)
  {
    if (geometry.isEmpty())
    {
      continue;
    }
    if (first)
    {
      united = geometry;
      first = false;
    }
    else
    {
      united = united.united(geometry);
    }
  }
  return united;
}

QImage CaptureOverlay::composeSelection(const QRect& selection, const QList<ScreenGrab>& grabs)
{
  if (selection.width() <= 0 || selection.height() <= 0)
  {
    return {};
  }

  qreal outputScale = 1.0;
  for (const ScreenGrab& grab : grabs)
  {
    if (grab.geometry.width() <= 0 || grab.geometry.height() <= 0 || grab.image.isNull())
    {
      continue;
    }
    if (!selection.intersects(grab.geometry))
    {
      continue;
    }
    outputScale = qMax(outputScale, grab.image.width() / static_cast<qreal>(grab.geometry.width()));
  }

  QImage composed(qMax(1, qRound(selection.width() * outputScale)),
                  qMax(1, qRound(selection.height() * outputScale)),
                  QImage::Format_ARGB32_Premultiplied);
  composed.fill(Qt::black);

  QPainter painter(&composed);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  bool painted = false;
  for (const ScreenGrab& grab : grabs)
  {
    if (grab.geometry.width() <= 0 || grab.geometry.height() <= 0 || grab.image.isNull())
    {
      continue;
    }
    const QRect intersection = selection.intersected(grab.geometry);
    if (intersection.isEmpty())
    {
      continue;
    }

    const qreal scaleX = grab.image.width() / static_cast<qreal>(grab.geometry.width());
    const qreal scaleY = grab.image.height() / static_cast<qreal>(grab.geometry.height());
    const QRectF source((intersection.x() - grab.geometry.x()) * scaleX,
                        (intersection.y() - grab.geometry.y()) * scaleY,
                        intersection.width() * scaleX, intersection.height() * scaleY);
    const QRectF target((intersection.x() - selection.x()) * outputScale,
                        (intersection.y() - selection.y()) * outputScale,
                        intersection.width() * outputScale, intersection.height() * outputScale);
    painter.drawImage(target, grab.image, source);
    painted = true;
  }
  painter.end();

  return painted ? composed : QImage();
}

QString CaptureOverlay::saveScreenshot(const QImage& image, const QString& directory,
                                       QString* errorMessage)
{
  if (image.isNull())
  {
    if (errorMessage != nullptr)
    {
      *errorMessage = QStringLiteral("The captured image is empty.");
    }
    return {};
  }

  QString targetDirectory = directory;
  if (targetDirectory.isEmpty())
  {
    targetDirectory = QDir::tempPath();
  }
  if (!QDir().mkpath(targetDirectory))
  {
    if (errorMessage != nullptr)
    {
      *errorMessage = QStringLiteral("Could not create the screenshot directory: %1")
                          .arg(QDir::toNativeSeparators(targetDirectory));
    }
    return {};
  }

  const QString base =
      QStringLiteral("screenshot-%1")
          .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
  QString path = QDir(targetDirectory).filePath(base + QStringLiteral(".png"));
  for (int suffix = 2; QFileInfo::exists(path); ++suffix)
  {
    path = QDir(targetDirectory).filePath(QStringLiteral("%1-%2.png").arg(base).arg(suffix));
  }

  if (!image.save(path, "PNG"))
  {
    if (errorMessage != nullptr)
    {
      *errorMessage =
          QStringLiteral("Could not save the screenshot: %1").arg(QDir::toNativeSeparators(path));
    }
    return {};
  }
  return path;
}

void CaptureOverlay::paintEvent(QPaintEvent* event)
{
  Q_UNUSED(event);
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.fillRect(rect(), Qt::black);
  for (const ScreenGrab& grab : screenGrabs_)
  {
    painter.drawImage(grab.geometry.translated(-desktopRect_.topLeft()), grab.image);
  }
  // Leave the selected part of the frozen frame unmasked.
  painter.save();
  painter.setClipRegion(QRegion(rect()).subtracted(QRegion(localSelection())));
  painter.fillRect(rect(), kMaskColor);
  painter.restore();

  const QRect selected = localSelection();
  if (!selected.isEmpty())
  {
    painter.setPen(QPen(kBorderColor, 2));
    painter.drawRect(selected.adjusted(0, 0, -1, -1));

    QFont font = painter.font();
    font.setBold(true);
    painter.setFont(font);
    const QString size =
        localized(Text::OverlaySizeFmt).arg(selection_.width()).arg(selection_.height());
    const QFontMetrics metrics(font);
    const int textWidth = metrics.horizontalAdvance(size) + 16;
    const int textHeight = metrics.height() + 8;
    QRect textRect(selected.right() - textWidth, selected.bottom() - textHeight, textWidth,
                   textHeight);
    if (textRect.left() < selected.left())
    {
      textRect.moveLeft(selected.left());
    }
    if (textRect.top() < selected.top())
    {
      textRect.moveTop(selected.top());
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(8, 12, 18, 210));
    painter.drawRoundedRect(textRect, 4, 4);
    painter.setPen(kTextColor);
    painter.drawText(textRect, Qt::AlignCenter, size);
    painter.setBrush(Qt::NoBrush);
  }

  QFont hintFont = painter.font();
  hintFont.setBold(true);
  if (hintFont.pointSizeF() > 0.0)
  {
    hintFont.setPointSizeF(hintFont.pointSizeF() + 1.0);
  }
  painter.setFont(hintFont);
  const QString hint = localized(Text::OverlayHint);
  const QFontMetrics hintMetrics(hintFont);
  const int hintWidth = hintMetrics.horizontalAdvance(hint) + 28;
  const int hintHeight = hintMetrics.height() + 16;
  QRect hintRect((width() - hintWidth) / 2, 28, hintWidth, hintHeight);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(8, 12, 18, 212));
  painter.drawRoundedRect(hintRect, 8, 8);
  painter.setPen(kTextColor);
  painter.drawText(hintRect, Qt::AlignCenter, hint);
}

void CaptureOverlay::mousePressEvent(QMouseEvent* event)
{
  if (event->button() == Qt::RightButton)
  {
    cancel();
    event->accept();
    return;
  }
  if (event->button() != Qt::LeftButton || finished_)
  {
    QWidget::mousePressEvent(event);
    return;
  }

  const QPoint point =
      clampToDesktop(QRect(event->globalPosition().toPoint(), QSize(1, 1))).topLeft();
  anchor_ = point;
  selection_ = QRect(anchor_, QSize(1, 1));
  dragging_ = true;
  update();
  event->accept();
}

void CaptureOverlay::mouseMoveEvent(QMouseEvent* event)
{
  if (!dragging_ || finished_)
  {
    QWidget::mouseMoveEvent(event);
    return;
  }

  selection_ = clampToDesktop(QRect(anchor_, event->globalPosition().toPoint()).normalized());
  update();
  event->accept();
}

void CaptureOverlay::mouseReleaseEvent(QMouseEvent* event)
{
  if (event->button() != Qt::LeftButton || !dragging_ || finished_)
  {
    QWidget::mouseReleaseEvent(event);
    return;
  }

  dragging_ = false;
  selection_ = clampToDesktop(QRect(anchor_, event->globalPosition().toPoint()).normalized());
  update();
  event->accept();

  if (selection_.width() < kMinimumSelection || selection_.height() < kMinimumSelection)
  {
    selection_ = QRect();
    update();
    return;
  }
  if (!event->modifiers().testFlag(Qt::ShiftModifier)) confirmSelection();
}

void CaptureOverlay::keyPressEvent(QKeyEvent* event)
{
  if (!dragging_ && !selection_.isEmpty() && event->key() >= Qt::Key_Left && event->key() <= Qt::Key_Down)
  {
    const int step = event->modifiers().testFlag(Qt::ControlModifier) ? 10 : 1;
    const int dx = (event->key() == Qt::Key_Right ? step : event->key() == Qt::Key_Left ? -step : 0);
    const int dy = (event->key() == Qt::Key_Down ? step : event->key() == Qt::Key_Up ? -step : 0);
    QRect next = selection_;
    if (event->modifiers().testFlag(Qt::ShiftModifier))
    {
      next.setWidth(qBound(kMinimumSelection, next.width() + dx, desktopRect_.right() - next.left() + 1));
      next.setHeight(qBound(kMinimumSelection, next.height() + dy, desktopRect_.bottom() - next.top() + 1));
    }
    else
    {
      next.moveLeft(qBound(desktopRect_.left(), next.left() + dx, desktopRect_.right() - next.width() + 1));
      next.moveTop(qBound(desktopRect_.top(), next.top() + dy, desktopRect_.bottom() - next.height() + 1));
    }
    setSelection(next);
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Escape)
  {
    cancel();
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
  {
    if (confirmSelection())
    {
      event->accept();
      return;
    }
  }
  QWidget::keyPressEvent(event);
}

QRect CaptureOverlay::localSelection() const
{
  return selection_.translated(-desktopRect_.topLeft());
}

QRect CaptureOverlay::clampToDesktop(const QRect& rect) const
{
  QRect normalized = rect.normalized();
  if (!desktopRect_.isEmpty())
  {
    normalized = normalized.intersected(desktopRect_);
  }
  return normalized;
}

QList<ScreenGrab> CaptureOverlay::grabScreens() const
{
  QList<ScreenGrab> grabs;
  const QList<QScreen*> screens = QGuiApplication::screens();
  for (QScreen* screen : screens)
  {
    if (screen == nullptr)
    {
      continue;
    }
    const QPixmap pixmap = screen->grabWindow(0);
    if (pixmap.isNull() || pixmap.width() <= 0 || pixmap.height() <= 0)
    {
      continue;
    }
    ScreenGrab grab;
    grab.geometry = screen->geometry();
    grab.image = pixmap.toImage();
    grab.devicePixelRatio = pixmap.devicePixelRatio() > 0.0 ? pixmap.devicePixelRatio() : 1.0;
    grabs.append(grab);
  }
  return grabs;
}

void CaptureOverlay::completeCapture(const QList<ScreenGrab>& grabs)
{
  const QImage composed = composeSelection(selection_, grabs);
  if (composed.isNull())
  {
    emit captureFailed(
        localized(Text::ScreenshotFailed).arg(QStringLiteral("no screen image could be grabbed")));
    return;
  }

  const qreal captureScale =
      selection_.width() > 0 ? composed.width() / static_cast<qreal>(selection_.width()) : 1.0;
  const QImage image = withScreenDpi(composed, captureScale);

  QString error;
  const QString path = saveScreenshot(
      image, outputDirectory_.isEmpty() ? QDir::tempPath() : outputDirectory_, &error);
  if (path.isEmpty())
  {
    emit captureFailed(error);
    return;
  }
  emit captured(image, path);
}

void CaptureOverlay::fail(const QString& reason)
{
  finished_ = true;
  if (grabbing_)
  {
    releaseKeyboard();
    grabbing_ = false;
  }
  hide();
  emit captureFailed(reason);
}

} // namespace visipilot::ide
