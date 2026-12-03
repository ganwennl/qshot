#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QWidget>

namespace qshot {

class PinWindow : public QWidget {
    Q_OBJECT
public:
    explicit PinWindow(const QImage &image,
                       const QRect &initialLogicalRect = {},
                       const QString &saveDir = {},
                       QWidget *parent = nullptr);

signals:
    void closeAllPinsRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    void applyZoom(qreal factor);
    void saveImageAs();

    QImage m_image;
    QSize m_baseLogicalSize;
    QString m_saveDir;
    qreal m_zoom = 1.0;
    qreal m_opacity = 1.0;
    bool m_showBorder = true;
    bool m_hovered = false;

    bool m_manualDragging = false;
    QPoint m_dragOffset;
};

} // namespace qshot
