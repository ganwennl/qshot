#pragma once

#include <QColor>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

namespace qshot {

enum class ToolType {
    None = 0,
    Rectangle,
    Ellipse,
    Arrow,
    Line,
    Pen,
    Highlighter,
    Mosaic,
    Counter,
    Text
};

// Mosaic size is a slider (0..kMosaicSizeLevels-1, brush 20..400 logical px); other tools
// keep 3 presets.
constexpr int kMosaicSizeLevels = 30;
constexpr int kMosaicDefaultLevel = 12;
inline int maxSizePresetFor(ToolType type) {
    return type == ToolType::Mosaic ? kMosaicSizeLevels - 1 : 2;
}

struct AnnotationItem {
    int id = 0;
    ToolType type = ToolType::None;
    QColor color = QColor(0xFF, 0x3B, 0x30);
    int sizePreset = 1; // 0 = Small, 1 = Medium, 2 = Large (Mosaic: slider level 0..29)
    bool filled = false;

    QPointF start;
    QPointF end;
    QVector<QPointF> points; // Used by Pen, Highlighter, Mosaic brush
    bool mosaicIsRect = false;

    int counterValue = 1;
    QString text;
    QRectF textBoundsLogical; // Cached/computed logical bounding box for text

    qreal strokeWidth() const;
    qreal fontSizePt() const;
    int mosaicBlockLogical() const;
    qreal mosaicBrushWidth() const;

    void translate(const QPointF &delta);
    QRectF boundingBox() const;
};

class AnnotationModel {
public:
    AnnotationModel();

    void clear();
    void setBaseImage(const QImage &physicalImage, const QSizeF &logicalCanvasSize);

    const QVector<AnnotationItem> &items() const { return m_items; }
    bool isEmpty() const { return m_items.isEmpty(); }
    bool canUndo() const { return !m_undoStack.isEmpty(); }
    bool canRedo() const { return !m_redoStack.isEmpty(); }

    void saveSnapshotForMutation();
    int addItem(AnnotationItem item);
    bool updateItem(int id, const AnnotationItem &updated);
    bool removeItem(int id);
    AnnotationItem *findItem(int id);
    const AnnotationItem *findItem(int id) const;

    bool undo();
    bool redo();

    int nextCounterValue() const;
    int hitTest(const QPointF &logicalPt) const;

    void renderAll(QPainter &painter,
                   const QRectF &clipLogicalRect,
                   const AnnotationItem *previewItem = nullptr,
                   int selectedItemId = -1,
                   int editingTextItemId = -1) const;

    QImage exportSelection(const QRectF &selectionLogical) const;

    static QPolygonF buildArrowPolygon(const QPointF &start, const QPointF &end, qreal baseWidth);
    static QPointF snapLineEndpoint(const QPointF &start, const QPointF &rawEnd);
    static QRectF computeTextRect(const QPointF &topLeft, const QString &text, qreal fontSizePt);

private:
    const QImage &pixelatedImageForBlock(int logicalBlockSize) const;
    void renderSingleItem(QPainter &painter, const AnnotationItem &item) const;
    void renderSelectionOutline(QPainter &painter, const AnnotationItem &item) const;

    QImage m_basePhysicalImage;
    QSizeF m_logicalSize = QSizeF(1920, 1080);
    mutable QHash<int, QImage> m_mosaicCache;

    int m_nextId = 1;
    QVector<AnnotationItem> m_items;
    QVector<QVector<AnnotationItem>> m_undoStack;
    QVector<QVector<AnnotationItem>> m_redoStack;
};

} // namespace qshot
