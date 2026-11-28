// Step 19 screenshot overlay.
//
// One frameless, always-on-top widget covers the union of every QScreen
// geometry (including negative virtual-desktop origins). A translucent mask and
// a rubber-band rectangle turn the whole desktop into a selection surface.
//
// Capture deliberately uses Qt itself (QScreen::grabWindow(0)) instead of the
// engine's ScreenBackend: the IDE is a Qt-only MSVCRT binary and must not load
// the UCRT engine DLLs. For a selection spanning several screens every screen is
// grabbed separately and stitched in virtual-desktop coordinates, which also
// handles mixed device pixel ratios.
//
// The static helpers are pure geometry/image functions so CTest can verify the
// negative-coordinate crop and the cross-screen stitch offscreen without a real
// desktop grab.

#pragma once

#include <QImage>
#include <QList>
#include <QRect>
#include <QWidget>

class QKeyEvent;
class QMouseEvent;
class QPaintEvent;

namespace visipilot::ide
{

struct ScreenGrab
{
  QRect geometry; // Logical global geometry (QScreen::geometry()).
  QImage image;   // Device pixels.
  qreal devicePixelRatio = 1.0;
};

class CaptureOverlay final : public QWidget
{
  Q_OBJECT

public:
  explicit CaptureOverlay(QWidget* parent = nullptr);
  ~CaptureOverlay() override;

  // Covers virtualDesktopRect(), shows the mask and takes the keyboard.
  void beginCapture();
  void setOutputDirectory(const QString& directory);
  QString outputDirectory() const;

  // Selection in logical virtual-desktop coordinates (same space as
  // QScreen::geometry()). setSelection() clamps to the covered desktop.
  QRect selection() const;
  void setSelection(const QRect& selection);

  // Accepts the current selection. Returns false when it is smaller than 4x4.
  // With an injected test grab the captured() signal is emitted synchronously;
  // otherwise the overlay hides, waits for the compositor, then grabs.
  bool confirmSelection();
  void cancel();

  static QRect virtualDesktopRect();
  static QRect unionOfGeometries(const QList<QRect>& geometries);
  static QImage composeSelection(const QRect& selection, const QList<ScreenGrab>& grabs);
  static QString saveScreenshot(const QImage& image, const QString& directory,
                                QString* errorMessage = nullptr);

  // Test hook: replaces QScreen::grabWindow() with synthetic screens and uses
  // their union as the covered desktop.
  void setScreenGrabsForTest(const QList<ScreenGrab>& grabs);

signals:
  void captured(const QImage& image, const QString& filePath);
  void canceled();
  void captureFailed(const QString& reason);

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

private:
  QRect localSelection() const;
  QRect clampToDesktop(const QRect& rect) const;
  QList<ScreenGrab> grabScreens() const;
  void completeCapture(const QList<ScreenGrab>& grabs);
  void fail(const QString& reason);

  QRect desktopRect_;
  QRect selection_;
  QPoint anchor_;
  QString outputDirectory_;
  QList<ScreenGrab> injectedGrabs_;
  bool hasInjectedGrabs_ = false;
  bool dragging_ = false;
  bool grabbing_ = false;
  bool finished_ = false;
};

} // namespace visipilot::ide
