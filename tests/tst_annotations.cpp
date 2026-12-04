#include "AnnotationModel.h"
#include "AppConfig.h"
#include "CaptureOverlay.h"

#include <QElapsedTimer>
#include <QImage>
#include <QtTest/QtTest>

using namespace qshot;

class TestQShot : public QObject {
    Q_OBJECT

private slots:
    void testShortcutConversion() {
        QCOMPARE(AppConfig::qtShortcutToGnome(QStringLiteral("Ctrl+Alt+A")),
                 QStringLiteral("<Control><Alt>a"));
        QCOMPARE(AppConfig::qtShortcutToGnome(QStringLiteral("Ctrl+Shift+S")),
                 QStringLiteral("<Control><Shift>s"));
        QCOMPARE(AppConfig::qtShortcutToGnome(QStringLiteral("F1")),
                 QStringLiteral("F1"));
        QCOMPARE(AppConfig::qtShortcutToGnome(QStringLiteral("F3")),
                 QStringLiteral("F3"));
        QCOMPARE(AppConfig::qtShortcutToGnome(QStringLiteral("Meta+Shift+P")),
                 QStringLiteral("<Super><Shift>p"));

        QCOMPARE(AppConfig::gnomeShortcutToQt(QStringLiteral("<Control><Alt>a")),
                 QStringLiteral("Ctrl+Alt+A"));
        QCOMPARE(AppConfig::gnomeShortcutToQt(QStringLiteral("F3")),
                 QStringLiteral("F3"));
    }

    void testFractionalHiDpiCropAndAnnotations() {
        // Simulate 3840x2160 4K monitor with 1.25x fractional scaling (3072x1728 logical)
        QImage phys(3840, 2160, QImage::Format_ARGB32);
        phys.fill(QColor(245, 247, 250));

        AnnotationModel model;
        model.setBaseImage(phys, QSizeF(3072.0, 1728.0));

        // Add Rectangle, Arrow, Counter, and Text inside logical selection (400, 300, 800, 600)
        AnnotationItem rectItem;
        rectItem.type = ToolType::Rectangle;
        rectItem.color = QColor(0xFF, 0x3B, 0x30);
        rectItem.sizePreset = 1;
        rectItem.start = QPointF(450, 350);
        rectItem.end = QPointF(650, 500);
        const int rectId = model.addItem(rectItem);

        AnnotationItem arrowItem;
        arrowItem.type = ToolType::Arrow;
        arrowItem.color = QColor(0x00, 0x7A, 0xFF);
        arrowItem.sizePreset = 2;
        arrowItem.start = QPointF(500, 600);
        arrowItem.end = QPointF(760, 420);
        const int arrowId = model.addItem(arrowItem);

        AnnotationItem c1;
        c1.type = ToolType::Counter;
        c1.counterValue = model.nextCounterValue();
        c1.start = QPointF(820, 420);
        c1.end = QPointF(820, 420);
        model.addItem(c1);
        QCOMPARE(c1.counterValue, 1);
        QCOMPARE(model.nextCounterValue(), 2);

        AnnotationItem textItem;
        textItem.type = ToolType::Text;
        textItem.color = QColor(0x10, 0xB9, 0x81);
        textItem.sizePreset = 1;
        textItem.start = QPointF(480, 700);
        textItem.text = QStringLiteral("测试中文标注 QShot");
        const int textId = model.addItem(textItem);

        // Verify hit-testing & undo/redo
        QCOMPARE(model.hitTest(QPointF(450, 420)), rectId);
        QCOMPARE(model.hitTest(QPointF(630, 510)), arrowId);
        QCOMPARE(model.hitTest(QPointF(495, 710)), textId);

        QVERIFY(model.canUndo());
        QVERIFY(model.undo());
        QCOMPARE(model.items().size(), 3);
        QVERIFY(model.canRedo());
        QVERIFY(model.redo());
        QCOMPARE(model.items().size(), 4);

        // Export logical 800x600 -> must produce exact physical 1000x750 image!
        const QImage out = model.exportSelection(QRectF(400.0, 300.0, 800.0, 600.0));
        QCOMPARE(out.width(), 1000);
        QCOMPARE(out.height(), 750);
    }

    void testMosaicTruePixelation() {
        // Create high-contrast 1px black/white checkerboard
        QImage checker(400, 400, QImage::Format_ARGB32);
        for (int y = 0; y < 400; ++y) {
            for (int x = 0; x < 400; ++x) {
                checker.setPixelColor(x, y, ((x + y) % 2 == 0) ? QColor(0, 0, 0) : QColor(255, 255, 255));
            }
        }

        AnnotationModel model;
        model.setBaseImage(checker, QSizeF(400.0, 400.0));

        AnnotationItem mosaic;
        mosaic.type = ToolType::Mosaic;
        mosaic.sizePreset = 1;
        mosaic.mosaicIsRect = true;
        mosaic.start = QPointF(50, 50);
        mosaic.end = QPointF(250, 250);
        model.addItem(mosaic);

        const QImage exported = model.exportSelection(QRectF(0, 0, 400, 400));
        QCOMPARE(exported.size(), QSize(400, 400));

        // Inside the mosaic box (120, 120), high-contrast 0/255 pixels must be averaged (~127)
        const QColor midPixel = exported.pixelColor(120, 120);
        QVERIFY2(midPixel.red() > 90 && midPixel.red() < 165,
                 qPrintable(QStringLiteral("Expected averaged gray pixel, got R=%1").arg(midPixel.red())));

        // Outside the mosaic box (10, 10), original sharp black pixel remains untouched
        QCOMPARE(exported.pixelColor(10, 10).red(), 0);
        QCOMPARE(exported.pixelColor(11, 10).red(), 255);
    }

    void testOverlay4KDragFrameBudget() {
        CapturedDesktop desktop;
        desktop.virtualGeometry = QRect(0, 0, 3072, 1728);
        desktop.image = QImage(3840, 2160, QImage::Format_RGB32);
        desktop.image.fill(QColor(38, 72, 118));

        AppConfig cfg;
        cfg.showMagnifier = true;
        cfg.smartWindowSnap = true;

        auto *overlay = new CaptureOverlay(desktop, cfg, nullptr);
        overlay->resize(3072, 1728);
        overlay->show();
        QVERIFY(QTest::qWaitForWindowExposed(overlay));
        overlay->repaint(); // Warm up initial frame

        QElapsedTimer timer;
        timer.start();
        const int steps = 50;
        QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, QPoint(300, 220));
        for (int i = 1; i <= steps; ++i) {
            QPoint pt(300 + i * 12, 220 + i * 8);
            QMouseEvent moveEv(QEvent::MouseMove,
                               QPointF(pt),
                               QPointF(pt),
                               Qt::NoButton,
                               Qt::LeftButton,
                               Qt::NoModifier);
            QCoreApplication::sendEvent(overlay, &moveEv);
            overlay->repaint();
        }
        QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, QPoint(300 + steps * 12, 220 + steps * 8));
        const double avgMs = double(timer.nsecsElapsed()) / 1e6 / steps;
        qInfo() << "4K CaptureOverlay drag frame avg:" << avgMs << "ms (" << (1000.0 / avgMs) << "FPS)";
        // Must comfortably stay way below the 8.33ms 120Hz frame budget!
        QVERIFY2(avgMs < 4.0, qPrintable(QStringLiteral("Drag repaint too slow: %1 ms").arg(avgMs)));
        overlay->close();
    }
};

QTEST_MAIN(TestQShot)
#include "tst_annotations.moc"
