#include "CaptureOverlay.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QColorDialog>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QScreen>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

namespace qshot {

namespace {

const QVector<QColor> kPaletteColors = {
    QColor(0xFF, 0x3B, 0x30), // QQ Red
    QColor(0xFF, 0x95, 0x00), // Orange
    QColor(0xFF, 0xCC, 0x00), // Yellow
    QColor(0x34, 0xC7, 0x59), // Green
    QColor(0x00, 0xC7, 0xBE), // Teal / Cyan
    QColor(0x00, 0x7A, 0xFF), // Blue
    QColor(0xAF, 0x52, 0xDE), // Purple
    QColor(0xFF, 0xFF, 0xFF), // White
    QColor(0x1C, 0x1C, 0x1E), // Charcoal Black
};

constexpr qreal kHandleHitRadius = 8.0;
constexpr qreal kHandleDrawSize = 7.0;

QRegion perimeterRingRegion(const QRect &r, int pad) {
    if (r.isEmpty()) {
        return {};
    }
    const QRect outer = r.adjusted(-pad, -pad, pad, pad);
    const QRect inner = r.adjusted(pad, pad, -pad, -pad);
    if (inner.width() > 0 && inner.height() > 0) {
        return QRegion(outer) - QRegion(inner);
    }
    return QRegion(outer);
}

QImage createFastDimmedRgb32(const QImage &brightRgb32) {
    QImage dimmed = brightRgb32.copy();
    const int w = dimmed.width();
    const int h = dimmed.height();
    // Pre-multiply RGB by 140/256 (~45% darkening, matching alpha 116 black mask) in pure integer scanlines
    for (int y = 0; y < h; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(dimmed.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb px = line[x];
            line[x] = qRgb((qRed(px) * 140) >> 8,
                           (qGreen(px) * 140) >> 8,
                           (qBlue(px) * 140) >> 8);
        }
    }
    return dimmed;
}

} // namespace

CaptureOverlay::CaptureOverlay(const CapturedDesktop &captured,
                               const AppConfig &config,
                               QScreen *targetScreen,
                               QWidget *parent)
    : QWidget(parent),
      m_captured(captured),
      m_config(config),
      m_badgeFont(QStringLiteral("Noto Sans CJK SC")),
      m_hudFont(QStringLiteral("Noto Sans CJK SC")),
      m_currentColor(config.defaultColor.isValid() ? config.defaultColor : QColor(0xFF, 0x3B, 0x30)),
      m_sizePreset(qBound(0, config.sizePreset, 2)) {
    // 马赛克有 6 档，其余工具 3 档；按当前工具在 selectSizePreset/applyRememberedStyle 中再收紧。
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_DeleteOnClose, true);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    m_badgeFont.setPointSizeF(9.5);
    m_badgeFont.setWeight(QFont::Medium);
    m_hudFont.setPointSizeF(8.5);

    QScreen *scr = targetScreen ? targetScreen : QGuiApplication::primaryScreen();
    if (scr) {
        setScreen(scr);
        m_screenOrigin = scr->geometry().topLeft();
        setGeometry(scr->geometry());
    }

    // Slice physical image for this screen if virtual desktop spans multiple monitors
    const QRect virt = m_captured.virtualGeometry;
    if (!virt.isEmpty() && scr && virt != scr->geometry()) {
        const qreal vx = qreal(m_captured.image.width()) / virt.width();
        const qreal vy = qreal(m_captured.image.height()) / virt.height();
        const QRect sGeo = scr->geometry();
        const int px = qBound(0, qRound((sGeo.x() - virt.x()) * vx), m_captured.image.width() - 1);
        const int py = qBound(0, qRound((sGeo.y() - virt.y()) * vy), m_captured.image.height() - 1);
        const int pw = qBound(1, qRound(sGeo.width() * vx), m_captured.image.width() - px);
        const int ph = qBound(1, qRound(sGeo.height() * vy), m_captured.image.height() - py);
        m_screenPhysicalImage = m_captured.image.copy(px, py, pw, ph);
    } else {
        m_screenPhysicalImage = m_captured.image;
    }

    if (m_screenPhysicalImage.format() != QImage::Format_RGB32 &&
        m_screenPhysicalImage.format() != QImage::Format_ARGB32) {
        m_screenPhysicalImage = m_screenPhysicalImage.convertToFormat(QImage::Format_RGB32);
    }

    const QSizeF logicalSz = scr ? QSizeF(scr->geometry().size()) : QSizeF(size());
    m_annotations.setBaseImage(m_screenPhysicalImage, logicalSz);
    rebuildDisplayPixmaps();

    setupToolbarUi();
    setupInlineTextEditor();

    m_lastMousePos = mapFromGlobal(QCursor::pos());
    updateHoveredWindow(m_lastMousePos);
    setOverlayCursor(Qt::CrossCursor);
}

CaptureOverlay::~CaptureOverlay() = default;

bool CaptureOverlay::event(QEvent *e) {
    if (e->type() == QEvent::DevicePixelRatioChange) {
        rebuildDisplayPixmaps();
        update();
    }
    return QWidget::event(e);
}

void CaptureOverlay::rebuildDisplayPixmaps() {
    if (m_screenPhysicalImage.isNull() || width() <= 0 || height() <= 0) {
        return;
    }
    const qreal targetDpr = qMax(1.0, devicePixelRatioF());
    const QSize targetPhysSz(qMax(1, qRound(width() * targetDpr)),
                             qMax(1, qRound(height() * targetDpr)));

    if (m_cachedDisplayPhysSize == targetPhysSz &&
        qFuzzyCompare(m_cachedDisplayDpr, targetDpr) &&
        !m_displayBrightPixmap.isNull() &&
        !m_displayDimPixmap.isNull()) {
        return;
    }

    QImage brightRgb;
    if (m_screenPhysicalImage.size() == targetPhysSz) {
        brightRgb = (m_screenPhysicalImage.format() == QImage::Format_RGB32)
            ? m_screenPhysicalImage
            : m_screenPhysicalImage.convertToFormat(QImage::Format_RGB32);
    } else {
        brightRgb = m_screenPhysicalImage
                        .scaled(targetPhysSz, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_RGB32);
    }
    brightRgb.setDevicePixelRatio(targetDpr);

    QImage dimRgb = createFastDimmedRgb32(brightRgb);
    dimRgb.setDevicePixelRatio(targetDpr);

    m_displayBrightPixmap = QPixmap::fromImage(brightRgb);
    m_displayDimPixmap = QPixmap::fromImage(dimRgb);
    m_cachedDisplayPhysSize = targetPhysSz;
    m_cachedDisplayDpr = targetDpr;
}

void CaptureOverlay::setOverlayCursor(Qt::CursorShape shape) {
    if (m_currentCursorShape != shape) {
        m_currentCursorShape = shape;
        setCursor(shape);
    }
}

QRect CaptureOverlay::currentBrightLogicalRect() const {
    if (m_hasSelection) {
        return m_selection.normalized().toAlignedRect().intersected(rect());
    }
    if (!m_hoveredWindowRect.isEmpty()) {
        return m_hoveredWindowRect.toAlignedRect().intersected(rect());
    }
    return {};
}

QRect CaptureOverlay::computeDimensionBadgeRect(const QRectF &targetRect,
                                                const QString &prefix,
                                                QString *labelOut) const {
    if (targetRect.isEmpty()) {
        if (labelOut) labelOut->clear();
        return {};
    }
    const int physW = qMax(1, qRound(targetRect.width() * scaleX()));
    const int physH = qMax(1, qRound(targetRect.height() * scaleY()));
    QString label = QStringLiteral("%1 × %2 px").arg(physW).arg(physH);
    if (!prefix.trimmed().isEmpty()) {
        QString cleanTitle = prefix.trimmed();
        if (cleanTitle.size() > 28) {
            cleanTitle = cleanTitle.left(27) + QStringLiteral("…");
        }
        label = QStringLiteral("%1  |  %2").arg(cleanTitle, label);
    }
    if (labelOut) {
        *labelOut = label;
    }

    const QFontMetricsF fm(m_badgeFont);
    const qreal bw = fm.horizontalAdvance(label) + 16.0;
    const qreal bh = fm.height() + 8.0;

    qreal bx = targetRect.left();
    qreal by = targetRect.top() - bh - 6.0;
    if (by < 6.0) {
        by = targetRect.top() + 6.0;
        bx = targetRect.left() + 6.0;
    }
    bx = qBound(6.0, bx, qMax(6.0, width() - bw - 6.0));
    return QRectF(bx, by, bw, bh).toAlignedRect().adjusted(-2, -2, 2, 2);
}

bool CaptureOverlay::shouldShowMagnifier() const {
    if (!m_config.showMagnifier) {
        return false;
    }
    if (!m_hasSelection) {
        return true;
    }
    return (m_mode == InteractionMode::CreatingSelection ||
            m_mode == InteractionMode::ResizingSelection);
}

QRect CaptureOverlay::computeMagnifierRect() const {
    if (!shouldShowMagnifier()) {
        return {};
    }
    const qreal cardW = 148.0;
    const qreal cardH = 170.0;
    const qreal offset = 22.0;

    qreal x = m_lastMousePos.x() + offset;
    qreal y = m_lastMousePos.y() + offset;
    if (x + cardW > width() - 8.0) {
        x = m_lastMousePos.x() - cardW - offset;
    }
    if (y + cardH > height() - 8.0) {
        y = m_lastMousePos.y() - cardH - offset;
    }
    x = qBound(8.0, x, qMax(8.0, width() - cardW - 8.0));
    y = qBound(8.0, y, qMax(8.0, height() - cardH - 8.0));
    return QRectF(x, y, cardW, cardH).toAlignedRect().adjusted(-3, -3, 3, 3);
}

QRect CaptureOverlay::currentPreviewDirtyRect() const {
    if (!m_hasPreview) {
        return {};
    }
    return m_previewItem.boundingBox().toAlignedRect().adjusted(-8, -8, 8, 8).intersected(rect());
}

QRect CaptureOverlay::currentSelectedItemDirtyRect() const {
    if (m_selectedItemId == -1) {
        return {};
    }
    if (const AnnotationItem *it = m_annotations.findItem(m_selectedItemId)) {
        return it->boundingBox().toAlignedRect().adjusted(-8, -8, 8, 8).intersected(rect());
    }
    return {};
}

ToolType CaptureOverlay::styleTargetTool() const {
    if (m_textEditor && m_textEditor->isVisible()) {
        return ToolType::Text;
    }
    if (m_selectedItemId != -1) {
        if (const AnnotationItem *it = m_annotations.findItem(m_selectedItemId)) {
            return it->type;
        }
    }
    return m_activeTool;
}

// 马赛克的“整块”开关存放在 m_shapeFilled（按工具记住）；按住 Shift 临时反转。
bool CaptureOverlay::mosaicRectMode(Qt::KeyboardModifiers mods) const {
    return m_shapeFilled != bool(mods & Qt::ShiftModifier);
}

QRect CaptureOverlay::currentMosaicCursorDirtyRect() const {
    if (m_hasSelection && m_activeTool == ToolType::Mosaic &&
        m_selection.normalized().contains(m_lastMousePos) &&
        !mosaicRectMode(QApplication::keyboardModifiers())) {
        const qreal r = AnnotationItem{0, ToolType::Mosaic, m_currentColor, m_sizePreset}.mosaicBrushWidth() * 0.5;
        return QRectF(m_lastMousePos.x() - r - 4.0,
                      m_lastMousePos.y() - r - 4.0,
                      r * 2.0 + 8.0,
                      r * 2.0 + 8.0).toAlignedRect();
    }
    return {};
}

void CaptureOverlay::requestSmartRepaint() {
    QRegion dirty;

    const QRect newBright = currentBrightLogicalRect();
    if (m_paintedBrightRect != newBright) {
        if (m_mode == InteractionMode::MovingSelection && !m_annotations.isEmpty()) {
            dirty += m_paintedBrightRect.united(newBright).adjusted(-12, -12, 12, 12);
        } else {
            dirty += (QRegion(m_paintedBrightRect) ^ QRegion(newBright));
            dirty += perimeterRingRegion(m_paintedBrightRect, 12);
            dirty += perimeterRingRegion(newBright, 12);
        }
    }

    const QRect newBadge = m_hasSelection
        ? computeDimensionBadgeRect(m_selection.normalized())
        : (!m_hoveredWindowRect.isEmpty()
               ? computeDimensionBadgeRect(m_hoveredWindowRect, m_hoveredWindowTitle)
               : QRect());
    if (m_paintedBadgeRect != newBadge) {
        if (!m_paintedBadgeRect.isEmpty()) dirty += m_paintedBadgeRect;
        if (!newBadge.isEmpty()) dirty += newBadge;
    }

    const QRect newMag = computeMagnifierRect();
    if (!m_paintedMagnifierRect.isEmpty() || !newMag.isEmpty()) {
        if (!m_paintedMagnifierRect.isEmpty()) dirty += m_paintedMagnifierRect;
        if (!newMag.isEmpty()) dirty += newMag;
    }

    const QRect newPrev = currentPreviewDirtyRect();
    if (!m_paintedPreviewRect.isEmpty() || !newPrev.isEmpty()) {
        if (!m_paintedPreviewRect.isEmpty()) dirty += m_paintedPreviewRect;
        if (!newPrev.isEmpty()) dirty += newPrev;
    }

    const QRect newSelItem = currentSelectedItemDirtyRect();
    if (m_paintedSelectedItemRect != newSelItem) {
        if (!m_paintedSelectedItemRect.isEmpty()) dirty += m_paintedSelectedItemRect;
        if (!newSelItem.isEmpty()) dirty += newSelItem;
    }

    const QRect newMosaicCur = currentMosaicCursorDirtyRect();
    if (m_paintedMosaicCursorRect != newMosaicCur) {
        if (!m_paintedMosaicCursorRect.isEmpty()) dirty += m_paintedMosaicCursorRect;
        if (!newMosaicCur.isEmpty()) dirty += newMosaicCur;
    }

    dirty &= QRegion(rect());
    if (!dirty.isEmpty()) {
        update(dirty);
    }
}

void CaptureOverlay::copyImageToSystemClipboard(const QImage &image) {
    if (image.isNull()) {
        return;
    }
    QImage clean = image;
    clean.setDevicePixelRatio(1.0);

    if (QClipboard *cb = QGuiApplication::clipboard()) {
        cb->setImage(clean, QClipboard::Clipboard);
    }

    const QString wlCopyBin = QStandardPaths::findExecutable(QStringLiteral("wl-copy"));
    if (!wlCopyBin.isEmpty() && !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
        QByteArray pngBytes;
        QBuffer buf(&pngBytes);
        buf.open(QIODevice::WriteOnly);
        clean.save(&buf, "PNG");

        auto *proc = new QProcess();
        proc->setStandardOutputFile(QProcess::nullDevice());
        proc->setStandardErrorFile(QProcess::nullDevice());
        QObject::connect(proc, &QProcess::finished, proc, &QObject::deleteLater);
        proc->start(wlCopyBin, {QStringLiteral("--type"), QStringLiteral("image/png")});
        if (proc->waitForStarted(250)) {
            proc->write(pngBytes);
            proc->closeWriteChannel();
        } else {
            proc->deleteLater();
        }
    }
}

qreal CaptureOverlay::scaleX() const {
    return width() > 0 ? (qreal(m_screenPhysicalImage.width()) / qreal(width())) : 1.0;
}

qreal CaptureOverlay::scaleY() const {
    return height() > 0 ? (qreal(m_screenPhysicalImage.height()) / qreal(height())) : 1.0;
}

QColor CaptureOverlay::samplePhysicalPixel(const QPointF &logicalPos, QPoint *physOut) const {
    if (m_screenPhysicalImage.isNull()) {
        return Qt::black;
    }
    const int px = qBound(0, qRound(logicalPos.x() * scaleX()), m_screenPhysicalImage.width() - 1);
    const int py = qBound(0, qRound(logicalPos.y() * scaleY()), m_screenPhysicalImage.height() - 1);
    if (physOut) {
        *physOut = QPoint(px, py);
    }
    return m_screenPhysicalImage.pixelColor(px, py);
}

void CaptureOverlay::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    m_annotations.setBaseImage(m_screenPhysicalImage, QSizeF(size()));
    rebuildDisplayPixmaps();
    if (m_hasSelection) {
        updateToolbarPosition();
    }
}

void CaptureOverlay::setupInlineTextEditor() {
    m_textEditor = new QPlainTextEdit(this);
    m_textEditor->hide();
    m_textEditor->setFrameShape(QFrame::NoFrame);
    m_textEditor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_textEditor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_textEditor->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_textEditor->installEventFilter(this);

    connect(m_textEditor, &QPlainTextEdit::textChanged, this, [this]() {
        if (!m_textEditor->isVisible()) return;
        const qreal pt = AnnotationItem{0, ToolType::Text, m_currentColor, m_sizePreset}.fontSizePt();
        const QRectF bounds = AnnotationModel::computeTextRect(
            m_editingTextPos, m_textEditor->toPlainText() + QStringLiteral("  "), pt);
        const qreal maxW = qMax(90.0, m_selection.right() - m_editingTextPos.x() - 4.0);
        const qreal maxH = qMax(36.0, m_selection.bottom() - m_editingTextPos.y() - 4.0);
        m_textEditor->resize(qCeil(qMin(qMax(96.0, bounds.width() + 18.0), maxW)),
                             qCeil(qMin(qMax(34.0, bounds.height() + 10.0), maxH)));
    });
}

bool CaptureOverlay::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_textEditor && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Escape) {
            cancelActiveTextEditor();
            return true;
        }
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) &&
            (ke->modifiers() & Qt::ControlModifier)) {
            commitActiveTextEditor();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

QIcon CaptureOverlay::createToolIcon(ToolType tool, const QColor &fg) const {
    QPixmap pm(44, 44);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(fg, 1.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (tool) {
    case ToolType::Rectangle:
        p.drawRoundedRect(QRectF(4.0, 5.0, 14.0, 12.0), 1.6, 1.6);
        break;
    case ToolType::Ellipse:
        p.drawEllipse(QRectF(3.5, 5.0, 15.0, 12.0));
        break;
    case ToolType::Arrow: {
        const QPolygonF poly = AnnotationModel::buildArrowPolygon(QPointF(4.0, 17.5), QPointF(18.0, 4.5), 2.4);
        p.setPen(Qt::NoPen);
        p.setBrush(fg);
        p.drawPolygon(poly);
        break;
    }
    case ToolType::Line:
        p.drawLine(QPointF(4.0, 17.5), QPointF(18.0, 4.5));
        break;
    case ToolType::Pen: {
        QPainterPath path;
        path.moveTo(4.0, 16.5);
        path.cubicTo(8.0, 6.0, 13.0, 18.0, 18.0, 6.0);
        p.drawPath(path);
        break;
    }
    case ToolType::Highlighter: {
        p.save();
        p.translate(11.0, 11.0);
        p.rotate(-38.0);
        p.drawRoundedRect(QRectF(-3.0, -7.0, 6.0, 11.0), 1.2, 1.2);
        p.setBrush(fg);
        p.drawRect(QRectF(-2.2, 4.0, 4.4, 3.0));
        p.restore();
        break;
    }
    case ToolType::Mosaic: {
        p.setPen(Qt::NoPen);
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                QColor cell = fg;
                cell.setAlpha(((r + c) % 2 == 0) ? 235 : 85);
                p.setBrush(cell);
                p.drawRoundedRect(QRectF(4.0 + c * 4.7, 4.0 + r * 4.7, 4.1, 4.1), 0.7, 0.7);
            }
        }
        break;
    }
    case ToolType::Counter: {
        p.drawEllipse(QPointF(11.0, 11.0), 7.2, 7.2);
        QFont f(QStringLiteral("Noto Sans CJK SC"));
        f.setPixelSize(11);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRectF(3.8, 3.8, 14.4, 14.4), Qt::AlignCenter, QStringLiteral("1"));
        break;
    }
    case ToolType::Text: {
        QFont f(QStringLiteral("Noto Sans CJK SC"));
        f.setPixelSize(15);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRectF(3.0, 2.5, 16.0, 17.0), Qt::AlignCenter, QStringLiteral("A"));
        break;
    }
    case ToolType::None:
        break;
    }
    return QIcon(pm);
}

QIcon CaptureOverlay::createActionIcon(const QString &kind, const QColor &fg) const {
    QPixmap pm(44, 44);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(fg, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    if (kind == QLatin1String("undo")) {
        QPainterPath path;
        path.moveTo(9.5, 7.5);
        path.lineTo(5.0, 7.5);
        path.moveTo(5.2, 7.5);
        path.cubicTo(13.0, 6.5, 17.5, 9.5, 17.0, 15.5);
        p.drawPath(path);
        p.drawLine(QPointF(5.0, 7.5), QPointF(8.3, 4.5));
        p.drawLine(QPointF(5.0, 7.5), QPointF(8.3, 10.5));
    } else if (kind == QLatin1String("redo")) {
        QPainterPath path;
        path.moveTo(16.8, 7.5);
        path.cubicTo(9.0, 6.5, 4.5, 9.5, 5.0, 15.5);
        p.drawPath(path);
        p.drawLine(QPointF(17.0, 7.5), QPointF(13.7, 4.5));
        p.drawLine(QPointF(17.0, 7.5), QPointF(13.7, 10.5));
    } else if (kind == QLatin1String("pin")) {
        p.drawLine(QPointF(7.0, 5.5), QPointF(15.0, 5.5));
        p.drawLine(QPointF(8.2, 5.5), QPointF(7.2, 12.2));
        p.drawLine(QPointF(13.8, 5.5), QPointF(14.8, 12.2));
        p.drawLine(QPointF(5.5, 12.2), QPointF(16.5, 12.2));
        p.drawLine(QPointF(11.0, 12.2), QPointF(11.0, 18.2));
    } else if (kind == QLatin1String("save")) {
        p.drawRoundedRect(QRectF(4.5, 4.5, 13.0, 13.0), 1.8, 1.8);
        p.drawRect(QRectF(7.5, 4.5, 6.5, 4.5));
        p.drawRect(QRectF(7.2, 12.0, 7.6, 5.5));
    } else if (kind == QLatin1String("cancel")) {
        p.drawLine(QPointF(6.0, 6.0), QPointF(16.0, 16.0));
        p.drawLine(QPointF(16.0, 6.0), QPointF(6.0, 16.0));
    } else if (kind == QLatin1String("ok")) {
        QPen boldPen(fg, 2.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(boldPen);
        p.drawLine(QPointF(4.8, 11.5), QPointF(9.2, 16.0));
        p.drawLine(QPointF(9.2, 16.0), QPointF(17.5, 6.5));
    } else if (kind == QLatin1String("fill")) {
        p.setBrush(fg);
        p.drawRoundedRect(QRectF(5.0, 5.0, 12.0, 12.0), 2.0, 2.0);
    }
    return QIcon(pm);
}

void CaptureOverlay::setupToolbarUi() {
    const QString barStyle = QStringLiteral(
        "QWidget#qshotBar {"
        "  background-color: rgba(26, 29, 36, 238);"
        "  border: 1px solid rgba(255, 255, 255, 38);"
        "  border-radius: 8px;"
        "}"
        "QToolButton {"
        "  background: transparent;"
        "  color: #F2F4F8;"
        "  border: none;"
        "  border-radius: 5px;"
        "  padding: 4px 6px;"
        "  font-size: 12px;"
        "}"
        "QToolButton:hover {"
        "  background-color: rgba(255, 255, 255, 28);"
        "}"
        "QToolButton:checked {"
        "  background-color: rgba(14, 165, 233, 210);"
        "  color: #FFFFFF;"
        "}"
        "QToolButton:disabled {"
        "  color: rgba(255, 255, 255, 75);"
        "}"
        "QFrame#sepLine {"
        "  background-color: rgba(255, 255, 255, 36);"
        "  max-width: 1px;"
        "  min-width: 1px;"
        "  margin: 5px 2px;"
        "}");

    m_toolbar = new QWidget(this);
    m_toolbar->setObjectName(QStringLiteral("qshotBar"));
    m_toolbar->setStyleSheet(barStyle);
    m_toolbar->setCursor(Qt::ArrowCursor);
    m_toolbar->hide();

    auto *barLayout = new QHBoxLayout(m_toolbar);
    barLayout->setContentsMargins(6, 4, 6, 4);
    barLayout->setSpacing(2);

    struct ToolDef {
        ToolType type;
        QString tooltip;
    };
    const QVector<ToolDef> defs = {
        {ToolType::Rectangle, QStringLiteral("矩形框 (1 / R，按住 Shift 正方形)")},
        {ToolType::Ellipse, QStringLiteral("椭圆 / 圆 (2 / E，按住 Shift 正圆)")},
        {ToolType::Arrow, QStringLiteral("箭头标注 (3 / A，按住 Shift 锁定 45°)")},
        {ToolType::Line, QStringLiteral("直线 (4 / L，按住 Shift 锁定 45°)")},
        {ToolType::Pen, QStringLiteral("画笔涂鸦 (5 / B)")},
        {ToolType::Highlighter, QStringLiteral("荧光马克笔 (6 / H)")},
        {ToolType::Mosaic, QStringLiteral("马赛克打码 (7 / M；拖动下方滑杆或滚轮调大小；“整块”开关或按住 Shift 框选整块打码)")},
        {ToolType::Counter, QStringLiteral("序号标注 ①②③ (8 / N，按下拖动可拉出指向尖角)")},
        {ToolType::Text, QStringLiteral("文字批注 (9 / T，支持中文输入法，双击已有文字可重编)")},
    };

    const QColor iconWhite(242, 244, 248);
    for (const ToolDef &d : defs) {
        auto *btn = new QToolButton(m_toolbar);
        btn->setCheckable(true);
        btn->setIcon(createToolIcon(d.type, iconWhite));
        btn->setIconSize(QSize(22, 22));
        btn->setFixedSize(32, 30);
        btn->setToolTip(d.tooltip);
        connect(btn, &QToolButton::clicked, this, [this, t = d.type]() {
            selectTool(m_activeTool == t ? ToolType::None : t);
        });
        barLayout->addWidget(btn);
        m_toolButtons.insert(static_cast<int>(d.type), btn);
    }

    auto addSeparator = [barLayout, this]() {
        auto *sep = new QFrame(m_toolbar);
        sep->setObjectName(QStringLiteral("sepLine"));
        sep->setFrameShape(QFrame::VLine);
        barLayout->addWidget(sep);
    };

    addSeparator();

    m_undoBtn = new QToolButton(m_toolbar);
    m_undoBtn->setIcon(createActionIcon(QStringLiteral("undo"), iconWhite));
    m_undoBtn->setIconSize(QSize(22, 22));
    m_undoBtn->setFixedSize(32, 30);
    m_undoBtn->setToolTip(QStringLiteral("撤销上一步 (Ctrl+Z)"));
    connect(m_undoBtn, &QToolButton::clicked, this, &CaptureOverlay::performUndo);
    barLayout->addWidget(m_undoBtn);

    m_redoBtn = new QToolButton(m_toolbar);
    m_redoBtn->setIcon(createActionIcon(QStringLiteral("redo"), iconWhite));
    m_redoBtn->setIconSize(QSize(22, 22));
    m_redoBtn->setFixedSize(32, 30);
    m_redoBtn->setToolTip(QStringLiteral("重做 (Ctrl+Y / Ctrl+Shift+Z)"));
    connect(m_redoBtn, &QToolButton::clicked, this, &CaptureOverlay::performRedo);
    barLayout->addWidget(m_redoBtn);

    addSeparator();

    auto *pinBtn = new QToolButton(m_toolbar);
    pinBtn->setIcon(createActionIcon(QStringLiteral("pin"), iconWhite));
    pinBtn->setIconSize(QSize(22, 22));
    pinBtn->setFixedSize(32, 30);
    pinBtn->setToolTip(QStringLiteral("贴图：钉在桌面上置顶显示 (P / Ctrl+T)"));
    connect(pinBtn, &QToolButton::clicked, this, &CaptureOverlay::performPin);
    barLayout->addWidget(pinBtn);

    auto *saveBtn = new QToolButton(m_toolbar);
    saveBtn->setIcon(createActionIcon(QStringLiteral("save"), iconWhite));
    saveBtn->setIconSize(QSize(22, 22));
    saveBtn->setFixedSize(32, 30);
    saveBtn->setToolTip(QStringLiteral("保存为图片文件 (Ctrl+S；快速直存 Ctrl+Shift+S)"));
    connect(saveBtn, &QToolButton::clicked, this, [this]() { performSave(false); });
    barLayout->addWidget(saveBtn);

    auto *cancelBtn = new QToolButton(m_toolbar);
    cancelBtn->setIcon(createActionIcon(QStringLiteral("cancel"), QColor(0xFF, 0x6B, 0x6B)));
    cancelBtn->setIconSize(QSize(22, 22));
    cancelBtn->setFixedSize(32, 30);
    cancelBtn->setToolTip(QStringLiteral("取消截图 (Esc)"));
    connect(cancelBtn, &QToolButton::clicked, this, [this]() {
        commitActiveTextEditor();
        emit captureCanceled();
        close();
    });
    barLayout->addWidget(cancelBtn);

    auto *okBtn = new QToolButton(m_toolbar);
    okBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    okBtn->setIcon(createActionIcon(QStringLiteral("ok"), QColor(0x34, 0xD3, 153)));
    okBtn->setIconSize(QSize(20, 20));
    okBtn->setText(QStringLiteral("完成"));
    okBtn->setFixedHeight(30);
    okBtn->setStyleSheet(QStringLiteral(
        "QToolButton {"
        "  background-color: rgba(16, 185, 129, 48);"
        "  border: 1px solid rgba(52, 211, 153, 120);"
        "  border-radius: 5px;"
        "  color: #ECFDF5;"
        "  font-weight: 600;"
        "  padding: 2px 10px 2px 6px;"
        "}"
        "QToolButton:hover {"
        "  background-color: rgba(16, 185, 129, 110);"
        "}"));
    okBtn->setToolTip(QStringLiteral("复制到剪贴板并完成 (Enter / Ctrl+C / 双击选区)"));
    connect(okBtn, &QToolButton::clicked, this, &CaptureOverlay::performFinishAndCopy);
    barLayout->addWidget(okBtn);

    m_toolbar->adjustSize();

    // Secondary Style Bar (Size dots + Fill toggle + QQ Color Swatches)
    m_styleBar = new QWidget(this);
    m_styleBar->setObjectName(QStringLiteral("qshotBar"));
    m_styleBar->setStyleSheet(barStyle);
    m_styleBar->setCursor(Qt::ArrowCursor);
    m_styleBar->hide();

    auto *styleLayout = new QHBoxLayout(m_styleBar);
    styleLayout->setContentsMargins(8, 4, 8, 4);
    styleLayout->setSpacing(4);

    const int dotRadii[3] = {3, 5, 8};
    const QString dotTips[3] = {
        QStringLiteral("小号粗细 / 字号 / 细马赛克"),
        QStringLiteral("中号粗细 / 字号 / 标准马赛克"),
        QStringLiteral("大号粗细 / 字号 / 粗马赛克")
    };
    for (int i = 0; i < 3; ++i) {
        auto *sBtn = new QToolButton(m_styleBar);
        sBtn->setCheckable(true);
        sBtn->setFixedSize(26, 26);
        sBtn->setToolTip(dotTips[i]);

        QPixmap dotPm(40, 40);
        dotPm.setDevicePixelRatio(2.0);
        dotPm.fill(Qt::transparent);
        {
            QPainter dp(&dotPm);
            dp.setRenderHint(QPainter::Antialiasing, true);
            dp.setPen(Qt::NoPen);
            dp.setBrush(iconWhite);
            dp.drawEllipse(QPointF(10.0, 10.0), dotRadii[i], dotRadii[i]);
        }
        sBtn->setIcon(QIcon(dotPm));
        sBtn->setIconSize(QSize(20, 20));
        connect(sBtn, &QToolButton::clicked, this, [this, i]() { selectSizePreset(i); });
        styleLayout->addWidget(sBtn);
        m_sizeButtons.append(sBtn);
    }

    m_mosaicSizeLabel = new QLabel(m_styleBar);
    m_mosaicSizeLabel->setStyleSheet(QStringLiteral("color: #E2E8F0; font-size: 12px; padding: 0 2px;"));
    m_mosaicSizeLabel->setFixedWidth(64);
    styleLayout->addWidget(m_mosaicSizeLabel);

    m_mosaicSizeSlider = new QSlider(Qt::Horizontal, m_styleBar);
    m_mosaicSizeSlider->setRange(0, kMosaicSizeLevels - 1);
    m_mosaicSizeSlider->setFixedWidth(180);
    m_mosaicSizeSlider->setFocusPolicy(Qt::NoFocus);
    m_mosaicSizeSlider->setToolTip(QStringLiteral("拖动调整马赛克大小（也可在选区内滚动鼠标滚轮）"));
    m_mosaicSizeSlider->setStyleSheet(QStringLiteral(
        "QSlider::groove:horizontal { height: 4px; background: rgba(255,255,255,60); border-radius: 2px; }"
        "QSlider::sub-page:horizontal { background: #38BDF8; border-radius: 2px; }"
        "QSlider::handle:horizontal { background: #FFFFFF; width: 14px; height: 14px;"
        "  margin: -5px 0; border-radius: 7px; }"));
    connect(m_mosaicSizeSlider, &QSlider::valueChanged, this, [this](int v) {
        if (v != m_sizePreset) {
            selectSizePreset(v);
        }
    });
    styleLayout->addWidget(m_mosaicSizeSlider);

    m_mosaicRectBtn = new QToolButton(m_styleBar);
    m_mosaicRectBtn->setCheckable(true);
    m_mosaicRectBtn->setText(QStringLiteral("整块"));
    m_mosaicRectBtn->setFixedHeight(26);
    m_mosaicRectBtn->setToolTip(QStringLiteral("开：拖出矩形整块打码；关：涂抹打码（按住 Shift 临时切换）"));
    connect(m_mosaicRectBtn, &QToolButton::toggled, this, [this](bool checked) {
        if (m_shapeFilled == checked) {
            return;
        }
        m_shapeFilled = checked;
        persistCurrentStyle();
        requestSmartRepaint();
        setFocus();
    });
    styleLayout->addWidget(m_mosaicRectBtn);

    m_fillToggleBtn = new QToolButton(m_styleBar);
    m_fillToggleBtn->setCheckable(true);
    m_fillToggleBtn->setIcon(createActionIcon(QStringLiteral("fill"), iconWhite));
    m_fillToggleBtn->setIconSize(QSize(18, 18));
    m_fillToggleBtn->setFixedSize(26, 26);
    m_fillToggleBtn->setToolTip(QStringLiteral("切换半透明填充 / 空心边框"));
    connect(m_fillToggleBtn, &QToolButton::toggled, this, [this](bool checked) {
        if (m_shapeFilled == checked) {
            return; // updateToolbarState 同步按钮时不算用户改动
        }
        m_shapeFilled = checked;
        persistCurrentStyle();
        if (m_selectedItemId != -1) {
            if (AnnotationItem *it = m_annotations.findItem(m_selectedItemId)) {
                if (it->type == ToolType::Rectangle || it->type == ToolType::Ellipse) {
                    m_annotations.saveSnapshotForMutation();
                    it->filled = checked;
                    updateToolbarState();
                    update(currentSelectedItemDirtyRect());
                }
            }
        }
    });
    styleLayout->addWidget(m_fillToggleBtn);

    m_colorSep = new QFrame(m_styleBar);
    m_colorSep->setObjectName(QStringLiteral("sepLine"));
    m_colorSep->setFrameShape(QFrame::VLine);
    styleLayout->addWidget(m_colorSep);

    for (const QColor &col : kPaletteColors) {
        auto *cBtn = new QPushButton(m_styleBar);
        cBtn->setFixedSize(20, 20);
        cBtn->setCursor(Qt::PointingHandCursor);
        cBtn->setProperty("swatchColor", col);
        connect(cBtn, &QPushButton::clicked, this, [this, col]() { selectColor(col); });
        styleLayout->addWidget(cBtn);
        m_colorSwatches.append(cBtn);
    }

    m_customColorBtn = new QPushButton(QStringLiteral("+"), m_styleBar);
    m_customColorBtn->setFixedSize(22, 20);
    m_customColorBtn->setToolTip(QStringLiteral("自定义颜色..."));
    m_customColorBtn->setStyleSheet(QStringLiteral(
        "QPushButton {"
        "  background: rgba(255,255,255,28);"
        "  color: #FFFFFF;"
        "  border: 1px solid rgba(255,255,255,70);"
        "  border-radius: 4px;"
        "  font-weight: bold;"
        "  font-size: 12px;"
        "}"));
    connect(m_customColorBtn, &QPushButton::clicked, this, [this]() {
        const QColor chosen = QColorDialog::getColor(m_currentColor, this, QStringLiteral("选择标注颜色"));
        if (chosen.isValid()) {
            selectColor(chosen);
        }
        setFocus();
    });
    styleLayout->addWidget(m_customColorBtn);

    m_styleBar->adjustSize();
    updateToolbarState();
}

void CaptureOverlay::updateToolbarState() {
    for (auto it = m_toolButtons.begin(); it != m_toolButtons.end(); ++it) {
        it.value()->setChecked(it.key() == static_cast<int>(m_activeTool));
    }
    if (m_undoBtn) m_undoBtn->setEnabled(m_annotations.canUndo());
    if (m_redoBtn) m_redoBtn->setEnabled(m_annotations.canRedo());

    const bool mosaicStyle = (styleTargetTool() == ToolType::Mosaic);
    for (int i = 0; i < m_sizeButtons.size(); ++i) {
        m_sizeButtons.at(i)->setVisible(!mosaicStyle);
        m_sizeButtons.at(i)->setChecked(i == m_sizePreset);
    }
    if (m_mosaicSizeSlider) {
        m_mosaicSizeSlider->setVisible(mosaicStyle);
        m_mosaicSizeLabel->setVisible(mosaicStyle);
        if (mosaicStyle) {
            const QSignalBlocker block(m_mosaicSizeSlider);
            m_mosaicSizeSlider->setValue(m_sizePreset);
            const AnnotationItem probe{0, ToolType::Mosaic, m_currentColor, m_sizePreset};
            m_mosaicSizeLabel->setText(QStringLiteral("大小 %1").arg(qRound(probe.mosaicBrushWidth())));
        }
    }
    if (m_mosaicRectBtn) {
        m_mosaicRectBtn->setVisible(mosaicStyle);
        m_mosaicRectBtn->setChecked(m_shapeFilled);
    }

    const bool showFill = (m_activeTool == ToolType::Rectangle || m_activeTool == ToolType::Ellipse);
    if (m_fillToggleBtn) {
        m_fillToggleBtn->setVisible(showFill);
        m_fillToggleBtn->setChecked(m_shapeFilled);
    }

    const bool showColors = (m_activeTool != ToolType::Mosaic);
    for (QPushButton *sw : m_colorSwatches) {
        sw->setVisible(showColors);
        const QColor col = sw->property("swatchColor").value<QColor>();
        const bool active = (col.rgb() == m_currentColor.rgb());
        sw->setStyleSheet(QStringLiteral(
            "QPushButton {"
            "  background-color: %1;"
            "  border: %2;"
            "  border-radius: 4px;"
            "}")
            .arg(col.name(QColor::HexRgb),
                 active ? QStringLiteral("2px solid #38BDF8")
                        : QStringLiteral("1px solid rgba(255,255,255,95)")));
    }
    if (m_customColorBtn) {
        m_customColorBtn->setVisible(showColors);
    }
    if (m_colorSep) {
        m_colorSep->setVisible(showColors);
    }

    if (m_styleBar) {
        m_styleBar->adjustSize();
        const bool needStyle = m_hasSelection &&
                               m_mode != InteractionMode::CreatingSelection &&
                               m_mode != InteractionMode::ResizingSelection &&
                               (m_activeTool != ToolType::None || m_selectedItemId != -1);
        m_styleBar->setVisible(needStyle);
    }
    if (m_hasSelection) {
        updateToolbarPosition();
    }
}

void CaptureOverlay::updateToolbarPosition() {
    if (!m_toolbar) return;
    const bool showBars = m_hasSelection &&
                          m_mode != InteractionMode::CreatingSelection &&
                          m_mode != InteractionMode::ResizingSelection &&
                          m_mode != InteractionMode::MovingSelection;
    if (!showBars) {
        m_toolbar->hide();
        if (m_styleBar) m_styleBar->hide();
        return;
    }

    m_toolbar->adjustSize();
    const QRectF sel = m_selection.normalized();
    const int tw = m_toolbar->width();
    const int th = m_toolbar->height();
    const int sh = (m_styleBar && m_styleBar->isVisible()) ? (m_styleBar->height() + 5) : 0;
    const int margin = 8;

    int tx = qRound(sel.right()) - tw;
    tx = qBound(margin, tx, qMax(margin, width() - tw - margin));

    int ty = qRound(sel.bottom()) + margin;
    bool styleBelow = true;
    if (ty + th + sh > height() - margin) {
        const int aboveY = qRound(sel.top()) - margin - th - sh;
        if (aboveY >= margin) {
            ty = qRound(sel.top()) - margin - th;
            styleBelow = false;
        } else {
            ty = qRound(sel.bottom()) - margin - th - sh;
            styleBelow = true;
        }
    }

    m_toolbar->move(tx, ty);
    m_toolbar->show();
    m_toolbar->raise();

    if (m_styleBar && m_styleBar->isVisible()) {
        m_styleBar->adjustSize();
        int sx = qRound(sel.right()) - m_styleBar->width();
        sx = qBound(margin, sx, qMax(margin, width() - m_styleBar->width() - margin));
        const int sy = styleBelow ? (ty + th + 5) : (ty - m_styleBar->height() - 5);
        m_styleBar->move(sx, qBound(margin, sy, qMax(margin, height() - m_styleBar->height() - margin)));
        m_styleBar->show();
        m_styleBar->raise();
    }
}

void CaptureOverlay::selectTool(ToolType tool) {
    commitActiveTextEditor();
    m_activeTool = tool;
    if (tool != ToolType::None) {
        m_selectedItemId = -1;
        applyRememberedStyle(tool);
    }
    updateToolbarState();
    updateCursorForPosition(m_lastMousePos);
    setFocus();
    requestSmartRepaint();
}

void CaptureOverlay::applyRememberedStyle(ToolType tool) {
    const auto it = m_config.toolStyles.constFind(static_cast<int>(tool));
    if (it == m_config.toolStyles.cend()) {
        m_sizePreset = qBound(0, m_sizePreset, maxSizePresetFor(tool));
        if (tool == ToolType::Mosaic) {
            m_shapeFilled = false;
            m_sizePreset = kMosaicDefaultLevel;
        }
        return;
    }
    m_currentColor = it->color.isValid() ? it->color : m_currentColor;
    m_sizePreset = qBound(0, it->sizePreset, maxSizePresetFor(tool));
    m_shapeFilled = it->filled;
}

void CaptureOverlay::persistCurrentStyle() {
    int tool = static_cast<int>(m_activeTool);
    if (m_textEditor && m_textEditor->isVisible()) {
        tool = static_cast<int>(ToolType::Text);
    } else if (m_selectedItemId != -1) {
        if (const AnnotationItem *it = m_annotations.findItem(m_selectedItemId)) {
            tool = static_cast<int>(it->type);
        }
    }
    if (tool > 0) {
        m_config.toolStyles.insert(tool, ToolStyle{m_currentColor, m_sizePreset, m_shapeFilled});
    }
    m_config.defaultColor = m_currentColor;
    m_config.sizePreset = qBound(0, m_sizePreset, 2);
    emit styleChanged(tool, m_currentColor, m_sizePreset, m_shapeFilled);
}

void CaptureOverlay::selectColor(const QColor &color) {
    m_currentColor = color;

    if (m_textEditor && m_textEditor->isVisible()) {
        m_textEditor->setStyleSheet(QStringLiteral(
            "QPlainTextEdit {"
            "  background-color: rgba(15, 23, 42, 130);"
            "  color: %1;"
            "  border: 1px dashed #38BDF8;"
            "  border-radius: 4px;"
            "  padding: 2px 4px;"
            "}").arg(m_currentColor.name(QColor::HexRgb)));
    }
    if (m_selectedItemId != -1) {
        if (AnnotationItem *it = m_annotations.findItem(m_selectedItemId)) {
            m_annotations.saveSnapshotForMutation();
            it->color = color;
        }
    }
    persistCurrentStyle();
    updateToolbarState();
    setFocus();
    update(m_selection.normalized().toAlignedRect().adjusted(-12, -12, 12, 12));
}

void CaptureOverlay::selectSizePreset(int preset) {
    m_sizePreset = qBound(0, preset, maxSizePresetFor(styleTargetTool()));

    if (m_textEditor && m_textEditor->isVisible()) {
        QFont f(QStringLiteral("Noto Sans CJK SC"));
        f.setPointSizeF(AnnotationItem{0, ToolType::Text, m_currentColor, m_sizePreset}.fontSizePt());
        m_textEditor->setFont(f);
        emit m_textEditor->textChanged();
    }
    if (m_selectedItemId != -1) {
        if (AnnotationItem *it = m_annotations.findItem(m_selectedItemId)) {
            m_annotations.saveSnapshotForMutation();
            it->sizePreset = m_sizePreset;
            if (it->type == ToolType::Text) {
                it->textBoundsLogical = AnnotationModel::computeTextRect(it->start, it->text, it->fontSizePt());
            }
        }
    }
    persistCurrentStyle();
    updateToolbarState();
    setFocus();
    update(m_selection.normalized().toAlignedRect().adjusted(-12, -12, 12, 12));
}

void CaptureOverlay::updateHoveredWindow(const QPointF &localPos) {
    m_hoveredWindowRect = QRectF();
    m_hoveredWindowTitle.clear();
    if (!m_config.smartWindowSnap) {
        return;
    }
    const QPoint globalLogical = m_screenOrigin + localPos.toPoint();
    for (const DetectedWindow &win : m_captured.windows) {
        if (win.bounds.contains(globalLogical)) {
            const QRect localBounds = win.bounds.translated(-m_screenOrigin).intersected(rect());
            if (localBounds.width() >= 20 && localBounds.height() >= 20) {
                m_hoveredWindowRect = QRectF(localBounds);
                m_hoveredWindowTitle = win.title;
                return;
            }
        }
    }
}

CaptureOverlay::ResizeHandle CaptureOverlay::hitTestSelectionHandles(const QPointF &pos) const {
    if (!m_hasSelection) {
        return ResizeHandle::None;
    }
    const QRectF r = m_selection.normalized();
    const QPointF tl = r.topLeft();
    const QPointF tr = r.topRight();
    const QPointF bl = r.bottomLeft();
    const QPointF br = r.bottomRight();
    const QPointF tm(r.center().x(), r.top());
    const QPointF bm(r.center().x(), r.bottom());
    const QPointF lm(r.left(), r.center().y());
    const QPointF rm(r.right(), r.center().y());

    auto nearPt = [&](const QPointF &p) {
        return QLineF(pos, p).length() <= kHandleHitRadius;
    };
    if (nearPt(tl)) return ResizeHandle::TopLeft;
    if (nearPt(tr)) return ResizeHandle::TopRight;
    if (nearPt(bl)) return ResizeHandle::BottomLeft;
    if (nearPt(br)) return ResizeHandle::BottomRight;
    if (nearPt(tm)) return ResizeHandle::Top;
    if (nearPt(bm)) return ResizeHandle::Bottom;
    if (nearPt(lm)) return ResizeHandle::Left;
    if (nearPt(rm)) return ResizeHandle::Right;

    if (pos.x() >= r.left() && pos.x() <= r.right()) {
        if (qAbs(pos.y() - r.top()) <= 5.0) return ResizeHandle::Top;
        if (qAbs(pos.y() - r.bottom()) <= 5.0) return ResizeHandle::Bottom;
    }
    if (pos.y() >= r.top() && pos.y() <= r.bottom()) {
        if (qAbs(pos.x() - r.left()) <= 5.0) return ResizeHandle::Left;
        if (qAbs(pos.x() - r.right()) <= 5.0) return ResizeHandle::Right;
    }

    if (r.contains(pos)) {
        return ResizeHandle::InsideMove;
    }
    return ResizeHandle::None;
}

void CaptureOverlay::updateCursorForPosition(const QPointF &pos) {
    if (!m_hasSelection) {
        setOverlayCursor(Qt::CrossCursor);
        return;
    }
    const ResizeHandle h = hitTestSelectionHandles(pos);
    switch (h) {
    case ResizeHandle::TopLeft:
    case ResizeHandle::BottomRight:
        setOverlayCursor(Qt::SizeFDiagCursor);
        return;
    case ResizeHandle::TopRight:
    case ResizeHandle::BottomLeft:
        setOverlayCursor(Qt::SizeBDiagCursor);
        return;
    case ResizeHandle::Top:
    case ResizeHandle::Bottom:
        setOverlayCursor(Qt::SizeVerCursor);
        return;
    case ResizeHandle::Left:
    case ResizeHandle::Right:
        setOverlayCursor(Qt::SizeHorCursor);
        return;
    case ResizeHandle::InsideMove:
        if (m_annotations.hitTest(pos) != -1) {
            setOverlayCursor(Qt::OpenHandCursor);
        } else if (m_activeTool == ToolType::Text) {
            setOverlayCursor(Qt::IBeamCursor);
        } else if (m_activeTool != ToolType::None) {
            setOverlayCursor(Qt::CrossCursor);
        } else {
            setOverlayCursor(Qt::SizeAllCursor);
        }
        return;
    case ResizeHandle::None:
        setOverlayCursor(Qt::ArrowCursor);
        return;
    }
}

void CaptureOverlay::startTextEditing(const QPointF &logicalPos, int existingItemId) {
    commitActiveTextEditor();

    m_editingTextItemId = existingItemId;
    QString initialText;
    if (existingItemId != -1) {
        if (const AnnotationItem *it = m_annotations.findItem(existingItemId)) {
            m_editingTextPos = it->start;
            m_currentColor = it->color;
            m_sizePreset = it->sizePreset;
            initialText = it->text;
        }
    } else {
        m_editingTextPos = logicalPos;
    }

    QFont f(QStringLiteral("Noto Sans CJK SC"));
    f.setPointSizeF(AnnotationItem{0, ToolType::Text, m_currentColor, m_sizePreset}.fontSizePt());
    m_textEditor->setFont(f);
    m_textEditor->setStyleSheet(QStringLiteral(
        "QPlainTextEdit {"
        "  background-color: rgba(15, 23, 42, 130);"
        "  color: %1;"
        "  border: 1px dashed #38BDF8;"
        "  border-radius: 4px;"
        "  padding: 2px 4px;"
        "}").arg(m_currentColor.name(QColor::HexRgb)));

    m_textEditor->setPlainText(initialText);
    QTextCursor tc = m_textEditor->textCursor();
    tc.movePosition(QTextCursor::End);
    m_textEditor->setTextCursor(tc);

    m_textEditor->move(qRound(m_editingTextPos.x()), qRound(m_editingTextPos.y()));
    m_textEditor->show();
    m_textEditor->raise();
    m_textEditor->setFocus();
    emit m_textEditor->textChanged();
    updateToolbarState();
    update(m_selection.normalized().toAlignedRect().adjusted(-12, -12, 12, 12));
}

void CaptureOverlay::commitActiveTextEditor() {
    if (!m_textEditor || !m_textEditor->isVisible()) {
        return;
    }
    const QString content = m_textEditor->toPlainText();
    const int editId = m_editingTextItemId;
    m_editingTextItemId = -1;
    m_textEditor->hide();
    setFocus();

    if (content.trimmed().isEmpty()) {
        if (editId != -1) {
            m_annotations.removeItem(editId);
        }
        updateToolbarState();
        update(m_selection.normalized().toAlignedRect().adjusted(-12, -12, 12, 12));
        return;
    }

    if (editId != -1) {
        if (const AnnotationItem *old = m_annotations.findItem(editId)) {
            AnnotationItem updated = *old;
            updated.text = content;
            updated.color = m_currentColor;
            updated.sizePreset = m_sizePreset;
            m_annotations.saveSnapshotForMutation();
            m_annotations.updateItem(editId, updated);
        }
    } else {
        AnnotationItem item;
        item.type = ToolType::Text;
        item.color = m_currentColor;
        item.sizePreset = m_sizePreset;
        item.start = m_editingTextPos;
        item.text = content;
        m_annotations.addItem(std::move(item));
    }
    updateToolbarState();
    update(m_selection.normalized().toAlignedRect().adjusted(-12, -12, 12, 12));
}

void CaptureOverlay::cancelActiveTextEditor() {
    if (!m_textEditor || !m_textEditor->isVisible()) {
        return;
    }
    m_editingTextItemId = -1;
    m_textEditor->hide();
    setFocus();
    update(m_selection.normalized().toAlignedRect().adjusted(-12, -12, 12, 12));
}

void CaptureOverlay::paintEvent(QPaintEvent *event) {
    rebuildDisplayPixmaps();

    QPainter painter(this);
    painter.setClipRegion(event->region());

    // 1. Zero-blend RGB32 1:1 scanline memcpy for dimmed desktop + bright active rect
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawPixmap(0, 0, m_displayDimPixmap);

    const QRect brightRect = currentBrightLogicalRect();
    if (!brightRect.isEmpty()) {
        const qreal dpr = m_displayBrightPixmap.devicePixelRatio();
        painter.drawPixmap(brightRect.topLeft(),
                           m_displayBrightPixmap,
                           QRectF(brightRect.x() * dpr,
                                  brightRect.y() * dpr,
                                  brightRect.width() * dpr,
                                  brightRect.height() * dpr));
    }
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (!m_hasSelection) {
        if (!m_hoveredWindowRect.isEmpty()) {
            QPen winPen(QColor(0x00, 0xA8, 0xFF), 2.4);
            painter.setPen(winPen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(m_hoveredWindowRect);
            drawDimensionBadge(painter, m_hoveredWindowRect, m_hoveredWindowTitle);
        }
        if (shouldShowMagnifier()) {
            drawMagnifierHud(painter);
        }
    } else {
        const QRectF sel = m_selection.normalized();

        // 2. Vector & mosaic annotations strictly inside selection & event clip
        if (!m_annotations.isEmpty() || m_hasPreview) {
            m_annotations.renderAll(painter,
                                    sel,
                                    m_hasPreview ? &m_previewItem : nullptr,
                                    m_selectedItemId,
                                    m_editingTextItemId);
        }

        // 3. Selection frame + 8 handles + physical dimension badge
        QPen borderPen(QColor(0x0E, 0xA5, 0xE9), 1.6);
        painter.setPen(borderPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(sel);

        drawSelectionHandles(painter, sel);
        drawDimensionBadge(painter, sel);

        // 4. Mosaic brush ring
        const QRect mosaicCur = currentMosaicCursorDirtyRect();
        if (!mosaicCur.isEmpty()) {
            const qreal r = AnnotationItem{0, ToolType::Mosaic, m_currentColor, m_sizePreset}.mosaicBrushWidth() * 0.5;
            painter.setPen(QPen(QColor(255, 255, 255, 210), 1.3));
            painter.setBrush(QColor(0, 0, 0, 40));
            painter.drawEllipse(m_lastMousePos, r, r);
        }

        if (shouldShowMagnifier()) {
            drawMagnifierHud(painter);
        }
    }

    // Record exact painted geometry for next incremental QRegion update
    m_paintedBrightRect = brightRect;
    m_paintedBadgeRect = m_hasSelection
        ? computeDimensionBadgeRect(m_selection.normalized())
        : (!m_hoveredWindowRect.isEmpty()
               ? computeDimensionBadgeRect(m_hoveredWindowRect, m_hoveredWindowTitle)
               : QRect());
    m_paintedMagnifierRect = computeMagnifierRect();
    m_paintedPreviewRect = currentPreviewDirtyRect();
    m_paintedSelectedItemRect = currentSelectedItemDirtyRect();
    m_paintedMosaicCursorRect = currentMosaicCursorDirtyRect();
}

void CaptureOverlay::drawSelectionHandles(QPainter &painter, const QRectF &rect) const {
    painter.save();
    painter.setPen(QPen(Qt::white, 1.4));
    painter.setBrush(QColor(0x0E, 0xA5, 0xE9));

    const QPointF pts[8] = {
        rect.topLeft(),
        QPointF(rect.center().x(), rect.top()),
        rect.topRight(),
        QPointF(rect.right(), rect.center().y()),
        rect.bottomRight(),
        QPointF(rect.center().x(), rect.bottom()),
        rect.bottomLeft(),
        QPointF(rect.left(), rect.center().y()),
    };
    const qreal half = kHandleDrawSize * 0.5;
    for (const QPointF &pt : pts) {
        painter.drawRoundedRect(QRectF(pt.x() - half, pt.y() - half, kHandleDrawSize, kHandleDrawSize), 1.8, 1.8);
    }
    painter.restore();
}

void CaptureOverlay::drawDimensionBadge(QPainter &painter, const QRectF &rect, const QString &prefix) const {
    QString label;
    const QRect aligned = computeDimensionBadgeRect(rect, prefix, &label);
    if (aligned.isEmpty()) {
        return;
    }
    const QRectF pill = QRectF(aligned.adjusted(2, 2, -2, -2));

    painter.save();
    painter.setFont(m_badgeFont);
    painter.setPen(QPen(QColor(255, 255, 255, 40), 1.0));
    painter.setBrush(QColor(20, 24, 31, 224));
    painter.drawRoundedRect(pill, 5.0, 5.0);

    painter.setPen(QColor(242, 245, 250));
    painter.drawText(pill, Qt::AlignCenter, label);
    painter.restore();
}

void CaptureOverlay::drawMagnifierHud(QPainter &painter) const {
    if (m_screenPhysicalImage.isNull()) {
        return;
    }
    const QRect outer = computeMagnifierRect();
    if (outer.isEmpty()) {
        return;
    }
    painter.save();

    const qreal x = outer.left() + 3.0;
    const qreal y = outer.top() + 3.0;
    const qreal cardW = 148.0;
    const qreal lensH = 104.0;
    const qreal infoH = 66.0;
    const qreal cardH = lensH + infoH;
    const QRectF cardRect(x, y, cardW, cardH);

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(18, 21, 28, 242));
    painter.drawRoundedRect(cardRect, 7.0, 7.0);

    // Single-call 15x11 nearest-neighbor QImage blit instead of 165 clipped fillRects!
    QPoint centerPhys;
    const QColor centerColor = samplePhysicalPixel(m_lastMousePos, &centerPhys);
    constexpr int cols = 15;
    constexpr int rows = 11;
    QImage lensPatch(cols, rows, QImage::Format_RGB32);
    const int imgW = m_screenPhysicalImage.width();
    const int imgH = m_screenPhysicalImage.height();
    for (int r = 0; r < rows; ++r) {
        const int sy = qBound(0, centerPhys.y() + (r - rows / 2), imgH - 1);
        const QRgb *srcLine = reinterpret_cast<const QRgb *>(m_screenPhysicalImage.constScanLine(sy));
        QRgb *dstLine = reinterpret_cast<QRgb *>(lensPatch.scanLine(r));
        for (int c = 0; c < cols; ++c) {
            const int sx = qBound(0, centerPhys.x() + (c - cols / 2), imgW - 1);
            dstLine[c] = srcLine[sx] | 0xFF000000u;
        }
    }

    const QRectF lensRect(x + 2.0, y + 2.0, cardW - 4.0, lensH - 2.0);
    const qreal cellW = lensRect.width() / cols;
    const qreal cellH = lensRect.height() / rows;

    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    painter.drawImage(lensRect, lensPatch);

    // Crosshair highlight
    const QRectF midCol(lensRect.left() + (cols / 2) * cellW, lensRect.top(), cellW, lensRect.height());
    const QRectF midRow(lensRect.left(), lensRect.top() + (rows / 2) * cellH, lensRect.width(), cellH);
    painter.fillRect(midCol, QColor(14, 165, 233, 75));
    painter.fillRect(midRow, QColor(14, 165, 233, 75));
    painter.setPen(QPen(QColor(56, 189, 248), 1.3));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(QRectF(midCol.left(), midRow.top(), cellW, cellH));

    painter.setPen(QPen(QColor(255, 255, 255, 55), 1.0));
    painter.drawRoundedRect(cardRect, 7.0, 7.0);
    painter.drawLine(QPointF(x, y + lensH), QPointF(x + cardW, y + lensH));

    // Info footer
    const QRectF swatchRect(x + 9.0, y + lensH + 9.0, 14.0, 14.0);
    painter.setPen(QPen(QColor(255, 255, 255, 160), 1.0));
    painter.setBrush(centerColor);
    painter.drawRoundedRect(swatchRect, 3.0, 3.0);

    painter.setFont(m_hudFont);
    painter.setPen(QColor(240, 244, 248));

    const QString hexStr = centerColor.name(QColor::HexRgb).toUpper();
    painter.drawText(QRectF(x + 28.0, y + lensH + 6.0, cardW - 34.0, 18.0),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("%1 (%2,%3)").arg(hexStr).arg(centerPhys.x()).arg(centerPhys.y()));

    painter.setPen(QColor(175, 184, 198));
    painter.drawText(QRectF(x + 9.0, y + lensH + 25.0, cardW - 16.0, 18.0),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("RGB: %1, %2, %3")
                         .arg(centerColor.red())
                         .arg(centerColor.green())
                         .arg(centerColor.blue()));

    painter.setPen(QColor(125, 211, 252));
    painter.drawText(QRectF(x + 9.0, y + lensH + 43.0, cardW - 16.0, 18.0),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("按 C 复制色值 · 右键重选"));
    painter.restore();
}

void CaptureOverlay::mousePressEvent(QMouseEvent *event) {
    m_lastMousePos = event->position();

    if (event->button() == Qt::RightButton) {
        commitActiveTextEditor();
        if (m_hasSelection) {
            resetSelectionToHover();
        } else {
            emit captureCanceled();
            close();
        }
        return;
    }

    if (event->button() != Qt::LeftButton) {
        return;
    }

    if (m_textEditor && m_textEditor->isVisible()) {
        commitActiveTextEditor();
        return;
    }

    if (!m_hasSelection) {
        m_mode = InteractionMode::CreatingSelection;
        m_dragOrigin = m_lastMousePos;
        m_selection = QRectF(m_dragOrigin, m_dragOrigin);
        requestSmartRepaint();
        return;
    }

    const ResizeHandle handle = hitTestSelectionHandles(m_lastMousePos);
    if (handle != ResizeHandle::None && handle != ResizeHandle::InsideMove) {
        m_mode = InteractionMode::ResizingSelection;
        m_activeHandle = handle;
        m_dragOrigin = m_lastMousePos;
        m_dragStartSelection = m_selection.normalized();
        m_selectedItemId = -1;
        updateToolbarPosition();
        requestSmartRepaint();
        return;
    }

    if (handle == ResizeHandle::InsideMove) {
        const int hitId = m_annotations.hitTest(m_lastMousePos);
        if (hitId != -1) {
            m_selectedItemId = hitId;
            if (const AnnotationItem *it = m_annotations.findItem(hitId)) {
                m_currentColor = it->color;
                m_sizePreset = it->sizePreset;
                m_shapeFilled = it->filled;
            }
            m_mode = InteractionMode::DraggingAnnotation;
            m_dragOrigin = m_lastMousePos;
            m_draggedItemSavedSnapshot = false;
            setOverlayCursor(Qt::ClosedHandCursor);
            updateToolbarState();
            requestSmartRepaint();
            return;
        }

        m_selectedItemId = -1;
        if (m_activeTool == ToolType::Text) {
            startTextEditing(m_lastMousePos, -1);
            return;
        }
        if (m_activeTool != ToolType::None) {
            m_mode = InteractionMode::DrawingAnnotation;
            m_dragOrigin = m_lastMousePos;
            m_previewItem = AnnotationItem{};
            m_previewItem.type = m_activeTool;
            m_previewItem.color = m_currentColor;
            m_previewItem.sizePreset = m_sizePreset;
            m_previewItem.filled = m_shapeFilled;
            m_previewItem.start = m_lastMousePos;
            m_previewItem.end = m_lastMousePos;
            if (m_activeTool == ToolType::Mosaic) {
                m_previewItem.mosaicIsRect = mosaicRectMode(event->modifiers());
                if (!m_previewItem.mosaicIsRect) {
                    m_previewItem.points.append(m_lastMousePos);
                }
            } else if (m_activeTool == ToolType::Pen || m_activeTool == ToolType::Highlighter) {
                m_previewItem.points.append(m_lastMousePos);
            } else if (m_activeTool == ToolType::Counter) {
                m_previewItem.counterValue = m_annotations.nextCounterValue();
            }
            m_hasPreview = true;
            requestSmartRepaint();
            return;
        }

        m_mode = InteractionMode::MovingSelection;
        m_dragOrigin = m_lastMousePos;
        m_dragStartSelection = m_selection.normalized();
        updateToolbarPosition();
        requestSmartRepaint();
        return;
    }

    if (m_annotations.isEmpty() && m_activeTool == ToolType::None) {
        m_hasSelection = false;
        m_mode = InteractionMode::CreatingSelection;
        m_dragOrigin = m_lastMousePos;
        m_selection = QRectF(m_dragOrigin, m_dragOrigin);
        updateToolbarPosition();
        requestSmartRepaint();
    } else if (m_selectedItemId != -1) {
        m_selectedItemId = -1;
        updateToolbarState();
        requestSmartRepaint();
    }
}

void CaptureOverlay::mouseMoveEvent(QMouseEvent *event) {
    m_lastMousePos = event->position();
    const QPointF clampedPos(qBound(0.0, m_lastMousePos.x(), qreal(width())),
                             qBound(0.0, m_lastMousePos.y(), qreal(height())));

    switch (m_mode) {
    case InteractionMode::IdleHover:
        if (!m_hasSelection) {
            updateHoveredWindow(clampedPos);
            setOverlayCursor(Qt::CrossCursor);
            requestSmartRepaint();
            return;
        }
        updateCursorForPosition(clampedPos);
        if (m_activeTool == ToolType::Mosaic) {
            requestSmartRepaint();
        }
        return;

    case InteractionMode::CreatingSelection: {
        if (QLineF(m_dragOrigin, clampedPos).length() >= 3.0) {
            m_hasSelection = true;
            m_selection = QRectF(m_dragOrigin, clampedPos).normalized().intersected(QRectF(rect()));
        }
        requestSmartRepaint();
        return;
    }

    case InteractionMode::MovingSelection: {
        const QPointF delta = clampedPos - m_dragOrigin;
        QRectF moved = m_dragStartSelection.translated(delta);
        if (moved.left() < 0) moved.moveLeft(0);
        if (moved.top() < 0) moved.moveTop(0);
        if (moved.right() > width()) moved.moveRight(width());
        if (moved.bottom() > height()) moved.moveBottom(height());
        const QPointF appliedDelta = moved.topLeft() - m_selection.topLeft();
        m_selection = moved;
        if (!m_annotations.isEmpty() && appliedDelta.manhattanLength() > 0.0) {
            for (const AnnotationItem &it : m_annotations.items()) {
                AnnotationItem copy = it;
                copy.translate(appliedDelta);
                m_annotations.updateItem(it.id, copy);
            }
        }
        requestSmartRepaint();
        return;
    }

    case InteractionMode::ResizingSelection: {
        QRectF r = m_dragStartSelection;
        switch (m_activeHandle) {
        case ResizeHandle::TopLeft:     r.setTopLeft(clampedPos); break;
        case ResizeHandle::Top:         r.setTop(clampedPos.y()); break;
        case ResizeHandle::TopRight:    r.setTopRight(clampedPos); break;
        case ResizeHandle::Right:       r.setRight(clampedPos.x()); break;
        case ResizeHandle::BottomRight: r.setBottomRight(clampedPos); break;
        case ResizeHandle::Bottom:      r.setBottom(clampedPos.y()); break;
        case ResizeHandle::BottomLeft:  r.setBottomLeft(clampedPos); break;
        case ResizeHandle::Left:        r.setLeft(clampedPos.x()); break;
        default: break;
        }
        r = r.normalized().intersected(QRectF(rect()));
        if (r.width() >= 4.0 && r.height() >= 4.0) {
            m_selection = r;
        }
        requestSmartRepaint();
        return;
    }

    case InteractionMode::DraggingAnnotation: {
        if (m_selectedItemId != -1) {
            const QPointF step = clampedPos - m_dragOrigin;
            if (step.manhattanLength() >= 1.0) {
                if (!m_draggedItemSavedSnapshot) {
                    m_annotations.saveSnapshotForMutation();
                    m_draggedItemSavedSnapshot = true;
                }
                if (AnnotationItem *it = m_annotations.findItem(m_selectedItemId)) {
                    it->translate(step);
                    if (it->type == ToolType::Text) {
                        it->textBoundsLogical = AnnotationModel::computeTextRect(it->start, it->text, it->fontSizePt());
                    }
                }
                m_dragOrigin = clampedPos;
                requestSmartRepaint();
            }
        }
        return;
    }

    case InteractionMode::DrawingAnnotation: {
        if (!m_hasPreview) return;
        QPointF target = clampedPos;
        const bool shiftHeld = (event->modifiers() & Qt::ShiftModifier);

        if ((m_previewItem.type == ToolType::Rectangle || m_previewItem.type == ToolType::Ellipse) && shiftHeld) {
            const QPointF d = target - m_previewItem.start;
            const qreal side = qMax(qAbs(d.x()), qAbs(d.y()));
            target = m_previewItem.start + QPointF(d.x() >= 0 ? side : -side, d.y() >= 0 ? side : -side);
        } else if ((m_previewItem.type == ToolType::Line || m_previewItem.type == ToolType::Arrow) && shiftHeld) {
            target = AnnotationModel::snapLineEndpoint(m_previewItem.start, target);
        }

        m_previewItem.end = target;
        if (m_previewItem.type == ToolType::Pen ||
            m_previewItem.type == ToolType::Highlighter ||
            (m_previewItem.type == ToolType::Mosaic && !m_previewItem.mosaicIsRect)) {
            if (m_previewItem.points.isEmpty() ||
                QLineF(m_previewItem.points.last(), target).length() >= 1.8) {
                m_previewItem.points.append(target);
            }
        }
        requestSmartRepaint();
        return;
    }
    }
}

void CaptureOverlay::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton) {
        return;
    }
    m_lastMousePos = event->position();

    switch (m_mode) {
    case InteractionMode::CreatingSelection: {
        if (!m_hasSelection || m_selection.width() < 4.0 || m_selection.height() < 4.0) {
            if (!m_hoveredWindowRect.isEmpty()) {
                m_selection = m_hoveredWindowRect;
            } else {
                m_selection = QRectF(rect());
            }
            m_hasSelection = true;
        }
        m_mode = InteractionMode::IdleHover;
        updateToolbarState();
        updateToolbarPosition();
        updateCursorForPosition(m_lastMousePos);
        requestSmartRepaint();
        return;
    }

    case InteractionMode::MovingSelection:
    case InteractionMode::ResizingSelection:
        m_mode = InteractionMode::IdleHover;
        m_activeHandle = ResizeHandle::None;
        updateToolbarState();
        updateToolbarPosition();
        updateCursorForPosition(m_lastMousePos);
        requestSmartRepaint();
        return;

    case InteractionMode::DraggingAnnotation:
        m_mode = InteractionMode::IdleHover;
        updateToolbarState();
        updateCursorForPosition(m_lastMousePos);
        requestSmartRepaint();
        return;

    case InteractionMode::DrawingAnnotation: {
        m_mode = InteractionMode::IdleHover;
        if (m_hasPreview) {
            const QRect commitDirty = currentPreviewDirtyRect();
            m_hasPreview = false;
            bool keep = true;
            if (m_previewItem.type == ToolType::Rectangle ||
                m_previewItem.type == ToolType::Ellipse ||
                m_previewItem.type == ToolType::Line ||
                m_previewItem.type == ToolType::Arrow ||
                (m_previewItem.type == ToolType::Mosaic && m_previewItem.mosaicIsRect)) {
                keep = QLineF(m_previewItem.start, m_previewItem.end).length() >= 3.0;
            }
            if (keep) {
                m_annotations.addItem(m_previewItem);
            }
            updateToolbarState();
            update(commitDirty.united(m_paintedPreviewRect));
        }
        return;
    }

    case InteractionMode::IdleHover:
        break;
    }
}

void CaptureOverlay::mouseDoubleClickEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton || !m_hasSelection) {
        return;
    }
    const QPointF pos = event->position();
    const int hitId = m_annotations.hitTest(pos);
    if (hitId != -1) {
        if (const AnnotationItem *it = m_annotations.findItem(hitId)) {
            if (it->type == ToolType::Text) {
                m_selectedItemId = -1;
                startTextEditing(it->start, hitId);
                return;
            }
        }
    }
    if (m_selection.normalized().contains(pos) && m_activeTool == ToolType::None) {
        performFinishAndCopy();
    }
}

void CaptureOverlay::wheelEvent(QWheelEvent *event) {
    if (m_activeTool != ToolType::None || m_selectedItemId != -1) {
        const int delta = event->angleDelta().y();
        const int step = (styleTargetTool() == ToolType::Mosaic) ? 2 : 1;
        if (delta > 0 && m_sizePreset < maxSizePresetFor(styleTargetTool())) {
            selectSizePreset(m_sizePreset + step);
        } else if (delta < 0 && m_sizePreset > 0) {
            selectSizePreset(qMax(0, m_sizePreset - step));
        }
        event->accept();
        return;
    }
    QWidget::wheelEvent(event);
}

void CaptureOverlay::keyPressEvent(QKeyEvent *event) {
    const Qt::KeyboardModifiers mods = event->modifiers();
    const int k = event->key();

    if (k == Qt::Key_Escape) {
        if (m_textEditor && m_textEditor->isVisible()) {
            cancelActiveTextEditor();
            return;
        }
        emit captureCanceled();
        close();
        return;
    }

    if (k == Qt::Key_Return || k == Qt::Key_Enter) {
        performFinishAndCopy();
        return;
    }

    if ((mods & Qt::ControlModifier) && k == Qt::Key_C) {
        performFinishAndCopy();
        return;
    }

    if ((mods & Qt::ControlModifier) && k == Qt::Key_Z) {
        if (mods & Qt::ShiftModifier) {
            performRedo();
        } else {
            performUndo();
        }
        return;
    }

    if ((mods & Qt::ControlModifier) && k == Qt::Key_Y) {
        performRedo();
        return;
    }

    if ((mods & Qt::ControlModifier) && k == Qt::Key_S) {
        performSave(mods & Qt::ShiftModifier);
        return;
    }

    if (((mods & Qt::ControlModifier) && k == Qt::Key_T) || (mods == Qt::NoModifier && k == Qt::Key_P)) {
        performPin();
        return;
    }

    if ((k == Qt::Key_Delete || k == Qt::Key_Backspace) && m_selectedItemId != -1) {
        const QRect delDirty = currentSelectedItemDirtyRect();
        m_annotations.removeItem(m_selectedItemId);
        m_selectedItemId = -1;
        updateToolbarState();
        update(delDirty);
        return;
    }

    if (k == Qt::Key_C && !(mods & Qt::ControlModifier) && !(mods & Qt::AltModifier)) {
        const QColor col = samplePhysicalPixel(m_lastMousePos);
        const QString text = (mods & Qt::ShiftModifier)
            ? QStringLiteral("rgb(%1, %2, %3)").arg(col.red()).arg(col.green()).arg(col.blue())
            : col.name(QColor::HexRgb).toUpper();
        if (QClipboard *cb = QGuiApplication::clipboard()) {
            cb->setText(text);
        }
        return;
    }

    if (mods == Qt::NoModifier) {
        switch (k) {
        case Qt::Key_1: case Qt::Key_R: selectTool(ToolType::Rectangle); return;
        case Qt::Key_2: case Qt::Key_E: selectTool(ToolType::Ellipse); return;
        case Qt::Key_3: case Qt::Key_A: selectTool(ToolType::Arrow); return;
        case Qt::Key_4: case Qt::Key_L: selectTool(ToolType::Line); return;
        case Qt::Key_5: case Qt::Key_B: selectTool(ToolType::Pen); return;
        case Qt::Key_6: case Qt::Key_H: selectTool(ToolType::Highlighter); return;
        case Qt::Key_7: case Qt::Key_M: selectTool(ToolType::Mosaic); return;
        case Qt::Key_8: case Qt::Key_N: selectTool(ToolType::Counter); return;
        case Qt::Key_9: case Qt::Key_T: selectTool(ToolType::Text); return;
        default: break;
        }
    }

    if (m_hasSelection && (k == Qt::Key_Left || k == Qt::Key_Right || k == Qt::Key_Up || k == Qt::Key_Down)) {
        const qreal step = (mods & Qt::ShiftModifier) ? 10.0 : 1.0;
        QPointF d(0, 0);
        if (k == Qt::Key_Left) d.setX(-step);
        if (k == Qt::Key_Right) d.setX(step);
        if (k == Qt::Key_Up) d.setY(-step);
        if (k == Qt::Key_Down) d.setY(step);

        if (m_selectedItemId != -1) {
            if (AnnotationItem *it = m_annotations.findItem(m_selectedItemId)) {
                m_annotations.saveSnapshotForMutation();
                it->translate(d);
                updateToolbarState();
                requestSmartRepaint();
            }
        } else {
            QRectF moved = m_selection.translated(d).intersected(QRectF(rect()));
            if (!moved.isEmpty()) {
                m_selection = moved;
                updateToolbarPosition();
                requestSmartRepaint();
            }
        }
        return;
    }

    QWidget::keyPressEvent(event);
}

void CaptureOverlay::performUndo() {
    commitActiveTextEditor();
    if (m_annotations.undo()) {
        m_selectedItemId = -1;
        updateToolbarState();
        update(m_selection.normalized().toAlignedRect().adjusted(-12, -12, 12, 12));
    }
}

void CaptureOverlay::performRedo() {
    commitActiveTextEditor();
    if (m_annotations.redo()) {
        m_selectedItemId = -1;
        updateToolbarState();
        update(m_selection.normalized().toAlignedRect().adjusted(-12, -12, 12, 12));
    }
}

void CaptureOverlay::performPin() {
    commitActiveTextEditor();
    if (!m_hasSelection) return;
    const QImage finalImg = m_annotations.exportSelection(m_selection);
    if (finalImg.isNull()) return;

    if (m_config.autoCopyOnSave) {
        copyImageToSystemClipboard(finalImg);
    }
    const QRect globalLogical = m_selection.normalized().toRect().translated(m_screenOrigin);
    emit pinRequested(finalImg, globalLogical);
    close();
}

void CaptureOverlay::performSave(bool quickSilentSave) {
    commitActiveTextEditor();
    if (!m_hasSelection) return;

    const QImage finalImg = m_annotations.exportSelection(m_selection);
    if (finalImg.isNull()) return;

    const QString saveDir = m_config.saveDirectory.isEmpty()
        ? AppConfig::defaultSaveDirectory()
        : m_config.saveDirectory;
    QDir().mkpath(saveDir);

    const QString defaultName = QStringLiteral("QShot_%1.png")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    QString targetPath = QDir(saveDir).filePath(defaultName);

    if (!quickSilentSave) {
        targetPath = QFileDialog::getSaveFileName(
            this,
            QStringLiteral("保存截图"),
            targetPath,
            QStringLiteral("PNG 图片 (*.png);;JPEG 图片 (*.jpg *.jpeg);;WebP 图片 (*.webp)"));
        if (targetPath.trimmed().isEmpty()) {
            setFocus();
            return;
        }
    }

    QImage clean = finalImg;
    clean.setDevicePixelRatio(1.0);
    if (clean.save(targetPath)) {
        if (m_config.autoCopyOnSave) {
            copyImageToSystemClipboard(clean);
        }
        emit captureFinished(clean, QStringLiteral("已保存截图至 %1").arg(targetPath));
        close();
    }
}

void CaptureOverlay::performFinishAndCopy() {
    commitActiveTextEditor();
    if (!m_hasSelection) {
        m_selection = !m_hoveredWindowRect.isEmpty() ? m_hoveredWindowRect : QRectF(rect());
        m_hasSelection = true;
    }
    const QImage finalImg = m_annotations.exportSelection(m_selection);
    if (!finalImg.isNull()) {
        copyImageToSystemClipboard(finalImg);
        emit captureFinished(finalImg, QStringLiteral("截图已复制到剪贴板"));
    }
    close();
}

void CaptureOverlay::resetSelectionToHover() {
    commitActiveTextEditor();
    m_annotations.clear();
    m_hasSelection = false;
    m_selection = QRectF();
    m_activeTool = ToolType::None;
    m_selectedItemId = -1;
    m_mode = InteractionMode::IdleHover;
    updateHoveredWindow(m_lastMousePos);
    updateToolbarState();
    updateToolbarPosition();
    setOverlayCursor(Qt::CrossCursor);
    update();
}

} // namespace qshot
