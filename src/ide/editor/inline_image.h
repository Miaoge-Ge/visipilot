// Inline screenshot object used by the Step 18 editor.
//
// A script keeps its image references as ordinary quoted strings ("button.png"),
// which is what SikuliX and the visipilot.runner understand, or as Pattern(...)
// expressions carrying match tuning (similarity, target offset, exact). While
// editing, such a reference is represented by a U+FFFC object-replacement
// character carrying a QTextCharFormat whose objectType is
// kInlineImageObjectType and whose user properties hold the path and the
// Pattern settings. Editor::scriptText() turns those objects back into source
// text: a plain quoted path for default settings, a Pattern expression
// otherwise.
//
// The handler is a process-wide singleton because
// QAbstractTextDocumentLayout::registerHandler() is static: every document of
// the same object type shares one handler, so it must outlive every editor.

#pragma once

#include <QColor>
#include <QDialog>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QTextFormat>
#include <QTextObjectInterface>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QMouseEvent;
class QPaintEvent;
class QPainter;
class QSlider;
class QSpinBox;
class QTabWidget;
class QTextCharFormat;

namespace visipilot::ide
{

// QTextFormat::UserObject is the first free object type; the +0x0C01 keeps the
// IDE's private range clearly separated from any future Qt built-in type.
inline constexpr int kInlineImageObjectType = QTextFormat::UserObject + 0x0C01;

// User properties on the object char format. kInlineImagePathProperty stores
// the path exactly as it is written in the script; the remaining properties
// store the Pattern(...) tuning. Missing properties mean the defaults.
inline constexpr int kInlineImagePathProperty = QTextFormat::UserProperty + 0x0C01;
inline constexpr int kInlineImageSimilarityProperty = QTextFormat::UserProperty + 0x0C02;
inline constexpr int kInlineImageOffsetXProperty = QTextFormat::UserProperty + 0x0C03;
inline constexpr int kInlineImageOffsetYProperty = QTextFormat::UserProperty + 0x0C04;
inline constexpr int kInlineImageExactProperty = QTextFormat::UserProperty + 0x0C05;

inline constexpr int kInlineImageAlgorithmProperty = QTextFormat::UserProperty + 0x0C06;

// Defaults and dialog ranges for the Pattern tuning. The defaults serialize as
// a bare quoted path so existing scripts and tests stay byte-compatible.
inline constexpr double kDefaultImageSimilarity = 0.70;
inline constexpr double kMinImageSimilarity = 0.10;
inline constexpr double kMaxImageSimilarity = 1.00;
inline constexpr int kMinImageOffset = -9999;
inline constexpr int kMaxImageOffset = 9999;

struct ImageSettings
{
  QString path;
  double similarity = kDefaultImageSimilarity;
  int offsetX = 0;
  int offsetY = 0;
  bool exact = false;
  QString algorithm = QStringLiteral("auto");

  bool isDefault() const;
};

bool operator==(const ImageSettings& left, const ImageSettings& right);
bool operator!=(const ImageSettings& left, const ImageSettings& right);

// One screenshot of the whole virtual desktop, taken after the IDE has hidden
// itself for the double-click preview. `image` is in device pixels; every
// coordinate passed to the dialog is in the logical space of `desktopRect`,
// which is what QScreen::geometry() uses.
struct DesktopPreview
{
  QImage image;
  QRect desktopRect;
  QString filePath; // Temporary PNG handed to the engine CLI.
  QString error;

  bool isValid() const;
};

// Parsed `visipilot find --json` result. `rect` is in the screenshot's pixels.
struct EngineMatch
{
  bool found = false;
  QRect rect;
  double score = 0.0;
  QString error;
};

// Grabs every QScreen with QScreen::grabWindow(0) and stitches the virtual
// desktop with CaptureOverlay::composeSelection(), then writes a temporary PNG.
DesktopPreview captureDesktopPreview();

// Same as captureDesktopPreview() for an already grabbed image (test hook and
// the editor's injected-capture path). The PNG file is still written because
// the engine CLI reads the screenshot from disk.
DesktopPreview previewFromImage(const QImage& image, const QRect& desktopRect);

// Engine lookup order: $VISIPILOT_ENGINE (authoritative when set), <ide>/visipilot.exe,
// <ide>/../bin/visipilot.exe and the build-tree .../src/cli/visipilot.exe. Returns an
// empty string when nothing exists.
QString locateEngineExecutable();

// Runs `find --image <target> --source <source> --similarity 0.01
// --algorithm <algorithm> --json` and parses the result. A NotFound error is a
// normal "not found" answer, not a failure.
EngineMatch runEngineFind(const QString& executable, const QString& targetImage,
                          const QString& sourceImage, const QString& algorithm,
                          int timeoutMs = 5000, QString* errorMessage = nullptr, bool exact = false);

// CLI spellings, in dialog order.
QStringList engineAlgorithms();

class InlineImageObject final : public QObject, public QTextObjectInterface
{
  Q_OBJECT
  Q_INTERFACES(QTextObjectInterface)

public:
  // Registers the handler on first use and returns the shared instance.
  static InlineImageObject* instance();

  // Path stored in the object format, empty when the format is not an image.
  static QString formatPath(const QTextFormat& format);

  // True for the file extensions Step 18 renders inline.
  static bool isImagePath(const QString& path);

  // Resolves a script-relative path against the document's base URL.
  static QString absolutePathFor(const QTextDocument* document, const QString& path);

  // Image settings stored in a char format (defaults when absent).
  static ImageSettings settingsFromFormat(const QTextCharFormat& format);
  // Writes path + Pattern tuning into a fresh object char format.
  static void applyToFormat(QTextCharFormat& format, const ImageSettings& settings);

  // Script spelling of a path / of a full settings record. Defaults produce a
  // bare quoted path; anything else produces a Pattern(...) expression.
  static QString quotedPath(const QString& path);
  static QString expressionFor(const ImageSettings& settings);

  QSizeF intrinsicSize(QTextDocument* document, int positionInDocument,
                       const QTextFormat& format) override;
  void drawObject(QPainter* painter, const QRectF& rect, QTextDocument* document,
                  int positionInDocument, const QTextFormat& format) override;

  // Drops the thumbnail cache (used when files on disk may have changed).
  void clearCache();

  // The inline object is capped to one line of the document font. The
  // thumbnail cache is decoded at a slightly larger bound so landscape,
  // portrait and ultra-wide sources all keep their aspect ratio.
  static constexpr int kMaxThumbnailWidth = 300;
  static constexpr int kMaxThumbnailHeight = 300;
  static constexpr qreal kMaxImageWidth = 300.0;
  static constexpr qreal kMaxImageHeightLines = 1.0;
  static constexpr qreal kObjectPadding = 2.0;

private:
  explicit InlineImageObject(QObject* parent);

  QImage thumbnail(const QString& absolutePath) const;

  mutable QHash<QString, QImage> thumbnails_;
};

// Clickable preview of the desktop screenshot. The widget keeps the logical
// virtual-desktop rectangle for coordinate mapping and paints the match
// rectangle plus the current target crosshair. Clicking is only allowed while a
// match above the active threshold exists.
class ImagePreviewWidget final : public QWidget
{
  Q_OBJECT

public:
  explicit ImagePreviewWidget(QWidget* parent = nullptr);

  void setPreview(const QImage& image, const QRect& desktopRect, const QRect& matchRect, bool found,
                  double score, double threshold, const QPoint& target, bool targetSet);
  void clearPreview();

  // Displayed screenshot rectangle in widget coordinates.
  QRect imageRect() const;
  QPoint desktopPointAt(const QPoint& widgetPoint) const;
  QPoint widgetPointForDesktop(const QPoint& desktopPoint) const;
  QColor matchColor() const;
  bool clickEnabled() const;

signals:
  void desktopPointClicked(const QPoint& desktopPoint);

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

private:
  QRect displayedImageRect() const;
  QRectF displayedMatchRect() const;
  void drawCrosshair(QPainter& painter, const QPointF& center, const QColor& color);

  QImage image_;
  QRect desktopRect_;
  QRect matchRect_;
  QPoint target_;
  bool found_ = false;
  bool targetSet_ = false;
  double score_ = 0.0;
  double threshold_ = kDefaultImageSimilarity;
};

// Double-click editor: path (browse / rename the reference), similarity,
// algorithm, click offset and the optional `.exact()` flag plus the desktop
// preview. The dialog only collects values; Editor::setImageSettings() writes
// them into the QTextCharFormat. The preview is fed with
// Editor::editImageSettings() (real screenshot + engine CLI) or with
// setPreviewForTest() so CTest never depends on the live desktop.
class ImageSettingsDialog final : public QDialog
{
  Q_OBJECT

public:
  explicit ImageSettingsDialog(const ImageSettings& settings, QWidget* parent = nullptr);

  ImageSettings settings() const;

  QLineEdit* pathEdit() const;
  QSlider* similaritySlider() const;
  double similarity() const;
  QLabel* offsetXLabel() const;
  QLabel* offsetYLabel() const;
  QSpinBox* offsetXSpin() const;
  QSpinBox* offsetYSpin() const;
  QTabWidget* tabs() const;
  QCheckBox* exactCheck() const;
  QComboBox* algorithmCombo() const;
  QString algorithm() const;
  ImagePreviewWidget* previewWidget() const;
  QLabel* previewStatusLabel() const;
  QLabel* clickInfoLabel() const;

  // Full preview. `matchRectInImage` uses the screenshot's pixel coordinates
  // (exactly what the engine prints); the dialog converts it to the logical
  // virtual-desktop space and remembers it for painting and click mapping.
  void setPreview(const QImage& image, const QRect& desktopRect, const QRect& matchRectInImage,
                  bool found, double score, const QString& statusText = QString());
  // Test hook: the image is assumed to be 1:1 with a desktop at (0, 0).
  void setPreviewForTest(const QImage& image, const QRect& matchRectInImage, double score);
  // Paths used when the algorithm combo changes; the engine is re-invoked
  // against the same screenshot without taking a new one.
  void setPreviewContext(const QString& targetImagePath, const QString& sourceImagePath,
                         const QString& engineExecutable);
  void setPreviewError(const QString& error);

  // Verification helpers for CTest.
  QRect matchRect() const; // Logical virtual-desktop coordinates.
  QPoint targetPoint() const;
  bool matchAboveThreshold() const;
  QColor matchRectColor() const;
  QRect previewImageRect() const;
  QPoint previewPointForDesktop(const QPoint& desktopPoint) const;

private:
  void browseForImage();
  void refreshPreview();
  void requeryAlgorithm();
  void applyPreviewClick(const QPoint& desktopPoint);
  void updateOffsetLabels();
  QRect imageRectToDesktop(const QRect& rect) const;
  QString targetPathForQuery() const;


private:
  QLineEdit* pathEdit_ = nullptr;
  QSlider* similaritySlider_ = nullptr;
  QLabel* similarityValueLabel_ = nullptr;
  QLabel* offsetXLabel_ = nullptr;
  QLabel* offsetYLabel_ = nullptr;
  QSpinBox* offsetXSpin_ = nullptr;
  QSpinBox* offsetYSpin_ = nullptr;
  QTabWidget* tabs_ = nullptr;
  QCheckBox* exactCheck_ = nullptr;
  QComboBox* algorithmCombo_ = nullptr;
  ImagePreviewWidget* preview_ = nullptr;
  ImagePreviewWidget* offsetPreview_ = nullptr;
  QLabel* previewStatusLabel_ = nullptr;
  QLabel* clickInfoLabel_ = nullptr;
  QLabel* previewScoreLabel_ = nullptr;

  QImage previewImage_;
  QRect previewDesktopRect_;
  QRect previewMatchRect_;
  QPoint targetPoint_;
  QString previewStatusOverride_;
  QString previewTargetPath_;
  QString previewSourcePath_;
  QString enginePath_;
  bool previewFound_ = false;
  bool targetSet_ = false;
  bool updatingAlgorithm_ = false;
  double previewScore_ = 0.0;
  int offsetX_ = 0;
  int offsetY_ = 0;
};

} // namespace visipilot::ide
