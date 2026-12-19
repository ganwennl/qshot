#include <cmath>
#include "AnnotationModel.h"
#include "AppConfig.h"
#include "CaptureOverlay.h"
#include "RecordWidgets.h"
#include "ScreenRecorder.h"
#include "SettingsDialog.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <QElapsedTimer>
#include <QImage>
#include <QtTest/QtTest>

using namespace qshot;

class TestQShot : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        // 测试不能改动真实的 ~/.config/qshot
        QStandardPaths::setTestModeEnabled(true);
        QFile::remove(AppConfig::configFilePath());
    }

    void testRememberSettings() {
        AppConfig cfg;
        cfg.toolStyles.insert(int(ToolType::Text), ToolStyle{QColor(10, 200, 30), 2, false});
        cfg.toolStyles.insert(int(ToolType::Rectangle), ToolStyle{QColor(0, 0, 255), 0, true});
        cfg.toolStyles.insert(int(ToolType::Mosaic), ToolStyle{QColor(0, 0, 0), 29, true});
        cfg.toolStyles.insert(int(ToolType::Pen), ToolStyle{QColor(0, 0, 0), 5, false});
        cfg.recorder.watermarkEnabled = true;
        cfg.recorder.watermarkText = QStringLiteral("测试水印");
        cfg.recorder.watermarkFontSize = 40;
        cfg.recorder.micVolume = 180;
        cfg.recorder.noiseSuppression = 3;
        QVERIFY(cfg.save());
        const AppConfig back = AppConfig::load();
        QCOMPARE(back.toolStyles.size(), 4);
        // Mosaic keeps its largest slider level and "整块" mode; other tools stay within 3 sizes.
        QCOMPARE(back.toolStyles.value(int(ToolType::Mosaic)).sizePreset, 29);
        QCOMPARE(back.toolStyles.value(int(ToolType::Mosaic)).filled, true);
        QCOMPARE(back.toolStyles.value(int(ToolType::Pen)).sizePreset, 2);
        QCOMPARE(back.toolStyles.value(int(ToolType::Text)).color, QColor(10, 200, 30));
        QCOMPARE(back.toolStyles.value(int(ToolType::Text)).sizePreset, 2);
        QCOMPARE(back.toolStyles.value(int(ToolType::Rectangle)).filled, true);
        QCOMPARE(back.recorder.watermarkText, QStringLiteral("测试水印"));
        QCOMPARE(back.recorder.watermarkFontSize, 40);
        QCOMPARE(back.recorder.micVolume, 180);
        QCOMPARE(back.recorder.noiseSuppression, 3);
        QFile::remove(AppConfig::configFilePath());
    }

    void testRecorderFoolproof() {
        QTemporaryDir dir;
        const QDateTime when(QDate(2026, 12, 6), QTime(9, 30, 15));
        const QString first = ScreenRecorder::uniqueOutputPath(dir.path(), when);
        QVERIFY(first.endsWith(QStringLiteral("QShot_录屏_20261206_093015.mp4")));
        QFile f(first);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.close();
        const QString second = ScreenRecorder::uniqueOutputPath(dir.path(), when);
        QVERIFY(second != first);
        QVERIFY(!QFile::exists(second));

        // 水印过长时字号要缩小，保证一行放得下
        const int big = ScreenRecorder::watermarkMaxFontPx(QStringLiteral("短"), false, 1920);
        const int small = ScreenRecorder::watermarkMaxFontPx(QString(60, QChar(0x6C34)), true, 1920);
        QVERIFY(big >= 200);
        QVERIFY(small < 40);
        QVERIFY(small * 60 <= 1920);

        QVERIFY(ScreenRecorder::freeBytes(dir.path() + QStringLiteral("/不存在/子目录")) > 0);
    }

    void testShortcutFoolproof() {
        using Named = QList<QPair<QString, QString>>;
        QVERIFY(SettingsDialog::shortcutProblem(Named{{QStringLiteral("a"), QStringLiteral("Ctrl+Alt+A")},
                                                      {QStringLiteral("b"), QStringLiteral("Ctrl+Alt+R")},
                                                      {QStringLiteral("c"), QString()},
                                                      {QStringLiteral("d"), QStringLiteral("F3")}})
                    .isEmpty());
        QVERIFY(SettingsDialog::shortcutProblem(Named{{QStringLiteral("a"), QStringLiteral("Ctrl+Alt+A")},
                                                      {QStringLiteral("b"), QStringLiteral("Ctrl+Alt+A")}})
                    .contains(QStringLiteral("同一个")));
        QVERIFY(SettingsDialog::shortcutProblem(Named{{QStringLiteral("a"), QStringLiteral("A")}})
                    .contains(QStringLiteral("误触发")));
        QVERIFY(SettingsDialog::shortcutProblem(Named{{QStringLiteral("a"), QStringLiteral("Shift+A")}})
                    .contains(QStringLiteral("误触发")));

        const QString listing = QStringLiteral(
            "org.gnome.desktop.wm.keybindings close ['<Alt>F4']\n"
            "org.gnome.desktop.wm.keybindings always-on-top @as []\n"
            "org.gnome.settings-daemon.plugins.media-keys terminal ['<Primary><Alt>t']\n"
            "org.gnome.settings-daemon.plugins.media-keys screenshot ['Print']\n"
            "org.gnome.settings-daemon.plugins.media-keys custom-keybindings ['/org/x/']\n"
            "自定义快捷键 'Foo' '<Control><Alt>r'\n");
        const auto system = AppConfig::parseSystemShortcuts(listing);
        QCOMPARE(AppConfig::shortcutConflicts(QStringLiteral("Alt+F4"), system),
                 QStringList{QStringLiteral("org.gnome.desktop.wm.keybindings close")});
        QCOMPARE(AppConfig::shortcutConflicts(QStringLiteral("Ctrl+Alt+T"), system).size(), 1);
        QCOMPARE(AppConfig::shortcutConflicts(QStringLiteral("Ctrl+Alt+R"), system).size(), 1);
        QVERIFY(AppConfig::shortcutConflicts(QStringLiteral("Ctrl+Alt+A"), system).isEmpty());
        QVERIFY(AppConfig::shortcutConflicts(QString(), system).isEmpty());
    }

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
        req.losslessAudio = ScreenRecorder::wantsLoudnessPass(req.settings);
        QVERIFY(req.losslessAudio);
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
        // YouTube 上传建议：关键帧间隔半秒、2 个 B 帧；录了麦克风且开人声增强时分段存无损声音
        QVERIFY(args.contains(QStringLiteral("key-int-max=30")));
        QVERIFY(args.contains(QStringLiteral("bframes=2")));
        QVERIFY(args.contains(QStringLiteral("flacenc")));
        QVERIFY(!args.contains(QStringLiteral("avenc_aac")));
        req.settings.voiceEnhance = false;
        req.losslessAudio = ScreenRecorder::wantsLoudnessPass(req.settings);
        const QStringList direct = ScreenRecorder::buildPipelineArgs(req, &out);
        QVERIFY(direct.contains(QStringLiteral("avenc_aac")));
        QVERIFY(direct.contains(QStringLiteral("bitrate=384000")));
        QVERIFY(!direct.contains(QStringLiteral("flacenc")));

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

    void testLoudnessAndMeterHelpers() {
        // 只在录了麦克风且开启人声增强时做响度统一
        RecorderSettings s;
        s.audioMode = RecorderSettings::AudioSystem;
        QVERIFY(!ScreenRecorder::wantsLoudnessPass(s));
        s.audioMode = RecorderSettings::AudioBoth;
        QVERIFY(ScreenRecorder::wantsLoudnessPass(s));
        s.voiceEnhance = false;
        QVERIFY(!ScreenRecorder::wantsLoudnessPass(s));

        double lufs = 0;
        QVERIFY(ScreenRecorder::parseMeasuredLoudness(
            QByteArray("{\n\t\"input_i\" : \"-27.50\",\n\t\"input_tp\" : \"-9.1\"\n}"), &lufs));
        QCOMPARE(lufs, -27.5);
        QVERIFY(!ScreenRecorder::parseMeasuredLoudness(QByteArray("\"input_i\" : \"-inf\","), &lufs)); // 静音不放大
        QVERIFY(!ScreenRecorder::parseMeasuredLoudness(QByteArray("\"input_i\" : \"-70.00\","), &lufs));
        QVERIFY(!ScreenRecorder::parseMeasuredLoudness(QByteArray("no json here"), &lufs));
        QCOMPARE(ScreenRecorder::loudnessGainDb(-27.5), 13.5);
        QCOMPARE(ScreenRecorder::loudnessGainDb(-50.0), 24.0);  // 放大有上限
        QCOMPARE(ScreenRecorder::loudnessGainDb(0.0), -12.0);   // 压低有下限

        // 源头限帧留 1/3 余量
        QCOMPARE(ScreenRecorder::sourceMaxFramerate(30), 40);
        QCOMPARE(ScreenRecorder::sourceMaxFramerate(60), 80);
        QCOMPARE(ScreenRecorder::sourceMaxFramerate(15), 20);

        double db = 0;
        QVERIFY(MicLevelMeter::parsePeakDb(
            QByteArray("Got message #55 from element \"level0\" (element): level, rms=(GValueArray)< -23.01 >, "
                       "peak=(GValueArray)< -20.000002203976269 >, decay=(GValueArray)< -20.0 >;"), &db));
        QVERIFY(qAbs(db + 20.0) < 0.001);
        QVERIFY(MicLevelMeter::parsePeakDb(QByteArray("peak=(GValueArray)< -inf >"), &db));
        QCOMPARE(db, -100.0);
        QVERIFY(!MicLevelMeter::parsePeakDb(QByteArray("state-changed"), &db));
        QCOMPARE(MicLevelMeter::verdict(-80), 0);
        QCOMPARE(MicLevelMeter::verdict(-30), 1);
        QCOMPARE(MicLevelMeter::verdict(-10), 2);
        QCOMPARE(MicLevelMeter::verdict(-0.5), 3);
    }

    // 录麦克风 + 人声增强：成品应是 YouTube 建议的格式，响度接近 -14 LUFS
    void testVoiceEnhanceYoutubeOutput() {
        if (QStandardPaths::findExecutable(QStringLiteral("gst-launch-1.0")).isEmpty() ||
            QStandardPaths::findExecutable(QStringLiteral("ffprobe")).isEmpty()) {
            QSKIP("需要 gst-launch-1.0 与 ffprobe");
        }
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RecordJob job;
        job.settings.countdown = false;
        job.settings.audioMode = RecorderSettings::AudioMic;
        job.settings.noiseSuppression = 0;
        job.testVideoSource = {QStringLiteral("videotestsrc"), QStringLiteral("is-live=true"), QStringLiteral("!"),
                               QStringLiteral("video/x-raw,width=320,height=240,framerate=30/1")};
        job.testVideoSize = QSize(320, 240);
        // 偏小声的“说话”：-30 dBFS 左右的正弦（在放大上限 24 dB 以内）
        job.testMicSource = {QStringLiteral("audiotestsrc"), QStringLiteral("is-live=true"),
                             QStringLiteral("freq=440"), QStringLiteral("volume=0.03")};
        job.outputPath = dir.filePath(QStringLiteral("voice.mp4"));
        ScreenRecorder rec;
        QSignalSpy finishedSpy(&rec, &ScreenRecorder::finished);
        QSignalSpy failedSpy(&rec, &ScreenRecorder::failed);
        QVERIFY(rec.start(job));
        QTRY_COMPARE_WITH_TIMEOUT(rec.state(), ScreenRecorder::State::Recording, 3000);
        QTest::qWait(1500);
        rec.pause();
        QTest::qWait(300);
        rec.resume();
        QTest::qWait(2500);
        rec.stop();
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == 1 || failedSpy.count() > 0, 20000);
        QVERIFY2(failedSpy.isEmpty(), failedSpy.isEmpty() ? "" : qPrintable(failedSpy.first().first().toString()));

        QProcess probe;
        probe.start(QStringLiteral("ffprobe"),
                    {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-show_entries"),
                     QStringLiteral("stream=codec_name,profile,sample_rate,channels,pix_fmt"),
                     QStringLiteral("-of"), QStringLiteral("default=nw=1"), job.outputPath});
        QVERIFY(probe.waitForFinished(10000));
        const QString info = QString::fromUtf8(probe.readAllStandardOutput());
        QVERIFY2(info.contains(QStringLiteral("codec_name=h264")), qPrintable(info));
        QVERIFY2(info.contains(QStringLiteral("profile=High")), qPrintable(info));
        QVERIFY2(info.contains(QStringLiteral("pix_fmt=yuv420p")), qPrintable(info));
        QVERIFY2(info.contains(QStringLiteral("codec_name=aac")), qPrintable(info));
        QVERIFY2(info.contains(QStringLiteral("profile=LC")), qPrintable(info));
        QVERIFY2(info.contains(QStringLiteral("sample_rate=48000")), qPrintable(info));
        QVERIFY2(info.contains(QStringLiteral("channels=2")), qPrintable(info));

        QProcess ff;
        ff.setProcessChannelMode(QProcess::MergedChannels);
        ff.start(QStringLiteral("ffmpeg"),
                 {QStringLiteral("-hide_banner"), QStringLiteral("-nostats"), QStringLiteral("-i"), job.outputPath,
                  QStringLiteral("-vn"), QStringLiteral("-af"), QStringLiteral("loudnorm=print_format=json"),
                  QStringLiteral("-f"), QStringLiteral("null"), QStringLiteral("-")});
        QVERIFY(ff.waitForFinished(15000));
        double lufs = 0;
        QVERIFY(ScreenRecorder::parseMeasuredLoudness(ff.readAll(), &lufs));
        QVERIFY2(qAbs(lufs + 14.0) < 2.0, qPrintable(QStringLiteral("成品响度 %1 LUFS").arg(lufs)));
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

    static HardwareInfo fakeHardware(double nvenc, double vaapi, double x264, int threads = 16) {
        HardwareInfo info;
        info.cpuModel = QStringLiteral("Test CPU");
        info.cpuThreads = threads;
        info.benchmarked = true;
        info.webrtcDsp = true;
        const QList<QPair<EncoderKind, double>> encs = {
            {EncoderKind::Nvenc, nvenc}, {EncoderKind::Vaapi, vaapi}, {EncoderKind::X264, x264}};
        for (const auto &e : encs) {
            EncoderBench b;
            b.kind = e.first;
            b.available = e.second >= 0;
            b.working = e.second > 0;
            b.fps1080 = qMax(0.0, e.second);
            info.encoders << b;
        }
        return info;
    }

    void testEncodePlanAdaptsToHardware() {
        const QSize uhd(3840, 2160);
        // 有 NVENC：4K60 直接硬件编码，不降规格
        EncodePlan p = HardwareProbe::plan(fakeHardware(400, 60, 300), uhd, 60, EncoderKind::Auto);
        QCOMPARE(p.encoder, EncoderKind::Nvenc);
        QCOMPARE(p.outputSize, uhd);
        QCOMPARE(p.fps, 60);
        QVERIFY(!p.reduced);

        // 只有核显且够快：用核显
        p = HardwareProbe::plan(fakeHardware(-1, 200, 100), QSize(1920, 1080), 30, EncoderKind::Auto);
        QCOMPARE(p.encoder, EncoderKind::Vaapi);

        // 只有一般 CPU：1080p30 选质量更好的 veryfast
        p = HardwareProbe::plan(fakeHardware(-1, -1, 300), QSize(1920, 1080), 30, EncoderKind::Auto);
        QCOMPARE(p.encoder, EncoderKind::X264);
        QCOMPARE(p.x264Preset, QStringLiteral("veryfast"));
        QVERIFY(!p.reduced);

        // 弱 CPU 录 4K60：先降到 30 帧再降分辨率
        p = HardwareProbe::plan(fakeHardware(-1, -1, 60, 4), uhd, 60, EncoderKind::Auto);
        QCOMPARE(p.encoder, EncoderKind::X264);
        QVERIFY(p.reduced);
        QVERIFY(p.fps <= 30);
        QVERIFY(p.outputSize.height() < 2160);
        QCOMPARE(p.outputSize.width() % 2, 0);
        QCOMPARE(p.outputSize.height() % 2, 0);
        QVERIFY(p.summary.contains(QStringLiteral("自动降低")));

        // 强制 CPU 编码
        p = HardwareProbe::plan(fakeHardware(400, 60, 300), QSize(1920, 1080), 30, EncoderKind::X264);
        QCOMPARE(p.encoder, EncoderKind::X264);

        // 指定的编码器坏了：自动改选
        p = HardwareProbe::plan(fakeHardware(0, -1, 300), QSize(1920, 1080), 30, EncoderKind::Nvenc);
        QCOMPARE(p.encoder, EncoderKind::X264);
        QVERIFY(p.summary.contains(QStringLiteral("不可用")));
    }

    void testPipelineHardwareEncoderAndMic() {
        PipelineRequest req;
        req.videoSource = {QStringLiteral("videotestsrc")};
        req.sourceSize = QSize(3840, 2160);
        req.plan.encoder = EncoderKind::Nvenc;
        req.plan.outputSize = QSize(2560, 1440);
        req.plan.fps = 30;
        req.settings.audioMode = RecorderSettings::AudioMic;
        req.settings.noiseSuppression = 3;
        req.settings.micVolume = 150;
        req.settings.micDevice = QStringLiteral("alsa_input.usb-mic");
        req.segmentPath = QStringLiteral("/tmp/seg.mkv");
        QSize out;
        const QStringList a = ScreenRecorder::buildPipelineArgs(req, &out);
        QCOMPARE(out, QSize(2560, 1440));
        QVERIFY(a.contains(QStringLiteral("videoscale")));
        QVERIFY(a.contains(QStringLiteral("video/x-raw,width=2560,height=1440,pixel-aspect-ratio=1/1")));
        QVERIFY(a.contains(QStringLiteral("nvh264enc")));
        QVERIFY(a.contains(QStringLiteral("gop-size=15")));
        QVERIFY(a.contains(QStringLiteral("bframes=2")));
        QVERIFY(a.contains(QStringLiteral("h264parse")));
        QVERIFY(!a.contains(QStringLiteral("x264enc")));
        QVERIFY(a.contains(QStringLiteral("webrtcdsp")));
        QVERIFY(a.contains(QStringLiteral("noise-suppression-level=very-high")));
        QVERIFY(a.contains(QStringLiteral("echo-cancel=false")));
        QVERIFY(a.contains(QStringLiteral("volume=1.50")));
        QVERIFY(a.contains(QStringLiteral("device=\"alsa_input.usb-mic\"")));
        QVERIFY(!a.contains(QStringLiteral("device=@DEFAULT_MONITOR@")));

        req.settings.noiseSuppression = 0;
        req.settings.micVolume = 100;
        req.plan.encoder = EncoderKind::Vaapi;
        const QStringList b = ScreenRecorder::buildPipelineArgs(req, &out);
        QVERIFY(!b.contains(QStringLiteral("webrtcdsp")));
        QVERIFY(!b.contains(QStringLiteral("volume")));
        QVERIFY(b.contains(QStringLiteral("vah264enc")));
        QVERIFY(b.contains(QStringLiteral("b-frames=2")));
    }

    static double recordMeanVolume(int noiseLevel, const QString &path) {
        RecordJob job;
        job.settings.countdown = false;
        job.settings.audioMode = RecorderSettings::AudioMic;
        job.settings.noiseSuppression = noiseLevel;
        job.settings.voiceEnhance = false; // 这里比的是降噪前后的原始音量，不能被响度统一拉平
        job.testVideoSource = {QStringLiteral("videotestsrc"), QStringLiteral("is-live=true"), QStringLiteral("!"),
                               QStringLiteral("video/x-raw,width=320,height=240,framerate=30/1")};
        job.testVideoSize = QSize(320, 240);
        // 模拟有风扇底噪的麦克风
        job.testMicSource = {QStringLiteral("audiotestsrc"), QStringLiteral("is-live=true"),
                             QStringLiteral("wave=pink-noise"), QStringLiteral("volume=0.2")};
        job.outputPath = path;
        ScreenRecorder rec;
        QSignalSpy finishedSpy(&rec, &ScreenRecorder::finished);
        QSignalSpy failedSpy(&rec, &ScreenRecorder::failed);
        if (!rec.start(job)) {
            return 999;
        }
        QTest::qWait(2500);
        rec.stop();
        QElapsedTimer wait;
        wait.start();
        while (finishedSpy.isEmpty() && failedSpy.isEmpty() && wait.elapsed() < 15000) {
            QTest::qWait(50);
        }
        if (finishedSpy.isEmpty() && failedSpy.isEmpty()) {
            return 999;
        }
        if (!failedSpy.isEmpty()) {
            qWarning() << failedSpy.first().first().toString();
            return 999;
        }
        QProcess ff;
        ff.start(QStringLiteral("ffmpeg"), {QStringLiteral("-hide_banner"), QStringLiteral("-ss"), QStringLiteral("1"),
                                            QStringLiteral("-i"), path, QStringLiteral("-af"), QStringLiteral("volumedetect"),
                                            QStringLiteral("-f"), QStringLiteral("null"), QStringLiteral("-")});
        ff.waitForFinished(10000);
        const QString log = QString::fromUtf8(ff.readAllStandardError());
        const QRegularExpression re(QStringLiteral("mean_volume: (-?[0-9.]+) dB"));
        const auto m = re.match(log);
        return m.hasMatch() ? m.captured(1).toDouble() : 999;
    }

    void testMicNoiseSuppressionEndToEnd() {
        if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
            QSKIP("需要 ffmpeg");
        }
        QProcess check;
        check.start(QStringLiteral("gst-inspect-1.0"), {QStringLiteral("--exists"), QStringLiteral("webrtcdsp")});
        check.waitForFinished(5000);
        if (check.exitCode() != 0) {
            QSKIP("缺少 webrtcdsp");
        }
        QTemporaryDir dir;
        const double raw = recordMeanVolume(0, dir.filePath(QStringLiteral("raw.mp4")));
        const double denoised = recordMeanVolume(3, dir.filePath(QStringLiteral("dn.mp4")));
        qInfo() << "mic noise mean volume raw" << raw << "dB, denoised" << denoised << "dB";
        QVERIFY(raw < 0 && raw > -60);
        QVERIFY2(denoised < raw - 10, qPrintable(QStringLiteral("%1 vs %2").arg(denoised).arg(raw)));
    }

    void testNvencRecordingIfAvailable() {
        QProcess check;
        check.start(QStringLiteral("gst-inspect-1.0"), {QStringLiteral("--exists"), QStringLiteral("nvh264enc")});
        check.waitForFinished(5000);
        if (check.exitCode() != 0) {
            QSKIP("没有 NVENC");
        }
        QTemporaryDir dir;
        RecordJob job;
        job.settings.countdown = false;
        job.settings.encoder = int(EncoderKind::Nvenc);
        job.hardware = fakeHardware(400, -1, 300);
        job.testVideoSource = {QStringLiteral("videotestsrc"), QStringLiteral("is-live=true"), QStringLiteral("pattern=ball"),
                               QStringLiteral("!"), QStringLiteral("video/x-raw,format=BGRx,width=1280,height=720,framerate=30/1")};
        job.testVideoSize = QSize(1280, 720);
        job.outputPath = dir.filePath(QStringLiteral("nv.mp4"));
        ScreenRecorder rec;
        QSignalSpy finishedSpy(&rec, &ScreenRecorder::finished);
        QSignalSpy failedSpy(&rec, &ScreenRecorder::failed);
        QVERIFY(rec.start(job));
        QTRY_COMPARE_WITH_TIMEOUT(rec.state(), ScreenRecorder::State::Recording, 3000);
        QCOMPARE(rec.plan().encoder, EncoderKind::Nvenc);
        QTest::qWait(1500);
        rec.stop();
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == 1 || failedSpy.count() > 0, 15000);
        QVERIFY2(failedSpy.isEmpty(), failedSpy.isEmpty() ? "" : qPrintable(failedSpy.first().first().toString()));
        QVERIFY(QFileInfo(job.outputPath).size() > 1000);
    }

    void testHardwareEncoderFailureFallsBackToCpu() {
        // 屏蔽 CUDA 设备模拟显卡驱动故障：NVENC 管线启动即失败，应自动改用 CPU 编码继续录
        QProcess check;
        check.start(QStringLiteral("gst-inspect-1.0"), {QStringLiteral("--exists"), QStringLiteral("nvh264enc")});
        check.waitForFinished(5000);
        if (check.exitCode() != 0) {
            QSKIP("没有 nvh264enc");
        }
        const QByteArray oldCuda = qgetenv("CUDA_VISIBLE_DEVICES");
        const bool hadCuda = qEnvironmentVariableIsSet("CUDA_VISIBLE_DEVICES");
        qputenv("CUDA_VISIBLE_DEVICES", "-1");
        auto restore = qScopeGuard([&]() {
            if (hadCuda) {
                qputenv("CUDA_VISIBLE_DEVICES", oldCuda);
            } else {
                qunsetenv("CUDA_VISIBLE_DEVICES");
            }
        });

        QTemporaryDir dir;
        RecordJob job;
        job.settings.countdown = false;
        job.settings.encoder = int(EncoderKind::Nvenc);
        job.hardware = fakeHardware(400, -1, 300);
        job.testVideoSource = {QStringLiteral("videotestsrc"), QStringLiteral("is-live=true"),
                               QStringLiteral("!"), QStringLiteral("video/x-raw,format=BGRx,width=640,height=360,framerate=30/1")};
        job.testVideoSize = QSize(640, 360);
        job.outputPath = dir.filePath(QStringLiteral("fallback.mp4"));
        ScreenRecorder rec;
        QSignalSpy finishedSpy(&rec, &ScreenRecorder::finished);
        QSignalSpy failedSpy(&rec, &ScreenRecorder::failed);
        QSignalSpy noticeSpy(&rec, &ScreenRecorder::notice);
        QVERIFY(rec.start(job));
        QCOMPARE(rec.plan().encoder, EncoderKind::Nvenc);
        QTRY_VERIFY_WITH_TIMEOUT(rec.plan().encoder == EncoderKind::X264, 8000);
        QTRY_COMPARE_WITH_TIMEOUT(rec.state(), ScreenRecorder::State::Recording, 3000);
        QTest::qWait(1500);
        rec.stop();
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == 1 || failedSpy.count() > 0, 15000);
        QVERIFY2(failedSpy.isEmpty(), failedSpy.isEmpty() ? "" : qPrintable(failedSpy.first().first().toString()));
        QVERIFY(!noticeSpy.isEmpty());
        qInfo() << "fallback notice:" << noticeSpy.first().first().toString();
        QVERIFY(QFileInfo(job.outputPath).size() > 1000);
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

    void testMosaicSizeLevels() {
        QCOMPARE(maxSizePresetFor(ToolType::Mosaic), kMosaicSizeLevels - 1);
        QCOMPARE(maxSizePresetFor(ToolType::Pen), 2);
        AnnotationItem m;
        m.type = ToolType::Mosaic;
        int prevBlock = 0;
        qreal prevBrush = 0.0;
        for (int i = 0; i < kMosaicSizeLevels; ++i) {
            m.sizePreset = i;
            QVERIFY(m.mosaicBlockLogical() >= prevBlock);
            QVERIFY(m.mosaicBrushWidth() > prevBrush);
            prevBlock = m.mosaicBlockLogical();
            prevBrush = m.mosaicBrushWidth();
        }
        m.sizePreset = 0;
        QCOMPARE(m.mosaicBrushWidth(), 20.0);
        m.sizePreset = kMosaicSizeLevels - 1;
        QCOMPARE(m.mosaicBrushWidth(), 400.0);
        QVERIFY(m.mosaicBlockLogical() >= 100);
        m.sizePreset = 99;
        QCOMPARE(m.mosaicBrushWidth(), prevBrush);
    }

    static QImage mosaicOnce(const QImage &base) {
        AnnotationModel model;
        model.setBaseImage(base, QSizeF(base.width(), base.height()));
        AnnotationItem mosaic;
        mosaic.type = ToolType::Mosaic;
        mosaic.sizePreset = 0;
        mosaic.mosaicIsRect = true;
        mosaic.start = QPointF(0, 0);
        mosaic.end = QPointF(base.width(), base.height());
        model.addItem(mosaic);
        return model.exportSelection(QRectF(0, 0, base.width(), base.height()));
    }

    void testMosaicIsNotReversible() {
        // Two different "texts" with identical ink amount at the same spot.
        auto makeText = [](bool variantB) {
            QImage img(160, 160, QImage::Format_RGB32);
            img.fill(Qt::white);
            for (int y = 70; y < 84; ++y) {
                for (int x = 50; x < 110; ++x) {
                    // Glyph-sized strokes (15 px) at different positions = different characters.
                    const bool ink = (((x - 50) / 15) % 2 == 0) != variantB;
                    if (ink) {
                        img.setPixelColor(x, y, Qt::black);
                    }
                }
            }
            return img;
        };
        const QImage a = makeText(false);
        const QImage b = makeText(true);

        // Same input twice must not give the same pixels (no deterministic mapping to match).
        QVERIFY(mosaicOnce(a) != mosaicOnce(a));

        // Averaged over many runs, the two texts must be indistinguishable everywhere.
        constexpr int kRuns = 120;
        QVector<double> sumA(160 * 160, 0.0), sumB(160 * 160, 0.0);
        for (int i = 0; i < kRuns; ++i) {
            const QImage ma = mosaicOnce(a);
            const QImage mb = mosaicOnce(b);
            for (int y = 0; y < 160; ++y) {
                for (int x = 0; x < 160; ++x) {
                    sumA[y * 160 + x] += qGray(ma.pixel(x, y));
                    sumB[y * 160 + x] += qGray(mb.pixel(x, y));
                }
            }
        }
        // Mean absolute difference over the text area and its surroundings. Random noise alone
        // gives ~1; plain pixelation (deterministic block averages) gives a clearly larger value.
        double diff = 0.0;
        int n = 0;
        for (int y = 40; y < 114; ++y) {
            for (int x = 20; x < 140; ++x) {
                diff += std::abs(sumA[y * 160 + x] - sumB[y * 160 + x]) / kRuns;
                ++n;
            }
        }
        diff /= n;
        qInfo() << "mosaic text distinguishability:" << diff;
        QVERIFY2(diff < 2.5, qPrintable(QStringLiteral("texts distinguishable: %1").arg(diff)));
    }

    void testOverlayMosaicSizeAndBlockMode() {
        CapturedDesktop desktop;
        desktop.virtualGeometry = QRect(0, 0, 1200, 800);
        desktop.image = QImage(1200, 800, QImage::Format_RGB32);
        desktop.image.fill(QColor(200, 210, 220));
        AppConfig cfg;
        cfg.showMagnifier = false;
        cfg.smartWindowSnap = false;
        auto *overlay = new CaptureOverlay(desktop, cfg, nullptr);
        overlay->resize(1200, 800);
        overlay->show();
        QVERIFY(QTest::qWaitForWindowExposed(overlay));
        QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, QPoint(100, 100));
        QMouseEvent mv(QEvent::MouseMove, QPointF(700, 450), QPointF(700, 450),
                       Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(overlay, &mv);
        QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, QPoint(700, 450));
        QTest::keyClick(overlay, Qt::Key_7);

        QToolButton *blockBtn = nullptr;
        for (QToolButton *b : overlay->findChildren<QToolButton *>()) {
            if (b->text() == QStringLiteral("整块")) blockBtn = b;
        }
        QVERIFY(blockBtn);
        QVERIFY(blockBtn->isVisible());
        QVERIFY(!blockBtn->isChecked());

        QSlider *slider = overlay->findChild<QSlider *>();
        QVERIFY(slider);
        QVERIFY(slider->isVisible());
        QCOMPARE(slider->value(), kMosaicDefaultLevel);
        for (int i = 0; i < 30; ++i) {
            QWheelEvent we(QPointF(300, 300), overlay->mapToGlobal(QPointF(300, 300)), QPoint(),
                           QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(overlay, &we);
        }
        QCOMPARE(slider->value(), kMosaicSizeLevels - 1);
        slider->setValue(3); // dragging the slider changes the size too
        slider->setValue(kMosaicSizeLevels - 1);
        blockBtn->click();
        QVERIFY(blockBtn->isChecked());
        if (qEnvironmentVariableIsSet("QSHOT_GRAB_DIR")) {
            overlay->grab().save(qEnvironmentVariable("QSHOT_GRAB_DIR") + QStringLiteral("/mosaic_bar.png"));
        }
        overlay->close();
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
