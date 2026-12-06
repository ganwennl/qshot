#include "AnnotationModel.h"
#include "AppConfig.h"
#include "CaptureOverlay.h"
#include "ScreenRecorder.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>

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
        QCOMPARE(AppConfig::qtShortcutToGnome(QStringLiteral("Ctrl+Alt+Space")),
                 QStringLiteral("<Control><Alt>space"));
        QCOMPARE(AppConfig::gnomeShortcutToQt(QStringLiteral("<Control><Alt>space")),
                 QStringLiteral("Ctrl+Alt+Space"));
    }

    void testRecorderPipelineArgs() {
        // 奇数坐标/尺寸的选区要对齐到偶数
        QCOMPARE(ScreenRecorder::alignCropRect(QRect(101, 51, 641, 361), QSize(3840, 2160)),
                 QRect(100, 50, 642, 362));
        QCOMPARE(ScreenRecorder::alignCropRect(QRect(3800, 2100, 200, 200), QSize(3840, 2160)),
                 QRect(3800, 2100, 40, 60));
        QVERIFY(ScreenRecorder::alignCropRect(QRect(0, 0, 4, 4), QSize(100, 100)).isEmpty());
        QCOMPARE(ScreenRecorder::sanitizeOverlayText(QStringLiteral(" 引\"号\\x\n ")),
                 QStringLiteral("引\uFF02号\uFF3Cx"));

        PipelineRequest req;
        req.videoSource = {QStringLiteral("videotestsrc")};
        req.sourceSize = QSize(3840, 2160);
        req.cropPhysical = QRect(100, 50, 1920, 1080);
        req.settings.fps = 60;
        req.settings.audioMode = RecorderSettings::AudioBoth;
        req.settings.watermarkEnabled = true;
        req.settings.watermarkText = QStringLiteral("仅供 内部");
        req.settings.watermarkWithTime = true;
        req.settings.watermarkPosition = RecorderSettings::TopLeft;
        req.segmentPath = QStringLiteral("/tmp/a b/seg.mkv");
        QSize out;
        const QStringList args = ScreenRecorder::buildPipelineArgs(req, &out);
        QCOMPARE(out, QSize(1920, 1080));
        QVERIFY(args.contains(QStringLiteral("left=100")));
        QVERIFY(args.contains(QStringLiteral("right=1820")));
        QVERIFY(args.contains(QStringLiteral("bottom=1030")));
        QVERIFY(args.contains(QStringLiteral("video/x-raw,framerate=60/1")));
        QVERIFY(args.contains(QStringLiteral("clockoverlay")));
        QVERIFY(args.contains(QStringLiteral("text=\"仅供 内部\"")));
        QVERIFY(args.contains(QStringLiteral("halignment=left")));
        QVERIFY(args.contains(QStringLiteral("audiomixer")));
        QVERIFY(args.contains(QStringLiteral("device=@DEFAULT_MONITOR@")));
        QVERIFY(args.contains(QStringLiteral("location=\"/tmp/a b/seg.mkv\"")));

        req.settings.audioMode = RecorderSettings::AudioNone;
        req.settings.watermarkEnabled = false;
        req.cropPhysical = QRect();
        const QStringList plain = ScreenRecorder::buildPipelineArgs(req, &out);
        QCOMPARE(out, QSize(3840, 2160));
        QVERIFY(!plain.contains(QStringLiteral("videocrop")));
        QVERIFY(!plain.contains(QStringLiteral("textoverlay")));
        QVERIFY(!plain.contains(QStringLiteral("clockoverlay")));
        QVERIFY(!plain.contains(QStringLiteral("avenc_aac")));
    }

    void testRecorderPauseResumeEndToEnd() {
        if (QStandardPaths::findExecutable(QStringLiteral("gst-launch-1.0")).isEmpty() ||
            QStandardPaths::findExecutable(QStringLiteral("ffprobe")).isEmpty()) {
            QSKIP("需要 gst-launch-1.0 与 ffprobe");
        }
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        RecordJob job;
        job.settings.fps = 30;
        job.settings.countdown = false;
        job.settings.watermarkEnabled = true;
        job.settings.watermarkText = QStringLiteral("QShot 测试 \"水印\"");
        job.settings.watermarkWithTime = true;
        job.testVideoSource = {QStringLiteral("videotestsrc"), QStringLiteral("is-live=true"),
                               QStringLiteral("pattern=ball"), QStringLiteral("!"),
                               QStringLiteral("video/x-raw,width=640,height=360,framerate=30/1")};
        job.testVideoSize = QSize(640, 360);
        job.testAudioSource = {QStringLiteral("audiotestsrc"), QStringLiteral("is-live=true")};
        job.regionLogical = QRect(11, 11, 401, 301); // 测试源下按物理像素裁剪
        job.outputPath = dir.filePath(QStringLiteral("录屏 测试.mp4"));

        ScreenRecorder rec;
        QSignalSpy finishedSpy(&rec, &ScreenRecorder::finished);
        QSignalSpy failedSpy(&rec, &ScreenRecorder::failed);
        QVERIFY(rec.start(job));
        QTRY_COMPARE_WITH_TIMEOUT(rec.state(), ScreenRecorder::State::Recording, 3000);
        QTest::qWait(1600);
        rec.pause();
        QCOMPARE(rec.state(), ScreenRecorder::State::Paused);
        const qint64 atPause = rec.elapsedMs();
        QTest::qWait(1200);
        QCOMPARE(rec.elapsedMs(), atPause); // 暂停期间不计时
        rec.resume();
        QCOMPARE(rec.state(), ScreenRecorder::State::Recording);
        QTest::qWait(1600);
        rec.stop();
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == 1 || failedSpy.count() > 0, 20000);
        QVERIFY2(failedSpy.isEmpty(), failedSpy.isEmpty() ? "" : qPrintable(failedSpy.first().first().toString()));
        QCOMPARE(rec.state(), ScreenRecorder::State::Idle);
        QCOMPARE(finishedSpy.first().first().toString(), job.outputPath);

        QProcess probe;
        probe.start(QStringLiteral("ffprobe"),
                    {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-print_format"), QStringLiteral("json"),
                     QStringLiteral("-show_format"), QStringLiteral("-show_streams"), job.outputPath});
        QVERIFY(probe.waitForFinished(10000));
        const QJsonObject info = QJsonDocument::fromJson(probe.readAllStandardOutput()).object();
        const double duration = info.value(QStringLiteral("format")).toObject()
                                    .value(QStringLiteral("duration")).toString().toDouble();
        qInfo() << "recorded duration" << duration << "elapsed" << rec.elapsedMs();
        // 两段各约 1.6 秒，暂停的 1.2 秒不应计入
        QVERIFY2(duration > 2.4 && duration < 3.9, qPrintable(QString::number(duration)));
        bool hasVideo = false;
        bool hasAudio = false;
        for (const QJsonValue &v : info.value(QStringLiteral("streams")).toArray()) {
            const QJsonObject st = v.toObject();
            if (st.value(QStringLiteral("codec_name")).toString() == QLatin1String("h264")) {
                hasVideo = true;
                QCOMPARE(st.value(QStringLiteral("width")).toInt(), 402);
                QCOMPARE(st.value(QStringLiteral("height")).toInt(), 302);
            }
            if (st.value(QStringLiteral("codec_name")).toString() == QLatin1String("aac")) {
                hasAudio = true;
            }
        }
        QVERIFY(hasVideo);
        QVERIFY(hasAudio);
    }

    void testRecorderDiscard() {
        if (QStandardPaths::findExecutable(QStringLiteral("gst-launch-1.0")).isEmpty()) {
            QSKIP("需要 gst-launch-1.0");
        }
        QTemporaryDir dir;
        RecordJob job;
        job.settings.countdown = false;
        job.testVideoSource = {QStringLiteral("videotestsrc"), QStringLiteral("is-live=true"), QStringLiteral("!"),
                               QStringLiteral("video/x-raw,width=320,height=240,framerate=30/1")};
        job.testVideoSize = QSize(320, 240);
        job.outputPath = dir.filePath(QStringLiteral("discard.mp4"));
        ScreenRecorder rec;
        QSignalSpy cancelledSpy(&rec, &ScreenRecorder::cancelled);
        QVERIFY(rec.start(job));
        QTRY_COMPARE_WITH_TIMEOUT(rec.state(), ScreenRecorder::State::Recording, 3000);
        QTest::qWait(600);
        rec.discard();
        QCOMPARE(rec.state(), ScreenRecorder::State::Idle);
        QCOMPARE(cancelledSpy.count(), 1);
        QTest::qWait(500);
        QVERIFY(!QFile::exists(job.outputPath));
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
