#pragma once

#include "AnnotationModel.h"
#include "AppConfig.h"
#include "ScreenCapturer.h"

#include <QColor>
#include <QLabel>
#include <QSlider>
#include <QFont>
#include <QImage>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPointF>
#include <QPushButton>
#include <QRectF>
#include <QRegion>
#include <QToolButton>
#include <QVector>
#include <QWidget>

namespace qshot {

class CaptureOverlay : public QWidget {
    Q_OBJECT
public:
    explicit CaptureOverlay(const CapturedDesktop &captured,
                            const AppConfig &config,
                            QScreen *targetScreen = nullptr,
                            QWidget *parent = nullptr);
    ~CaptureOverlay() override;

    static void copyImageToSystemClipboard(const QImage &image);

signals:
    void captureFinished(const QImage &finalImage, const QString &message);
    void pinRequested(const QImage &pinnedImage, const QRect &globalLogicalRect);
    void captureCanceled();
    // 样式改动：tool 为 ToolType 数值（0 表示未选工具）
    void styleChanged(int tool, const QColor &color, int sizePreset, bool filled);

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum class ResizeHandle {
        None = 0,
        TopLeft,
        Top,
        TopRight,
        Right,
        BottomRight,
        Bottom,
        BottomLeft,
        Left,
        InsideMove
    };

    enum class InteractionMode {
        IdleHover = 0,
        CreatingSelection,
        ResizingSelection,
        MovingSelection,
        DrawingAnnotation,
        DraggingAnnotation
    };

    void rebuildDisplayPixmaps();
    void requestSmartRepaint();
    void setOverlayCursor(Qt::CursorShape shape);

    QRect currentBrightLogicalRect() const;
    QRect computeDimensionBadgeRect(const QRectF &rect, const QString &prefix = {}, QString *labelOut = nullptr) const;
    bool shouldShowMagnifier() const;
    QRect computeMagnifierRect() const;
    QRect currentPreviewDirtyRect() const;
    QRect currentSelectedItemDirtyRect() const;
    QRect currentMosaicCursorDirtyRect() const;
    ToolType styleTargetTool() const;
    bool mosaicRectMode(Qt::KeyboardModifiers mods) const;

    void setupToolbarUi();
    void setupInlineTextEditor();
    void updateToolbarPosition();
    void updateToolbarState();
    void selectTool(ToolType tool);
    void selectColor(const QColor &color);
    void selectSizePreset(int preset);
    void persistCurrentStyle();
    void applyRememberedStyle(ToolType tool);

    void updateHoveredWindow(const QPointF &localPos);
    ResizeHandle hitTestSelectionHandles(const QPointF &pos) const;
    void updateCursorForPosition(const QPointF &pos);

    void startTextEditing(const QPointF &logicalPos, int existingItemId = -1);
    void commitActiveTextEditor();
    void cancelActiveTextEditor();

    void performUndo();
    void performRedo();
    void performPin();
    void performSave(bool quickSilentSave = false);
    void performFinishAndCopy();
    void resetSelectionToHover();

    void drawMagnifierHud(QPainter &painter) const;
    void drawDimensionBadge(QPainter &painter, const QRectF &rect, const QString &prefix = {}) const;
    void drawSelectionHandles(QPainter &painter, const QRectF &rect) const;

    QIcon createToolIcon(ToolType tool, const QColor &fg) const;
    QIcon createActionIcon(const QString &kind, const QColor &fg) const;

    qreal scaleX() const;
    qreal scaleY() const;
    QColor samplePhysicalPixel(const QPointF &logicalPos, QPoint *physOut = nullptr) const;

    CapturedDesktop m_captured;
    AppConfig m_config;
    QPoint m_screenOrigin;
    QImage m_screenPhysicalImage;

    // Pre-baked native-DPR opaque RGB32 display buffers (zero runtime scaling/blending)
    QPixmap m_displayBrightPixmap;
    QPixmap m_displayDimPixmap;
    QSize m_cachedDisplayPhysSize;
    qreal m_cachedDisplayDpr = 0.0;

    // Cached fonts to avoid per-frame font database queries
    QFont m_badgeFont;
    QFont m_hudFont;
    Qt::CursorShape m_currentCursorShape = Qt::ArrowCursor;

    // Last painted visual rects for exact 120Hz QRegion incremental damage
    QRect m_paintedBrightRect;
    QRect m_paintedBadgeRect;
    QRect m_paintedMagnifierRect;
    QRect m_paintedPreviewRect;
    QRect m_paintedSelectedItemRect;
    QRect m_paintedMosaicCursorRect;

    AnnotationModel m_annotations;
    ToolType m_activeTool = ToolType::None;
    QColor m_currentColor = QColor(0xFF, 0x3B, 0x30);
    int m_sizePreset = 1;
    bool m_shapeFilled = false;

    InteractionMode m_mode = InteractionMode::IdleHover;
    ResizeHandle m_activeHandle = ResizeHandle::None;
    bool m_hasSelection = false;
    QRectF m_selection;
    QRectF m_dragStartSelection;
    QPointF m_dragOrigin;
    QPointF m_lastMousePos;

    QRectF m_hoveredWindowRect;
    QString m_hoveredWindowTitle;

    bool m_hasPreview = false;
    AnnotationItem m_previewItem;
    int m_selectedItemId = -1;
    bool m_draggedItemSavedSnapshot = false;

    int m_editingTextItemId = -1;
    QPointF m_editingTextPos;
    QPlainTextEdit *m_textEditor = nullptr;

    QWidget *m_toolbar = nullptr;
    QWidget *m_styleBar = nullptr;
    QHash<int, QToolButton *> m_toolButtons;
    QToolButton *m_fillToggleBtn = nullptr;
    QToolButton *m_undoBtn = nullptr;
    QToolButton *m_redoBtn = nullptr;
    QVector<QToolButton *> m_sizeButtons;
    QSlider *m_mosaicSizeSlider = nullptr;
    QLabel *m_mosaicSizeLabel = nullptr;
    QToolButton *m_mosaicRectBtn = nullptr;
    QFrame *m_colorSep = nullptr;
    QVector<QPushButton *> m_colorSwatches;
    QPushButton *m_customColorBtn = nullptr;
};

} // namespace qshot
