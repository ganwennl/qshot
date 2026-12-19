#include "AnnotationModel.h"

#include <QFont>
#include <QFontMetricsF>
#include <QtMath>
#include <QRandomGenerator>
#include <algorithm>
#include <cmath>

namespace qshot {

namespace {

QFont makeAnnotationFont(qreal fontSizePt, bool bold = false) {
    QFont font(QStringLiteral("Noto Sans CJK SC"));
    font.setPointSizeF(fontSizePt);
    font.setBold(bold);
    font.setStyleStrategy(QFont::PreferAntialias);
    return font;
}

QPainterPath buildSmoothStrokePath(const QVector<QPointF> &pts) {
    QPainterPath path;
    if (pts.isEmpty()) {
        return path;
    }
    path.moveTo(pts.first());
    if (pts.size() == 1) {
        path.lineTo(pts.first() + QPointF(0.1, 0.1));
        return path;
    }
    if (pts.size() == 2) {
        path.lineTo(pts.last());
        return path;
    }
    for (int i = 1; i < pts.size() - 1; ++i) {
        const QPointF mid = (pts.at(i) + pts.at(i + 1)) * 0.5;
        path.quadTo(pts.at(i), mid);
    }
    path.lineTo(pts.last());
    return path;
}

qreal distancePointToSegment(const QPointF &p, const QPointF &a, const QPointF &b) {
    const QPointF ab = b - a;
    const qreal lenSq = ab.x() * ab.x() + ab.y() * ab.y();
    if (lenSq < 1e-6) {
        return QLineF(p, a).length();
    }
    const qreal t = qBound(0.0, ((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / lenSq, 1.0);
    const QPointF proj = a + ab * t;
    return QLineF(p, proj).length();
}

QImage createPixelatedPhysicalImage(const QImage &src, int physicalBlock, int physicalWindow) {
    if (src.isNull() || physicalBlock <= 1) {
        return src;
    }
    QImage img = (src.format() == QImage::Format_RGB32 || src.format() == QImage::Format_ARGB32)
        ? src.copy()
        : src.convertToFormat(QImage::Format_RGB32);
    const int w = img.width();
    const int h = img.height();
    const int b = qMax(2, physicalBlock);
    // Irreversible mosaic. Plain pixelation (exact per-block averages on a fixed grid) is a
    // deterministic function of the hidden text, so it can be brute-forced (Depix-style) or
    // reversed by ML models. Here a block's colour never comes from its own pixels:
    //  1. the grid gets a random offset;
    //  2. blocks are grouped into large cells (>= ~96 logical px, wider than several characters
    //     and lines, with a random phase); every block in a cell shares the cell's mean, so
    //     nothing about where the ink sits inside the cell survives;
    //  3. that mean is quantised to coarse steps, so tiny residual differences vanish;
    //  4. strong random noise is added per block and never stored.
    // The output carries at most the coarse background tone of the area, not the content.
    QRandomGenerator *rng = QRandomGenerator::global();
    const int offX = int(rng->bounded(b));
    const int offY = int(rng->bounded(b));
    const int cols = (w + offX + b - 1) / b;
    const int rows = (h + offY + b - 1) / b;
    const int cell = qMax(2, int(std::ceil(qreal(qMax(physicalWindow, b)) / b)));
    const int cellOffR = int(rng->bounded(cell));
    const int cellOffC = int(rng->bounded(cell));
    constexpr int kQuant = 24;
    constexpr int kNoise = 18;

    // Per-block sums (summed-area table over the block grid for fast window means).
    const int gw = cols + 1;
    QVector<quint64> satR(gw * (rows + 1), 0), satG(satR.size(), 0), satB(satR.size(), 0),
        satN(satR.size(), 0);
    for (int r = 0; r < rows; ++r) {
        const int yStart = qMax(0, r * b - offY);
        const int yEnd = qMin(h, (r + 1) * b - offY);
        quint64 rowR = 0, rowG = 0, rowB = 0, rowN = 0;
        for (int c = 0; c < cols; ++c) {
            const int xStart = qMax(0, c * b - offX);
            const int xEnd = qMin(w, (c + 1) * b - offX);
            for (int y = yStart; y < yEnd; ++y) {
                const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
                for (int x = xStart; x < xEnd; ++x) {
                    rowR += qRed(line[x]);
                    rowG += qGreen(line[x]);
                    rowB += qBlue(line[x]);
                }
            }
            rowN += quint64(qMax(0, yEnd - yStart) * qMax(0, xEnd - xStart));
            const int i = (r + 1) * gw + (c + 1);
            const int up = r * gw + (c + 1);
            satR[i] = satR[up] + rowR;
            satG[i] = satG[up] + rowG;
            satB[i] = satB[up] + rowB;
            satN[i] = satN[up] + rowN;
        }
    }
    auto rect = [&](const QVector<quint64> &t, int r0, int c0, int r1, int c1) {
        return t[r1 * gw + c1] - t[r0 * gw + c1] - t[r1 * gw + c0] + t[r0 * gw + c0];
    };

    for (int r = 0; r < rows; ++r) {
        const int yStart = qMax(0, r * b - offY);
        const int yEnd = qMin(h, (r + 1) * b - offY);
        if (yEnd <= yStart) {
            continue;
        }
        const int rCell = (r + cellOffR) / cell * cell - cellOffR;
        const int r0 = qMax(0, rCell);
        const int r1 = qMin(rows, rCell + cell);
        for (int c = 0; c < cols; ++c) {
            const int xStart = qMax(0, c * b - offX);
            const int xEnd = qMin(w, (c + 1) * b - offX);
            if (xEnd <= xStart) {
                continue;
            }
            const int cCell = (c + cellOffC) / cell * cell - cellOffC;
            const int c0 = qMax(0, cCell);
            const int c1 = qMin(cols, cCell + cell);
            const quint64 n = rect(satN, r0, c0, r1, c1);
            if (n == 0) {
                continue;
            }
            const int shift = int(rng->bounded(2 * kNoise + 1)) - kNoise;
            auto tone = [&](quint64 sum) {
                const int mean = int(sum / n);
                const int q = qMin(255, (mean + kQuant / 2) / kQuant * kQuant);
                return qBound(0, q + shift + int(rng->bounded(7)) - 3, 255);
            };
            const QRgb color = qRgb(tone(rect(satR, r0, c0, r1, c1)),
                                    tone(rect(satG, r0, c0, r1, c1)),
                                    tone(rect(satB, r0, c0, r1, c1)));
            for (int y = yStart; y < yEnd; ++y) {
                QRgb *line = reinterpret_cast<QRgb *>(img.scanLine(y));
                std::fill(line + xStart, line + xEnd, color);
            }
        }
    }
    return img;
}

} // namespace

qreal AnnotationItem::strokeWidth() const {
    static const qreal kWidths[3] = {2.0, 4.0, 7.0};
    const int idx = qBound(0, sizePreset, 2);
    if (type == ToolType::Highlighter) {
        static const qreal kHighlightWidths[3] = {12.0, 20.0, 30.0};
        return kHighlightWidths[idx];
    }
    return kWidths[idx];
}

qreal AnnotationItem::fontSizePt() const {
    static const qreal kSizes[3] = {13.0, 18.0, 26.0};
    return kSizes[qBound(0, sizePreset, 2)];
}

int AnnotationItem::mosaicBlockLogical() const {
    // Tiles grow with the brush: about half the brush width, 12..140 logical px.
    return qBound(12, qRound(mosaicBrushWidth() * 0.45), 140);
}

qreal AnnotationItem::mosaicBrushWidth() const {
    // Exponential scale so the slider feels even: 20 px at the left end, 400 px at the right.
    const qreal t = qreal(qBound(0, sizePreset, kMosaicSizeLevels - 1)) / (kMosaicSizeLevels - 1);
    return qRound(20.0 * std::pow(20.0, t));
}

void AnnotationItem::translate(const QPointF &delta) {
    start += delta;
    end += delta;
    for (QPointF &pt : points) {
        pt += delta;
    }
    if (!textBoundsLogical.isNull()) {
        textBoundsLogical.translate(delta);
    }
}

QRectF AnnotationItem::boundingBox() const {
    switch (type) {
    case ToolType::Rectangle:
    case ToolType::Ellipse:
    case ToolType::Line:
    case ToolType::Arrow: {
        QRectF r = QRectF(start, end).normalized();
        const qreal pad = qMax(8.0, strokeWidth() * 2.5);
        return r.adjusted(-pad, -pad, pad, pad);
    }
    case ToolType::Pen:
    case ToolType::Highlighter:
    case ToolType::Mosaic: {
        if (type == ToolType::Mosaic && mosaicIsRect) {
            return QRectF(start, end).normalized().adjusted(-4, -4, 4, 4);
        }
        if (points.isEmpty()) {
            return QRectF(start, QSizeF(1, 1));
        }
        qreal minX = points.first().x(), maxX = minX;
        qreal minY = points.first().y(), maxY = minY;
        for (const QPointF &pt : points) {
            minX = qMin(minX, pt.x());
            maxX = qMax(maxX, pt.x());
            minY = qMin(minY, pt.y());
            maxY = qMax(maxY, pt.y());
        }
        const qreal pad = (type == ToolType::Mosaic ? mosaicBrushWidth() : strokeWidth()) * 0.6 + 4.0;
        return QRectF(QPointF(minX, minY), QPointF(maxX, maxY)).adjusted(-pad, -pad, pad, pad);
    }
    case ToolType::Counter: {
        const qreal radius = 11.0 + sizePreset * 3.0;
        QRectF r(start.x() - radius, start.y() - radius, radius * 2.0, radius * 2.0);
        if (QLineF(start, end).length() > radius + 4.0) {
            r = r.united(QRectF(end, QSizeF(1, 1)).adjusted(-6, -6, 6, 6));
        }
        return r.adjusted(-4, -4, 4, 4);
    }
    case ToolType::Text: {
        if (!textBoundsLogical.isEmpty()) {
            return textBoundsLogical.adjusted(-4, -4, 4, 4);
        }
        return AnnotationModel::computeTextRect(start, text, fontSizePt()).adjusted(-4, -4, 4, 4);
    }
    case ToolType::None:
        break;
    }
    return {};
}

AnnotationModel::AnnotationModel() = default;

void AnnotationModel::clear() {
    m_items.clear();
    m_undoStack.clear();
    m_redoStack.clear();
    m_nextId = 1;
}

void AnnotationModel::setBaseImage(const QImage &physicalImage, const QSizeF &logicalCanvasSize) {
    m_basePhysicalImage = physicalImage;
    m_logicalSize = logicalCanvasSize.isEmpty()
        ? QSizeF(physicalImage.width(), physicalImage.height())
        : logicalCanvasSize;
    m_mosaicCache.clear();
}

void AnnotationModel::saveSnapshotForMutation() {
    m_undoStack.push_back(m_items);
    if (m_undoStack.size() > 60) {
        m_undoStack.removeFirst();
    }
    m_redoStack.clear();
}

int AnnotationModel::addItem(AnnotationItem item) {
    saveSnapshotForMutation();
    item.id = m_nextId++;
    if (item.type == ToolType::Text) {
        item.textBoundsLogical = computeTextRect(item.start, item.text, item.fontSizePt());
    }
    m_items.push_back(std::move(item));
    return m_items.back().id;
}

bool AnnotationModel::updateItem(int id, const AnnotationItem &updated) {
    for (AnnotationItem &it : m_items) {
        if (it.id == id) {
            it = updated;
            it.id = id;
            if (it.type == ToolType::Text) {
                it.textBoundsLogical = computeTextRect(it.start, it.text, it.fontSizePt());
            }
            return true;
        }
    }
    return false;
}

bool AnnotationModel::removeItem(int id) {
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).id == id) {
            saveSnapshotForMutation();
            m_items.removeAt(i);
            return true;
        }
    }
    return false;
}

AnnotationItem *AnnotationModel::findItem(int id) {
    for (AnnotationItem &it : m_items) {
        if (it.id == id) return &it;
    }
    return nullptr;
}

const AnnotationItem *AnnotationModel::findItem(int id) const {
    for (const AnnotationItem &it : m_items) {
        if (it.id == id) return &it;
    }
    return nullptr;
}

bool AnnotationModel::undo() {
    if (m_undoStack.isEmpty()) {
        return false;
    }
    m_redoStack.push_back(m_items);
    m_items = m_undoStack.takeLast();
    return true;
}

bool AnnotationModel::redo() {
    if (m_redoStack.isEmpty()) {
        return false;
    }
    m_undoStack.push_back(m_items);
    m_items = m_redoStack.takeLast();
    return true;
}

int AnnotationModel::nextCounterValue() const {
    int maxVal = 0;
    for (const AnnotationItem &it : m_items) {
        if (it.type == ToolType::Counter) {
            maxVal = qMax(maxVal, it.counterValue);
        }
    }
    return maxVal + 1;
}

int AnnotationModel::hitTest(const QPointF &logicalPt) const {
    for (int i = m_items.size() - 1; i >= 0; --i) {
        const AnnotationItem &it = m_items.at(i);
        if (!it.boundingBox().contains(logicalPt)) {
            continue;
        }
        switch (it.type) {
        case ToolType::Mosaic:
            // Mosaic strokes fuse into the image like pixels; skip object drag hit-testing.
            continue;
        case ToolType::Text:
        case ToolType::Counter:
            return it.id;
        case ToolType::Rectangle: {
            const QRectF r = QRectF(it.start, it.end).normalized();
            if (it.filled && r.contains(logicalPt)) return it.id;
            const qreal tol = qMax(6.0, it.strokeWidth() + 4.0);
            const QRectF outer = r.adjusted(-tol, -tol, tol, tol);
            const QRectF inner = r.adjusted(tol, tol, -tol, -tol);
            if (outer.contains(logicalPt) && (!inner.isValid() || !inner.contains(logicalPt))) {
                return it.id;
            }
            break;
        }
        case ToolType::Ellipse: {
            const QRectF r = QRectF(it.start, it.end).normalized();
            if (r.width() < 2 || r.height() < 2) break;
            const QPointF c = r.center();
            const qreal rx = r.width() * 0.5;
            const qreal ry = r.height() * 0.5;
            const qreal norm = qPow((logicalPt.x() - c.x()) / rx, 2) +
                               qPow((logicalPt.y() - c.y()) / ry, 2);
            if (it.filled && norm <= 1.05) return it.id;
            const qreal tolRatio = qMax(6.0, it.strokeWidth() + 4.0) / qMin(rx, ry);
            if (qAbs(qSqrt(norm) - 1.0) <= tolRatio) {
                return it.id;
            }
            break;
        }
        case ToolType::Line:
        case ToolType::Arrow: {
            const qreal tol = qMax(7.0, it.strokeWidth() * 2.0);
            if (distancePointToSegment(logicalPt, it.start, it.end) <= tol) {
                return it.id;
            }
            if (it.type == ToolType::Arrow) {
                const QPolygonF poly = buildArrowPolygon(it.start, it.end, it.strokeWidth());
                if (poly.containsPoint(logicalPt, Qt::OddEvenFill)) {
                    return it.id;
                }
            }
            break;
        }
        case ToolType::Pen:
        case ToolType::Highlighter: {
            const qreal tol = qMax(6.0, it.strokeWidth() * 0.7);
            for (int k = 1; k < it.points.size(); ++k) {
                if (distancePointToSegment(logicalPt, it.points.at(k - 1), it.points.at(k)) <= tol) {
                    return it.id;
                }
            }
            break;
        }
        case ToolType::None:
            break;
        }
    }
    return -1;
}

QPolygonF AnnotationModel::buildArrowPolygon(const QPointF &start, const QPointF &end, qreal baseWidth) {
    const QPointF diff = end - start;
    const qreal len = qHypot(diff.x(), diff.y());
    if (len < 1.5) {
        return {};
    }
    const QPointF u = diff / len;
    const QPointF n(-u.y(), u.x());

    const qreal headLen = qBound(12.0, baseWidth * 4.4 + 8.0, qMax(12.0, len * 0.75));
    const qreal headHalfW = headLen * 0.44;
    const qreal neckDist = headLen * 0.80;
    const qreal tailHalfW = qMax(1.2, baseWidth * 0.24);
    const qreal neckHalfW = qMax(2.2, baseWidth * 0.56);

    if (len <= headLen * 1.05) {
        const qreal shortHalfW = len * 0.42;
        QPolygonF tri;
        tri << end
            << (start + n * shortHalfW)
            << (start + u * (len * 0.18))
            << (start - n * shortHalfW);
        return tri;
    }

    const QPointF neckCenter = end - u * neckDist;
    const QPointF wingBase = end - u * headLen;

    QPolygonF poly;
    poly << (start + n * tailHalfW)
         << (neckCenter + n * neckHalfW)
         << (wingBase + n * headHalfW)
         << end
         << (wingBase - n * headHalfW)
         << (neckCenter - n * neckHalfW)
         << (start - n * tailHalfW);
    return poly;
}

QPointF AnnotationModel::snapLineEndpoint(const QPointF &start, const QPointF &rawEnd) {
    const QPointF d = rawEnd - start;
    const qreal len = qHypot(d.x(), d.y());
    if (len < 1.0) {
        return rawEnd;
    }
    const qreal angle = qAtan2(d.y(), d.x());
    const qreal step = M_PI / 4.0; // 45-degree increments
    const qreal snapped = qRound(angle / step) * step;
    return start + QPointF(qCos(snapped) * len, qSin(snapped) * len);
}

QRectF AnnotationModel::computeTextRect(const QPointF &topLeft, const QString &text, qreal fontSizePt) {
    const QFont font = makeAnnotationFont(fontSizePt, false);
    const QFontMetricsF fm(font);
    const QString sample = text.isEmpty() ? QStringLiteral(" ") : text;
    const QStringList lines = sample.split(QLatin1Char('\n'));
    qreal maxW = 24.0;
    for (const QString &line : lines) {
        maxW = qMax(maxW, fm.horizontalAdvance(line.isEmpty() ? QStringLiteral(" ") : line) + 10.0);
    }
    const qreal totalH = qMax(fm.height(), lines.size() * fm.lineSpacing()) + 6.0;
    return QRectF(topLeft, QSizeF(maxW, totalH));
}

const QImage &AnnotationModel::pixelatedImageForBlock(int logicalBlockSize) const {
    auto it = m_mosaicCache.find(logicalBlockSize);
    if (it != m_mosaicCache.end()) {
        return it.value();
    }
    const qreal sx = m_logicalSize.width() > 0.0
        ? (qreal(m_basePhysicalImage.width()) / m_logicalSize.width())
        : 1.0;
    const int physBlock = qMax(3, qRound(logicalBlockSize * sx));
    if (m_mosaicCache.size() >= 3) {
        m_mosaicCache.clear(); // each entry is a full-screen image; dragging the slider makes many
    }
    auto inserted = m_mosaicCache.insert(
        logicalBlockSize, createPixelatedPhysicalImage(m_basePhysicalImage, physBlock, qRound(96.0 * sx)));
    return inserted.value();
}

void AnnotationModel::renderAll(QPainter &painter,
                                const QRectF &clipLogicalRect,
                                const AnnotationItem *previewItem,
                                int selectedItemId,
                                int editingTextItemId) const {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    if (!clipLogicalRect.isEmpty()) {
        painter.setClipRect(clipLogicalRect, Qt::IntersectClip);
    }

    // Layer 1: Mosaic items directly under vector annotations (just like QQ Screenshot!)
    for (const AnnotationItem &it : m_items) {
        if (it.type == ToolType::Mosaic) {
            renderSingleItem(painter, it);
        }
    }
    if (previewItem && previewItem->type == ToolType::Mosaic) {
        renderSingleItem(painter, *previewItem);
    }

    // Layer 2: Vector & Text annotations in creation order
    for (const AnnotationItem &it : m_items) {
        if (it.type == ToolType::Mosaic) {
            continue;
        }
        if (it.id == editingTextItemId) {
            continue;
        }
        renderSingleItem(painter, it);
        if (it.id == selectedItemId) {
            renderSelectionOutline(painter, it);
        }
    }
    if (previewItem && previewItem->type != ToolType::Mosaic && previewItem->type != ToolType::None) {
        renderSingleItem(painter, *previewItem);
    }

    painter.restore();
}

void AnnotationModel::renderSingleItem(QPainter &painter, const AnnotationItem &item) const {
    painter.save();

    switch (item.type) {
    case ToolType::Mosaic: {
        if (m_basePhysicalImage.isNull()) {
            break;
        }
        QPainterPath maskPath;
        if (item.mosaicIsRect) {
            maskPath.addRect(QRectF(item.start, item.end).normalized());
        } else if (!item.points.isEmpty()) {
            QPainterPath strokeCenter = buildSmoothStrokePath(item.points);
            QPainterPathStroker stroker;
            stroker.setWidth(item.mosaicBrushWidth());
            stroker.setCapStyle(Qt::RoundCap);
            stroker.setJoinStyle(Qt::RoundJoin);
            maskPath = stroker.createStroke(strokeCenter);
        }
        if (!maskPath.isEmpty()) {
            const QRectF subLogical = maskPath.boundingRect()
                                          .adjusted(-2.0, -2.0, 2.0, 2.0)
                                          .intersected(QRectF(QPointF(0, 0), m_logicalSize));
            if (!subLogical.isEmpty()) {
                painter.setClipPath(maskPath, Qt::IntersectClip);
                painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
                const QImage &pixImg = pixelatedImageForBlock(item.mosaicBlockLogical());
                const qreal sx = m_logicalSize.width() > 0.0
                    ? (qreal(pixImg.width()) / m_logicalSize.width())
                    : 1.0;
                const qreal sy = m_logicalSize.height() > 0.0
                    ? (qreal(pixImg.height()) / m_logicalSize.height())
                    : 1.0;
                const QRectF srcRect(subLogical.left() * sx,
                                     subLogical.top() * sy,
                                     subLogical.width() * sx,
                                     subLogical.height() * sy);
                painter.drawImage(subLogical, pixImg, srcRect);
            }
        }
        break;
    }
    case ToolType::Rectangle: {
        const QRectF r = QRectF(item.start, item.end).normalized();
        QPen pen(item.color, item.strokeWidth(), Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin);
        painter.setPen(pen);
        if (item.filled) {
            QColor fillCol = item.color;
            fillCol.setAlpha(65);
            painter.setBrush(fillCol);
        } else {
            painter.setBrush(Qt::NoBrush);
        }
        painter.drawRect(r);
        break;
    }
    case ToolType::Ellipse: {
        const QRectF r = QRectF(item.start, item.end).normalized();
        QPen pen(item.color, item.strokeWidth(), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        if (item.filled) {
            QColor fillCol = item.color;
            fillCol.setAlpha(65);
            painter.setBrush(fillCol);
        } else {
            painter.setBrush(Qt::NoBrush);
        }
        painter.drawEllipse(r);
        break;
    }
    case ToolType::Line: {
        QPen pen(item.color, item.strokeWidth(), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.drawLine(item.start, item.end);
        break;
    }
    case ToolType::Arrow: {
        const QPolygonF poly = buildArrowPolygon(item.start, item.end, item.strokeWidth());
        if (!poly.isEmpty()) {
            // Subtle shadow for high contrast on any background
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 55));
            painter.drawPolygon(poly.translated(0.8, 1.0));

            painter.setPen(QPen(item.color, 0.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(item.color);
            painter.drawPolygon(poly);
        }
        break;
    }
    case ToolType::Pen: {
        if (!item.points.isEmpty()) {
            const QPainterPath path = buildSmoothStrokePath(item.points);
            QPen pen(item.color, item.strokeWidth(), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
        }
        break;
    }
    case ToolType::Highlighter: {
        if (!item.points.isEmpty()) {
            const QPainterPath path = buildSmoothStrokePath(item.points);
            QColor markerCol = item.color;
            markerCol.setAlpha(110);
            QPen pen(markerCol, item.strokeWidth(), Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
        }
        break;
    }
    case ToolType::Counter: {
        const qreal radius = 11.0 + item.sizePreset * 3.0;
        const QLineF pointerLine(item.start, item.end);
        // Optional pointer wedge if user dragged outward when placing badge
        if (pointerLine.length() > radius + 5.0) {
            const QPointF u = (item.end - item.start) / pointerLine.length();
            const QPointF n(-u.y(), u.x());
            QPolygonF tail;
            tail << (item.start + n * (radius * 0.48))
                 << item.end
                 << (item.start - n * (radius * 0.48));
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 65));
            painter.drawPolygon(tail.translated(0.8, 1.2));
            painter.setBrush(item.color);
            painter.drawPolygon(tail);
        }

        // Shadow + White outer ring + Colored circle + Number
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 75));
        painter.drawEllipse(item.start + QPointF(0.8, 1.4), radius + 1.2, radius + 1.2);

        painter.setPen(QPen(Qt::white, 2.0));
        painter.setBrush(item.color);
        painter.drawEllipse(item.start, radius, radius);

        const QFont font = makeAnnotationFont(radius * 0.92, true);
        painter.setFont(font);
        const QColor textCol = (item.color.lightness() > 195) ? QColor(28, 28, 30) : QColor(Qt::white);
        painter.setPen(textCol);
        const QRectF numRect(item.start.x() - radius, item.start.y() - radius, radius * 2.0, radius * 2.0);
        painter.drawText(numRect, Qt::AlignCenter, QString::number(item.counterValue));
        break;
    }
    case ToolType::Text: {
        if (item.text.trimmed().isEmpty()) {
            break;
        }
        const QFont font = makeAnnotationFont(item.fontSizePt(), false);
        painter.setFont(font);
        const QRectF box = computeTextRect(item.start, item.text, item.fontSizePt());
        const QRectF drawRect = box.adjusted(3, 2, 4, 4);

        // Soft contrast shadow so light/colored text stays legible everywhere
        const QColor shadowCol = (item.color.lightness() < 60)
            ? QColor(255, 255, 255, 130)
            : QColor(0, 0, 0, 135);
        painter.setPen(shadowCol);
        painter.drawText(drawRect.translated(1.0, 1.0), Qt::AlignLeft | Qt::AlignTop, item.text);

        painter.setPen(item.color);
        painter.drawText(drawRect, Qt::AlignLeft | Qt::AlignTop, item.text);
        break;
    }
    case ToolType::None:
        break;
    }

    painter.restore();
}

void AnnotationModel::renderSelectionOutline(QPainter &painter, const AnnotationItem &item) const {
    painter.save();
    QPen dashPen(QColor(0x00, 0xA8, 0xFF, 220), 1.3, Qt::DashLine);
    painter.setPen(dashPen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(item.boundingBox(), 4.0, 4.0);
    painter.restore();
}

QImage AnnotationModel::exportSelection(const QRectF &selectionLogical) const {
    if (m_basePhysicalImage.isNull() || selectionLogical.isEmpty()) {
        return {};
    }
    const qreal sx = m_logicalSize.width() > 0.0
        ? (qreal(m_basePhysicalImage.width()) / m_logicalSize.width())
        : 1.0;
    const qreal sy = m_logicalSize.height() > 0.0
        ? (qreal(m_basePhysicalImage.height()) / m_logicalSize.height())
        : 1.0;

    const QRectF norm = selectionLogical.normalized();
    const int px = qBound(0, qRound(norm.left() * sx), m_basePhysicalImage.width() - 1);
    const int py = qBound(0, qRound(norm.top() * sy), m_basePhysicalImage.height() - 1);
    const int pw = qBound(1, qRound(norm.width() * sx), m_basePhysicalImage.width() - px);
    const int ph = qBound(1, qRound(norm.height() * sy), m_basePhysicalImage.height() - py);

    QImage out = m_basePhysicalImage.copy(px, py, pw, ph).convertToFormat(QImage::Format_ARGB32);

    if (!m_items.isEmpty()) {
        QPainter painter(&out);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.scale(sx, sy);
        painter.translate(-qreal(px) / sx, -qreal(py) / sy);
        renderAll(painter, norm, nullptr, -1, -1);
    }
    return out;
}

} // namespace qshot
