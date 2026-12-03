#include "PinWindow.h"
#include "AppConfig.h"
#include "CaptureOverlay.h"

#include <QContextMenuEvent>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QWheelEvent>
#include <QWindow>

namespace qshot {

PinWindow::PinWindow(const QImage &image,
                     const QRect &initialLogicalRect,
                     const QString &saveDir,
                     QWidget *parent)
    : QWidget(parent),
      m_image(image),
      m_saveDir(saveDir.isEmpty() ? AppConfig::defaultSaveDirectory() : saveDir) {
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_DeleteOnClose, true);
    setWindowTitle(QStringLiteral("QShot 贴图"));

    const qreal dpr = QGuiApplication::primaryScreen()
        ? QGuiApplication::primaryScreen()->devicePixelRatio()
        : 1.0;

    if (!initialLogicalRect.isEmpty()) {
        m_baseLogicalSize = initialLogicalRect.size();
        setGeometry(initialLogicalRect);
    } else {
        m_baseLogicalSize = QSize(qMax(32, qRound(m_image.width() / dpr)),
                                  qMax(32, qRound(m_image.height() / dpr)));
        resize(m_baseLogicalSize);
    }
}

void PinWindow::applyZoom(qreal factor) {
    m_zoom = qBound(0.2, factor, 5.0);
    const QSize targetSz(qMax(36, qRound(m_baseLogicalSize.width() * m_zoom)),
                         qMax(36, qRound(m_baseLogicalSize.height() * m_zoom)));
    resize(targetSz);
    update();
}

void PinWindow::paintEvent(QPaintEvent *event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    painter.drawImage(rect(), m_image);

    if (m_showBorder) {
        const QColor borderCol = m_hovered
            ? QColor(0x0E, 0xA5, 0xE9, 235)
            : QColor(0x0F, 0x17, 0x2A, 150);
        painter.setPen(QPen(borderCol, 2.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0));
    }
}

void PinWindow::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::MiddleButton) {
        close();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        if (windowHandle() && windowHandle()->startSystemMove()) {
            event->accept();
            return;
        }
        m_manualDragging = true;
        m_dragOffset = event->globalPosition().toPoint() - frameGeometry().topLeft();
        event->accept();
    }
}

void PinWindow::mouseMoveEvent(QMouseEvent *event) {
    if (m_manualDragging && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - m_dragOffset);
    }
}

void PinWindow::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        m_manualDragging = false;
    }
}

void PinWindow::mouseDoubleClickEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        close();
    }
}

void PinWindow::wheelEvent(QWheelEvent *event) {
    const int delta = event->angleDelta().y();
    if (delta == 0) return;

    if (event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)) {
        m_opacity = qBound(0.2, m_opacity + (delta > 0 ? 0.08 : -0.08), 1.0);
        setWindowOpacity(m_opacity);
    } else {
        const qreal step = (delta > 0) ? 1.10 : (1.0 / 1.10);
        applyZoom(m_zoom * step);
    }
    event->accept();
}

void PinWindow::saveImageAs() {
    QDir().mkpath(m_saveDir);
    const QString defaultPath = QDir(m_saveDir).filePath(
        QStringLiteral("QShot_Pin_%1.png")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
    const QString target = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("保存贴图"),
        defaultPath,
        QStringLiteral("PNG 图片 (*.png);;JPEG 图片 (*.jpg *.jpeg);;WebP 图片 (*.webp)"));
    if (!target.trimmed().isEmpty()) {
        QImage clean = m_image;
        clean.setDevicePixelRatio(1.0);
        clean.save(target);
    }
}

void PinWindow::contextMenuEvent(QContextMenuEvent *event) {
    QMenu menu(this);
    auto *copyAct = menu.addAction(QStringLiteral("复制到剪贴板 (Ctrl+C)"));
    auto *saveAct = menu.addAction(QStringLiteral("另存为图片... (Ctrl+S)"));
    menu.addSeparator();
    auto *resetZoomAct = menu.addAction(QStringLiteral("还原 100% 原始大小 (%1%)").arg(qRound(m_zoom * 100)));
    auto *borderAct = menu.addAction(QStringLiteral("显示边框"));
    borderAct->setCheckable(true);
    borderAct->setChecked(m_showBorder);

    QMenu *opacityMenu = menu.addMenu(QStringLiteral("不透明度（Shift+滚轮微调）"));
    for (int pct : {100, 85, 70, 50, 35}) {
        QAction *a = opacityMenu->addAction(QStringLiteral("%1%").arg(pct));
        connect(a, &QAction::triggered, this, [this, pct]() {
            m_opacity = pct / 100.0;
            setWindowOpacity(m_opacity);
        });
    }

    menu.addSeparator();
    auto *closeAct = menu.addAction(QStringLiteral("关闭此贴图 (Esc / 双击 / 中键)"));
    auto *closeAllAct = menu.addAction(QStringLiteral("关闭全部贴图"));

    QAction *chosen = menu.exec(event->globalPos());
    if (chosen == copyAct) {
        CaptureOverlay::copyImageToSystemClipboard(m_image);
    } else if (chosen == saveAct) {
        saveImageAs();
    } else if (chosen == resetZoomAct) {
        applyZoom(1.0);
    } else if (chosen == borderAct) {
        m_showBorder = borderAct->isChecked();
        update();
    } else if (chosen == closeAct) {
        close();
    } else if (chosen == closeAllAct) {
        emit closeAllPinsRequested();
    }
}

void PinWindow::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_C) {
        CaptureOverlay::copyImageToSystemClipboard(m_image);
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_S) {
        saveImageAs();
        return;
    }
    if (event->key() == Qt::Key_1 && event->modifiers() == Qt::NoModifier) {
        applyZoom(1.0);
        return;
    }
    QWidget::keyPressEvent(event);
}

void PinWindow::enterEvent(QEnterEvent *event) {
    QWidget::enterEvent(event);
    m_hovered = true;
    update();
}

void PinWindow::leaveEvent(QEvent *event) {
    QWidget::leaveEvent(event);
    m_hovered = false;
    update();
}

} // namespace qshot
