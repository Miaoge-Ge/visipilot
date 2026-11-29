#include "inline_image.h"

#include "capture_overlay.h"
#include "i18n.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QUrl>
#include <QVBoxLayout>

#include <array>

namespace visipilot::ide
{
namespace
{

// The missing-image placeholder is wider than tall but still capped by the
// single-line height computed in intrinsicSize().
constexpr qreal kMissingImageWidth = 220.0;

QString resolvedPath(const QTextDocument* document, const QString& path)
{
  if (path.isEmpty())
  {
    return {};
  }
  const QFileInfo info(path);
  if (info.isAbsolute())
  {
    return QDir::cleanPath(info.absoluteFilePath());
  }
  const QString base = document != nullptr ? document->baseUrl().toLocalFile() : QString();
  if (!base.isEmpty())
  {
    return QDir::cleanPath(QDir(base).filePath(path));
  }
  return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool similarityIsDefault(double similarity)
{
  return qAbs(similarity - kDefaultImageSimilarity) < 1e-9;
}

} // namespace

bool ImageSettings::isDefault() const
{
  return similarityIsDefault(similarity) && offsetX == 0 && offsetY == 0 && !exact && algorithm == QStringLiteral("auto");
}

bool operator==(const ImageSettings& left, const ImageSettings& right)
{
  return left.path == right.path && qAbs(left.similarity - right.similarity) < 1e-9 &&
         left.offsetX == right.offsetX && left.offsetY == right.offsetY &&
         left.exact == right.exact && left.algorithm == right.algorithm;
}

bool operator!=(const ImageSettings& left, const ImageSettings& right)
{
  return !(left == right);
}

// ---------------------------------------------------------------------------
// Desktop preview capture and engine CLI
// ---------------------------------------------------------------------------

bool DesktopPreview::isValid() const
{
  return !image.isNull() && !desktopRect.isEmpty();
}

QStringList engineAlgorithms()
{
  return {QStringLiteral("sqdiff"), QStringLiteral("ccorr"), QStringLiteral("ccoeff"),
          QStringLiteral("gray"), QStringLiteral("edge"), QStringLiteral("chroma")};
}

DesktopPreview previewFromImage(const QImage& image, const QRect& desktopRect)
{
  DesktopPreview preview;
  preview.image = image;
  preview.desktopRect = desktopRect;
  if (image.isNull() || desktopRect.isEmpty())
  {
    preview.error = localized(Text::PreviewCaptureFailedFmt).arg(localized(Text::PreviewNoImage));
    return preview;
  }

  // Stamp the physical screen scale onto the PNG so a later engine find does
  // not scale the template a second time (125% display => 120 dpi).
  if (desktopRect.width() > 0)
  {
    const double scale = image.width() / static_cast<double>(desktopRect.width());
    const int dots_per_meter = static_cast<int>(96.0 * scale / 0.0254 + 0.5);
    preview.image.setDotsPerMeterX(dots_per_meter);
    preview.image.setDotsPerMeterY(dots_per_meter);
  }

  QString saveError;
  preview.filePath = CaptureOverlay::saveScreenshot(preview.image, QDir::tempPath(), &saveError);
  if (preview.filePath.isEmpty())
  {
    preview.error = localized(Text::PreviewCaptureFailedFmt).arg(saveError);
  }
  return preview;
}

DesktopPreview captureDesktopPreview()
{
  const QRect desktopRect = CaptureOverlay::virtualDesktopRect();
  if (desktopRect.isEmpty())
  {
    DesktopPreview preview;
    preview.error = localized(Text::PreviewCaptureFailedFmt).arg(localized(Text::PreviewNoImage));
    return preview;
  }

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

  if (grabs.isEmpty())
  {
    DesktopPreview preview;
    preview.error = localized(Text::PreviewCaptureFailedFmt)
                        .arg(QStringLiteral("no screen image could be grabbed"));
    return preview;
  }

  const QImage image = CaptureOverlay::composeSelection(desktopRect, grabs);
  if (image.isNull())
  {
    DesktopPreview preview;
    preview.error = localized(Text::PreviewCaptureFailedFmt)
                        .arg(QStringLiteral("the composed desktop image is empty"));
    return preview;
  }
  return previewFromImage(image, desktopRect);
}

QString locateEngineExecutable()
{
  // An explicitly configured engine is authoritative: a typo must surface as
  // "engine unavailable" instead of silently falling back to another build.
  const QString fromEnvironment = qEnvironmentVariable("VISIPILOT_ENGINE").trimmed();
  if (!fromEnvironment.isEmpty())
  {
    return QDir::cleanPath(fromEnvironment);
  }

  const QDir applicationDirectory(QCoreApplication::applicationDirPath());
  QStringList candidates;
  candidates << applicationDirectory.filePath(QStringLiteral("visipilot.exe"));
  candidates << applicationDirectory.filePath(QStringLiteral("../bin/visipilot.exe"));
  candidates << applicationDirectory.filePath(QStringLiteral("src/cli/visipilot.exe"));

  QDir directory(applicationDirectory.absolutePath());
  for (int depth = 0; depth < 8; ++depth)
  {
    candidates << directory.filePath(QStringLiteral("src/cli/visipilot.exe"));
    candidates << directory.filePath(QStringLiteral("bin/visipilot.exe"));
    candidates << directory.filePath(QStringLiteral("build/mingw-debug/src/cli/visipilot.exe"));
    candidates << directory.filePath(QStringLiteral("build/mingw-release/src/cli/visipilot.exe"));

    const QDir buildDirectory(directory.filePath(QStringLiteral("build")));
    if (buildDirectory.exists())
    {
      const QStringList trees =
          buildDirectory.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
      for (const QString& tree : trees)
      {
        candidates << buildDirectory.filePath(tree + QStringLiteral("/src/cli/visipilot.exe"));
      }
    }
    if (!directory.cdUp())
    {
      break;
    }
  }

  for (const QString& candidate : candidates)
  {
    const QFileInfo info(candidate);
    if (info.isFile())
    {
      return QDir::cleanPath(info.absoluteFilePath());
    }
  }
  return {};
}

EngineMatch runEngineFind(const QString& executable, const QString& targetImage,
                          const QString& sourceImage, const QString& algorithm, int timeoutMs,
                          QString* errorMessage, bool exact)
{
  EngineMatch match;
  const auto fail = [&match, errorMessage](const QString& error)
  {
    match.found = false;
    match.rect = QRect();
    match.score = 0.0;
    match.error = error;
    if (errorMessage != nullptr)
    {
      *errorMessage = error;
    }
    return match;
  };

  const QFileInfo executableInfo(executable);
  if (executable.trimmed().isEmpty() || !executableInfo.isFile())
  {
    return fail(localized(Text::PreviewEngineMissing));
  }
  if (targetImage.isEmpty() || !QFileInfo::exists(targetImage))
  {
    return fail(
        localized(Text::PreviewTargetMissingFmt).arg(QDir::toNativeSeparators(targetImage)));
  }
  if (sourceImage.isEmpty() || !QFileInfo::exists(sourceImage))
  {
    return fail(localized(Text::PreviewCaptureFailedFmt).arg(sourceImage));
  }

  const QString normalizedAlgorithm =
      engineAlgorithms().contains(algorithm) ? algorithm : QStringLiteral("sqdiff");

  QProcess process;
  process.setProgram(executableInfo.absoluteFilePath());
  process.setWorkingDirectory(executableInfo.absolutePath());
  QStringList arguments{QStringLiteral("find"), QStringLiteral("--image"), targetImage,
                        QStringLiteral("--source"), sourceImage, QStringLiteral("--similarity"),
                        QStringLiteral("0"), QStringLiteral("--algorithm"), normalizedAlgorithm,
                        QStringLiteral("--json")};
  if (exact) arguments.append(QStringLiteral("--exact"));
  process.setArguments(arguments);
  process.start();
  if (!process.waitForStarted(3000))
  {
    return fail(localized(Text::PreviewEngineFailedFmt).arg(process.errorString()));
  }
  if (!process.waitForFinished(timeoutMs))
  {
    process.kill();
    process.waitForFinished(1000);
    return fail(localized(Text::PreviewEngineTimeoutFmt).arg(timeoutMs));
  }

  const QByteArray output = process.readAllStandardOutput().trimmed();
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(output, &parseError);
  if (!document.isObject())
  {
    QString detail = QString::fromUtf8(process.readAllStandardError()).trimmed();
    if (detail.isEmpty())
    {
      detail = parseError.errorString();
    }
    if (detail.isEmpty())
    {
      detail = QString::fromUtf8(output.left(200));
    }
    return fail(localized(Text::PreviewEngineFailedFmt).arg(detail));
  }

  const QJsonObject body = document.object();
  if (!body.value(QStringLiteral("ok")).toBool())
  {
    // NotFound is a normal answer: report "not found" with a 0 score instead of
    // surfacing the engine's English diagnostic.
    return fail(localized(Text::PreviewNoMatch));
  }

  const QJsonObject matchObject = body.value(QStringLiteral("match")).toObject();
  const QRect rect(matchObject.value(QStringLiteral("x")).toInt(),
                   matchObject.value(QStringLiteral("y")).toInt(),
                   matchObject.value(QStringLiteral("w")).toInt(),
                   matchObject.value(QStringLiteral("h")).toInt());
  match.found = !rect.isEmpty();
  match.rect = rect;
  match.score = matchObject.value(QStringLiteral("score")).toDouble();
  if (errorMessage != nullptr)
  {
    errorMessage->clear();
  }
  return match;
}

// ---------------------------------------------------------------------------
// ImagePreviewWidget
// ---------------------------------------------------------------------------

ImagePreviewWidget::ImagePreviewWidget(QWidget* parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("imagePreview"));
  setMinimumSize(360, 210);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setCursor(Qt::CrossCursor);
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
}

void ImagePreviewWidget::setPreview(const QImage& image, const QRect& desktopRect,
                                    const QRect& matchRect, bool found, double score,
                                    double threshold, const QPoint& target, bool targetSet)
{
  image_ = image;
  desktopRect_ = desktopRect;
  matchRect_ = matchRect;
  found_ = found;
  score_ = score;
  threshold_ = threshold;
  target_ = target;
  targetSet_ = targetSet;
  update();
}

void ImagePreviewWidget::clearPreview()
{
  image_ = QImage();
  desktopRect_ = QRect();
  matchRect_ = QRect();
  found_ = false;
  targetSet_ = false;
  score_ = 0.0;
  update();
}

QRect ImagePreviewWidget::displayedImageRect() const
{
  if (image_.isNull())
  {
    return {};
  }
  const QRect available = rect().adjusted(8, 8, -8, -8);
  if (available.width() <= 0 || available.height() <= 0)
  {
    return {};
  }
  const QSize scaled = image_.size().scaled(available.size(), Qt::KeepAspectRatio);
  if (!scaled.isValid())
  {
    return {};
  }
  QRect target(QPoint(0, 0), scaled);
  target.moveCenter(available.center());
  return target;
}

QRect ImagePreviewWidget::imageRect() const
{
  return displayedImageRect();
}

QPoint ImagePreviewWidget::widgetPointForDesktop(const QPoint& desktopPoint) const
{
  const QRect imageRectValue = displayedImageRect();
  if (imageRectValue.isEmpty() || desktopRect_.isEmpty())
  {
    return {};
  }
  const qreal fx = (desktopPoint.x() - desktopRect_.x()) / static_cast<qreal>(desktopRect_.width());
  const qreal fy =
      (desktopPoint.y() - desktopRect_.y()) / static_cast<qreal>(desktopRect_.height());
  return QPoint(qRound(imageRectValue.x() + fx * imageRectValue.width()),
                qRound(imageRectValue.y() + fy * imageRectValue.height()));
}

QPoint ImagePreviewWidget::desktopPointAt(const QPoint& widgetPoint) const
{
  const QRect imageRectValue = displayedImageRect();
  if (imageRectValue.isEmpty() || desktopRect_.isEmpty() || !imageRectValue.contains(widgetPoint))
  {
    return {};
  }
  const qreal fx =
      (widgetPoint.x() - imageRectValue.x()) / static_cast<qreal>(imageRectValue.width());
  const qreal fy =
      (widgetPoint.y() - imageRectValue.y()) / static_cast<qreal>(imageRectValue.height());
  const int x = desktopRect_.x() + qRound(fx * desktopRect_.width());
  const int y = desktopRect_.y() + qRound(fy * desktopRect_.height());
  return QPoint(qBound(desktopRect_.left(), x, desktopRect_.right()),
                qBound(desktopRect_.top(), y, desktopRect_.bottom()));
}

QRectF ImagePreviewWidget::displayedMatchRect() const
{
  const QRect imageRectValue = displayedImageRect();
  if (imageRectValue.isEmpty() || desktopRect_.isEmpty() || matchRect_.isEmpty())
  {
    return {};
  }
  const qreal scaleX = imageRectValue.width() / static_cast<qreal>(desktopRect_.width());
  const qreal scaleY = imageRectValue.height() / static_cast<qreal>(desktopRect_.height());
  return QRectF(imageRectValue.x() + (matchRect_.x() - desktopRect_.x()) * scaleX,
                imageRectValue.y() + (matchRect_.y() - desktopRect_.y()) * scaleY,
                matchRect_.width() * scaleX, matchRect_.height() * scaleY);
}

QColor ImagePreviewWidget::matchColor() const
{
  if (!found_)
  {
    return QColor(218, 54, 51);
  }
  return score_ + 1e-9 >= threshold_ ? QColor(46, 160, 67) : QColor(218, 54, 51);
}

bool ImagePreviewWidget::clickEnabled() const
{
  return found_ && !image_.isNull() && score_ + 1e-9 >= threshold_;
}

void ImagePreviewWidget::drawCrosshair(QPainter& painter, const QPointF& center,
                                       const QColor& color)
{
  const qreal arm = 12.0;
  QPen shadow(QColor(0, 0, 0, 180), 3.0);
  painter.setPen(shadow);
  painter.setBrush(Qt::NoBrush);
  painter.drawLine(QPointF(center.x() - arm, center.y()), QPointF(center.x() + arm, center.y()));
  painter.drawLine(QPointF(center.x(), center.y() - arm), QPointF(center.x(), center.y() + arm));

  QPen pen(color, 1.5);
  painter.setPen(pen);
  painter.drawLine(QPointF(center.x() - arm, center.y()), QPointF(center.x() + arm, center.y()));
  painter.drawLine(QPointF(center.x(), center.y() - arm), QPointF(center.x(), center.y() + arm));
  painter.drawEllipse(center, 2.5, 2.5);
}

void ImagePreviewWidget::paintEvent(QPaintEvent* event)
{
  Q_UNUSED(event);
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.fillRect(rect(), QColor(14, 18, 24));

  const QRect imageRectValue = displayedImageRect();
  if (image_.isNull() || imageRectValue.isEmpty())
  {
    painter.setPen(QColor(148, 163, 184));
    painter.drawText(rect(), Qt::AlignCenter, localized(Text::PreviewNoImage));
    return;
  }

  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  painter.drawImage(imageRectValue, image_);

  if (!found_)
  {
    const QString label = localized(Text::PreviewNoMatch);
    QFont font = painter.font();
    font.setBold(true);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    const QRectF banner(0, 0, metrics.horizontalAdvance(label) + 28.0, metrics.height() + 14.0);
    QRectF centered = banner;
    centered.moveCenter(QRectF(imageRectValue).center());
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(8, 12, 18, 205));
    painter.drawRoundedRect(centered, 6.0, 6.0);
    painter.setPen(QColor(241, 245, 249));
    painter.drawText(centered, Qt::AlignCenter, label);
    return;
  }

  const bool hit = score_ + 1e-9 >= threshold_;
  const QColor color = matchColor();
  const QRectF match = displayedMatchRect();
  QPen pen(color, 2.0);
  if (!hit)
  {
    pen.setStyle(Qt::DashLine);
  }
  painter.setPen(pen);
  painter.setBrush(QColor(color.red(), color.green(), color.blue(), 45));
  painter.drawRect(match);
  painter.setBrush(Qt::NoBrush);

  // Selection handles: eight small white squares with the match colour border,
  // mirroring the reference image's crop frame.
  const qreal handle = 7.0;
  const QList<QPointF> handles = {
      match.topLeft(), QPointF(match.center().x(), match.top()), match.topRight(),
      QPointF(match.right(), match.center().y()), match.bottomRight(),
      QPointF(match.center().x(), match.bottom()), match.bottomLeft(),
      QPointF(match.left(), match.center().y())};
  for (const QPointF& point : handles)
  {
    const QRectF square(point.x() - handle / 2.0, point.y() - handle / 2.0, handle, handle);
    painter.setPen(QPen(color, 1.0));
    painter.setBrush(QColor(255, 255, 255, 235));
    painter.drawRect(square);
  }
  painter.setBrush(Qt::NoBrush);

  if (targetSet_)
  {
    drawCrosshair(painter, QPointF(widgetPointForDesktop(target_)),
                  hit ? QColor(255, 214, 10) : color);
  }
}

void ImagePreviewWidget::mousePressEvent(QMouseEvent* event)
{
  if (event->button() != Qt::LeftButton || !clickEnabled())
  {
    QWidget::mousePressEvent(event);
    return;
  }
  if (!displayedImageRect().contains(event->position().toPoint()))
  {
    QWidget::mousePressEvent(event);
    return;
  }
  emit desktopPointClicked(desktopPointAt(event->position().toPoint()));
  event->accept();
}

InlineImageObject* InlineImageObject::instance()
{
  static InlineImageObject* handler = nullptr;
  if (handler == nullptr)
  {
    // Parented to the application so the handler always outlives documents.
    // registration itself is per document layout (Editor::setupDocument).
    handler = new InlineImageObject(qApp);
  }
  return handler;
}

QString InlineImageObject::formatPath(const QTextFormat& format)
{
  return format.property(kInlineImagePathProperty).toString();
}

bool InlineImageObject::isImagePath(const QString& path)
{
  static const QStringList extensions = {QStringLiteral("png"),  QStringLiteral("jpg"),
                                         QStringLiteral("jpeg"), QStringLiteral("bmp"),
                                         QStringLiteral("gif"),  QStringLiteral("webp")};
  const QString suffix = QFileInfo(path).suffix().toLower();
  return !suffix.isEmpty() && extensions.contains(suffix);
}

QString InlineImageObject::absolutePathFor(const QTextDocument* document, const QString& path)
{
  return resolvedPath(document, path);
}

ImageSettings InlineImageObject::settingsFromFormat(const QTextCharFormat& format)
{
  ImageSettings settings;
  settings.path = formatPath(format);

  const QVariant similarity = format.property(kInlineImageSimilarityProperty);
  if (similarity.isValid())
  {
    settings.similarity = similarity.toDouble();
  }
  const QVariant offsetX = format.property(kInlineImageOffsetXProperty);
  if (offsetX.isValid())
  {
    settings.offsetX = offsetX.toInt();
  }
  const QVariant offsetY = format.property(kInlineImageOffsetYProperty);
  if (offsetY.isValid())
  {
    settings.offsetY = offsetY.toInt();
  }
  const auto key = format.property(kInlineImageAlgorithmProperty).toString();
  if (engineAlgorithms().contains(key)) settings.algorithm = key;
  settings.exact = format.property(kInlineImageExactProperty).toBool();
  return settings;
}

void InlineImageObject::applyToFormat(QTextCharFormat& format, const ImageSettings& settings)
{
  format.setObjectType(kInlineImageObjectType);
  format.setProperty(kInlineImagePathProperty, settings.path);
  format.setProperty(kInlineImageSimilarityProperty, settings.similarity);
  format.setProperty(kInlineImageOffsetXProperty, settings.offsetX);
  format.setProperty(kInlineImageOffsetYProperty, settings.offsetY);
  format.setProperty(kInlineImageAlgorithmProperty, settings.algorithm);
  format.setProperty(kInlineImageExactProperty, settings.exact);
}

QString InlineImageObject::quotedPath(const QString& path)
{
  QString escaped = path;
  escaped.replace(QLatin1Char('\\'), QLatin1String("\\\\"));
  escaped.replace(QLatin1Char('"'), QLatin1String("\\\""));
  return QStringLiteral("\"") + escaped + QStringLiteral("\"");
}

QString InlineImageObject::expressionFor(const ImageSettings& settings)
{
  if (settings.isDefault())
  {
    return quotedPath(settings.path);
  }

  QString expression = QStringLiteral("Pattern(") + quotedPath(settings.path) + QLatin1Char(')');
  if (settings.algorithm != QStringLiteral("auto"))
    expression += QStringLiteral(".algorithm(") + quotedPath(settings.algorithm) + QLatin1Char(')');
  if (!similarityIsDefault(settings.similarity))
  {
    expression += QStringLiteral(".similar(") + QString::number(settings.similarity, 'f', 2) +
                  QLatin1Char(')');
  }
  if (settings.offsetX != 0 || settings.offsetY != 0)
  {
    expression += QStringLiteral(".target_offset(") + QString::number(settings.offsetX) +
                  QStringLiteral(", ") + QString::number(settings.offsetY) + QLatin1Char(')');
  }
  if (settings.exact)
  {
    expression += QStringLiteral(".exact()");
  }
  return expression;
}

InlineImageObject::InlineImageObject(QObject* parent) : QObject(parent)
{
}

void InlineImageObject::clearCache()
{
  thumbnails_.clear();
}

QImage InlineImageObject::thumbnail(const QString& absolutePath) const
{
  const auto cached = thumbnails_.constFind(absolutePath);
  if (cached != thumbnails_.constEnd())
  {
    return cached.value();
  }

  QImage image;
  QImageReader reader(absolutePath);
  reader.setAutoTransform(true);
  const QSize sourceSize = reader.size();
  if (sourceSize.isValid() &&
      (sourceSize.width() > kMaxThumbnailWidth || sourceSize.height() > kMaxThumbnailHeight))
  {
    // Scale in the decoder: a 4K screenshot never has to be fully decoded just
    // to be shown as a ~300 px thumbnail.
    reader.setScaledSize(
        sourceSize.scaled(QSize(kMaxThumbnailWidth, kMaxThumbnailHeight), Qt::KeepAspectRatio));
  }
  image = reader.read();

  thumbnails_.insert(absolutePath, image);
  return image;
}

QSizeF InlineImageObject::intrinsicSize(QTextDocument* document, int positionInDocument,
                                        const QTextFormat& format)
{
  Q_UNUSED(positionInDocument);

  // The inline object is capped at one code line of the document font. Padding
  // is included in that budget so the layout line never exceeds the cap.
  const QFont font = document != nullptr ? document->defaultFont() : QFont();
  const qreal lineSpacing = qMax(1.0, QFontMetricsF(font).lineSpacing());
  const qreal maxHeight = kMaxImageHeightLines * lineSpacing;
  const qreal maxContentWidth = qMax(1.0, kMaxImageWidth - 2.0 * kObjectPadding);
  const qreal maxContentHeight = qMax(1.0, maxHeight - 2.0 * kObjectPadding);

  const QString path = formatPath(format);
  const QImage image = path.isEmpty() ? QImage() : thumbnail(resolvedPath(document, path));
  if (image.isNull())
  {
    // A missing image still occupies at most one line. Leave the padding
    // budget out of the placeholder height: on a line that also contains text
    // the layout adds the object padding back to the line box.
    return QSizeF(qMin(kMaxImageWidth, kMissingImageWidth),
                  qMax(1.0, maxHeight - 2.0 * kObjectPadding));
  }

  const QSizeF content =
      QSizeF(image.size()).scaled(QSizeF(maxContentWidth, maxContentHeight), Qt::KeepAspectRatio);
  return QSizeF(content.width() + 2.0 * kObjectPadding, content.height() + 2.0 * kObjectPadding);
}

void InlineImageObject::drawObject(QPainter* painter, const QRectF& rect, QTextDocument* document,
                                   int positionInDocument, const QTextFormat& format)
{
  Q_UNUSED(positionInDocument);
  const QString path = formatPath(format);
  const QImage image = path.isEmpty() ? QImage() : thumbnail(resolvedPath(document, path));

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setRenderHint(QPainter::SmoothPixmapTransform, true);

  const QRectF frame = rect.adjusted(0.5, 0.5, -0.5, -0.5);
  if (!image.isNull())
  {
    const QRectF content =
        rect.adjusted(kObjectPadding, kObjectPadding, -kObjectPadding, -kObjectPadding);
    const QSizeF targetSize = QSizeF(image.size()).scaled(content.size(), Qt::KeepAspectRatio);
    QRectF target(QPointF(0.0, 0.0), targetSize);
    target.moveCenter(content.center());
    painter->drawImage(target, image);

    QPen pen(QColor(128, 128, 128, 110));
    pen.setWidthF(1.0);
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(frame, 2.0, 2.0);
  }
  else
  {
    QPen pen(QColor(190, 120, 90), 1.0, Qt::DashLine);
    painter->setPen(pen);
    painter->setBrush(QColor(190, 120, 90, 30));
    painter->drawRoundedRect(frame, 2.0, 2.0);

    QFont font = painter->font();
    font.setPointSizeF(qMax(7.0, font.pointSizeF() - 1.0));
    painter->setFont(font);
    painter->setPen(QColor(175, 115, 88));

    const QString label = path.isEmpty()
                              ? QStringLiteral("missing image")
                              : QFileInfo(path).fileName() + QStringLiteral("  (missing)");
    const QFontMetricsF metrics(font);
    const QString elided =
        metrics.elidedText(label, Qt::ElideMiddle, qMax(10.0, rect.width() - 8.0));
    painter->drawText(rect.adjusted(4.0, 0.0, -4.0, 0.0), Qt::AlignCenter, elided);
  }
  painter->restore();
}

// ---------------------------------------------------------------------------
// ImageSettingsDialog
// ---------------------------------------------------------------------------

namespace
{

Text algorithmText(const QString& key)
{
  if (key == QLatin1String("sqdiff"))
  {
    return Text::PreviewAlgorithmSqdiff;
  }
  if (key == QLatin1String("ccorr"))
  {
    return Text::PreviewAlgorithmCcorr;
  }
  if (key == QLatin1String("ccoeff"))
  {
    return Text::PreviewAlgorithmCcoeff;
  }
  return Text::PreviewAlgorithmAuto;
}

// Geometric rectangle centre. QRect::center() uses (left + right) / 2 with
// integer division, which is half a pixel off for even sizes; the Pattern
// offset convention is x + w/2, y + h/2.
QPoint matchCenter(const QRect& rect)
{
  return QPoint(rect.x() + rect.width() / 2, rect.y() + rect.height() / 2);
}

} // namespace

ImageSettingsDialog::ImageSettingsDialog(const ImageSettings& settings, QWidget* parent)
    : QDialog(parent)
{
  setObjectName(QStringLiteral("imageSettingsDialog"));
  setWindowTitle(localized(Text::ImageSettingsTitle));
  resize(668, 562);
  setSizeGripEnabled(true);
  offsetX_ = qBound(kMinImageOffset, settings.offsetX, kMaxImageOffset);
  offsetY_ = qBound(kMinImageOffset, settings.offsetY, kMaxImageOffset);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(18, 16, 18, 16);
  layout->setSpacing(10);
  auto* form = new QFormLayout();
  form->setSpacing(8);
  form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

  pathEdit_ = new QLineEdit(settings.path, this);
  pathEdit_->setObjectName(QStringLiteral("imagePathEdit"));
  auto* browseButton = new QPushButton(localized(Text::ImageSettingsBrowse), this);
  browseButton->setObjectName(QStringLiteral("imageBrowseButton"));
  connect(browseButton, &QPushButton::clicked, this, &ImageSettingsDialog::browseForImage);
  auto* pathRow = new QHBoxLayout();
  pathRow->addWidget(pathEdit_, 1);
  pathRow->addWidget(browseButton);
  form->addRow(localized(Text::ImageSettingsPath), pathRow);

  algorithmCombo_ = new QComboBox(this);
  algorithmCombo_->setObjectName(QStringLiteral("imageAlgorithmCombo"));
  const QStringList algorithms = engineAlgorithms();
  for (const QString& key : algorithms)
  {
    const bool zh = Translator::instance().language() == Lang::Chinese;
    QString label;
    if (key == "gray") label = zh ? "灰度结构 (gray)" : "Grayscale structure (gray)";
    else if (key == "edge") label = zh ? "边缘轮廓 (edge)" : "Edge contours (edge)";
    else if (key == "chroma") label = zh ? "Lab 色度 (chroma)" : "Lab chroma (chroma)";
    else label = localized(algorithmText(key));
    algorithmCombo_->addItem(label, key);
  }
  algorithmCombo_->setCurrentIndex(qMax(0, algorithmCombo_->findData(settings.algorithm)));
  auto* algorithmRow = new QHBoxLayout();
  algorithmRow->addWidget(algorithmCombo_);

  exactCheck_ = new QCheckBox(localized(Text::ImageSettingsExact), this);
  exactCheck_->setObjectName(QStringLiteral("imageExactCheck"));
  exactCheck_->setChecked(settings.exact);
  algorithmRow->addWidget(exactCheck_);
  algorithmRow->addStretch();
  form->addRow(localized(Text::PreviewAlgorithm), algorithmRow);
  layout->addLayout(form);

  tabs_ = new QTabWidget(this);
  tabs_->setObjectName(QStringLiteral("imageSettingsTabs"));
  tabs_->setDocumentMode(true);

  // --- Match preview tab -------------------------------------------------
  auto* previewTab = new QWidget(tabs_);
  auto* previewLayout = new QVBoxLayout(previewTab);
  previewLayout->setContentsMargins(10, 10, 10, 10);
  previewLayout->setSpacing(8);

  preview_ = new ImagePreviewWidget(previewTab);
  preview_->setObjectName(QStringLiteral("imagePreview"));
  preview_->setMinimumHeight(240);
  previewLayout->addWidget(preview_, 1);

  previewStatusLabel_ = new QLabel(previewTab);
  previewStatusLabel_->setObjectName(QStringLiteral("imagePreviewStatus"));
  previewStatusLabel_->setWordWrap(true);
  previewStatusLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

  clickInfoLabel_ = new QLabel(previewTab);
  clickInfoLabel_->setObjectName(QStringLiteral("imageClickInfo"));
  clickInfoLabel_->setWordWrap(true);
  clickInfoLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

  auto* similarityRow = new QHBoxLayout();
  similarityRow->setSpacing(10);
  similaritySlider_ = new QSlider(Qt::Horizontal, previewTab);
  similaritySlider_->setObjectName(QStringLiteral("imageSimilaritySlider"));
  similaritySlider_->setRange(qRound(kMinImageSimilarity * 100.0),
                              qRound(kMaxImageSimilarity * 100.0));
  similaritySlider_->setSingleStep(1);
  similaritySlider_->setPageStep(1);
  similaritySlider_->setTracking(true);
  similaritySlider_->setTickPosition(QSlider::TicksBelow);
  similaritySlider_->setTickInterval(5);
  similaritySlider_->setStyleSheet(QStringLiteral(
      "QSlider::groove:horizontal{height:6px;border-radius:3px;"
      "background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #f7b7c8,stop:0.5 #e86f9f,stop:1 #b23f72);}"
      "QSlider::handle:horizontal{width:14px;margin:-5px 0;border-radius:7px;"
      "background:#ffffff;border:1px solid #b23f72;}"));
  const int initialSimilarity =
      qBound(similaritySlider_->minimum(), qRound(settings.similarity * 100.0),
             similaritySlider_->maximum());
  similaritySlider_->setValue(initialSimilarity);
  similarityValueLabel_ = new QLabel(QString::number(initialSimilarity / 100.0, 'f', 2), previewTab);
  similarityValueLabel_->setObjectName(QStringLiteral("imageSimilarityValue"));
  similarityValueLabel_->setMinimumWidth(44);
  similarityValueLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  previewScoreLabel_ = new QLabel(previewTab);
  previewScoreLabel_->setObjectName(QStringLiteral("imagePreviewScore"));
  previewScoreLabel_->setMinimumWidth(100);
  previewScoreLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  const bool zh = Translator::instance().language() == Lang::Chinese;
  similarityRow->addWidget(new QLabel(zh ? QStringLiteral("匹配阈值") : QStringLiteral("Match threshold"), previewTab));
  similarityRow->addWidget(similaritySlider_, 1);
  similarityRow->addWidget(similarityValueLabel_);


  previewLayout->addWidget(previewStatusLabel_);
  previewLayout->addLayout(similarityRow);
  previewScoreLabel_->setAlignment(Qt::AlignLeft);
  previewLayout->addWidget(previewScoreLabel_);
  tabs_->addTab(previewTab, localized(Text::ImageSettingsMatchTab));

  // --- Target offset tab -------------------------------------------------
  auto* offsetTab = new QWidget(tabs_);
  auto* offsetLayout = new QVBoxLayout(offsetTab);
  offsetLayout->setContentsMargins(10, 10, 10, 10);
  offsetLayout->setSpacing(8);

  offsetPreview_ = new ImagePreviewWidget(offsetTab);
  offsetPreview_->setObjectName(QStringLiteral("imageOffsetPreview"));
  offsetPreview_->setMinimumHeight(240);
  offsetLayout->addWidget(offsetPreview_, 1);

  auto* offsetRow = new QHBoxLayout();
  offsetRow->setSpacing(8);
  auto* offsetTitle = new QLabel(localized(Text::ImageSettingsOffsetTab), offsetTab);
  offsetTitle->setObjectName(QStringLiteral("imageOffsetTitle"));
  offsetXSpin_ = new QSpinBox(offsetTab);
  offsetXSpin_->setObjectName(QStringLiteral("imageOffsetXSpin"));
  offsetXSpin_->setRange(kMinImageOffset, kMaxImageOffset);
  offsetXSpin_->setValue(offsetX_);
  offsetYSpin_ = new QSpinBox(offsetTab);
  offsetYSpin_->setObjectName(QStringLiteral("imageOffsetYSpin"));
  offsetYSpin_->setRange(kMinImageOffset, kMaxImageOffset);
  offsetYSpin_->setValue(offsetY_);
  offsetRow->addWidget(offsetTitle);
  offsetRow->addWidget(new QLabel(QStringLiteral("X:"), offsetTab));
  offsetRow->addWidget(offsetXSpin_);
  offsetRow->addWidget(new QLabel(QStringLiteral("Y:"), offsetTab));
  offsetRow->addWidget(offsetYSpin_);
  offsetRow->addStretch(1);
  offsetLayout->addLayout(offsetRow);
  offsetLayout->addWidget(clickInfoLabel_);

  auto* center = new QPushButton(Translator::instance().language() == Lang::Chinese ? QStringLiteral("偏移归零") : QStringLiteral("Reset offset"), offsetTab);
  center->setObjectName(QStringLiteral("imageResetOffset"));
  offsetRow->addWidget(center);
  connect(center, &QPushButton::clicked, this, [this] { offsetXSpin_->setValue(0); offsetYSpin_->setValue(0); });

  // Kept for the existing self-test contract; the spin boxes are the visible
  // editors now, so the labels are only the programmatic mirror.
  offsetXLabel_ = new QLabel(QString::number(offsetX_), offsetTab);
  offsetXLabel_->setObjectName(QStringLiteral("imageOffsetXLabel"));
  offsetXLabel_->setVisible(false);
  offsetYLabel_ = new QLabel(QString::number(offsetY_), offsetTab);
  offsetYLabel_->setObjectName(QStringLiteral("imageOffsetYLabel"));
  offsetYLabel_->setVisible(false);
  offsetLayout->addWidget(offsetXLabel_);
  offsetLayout->addWidget(offsetYLabel_);
  tabs_->addTab(offsetTab, localized(Text::ImageSettingsOffsetTab));

  auto* footer = new QHBoxLayout();
  footer->addStretch();
  auto* ok = new QPushButton(localized(Text::PrefsOk), this);
  auto* cancel = new QPushButton(localized(Text::PrefsCancel), this);
  ok->setObjectName("imageOk"); cancel->setObjectName("imageCancel");
  footer->addWidget(ok); footer->addWidget(cancel);
  ok->setDefault(true);
  connect(ok, &QPushButton::clicked, this, &QDialog::accept);
  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
  layout->addWidget(tabs_, 1);
  layout->addLayout(footer);

  // The threshold only re-colours the already computed match: it must not
  // trigger another engine call. The algorithm, on the other hand, changes the
  // engine answer and therefore re-runs the CLI against the same screenshot.
  connect(similaritySlider_, &QSlider::valueChanged, this,
          [this](int value)
          {
            similarityValueLabel_->setText(QString::number(value / 100.0, 'f', 2));
            refreshPreview();
          });
  connect(exactCheck_, &QCheckBox::toggled, this, [this] { requeryAlgorithm(); });
  connect(algorithmCombo_, &QComboBox::currentIndexChanged, this,
          [this](int) { requeryAlgorithm(); });
  connect(preview_, &ImagePreviewWidget::desktopPointClicked, this,
          &ImageSettingsDialog::applyPreviewClick);
  connect(offsetPreview_, &ImagePreviewWidget::desktopPointClicked, this,
          &ImageSettingsDialog::applyPreviewClick);
  auto syncOffsets = [this](int)
  {
    offsetX_ = qBound(kMinImageOffset, offsetXSpin_->value(), kMaxImageOffset);
    offsetY_ = qBound(kMinImageOffset, offsetYSpin_->value(), kMaxImageOffset);
    if (previewFound_ && !previewDesktopRect_.isEmpty())
    {
      targetPoint_ = matchCenter(previewMatchRect_) + QPoint(offsetX_, offsetY_);
      targetSet_ = true;
    }
    refreshPreview();
  };
  connect(offsetXSpin_, &QSpinBox::valueChanged, this, syncOffsets);
  connect(offsetYSpin_, &QSpinBox::valueChanged, this, syncOffsets);

  refreshPreview();
}

ImageSettings ImageSettingsDialog::settings() const
{
  ImageSettings result;
  result.path = QDir::fromNativeSeparators(pathEdit_->text().trimmed());
  result.similarity = similarity();
  result.offsetX = offsetX_;
  result.offsetY = offsetY_;
  result.exact = exactCheck_->isChecked();
  result.algorithm = algorithm();
  return result;
}

QLineEdit* ImageSettingsDialog::pathEdit() const
{
  return pathEdit_;
}

QSlider* ImageSettingsDialog::similaritySlider() const
{
  return similaritySlider_;
}

double ImageSettingsDialog::similarity() const
{
  return similaritySlider_ != nullptr ? similaritySlider_->value() / 100.0
                                      : kDefaultImageSimilarity;
}

QLabel* ImageSettingsDialog::offsetXLabel() const
{
  return offsetXLabel_;
}

QLabel* ImageSettingsDialog::offsetYLabel() const
{
  return offsetYLabel_;
}

QSpinBox* ImageSettingsDialog::offsetXSpin() const
{
  return offsetXSpin_;
}

QSpinBox* ImageSettingsDialog::offsetYSpin() const
{
  return offsetYSpin_;
}

QTabWidget* ImageSettingsDialog::tabs() const
{
  return tabs_;
}

QCheckBox* ImageSettingsDialog::exactCheck() const
{
  return exactCheck_;
}

QComboBox* ImageSettingsDialog::algorithmCombo() const
{
  return algorithmCombo_;
}

QString ImageSettingsDialog::algorithm() const
{
  if (algorithmCombo_ == nullptr)
  {
    return QStringLiteral("auto");
  }
  const QString key = algorithmCombo_->currentData().toString();
  return key.isEmpty() ? QStringLiteral("auto") : key;
}

ImagePreviewWidget* ImageSettingsDialog::previewWidget() const
{
  return preview_;
}

QLabel* ImageSettingsDialog::previewStatusLabel() const
{
  return previewStatusLabel_;
}

QLabel* ImageSettingsDialog::clickInfoLabel() const
{
  return clickInfoLabel_;
}

void ImageSettingsDialog::setPreview(const QImage& image, const QRect& desktopRect,
                                     const QRect& matchRectInImage, bool found, double score,
                                     const QString& statusText)
{
  previewImage_ = image;
  previewDesktopRect_ = desktopRect;
  previewStatusOverride_ = statusText;
  previewFound_ = found && !matchRectInImage.isEmpty() && !image.isNull() && !desktopRect.isEmpty();
  previewScore_ = previewFound_ ? score : 0.0;
  previewMatchRect_ = previewFound_ ? imageRectToDesktop(matchRectInImage) : QRect();
  if (previewFound_)
  {
    targetPoint_ = matchCenter(previewMatchRect_) + QPoint(offsetX_, offsetY_);
    targetSet_ = true;
  }
  else
  {
    targetPoint_ = QPoint();
    targetSet_ = false;
  }
  refreshPreview();
}

void ImageSettingsDialog::setPreviewForTest(const QImage& image, const QRect& matchRectInImage,
                                            double score)
{
  if (image.isNull())
  {
    setPreview(image, QRect(), QRect(), false, 0.0, localized(Text::PreviewNoImage));
    return;
  }
  const QRect desktopRect(0, 0, image.width(), image.height());
  setPreview(image, desktopRect, matchRectInImage, !matchRectInImage.isEmpty(), score);
}

void ImageSettingsDialog::setPreviewContext(const QString& targetImagePath,
                                            const QString& sourceImagePath,
                                            const QString& engineExecutable)
{
  previewTargetPath_ = targetImagePath;
  previewSourcePath_ = sourceImagePath;
  enginePath_ = engineExecutable;
}

void ImageSettingsDialog::setPreviewError(const QString& error)
{
  previewStatusOverride_ = error;
  previewFound_ = false;
  previewScore_ = 0.0;
  previewMatchRect_ = QRect();
  targetSet_ = false;
  refreshPreview();
}

QRect ImageSettingsDialog::matchRect() const
{
  return previewFound_ ? previewMatchRect_ : QRect();
}

QPoint ImageSettingsDialog::targetPoint() const
{
  return targetSet_ ? targetPoint_ : QPoint();
}

bool ImageSettingsDialog::matchAboveThreshold() const
{
  return previewFound_ && previewScore_ + 1e-9 >= similarity();
}

QColor ImageSettingsDialog::matchRectColor() const
{
  return preview_ != nullptr ? preview_->matchColor() : QColor();
}

QRect ImageSettingsDialog::previewImageRect() const
{
  return preview_ != nullptr ? preview_->imageRect() : QRect();
}

QPoint ImageSettingsDialog::previewPointForDesktop(const QPoint& desktopPoint) const
{
  return preview_ != nullptr ? preview_->widgetPointForDesktop(desktopPoint) : QPoint();
}

void ImageSettingsDialog::refreshPreview()
{
  const bool available = !previewImage_.isNull() && !previewDesktopRect_.isEmpty();
  const double threshold = similarity();
  const bool hit = previewFound_ && previewScore_ + 1e-9 >= threshold;

  if (preview_ != nullptr)
  {
    preview_->setPreview(previewImage_, previewDesktopRect_, previewMatchRect_,
                         previewFound_ && available, previewScore_, threshold, targetPoint_,
                         targetSet_ && available);
  }
  if (offsetPreview_ != nullptr)
  {
    offsetPreview_->setPreview(previewImage_, previewDesktopRect_, previewMatchRect_,
                               previewFound_ && available, previewScore_, threshold, targetPoint_,
                               targetSet_ && available);
  }

  if (previewScoreLabel_ != nullptr)
  {
    const bool zh = Translator::instance().language() == Lang::Chinese;
    const QString score = previewFound_ ? QString::number(previewScore_, 'f', 2) : QStringLiteral("—");
    previewScoreLabel_->setText((zh ? QStringLiteral("当前画面最高置信度：%1") : QStringLiteral("Highest confidence in this frame: %1")).arg(score));
  }

  if (offsetXSpin_ != nullptr && offsetXSpin_->value() != offsetX_)
  {
    const QSignalBlocker blocker(offsetXSpin_);
    offsetXSpin_->setValue(offsetX_);
  }
  if (offsetYSpin_ != nullptr && offsetYSpin_->value() != offsetY_)
  {
    const QSignalBlocker blocker(offsetYSpin_);
    offsetYSpin_->setValue(offsetY_);
  }

  if (previewStatusLabel_ != nullptr)
  {
    QString status;
    if (!available)
    {
      status = previewStatusOverride_.isEmpty() ? localized(Text::PreviewNoImage)
                                                : previewStatusOverride_;
    }
    else if (!previewStatusOverride_.isEmpty() || !previewFound_)
    {
      status = previewStatusOverride_.isEmpty() ? localized(Text::PreviewNoMatch) : previewStatusOverride_;
    }
    previewStatusLabel_->setVisible(!status.isEmpty());
    previewStatusLabel_->setText(status);
  }

  if (clickInfoLabel_ != nullptr)
  {
    QString clickInfo;
    if (!available || !previewFound_)
    {
      clickInfo = localized(Text::PreviewClickNoMatch);
    }
    else if (!hit)
    {
      clickInfo = localized(Text::PreviewBelowThresholdFmt)
                      .arg(previewScore_, 0, 'f', 2)
                      .arg(threshold, 0, 'f', 2);
    }
    else if (targetSet_)
    {
      clickInfo = localized(Text::PreviewClickInfoFmt)
                      .arg(targetPoint_.x())
                      .arg(targetPoint_.y())
                      .arg(offsetX_)
                      .arg(offsetY_);
    }
    else
    {
      clickInfo = localized(Text::PreviewClickHint);
    }
    clickInfoLabel_->setText(clickInfo);
  }

  updateOffsetLabels();
}

void ImageSettingsDialog::requeryAlgorithm()
{
  if (updatingAlgorithm_)
  {
    return;
  }
  const QString engine = enginePath_.isEmpty() ? locateEngineExecutable() : enginePath_;
  const bool available = !previewImage_.isNull() && !previewDesktopRect_.isEmpty();
  if (!available || previewSourcePath_.isEmpty())
  {
    refreshPreview();
    return;
  }

  if (engine.isEmpty() || !QFileInfo::exists(engine))
  {
    previewFound_ = false;
    previewScore_ = 0.0;
    previewMatchRect_ = QRect();
    targetSet_ = false;
    previewStatusOverride_ = localized(Text::PreviewEngineMissing);
    refreshPreview();
    return;
  }

  QString error;
  const EngineMatch match =
      runEngineFind(engine, targetPathForQuery(), previewSourcePath_, algorithm(), 5000, &error, exactCheck_->isChecked() || similarity() >= 0.99);
  if (!match.found)
  {
    previewFound_ = false;
    previewScore_ = 0.0;
    previewMatchRect_ = QRect();
    targetSet_ = false;
    previewStatusOverride_ = error.isEmpty() ? localized(Text::PreviewNoMatch) : error;
  }
  else
  {
    previewFound_ = true;
    previewScore_ = match.score;
    previewMatchRect_ = imageRectToDesktop(match.rect);
    targetPoint_ = matchCenter(previewMatchRect_) + QPoint(offsetX_, offsetY_);
    targetSet_ = true;
    previewStatusOverride_.clear();
  }
  refreshPreview();
}

void ImageSettingsDialog::applyPreviewClick(const QPoint& desktopPoint)
{
  if (!previewFound_ || previewDesktopRect_.isEmpty())
  {
    refreshPreview();
    return;
  }
  if (previewScore_ + 1e-9 < similarity())
  {
    // The rectangle is below the threshold: the click remains disabled and the
    // hint tells the user to lower the similarity first.
    refreshPreview();
    return;
  }

  const QPoint center = matchCenter(previewMatchRect_);
  offsetX_ = qBound(kMinImageOffset, desktopPoint.x() - center.x(), kMaxImageOffset);
  offsetY_ = qBound(kMinImageOffset, desktopPoint.y() - center.y(), kMaxImageOffset);
  targetPoint_ = QPoint(center.x() + offsetX_, center.y() + offsetY_);
  targetSet_ = true;
  refreshPreview();
}

void ImageSettingsDialog::updateOffsetLabels()
{
  if (offsetXLabel_ != nullptr)
  {
    offsetXLabel_->setText(QString::number(offsetX_));
  }
  if (offsetYLabel_ != nullptr)
  {
    offsetYLabel_->setText(QString::number(offsetY_));
  }
}

QRect ImageSettingsDialog::imageRectToDesktop(const QRect& rect) const
{
  if (rect.isEmpty() || previewDesktopRect_.isEmpty() || previewImage_.isNull())
  {
    return {};
  }
  const qreal scaleX = previewImage_.width() / static_cast<qreal>(previewDesktopRect_.width());
  const qreal scaleY = previewImage_.height() / static_cast<qreal>(previewDesktopRect_.height());
  if (scaleX <= 0.0 || scaleY <= 0.0)
  {
    return {};
  }
  const int x = previewDesktopRect_.x() + qRound(rect.x() / scaleX);
  const int y = previewDesktopRect_.y() + qRound(rect.y() / scaleY);
  const int width = qMax(1, qRound(rect.width() / scaleX));
  const int height = qMax(1, qRound(rect.height() / scaleY));
  return QRect(x, y, width, height);
}

QString ImageSettingsDialog::targetPathForQuery() const
{
  const QString candidate = QDir::fromNativeSeparators(pathEdit_->text().trimmed());
  if (!candidate.isEmpty())
  {
    const QFileInfo info(candidate);
    if (info.isAbsolute() && info.exists())
    {
      return info.absoluteFilePath();
    }
  }
  return previewTargetPath_;
}

void ImageSettingsDialog::browseForImage()
{
  const QString current = pathEdit_->text().trimmed();
  const QString startDirectory = current.isEmpty() ? QString() : QFileInfo(current).absolutePath();
  const QString path = QFileDialog::getOpenFileName(this, localized(Text::InsertImageTitle),
                                                    startDirectory, localized(Text::ImageFilter));
  if (!path.isEmpty())
  {
    pathEdit_->setText(QDir::fromNativeSeparators(path));
  }
}

} // namespace visipilot::ide
