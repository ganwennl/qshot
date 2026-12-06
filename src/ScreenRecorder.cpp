#include "ScreenRecorder.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QRandomGenerator>
#include <QScreen>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QThread>
#include <QTimer>
#include <QtMath>

#include <algorithm>
#include <csignal>
#include <fcntl.h>

namespace qshot {

namespace {

const QString kPortalService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString kPortalPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString kScreenCastIface = QStringLiteral("org.freedesktop.portal.ScreenCast");
const QString kRequestIface = QStringLiteral("org.freedesktop.portal.Request");
const QString kSessionIface = QStringLiteral("org.freedesktop.portal.Session");

constexpr int kCountdownMs = 3000;
constexpr qint64 kMinSegmentBytes = 2048;
constexpr qint64 kStartMinFreeBytes = 1024LL * 1024 * 1024;   // 开始录制至少 1 GB
constexpr qint64 kStopMinFreeBytes = 400LL * 1024 * 1024;     // 低于 400 MB 自动停止
// YouTube 上传建议：响度 -14 LUFS，峰值留 1.5 dB 余量，AAC-LC 48 kHz 立体声 384 kbps
constexpr double kTargetLufs = -14.0;
constexpr double kSilenceLufs = -55.0;
constexpr int kAacBitrate = 384000;

QString randomToken(const char *prefix) {
    return QStringLiteral("%1_%2").arg(QLatin1String(prefix))
        .arg(QRandomGenerator::global()->generate64(), 0, 16);
}

QString senderPathToken(const QDBusConnection &bus) {
    QString token = bus.baseService();
    if (token.startsWith(QLatin1Char(':'))) {
        token.remove(0, 1);
    }
    token.replace(QLatin1Char('.'), QLatin1Char('_'));
    return token;
}

QString lastLogLines(const QByteArray &log, int maxLines = 4) {
    QStringList lines = QString::fromUtf8(log).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QStringList picked;
    for (const QString &l : lines) {
        if (l.contains(QLatin1String("ERROR")) || l.contains(QLatin1String("WARNING")) ||
            l.contains(QLatin1String("Error"))) {
            picked.append(l.trimmed());
        }
    }
    if (picked.isEmpty()) {
        picked = lines;
    }
    while (picked.size() > maxLines) {
        picked.removeFirst();
    }
    return picked.join(QLatin1Char('\n'));
}

QPair<int, int> readIntPair(const QVariant &v) {
    if (!v.canConvert<QDBusArgument>()) {
        return {0, 0};
    }
    const QDBusArgument arg = v.value<QDBusArgument>();
    int a = 0;
    int b = 0;
    arg.beginStructure();
    arg >> a >> b;
    arg.endStructure();
    return {a, b};
}

} // namespace

// 门户 Request 对象的 Response 信号接收器
class PortalResponseWatcher : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
signals:
    void responded(uint code, const QVariantMap &results);
public slots:
    void onResponse(uint code, const QVariantMap &results) { emit responded(code, results); }
};

ScreenRecorder::ScreenRecorder(QObject *parent)
    : QObject(parent) {}

ScreenRecorder::~ScreenRecorder() {
    if (m_segmentProc) {
        m_segmentProc->disconnect(this);
        ::kill(m_segmentProc->processId(), SIGINT);
        if (!m_segmentProc->waitForFinished(5000)) {
            m_segmentProc->kill();
            m_segmentProc->waitForFinished(1000);
        }
    }
    closePortalSession();
    if (m_state != State::Idle) {
        cleanupTemp();
    }
}

QString ScreenRecorder::restoreTokenPath() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    return QDir(base).filePath(QStringLiteral("qshot/screencast.token"));
}

QString ScreenRecorder::sanitizeOverlayText(const QString &text) {
    QString out = text;
    // gst-launch 解析器对双引号和反斜杠敏感，换成外观相近的全角字符
    out.replace(QLatin1Char('"'), QChar(0xFF02));
    out.replace(QLatin1Char('\\'), QChar(0xFF3C));
    out.replace(QLatin1Char('\n'), QLatin1Char(' '));
    out.replace(QLatin1Char('\r'), QLatin1Char(' '));
    out.replace(QLatin1Char('\t'), QLatin1Char(' '));
    return out.trimmed();
}

QRect ScreenRecorder::alignCropRect(const QRect &crop, const QSize &bounds) {
    QRect r = crop.intersected(QRect(QPoint(0, 0), bounds));
    if (r.isEmpty()) {
        return {};
    }
    // H.264 4:2:0 需要偶数坐标与偶数宽高
    int x = r.x() & ~1;
    int y = r.y() & ~1;
    int w = (r.right() + 1 - x) & ~1;
    int h = (r.bottom() + 1 - y) & ~1;
    w = qMin(w, (bounds.width() - x) & ~1);
    h = qMin(h, (bounds.height() - y) & ~1);
    if (w < 16 || h < 16) {
        return {};
    }
    return QRect(x, y, w, h);
}

int ScreenRecorder::watermarkMaxFontPx(const QString &text, bool withTime, int frameWidth) {
    if (frameWidth <= 0) {
        return 0;
    }
    // 估算字符宽度：中日韩等全角字符约 1 个字号宽，其余约 0.6
    double units = 0;
    QString full = text;
    if (withTime) {
        full += (full.isEmpty() ? QString() : QStringLiteral(" ")) + QStringLiteral("2026-12-06 09:30:00");
    }
    for (const QChar ch : full) {
        units += ch.unicode() >= 0x2E80 ? 1.0 : 0.6;
    }
    if (units <= 0) {
        return 0;
    }
    return int(frameWidth * 0.9 / units);
}

QString ScreenRecorder::uniqueOutputPath(const QString &dir, const QDateTime &when) {
    const QString base = QStringLiteral("QShot_录屏_%1").arg(when.toString(QStringLiteral("yyyyMMdd_HHmmss")));
    QString path = QDir(dir).filePath(base + QStringLiteral(".mp4"));
    for (int i = 2; QFileInfo::exists(path) && i < 1000; ++i) {
        path = QDir(dir).filePath(QStringLiteral("%1_%2.mp4").arg(base).arg(i));
    }
    return path;
}

qint64 ScreenRecorder::freeBytes(const QString &path) {
    QString probe = path;
    while (!probe.isEmpty() && !QFileInfo::exists(probe)) {
        const QString parent = QFileInfo(probe).absolutePath();
        if (parent == probe) {
            break;
        }
        probe = parent;
    }
    QStorageInfo info(probe.isEmpty() ? QDir::homePath() : probe);
    info.refresh();
    return info.isValid() ? info.bytesAvailable() : -1;
}

bool ScreenRecorder::wantsLoudnessPass(const RecorderSettings &s) {
    const bool mic = s.audioMode == RecorderSettings::AudioMic || s.audioMode == RecorderSettings::AudioBoth;
    return mic && s.voiceEnhance;
}

bool ScreenRecorder::parseMeasuredLoudness(const QByteArray &ffmpegLog, double *lufs) {
    // loudnorm print_format=json 输出里的  "input_i" : "-23.45",
    const int key = ffmpegLog.lastIndexOf("\"input_i\"");
    if (key < 0) {
        return false;
    }
    const int q1 = ffmpegLog.indexOf('"', ffmpegLog.indexOf(':', key));
    const int q2 = q1 < 0 ? -1 : ffmpegLog.indexOf('"', q1 + 1);
    if (q1 < 0 || q2 < 0) {
        return false;
    }
    bool ok = false;
    const double v = ffmpegLog.mid(q1 + 1, q2 - q1 - 1).trimmed().toDouble(&ok);
    if (!ok || !qIsFinite(v) || v < kSilenceLufs) {
        return false; // 静音（-inf）或几乎没声音：不放大
    }
    if (lufs) {
        *lufs = v;
    }
    return true;
}

double ScreenRecorder::loudnessGainDb(double measuredLufs) {
    // 最多放大 24 dB（再大只是在放大底噪）、最多压低 12 dB
    return qBound(-12.0, kTargetLufs - measuredLufs, 24.0);
}

int ScreenRecorder::sourceMaxFramerate(int targetFps) {
    // 系统限帧会略低于上限（实测要 30 给 27），留 1/3 余量保证不缺帧
    const int fps = qBound(5, targetFps, 60);
    return (fps * 4 + 2) / 3;
}

QStringList ScreenRecorder::buildPipelineArgs(const PipelineRequest &req, QSize *outputSize) {
    const RecorderSettings &s = req.settings;
    QStringList a = req.videoSource;

    QSize outSize(req.sourceSize.width() & ~1, req.sourceSize.height() & ~1);
    const QRect crop = req.cropPhysical.isEmpty()
        ? QRect()
        : alignCropRect(req.cropPhysical, req.sourceSize);
    if (!crop.isEmpty() && crop.size() != req.sourceSize) {
        a << QStringLiteral("!") << QStringLiteral("videocrop")
          << QStringLiteral("left=%1").arg(crop.x())
          << QStringLiteral("top=%1").arg(crop.y())
          << QStringLiteral("right=%1").arg(req.sourceSize.width() - crop.right() - 1)
          << QStringLiteral("bottom=%1").arg(req.sourceSize.height() - crop.bottom() - 1);
        outSize = crop.size();
    } else if (outSize != req.sourceSize && !req.sourceSize.isEmpty()) {
        // 奇数分辨率时裁掉最后一行/列
        a << QStringLiteral("!") << QStringLiteral("videocrop")
          << QStringLiteral("right=%1").arg(req.sourceSize.width() - outSize.width())
          << QStringLiteral("bottom=%1").arg(req.sourceSize.height() - outSize.height());
    }
    const QSize planned = req.plan.outputSize;
    if (!planned.isEmpty() && planned != outSize) {
        a << QStringLiteral("!") << QStringLiteral("videoscale") << QStringLiteral("method=bilinear")
          << QStringLiteral("!") << QStringLiteral("video/x-raw,width=%1,height=%2,pixel-aspect-ratio=1/1")
                                        .arg(planned.width()).arg(planned.height());
        outSize = planned;
    }
    if (outputSize) {
        *outputSize = outSize;
    }

    const int fps = qBound(5, req.plan.outputSize.isEmpty() ? s.fps : req.plan.fps, 60);
    a << QStringLiteral("!") << QStringLiteral("videorate")
      << QStringLiteral("!") << QStringLiteral("video/x-raw,framerate=%1/1").arg(fps);

    const QString wmText = sanitizeOverlayText(s.watermarkText);
    if (s.watermarkEnabled && (!wmText.isEmpty() || s.watermarkWithTime)) {
        const qreal scale = outSize.height() > 0 ? outSize.height() / 1080.0 : 1.0;
        int fontPx = qMax(8, qRound(s.watermarkFontSize * scale));
        // 防呆：字号太大放不下时自动缩小到画面宽度的 90% 以内
        const int maxFont = watermarkMaxFontPx(wmText, s.watermarkWithTime, outSize.width());
        if (maxFont > 0 && fontPx > maxFont) {
            fontPx = qMax(8, maxFont);
        }
        const int pad = qMax(6, qRound(24 * scale));
        const int alpha = qBound(26, qRound(s.watermarkOpacity * 2.55), 255);
        const QColor c = s.watermarkColor.isValid() ? s.watermarkColor : QColor(Qt::white);
        const quint32 argb = (quint32(alpha) << 24) | (quint32(c.red()) << 16) |
                             (quint32(c.green()) << 8) | quint32(c.blue());
        const quint32 outlineArgb = quint32(qRound(alpha * 0.75)) << 24;

        QString halign = QStringLiteral("right");
        QString valign = QStringLiteral("bottom");
        switch (s.watermarkPosition) {
        case RecorderSettings::TopLeft: halign = QStringLiteral("left"); valign = QStringLiteral("top"); break;
        case RecorderSettings::TopRight: halign = QStringLiteral("right"); valign = QStringLiteral("top"); break;
        case RecorderSettings::BottomLeft: halign = QStringLiteral("left"); valign = QStringLiteral("bottom"); break;
        case RecorderSettings::Center: halign = QStringLiteral("center"); valign = QStringLiteral("center"); break;
        default: break;
        }

        a << QStringLiteral("!");
        if (s.watermarkWithTime) {
            a << QStringLiteral("clockoverlay")
              << QStringLiteral("time-format=\"%Y-%m-%d %H:%M:%S\"");
        } else {
            a << QStringLiteral("textoverlay");
        }
        a << QStringLiteral("text=\"%1\"").arg(wmText)
          << QStringLiteral("font-desc=\"Noto Sans CJK SC Bold %1px\"").arg(fontPx)
          << QStringLiteral("auto-resize=false")
          << QStringLiteral("wrap-mode=none")
          << QStringLiteral("shaded-background=false")
          << QStringLiteral("halignment=%1").arg(halign)
          << QStringLiteral("valignment=%1").arg(valign)
          << QStringLiteral("xpad=%1").arg(pad)
          << QStringLiteral("ypad=%1").arg(pad)
          << QStringLiteral("color=%1").arg(argb)
          << QStringLiteral("draw-outline=true")
          << QStringLiteral("outline-color=%1").arg(outlineArgb)
          << QStringLiteral("draw-shadow=false");
    }

    const int threads = qBound(2, QThread::idealThreadCount() / 2, 8);
    const int quantizer = s.quality <= 0 ? 28 : (s.quality == 1 ? 23 : 18);
    const EncoderKind enc = req.plan.outputSize.isEmpty() ? EncoderKind::X264 : req.plan.encoder;
    // YouTube 上传建议：H.264 High、关键帧间隔为帧率的一半、2 个连续 B 帧、封闭 GOP
    const int gop = qMax(1, fps / 2);
    a << QStringLiteral("!") << QStringLiteral("videoconvert") << QStringLiteral("n-threads=%1").arg(threads);
    if (enc == EncoderKind::Nvenc) {
        // NVENC 直接吃 BGRx，颜色转换在显卡里做
        a << QStringLiteral("!") << QStringLiteral("nvh264enc")
          << QStringLiteral("preset=p4") << QStringLiteral("tune=high-quality")
          << QStringLiteral("rc-mode=vbr") << QStringLiteral("const-quality=%1").arg(quantizer)
          << QStringLiteral("gop-size=%1").arg(gop) << QStringLiteral("bframes=2")
          << QStringLiteral("!") << QStringLiteral("video/x-h264,profile=high")
          << QStringLiteral("!") << QStringLiteral("h264parse");
    } else if (enc == EncoderKind::Vaapi) {
        a << QStringLiteral("!") << QStringLiteral("vapostproc")
          << QStringLiteral("!") << QStringLiteral("video/x-raw(memory:VAMemory),format=NV12")
          << QStringLiteral("!") << QStringLiteral("vah264enc")
          << QStringLiteral("rate-control=cqp")
          << QStringLiteral("qpi=%1").arg(quantizer) << QStringLiteral("qpp=%1").arg(quantizer)
          << QStringLiteral("qpb=%1").arg(quantizer)
          << QStringLiteral("key-int-max=%1").arg(gop) << QStringLiteral("b-frames=2")
          << QStringLiteral("!") << QStringLiteral("h264parse");
    } else {
        QString preset = req.plan.x264Preset;
        if (req.plan.outputSize.isEmpty() || preset.isEmpty()) {
            const bool large = qint64(outSize.width()) * outSize.height() > 2500000;
            preset = large ? QStringLiteral("superfast") : QStringLiteral("veryfast");
        }
        a << QStringLiteral("!") << QStringLiteral("video/x-raw,format=I420")
          << QStringLiteral("!") << QStringLiteral("x264enc")
          << QStringLiteral("speed-preset=%1").arg(preset)
          << QStringLiteral("pass=qual")
          << QStringLiteral("quantizer=%1").arg(quantizer)
          << QStringLiteral("key-int-max=%1").arg(gop) << QStringLiteral("bframes=2")
          << QStringLiteral("threads=0")
          << QStringLiteral("!") << QStringLiteral("video/x-h264,profile=high");
    }
    a << QStringLiteral("!") << QStringLiteral("queue")
      << QStringLiteral("!") << QStringLiteral("mux.");

    auto audioChain = [](const QStringList &src) {
        QStringList c = src;
        c << QStringLiteral("!") << QStringLiteral("audioconvert")
          << QStringLiteral("!") << QStringLiteral("audioresample")
          << QStringLiteral("!") << QStringLiteral("audio/x-raw,rate=48000,channels=2");
        return c;
    };
    const QStringList aacTail = req.losslessAudio
        ? QStringList{QStringLiteral("!"), QStringLiteral("audioconvert"),
                      QStringLiteral("!"), QStringLiteral("flacenc"),
                      QStringLiteral("!"), QStringLiteral("queue"),
                      QStringLiteral("!"), QStringLiteral("mux.")}
        : QStringList{QStringLiteral("!"), QStringLiteral("avenc_aac"),
                      QStringLiteral("bitrate=%1").arg(kAacBitrate),
                      QStringLiteral("!"), QStringLiteral("queue"),
                      QStringLiteral("!"), QStringLiteral("mux.")};

    QList<QStringList> audioSources;
    const QStringList pulseBase = {QStringLiteral("pulsesrc"), QStringLiteral("client-name=QShot")};
    const bool wantSystem = s.audioMode == RecorderSettings::AudioSystem || s.audioMode == RecorderSettings::AudioBoth;
    const bool wantMic = s.audioMode == RecorderSettings::AudioMic || s.audioMode == RecorderSettings::AudioBoth;
    if (wantSystem) {
        audioSources.append(audioChain(!req.systemAudioOverride.isEmpty()
                                           ? req.systemAudioOverride
                                           : pulseBase + QStringList{QStringLiteral("device=@DEFAULT_MONITOR@")}));
    }
    if (wantMic) {
        QStringList mic = !req.micOverride.isEmpty() ? req.micOverride : pulseBase;
        if (req.micOverride.isEmpty() && !s.micDevice.isEmpty()) {
            mic << QStringLiteral("device=\"%1\"").arg(sanitizeOverlayText(s.micDevice));
        }
        mic << QStringLiteral("!") << QStringLiteral("audioconvert")
            << QStringLiteral("!") << QStringLiteral("audioresample")
            << QStringLiteral("!") << QStringLiteral("audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1");
        if (s.noiseSuppression > 0 && req.webrtcDsp) {
            static const char *levels[] = {"moderate", "moderate", "high", "very-high"};
            mic << QStringLiteral("!") << QStringLiteral("webrtcdsp")
                << QStringLiteral("echo-cancel=false") << QStringLiteral("gain-control=false")
                << QStringLiteral("high-pass-filter=true") << QStringLiteral("noise-suppression=true")
                << QStringLiteral("noise-suppression-level=%1").arg(QLatin1String(levels[qBound(0, s.noiseSuppression, 3)]));
        }
        if (s.micVolume != 100) {
            mic << QStringLiteral("!") << QStringLiteral("volume")
                << QStringLiteral("volume=%1").arg(qBound(50, s.micVolume, 300) / 100.0, 0, 'f', 2);
        }
        audioSources.append(audioChain(mic));
    }
    if (audioSources.size() == 1) {
        a << audioSources.first() << aacTail;
    } else if (audioSources.size() > 1) {
        for (const QStringList &src : audioSources) {
            a << src << QStringLiteral("!") << QStringLiteral("queue")
              << QStringLiteral("!") << QStringLiteral("amix.");
        }
        a << QStringLiteral("audiomixer") << QStringLiteral("name=amix")
          << QStringLiteral("!") << QStringLiteral("audioconvert") << aacTail;
    }

    a << QStringLiteral("matroskamux") << QStringLiteral("name=mux")
      << QStringLiteral("!") << QStringLiteral("filesink")
      << QStringLiteral("location=\"%1\"").arg(req.segmentPath);
    return a;
}

qint64 ScreenRecorder::elapsedMs() const {
    qint64 ms = m_accumulatedMs;
    if (m_state == State::Recording && m_runTimer.isValid()) {
        ms += m_runTimer.elapsed();
    }
    return ms;
}

void ScreenRecorder::setState(State s) {
    if (m_state == s) {
        return;
    }
    m_state = s;
    emit stateChanged(s);
}

bool ScreenRecorder::start(const RecordJob &job) {
    if (m_state != State::Idle) {
        return false;
    }
    m_job = job;
    m_plan = EncodePlan();
    {
        QString audioError;
        if (!prepareAudio(&audioError)) {
            emit failed(audioError);
            return true;
        }
    }
    m_segments.clear();
    m_segmentLog.clear();
    m_pendingError.clear();
    m_accumulatedMs = 0;
    m_runTimer.invalidate();
    m_segmentCounter = 0;
    m_finalizeAfterSegment = false;
    m_discarding = false;
    m_sessionHandle.clear();
    m_nodeId = 0;
    m_streamLogical = QRect();

    const QString cacheBase = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    m_tempDir = QDir(cacheBase.isEmpty() ? QDir::tempPath() : cacheBase)
                    .filePath(QStringLiteral("recording-%1")
                                  .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"))));
    if (!QDir().mkpath(m_tempDir)) {
        emit failed(QStringLiteral("无法创建临时目录 %1").arg(m_tempDir));
        m_tempDir.clear();
        return true;
    }
    if (m_job.outputPath.isEmpty()) {
        const QString dir = m_job.settings.videoDirectory.isEmpty()
            ? RecorderSettings::defaultVideoDirectory()
            : m_job.settings.videoDirectory;
        m_job.outputPath = uniqueOutputPath(dir, QDateTime::currentDateTime());
    }
    {
        const QString outDir = QFileInfo(m_job.outputPath).absolutePath();
        if (!QDir().mkpath(outDir) || !QFileInfo(outDir).isWritable()) {
            cleanupTemp();
            emit failed(QStringLiteral("保存目录无法写入：%1\n请在录屏面板换一个保存目录。").arg(outDir));
            return true;
        }
    }
    {
        // 防呆：保存目录和临时目录所在磁盘空间不足时不开始
        const qint64 outFree = freeBytes(QFileInfo(m_job.outputPath).absolutePath());
        const qint64 tmpFree = freeBytes(m_tempDir);
        const qint64 minFree = qMin(outFree < 0 ? kStartMinFreeBytes : outFree, tmpFree < 0 ? kStartMinFreeBytes : tmpFree);
        if (minFree < kStartMinFreeBytes) {
            cleanupTemp();
            emit failed(QStringLiteral("磁盘剩余空间只有 %1 MB，至少需要 %2 MB 才能开始录制，请清理磁盘或更换保存目录。")
                            .arg(minFree / (1024 * 1024)).arg(kStartMinFreeBytes / (1024 * 1024)));
            return true;
        }
    }
    if (!m_diskTimer) {
        m_diskTimer = new QTimer(this);
        m_diskTimer->setInterval(5000);
        connect(m_diskTimer, &QTimer::timeout, this, &ScreenRecorder::checkDiskSpace);
    }

    setState(State::Starting);

    if (!m_job.testVideoSource.isEmpty()) {
        m_sourceSize = m_job.testVideoSize;
        m_streamLogical = QRect(QPoint(0, 0), m_job.testVideoSize);
        m_cropPhysical = m_job.regionLogical;
        preparePlan();
        QTimer::singleShot(0, this, &ScreenRecorder::startSegment);
        return true;
    }

    QVariantMap opts;
    opts.insert(QStringLiteral("session_handle_token"), randomToken("qshot_session"));
    portalRequest(QStringLiteral("CreateSession"), {}, opts,
                  [this](uint code, const QVariantMap &res) { onSessionCreated(code, res); });
    return true;
}

void ScreenRecorder::portalRequest(const QString &method, const QList<QVariant> &leadingArgs,
                                   QVariantMap options,
                                   std::function<void(uint, const QVariantMap &)> onResponse) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        failWith(QStringLiteral("无法连接 D-Bus 会话总线"));
        return;
    }
    const QString token = randomToken("qshot_rec");
    options.insert(QStringLiteral("handle_token"), token);
    const QString requestPath = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
                                    .arg(senderPathToken(bus), token);

    auto *watcher = new PortalResponseWatcher(this);
    bus.connect(kPortalService, requestPath, kRequestIface, QStringLiteral("Response"),
                watcher, SLOT(onResponse(uint,QVariantMap)));
    connect(watcher, &PortalResponseWatcher::responded, this,
            [watcher, requestPath, onResponse](uint code, const QVariantMap &results) {
                QDBusConnection::sessionBus().disconnect(kPortalService, requestPath, kRequestIface,
                                                         QStringLiteral("Response"), watcher,
                                                         SLOT(onResponse(uint,QVariantMap)));
                watcher->deleteLater();
                onResponse(code, results);
            });

    QDBusMessage msg = QDBusMessage::createMethodCall(kPortalService, kPortalPath, kScreenCastIface, method);
    QList<QVariant> args = leadingArgs;
    args.append(options);
    msg.setArguments(args);
    auto *call = new QDBusPendingCallWatcher(bus.asyncCall(msg, 10000), this);
    connect(call, &QDBusPendingCallWatcher::finished, this, [this, call, watcher, method](QDBusPendingCallWatcher *) {
        call->deleteLater();
        if (call->isError()) {
            watcher->deleteLater();
            failWith(QStringLiteral("系统录屏门户 %1 调用失败：%2").arg(method, call->error().message()));
        }
    });
}

void ScreenRecorder::onSessionCreated(uint code, const QVariantMap &results) {
    if (m_state != State::Starting) {
        return;
    }
    if (code != 0) {
        failWith(QStringLiteral("系统拒绝创建录屏会话（代码 %1）").arg(code));
        return;
    }
    m_sessionHandle = results.value(QStringLiteral("session_handle")).toString();
    if (m_sessionHandle.isEmpty()) {
        failWith(QStringLiteral("系统录屏门户未返回会话"));
        return;
    }
    QDBusConnection::sessionBus().connect(kPortalService, m_sessionHandle, kSessionIface,
                                          QStringLiteral("Closed"), this,
                                          SLOT(onPortalSessionClosed(QVariantMap)));

    QVariantMap opts;
    opts.insert(QStringLiteral("types"), uint(1));        // 显示器
    opts.insert(QStringLiteral("multiple"), false);
    opts.insert(QStringLiteral("cursor_mode"), uint(2));  // 鼠标指针绘入画面
    opts.insert(QStringLiteral("persist_mode"), uint(2)); // 记住选择，下次不再弹窗
    QFile tokenFile(restoreTokenPath());
    if (tokenFile.open(QIODevice::ReadOnly)) {
        const QString token = QString::fromUtf8(tokenFile.readAll()).trimmed();
        if (!token.isEmpty()) {
            opts.insert(QStringLiteral("restore_token"), token);
        }
    }
    portalRequest(QStringLiteral("SelectSources"), {QVariant::fromValue(QDBusObjectPath(m_sessionHandle))}, opts,
                  [this](uint c, const QVariantMap &r) { onSourcesSelected(c, r); });
}

void ScreenRecorder::onSourcesSelected(uint code, const QVariantMap &) {
    if (m_state != State::Starting) {
        return;
    }
    if (code != 0) {
        failWith(QStringLiteral("选择录制屏幕失败（代码 %1）").arg(code));
        return;
    }
    portalRequest(QStringLiteral("Start"),
                  {QVariant::fromValue(QDBusObjectPath(m_sessionHandle)), QString()}, {},
                  [this](uint c, const QVariantMap &r) { onStarted(c, r); });
}

void ScreenRecorder::onStarted(uint code, const QVariantMap &results) {
    if (m_state != State::Starting) {
        return;
    }
    if (code == 1) {
        closePortalSession();
        cleanupTemp();
        setState(State::Idle);
        emit cancelled();
        return;
    }
    if (code != 0) {
        failWith(QStringLiteral("系统录屏授权失败（代码 %1）").arg(code));
        return;
    }

    const QString newToken = results.value(QStringLiteral("restore_token")).toString();
    if (!newToken.isEmpty()) {
        QDir().mkpath(QFileInfo(restoreTokenPath()).absolutePath());
        QFile f(restoreTokenPath());
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
            f.write(newToken.toUtf8());
        }
    }

    const QVariant streamsVar = results.value(QStringLiteral("streams"));
    if (streamsVar.canConvert<QDBusArgument>()) {
        const QDBusArgument arg = streamsVar.value<QDBusArgument>();
        arg.beginArray();
        while (!arg.atEnd()) {
            uint node = 0;
            QVariantMap props;
            arg.beginStructure();
            arg >> node >> props;
            arg.endStructure();
            if (m_nodeId == 0) {
                m_nodeId = node;
                const auto pos = readIntPair(props.value(QStringLiteral("position")));
                const auto sz = readIntPair(props.value(QStringLiteral("size")));
                if (sz.first > 0 && sz.second > 0) {
                    m_streamLogical = QRect(pos.first, pos.second, sz.first, sz.second);
                }
            }
        }
        arg.endArray();
    }
    if (m_nodeId == 0) {
        failWith(QStringLiteral("系统录屏门户没有返回视频流"));
        return;
    }

    if (m_streamLogical.isEmpty()) {
        if (QScreen *scr = QGuiApplication::primaryScreen()) {
            m_streamLogical = scr->geometry();
        }
    }
    m_sourceSize = resolveSourceSize();
    m_cropPhysical = QRect();
    if (!m_job.regionLogical.isEmpty() && !m_streamLogical.isEmpty()) {
        const QRect inStream = m_job.regionLogical.intersected(m_streamLogical);
        if (!inStream.isEmpty()) {
            const qreal sx = qreal(m_sourceSize.width()) / m_streamLogical.width();
            const qreal sy = qreal(m_sourceSize.height()) / m_streamLogical.height();
            m_cropPhysical = QRect(qRound((inStream.x() - m_streamLogical.x()) * sx),
                                   qRound((inStream.y() - m_streamLogical.y()) * sy),
                                   qRound(inStream.width() * sx),
                                   qRound(inStream.height() * sy));
        }
    }

    preparePlan();

    if (m_job.settings.countdown) {
        emit countdownStarted(kCountdownMs / 1000);
        QTimer::singleShot(kCountdownMs + 150, this, [this]() {
            if (m_state == State::Starting) {
                startSegment();
            }
        });
    } else {
        startSegment();
    }
}

QSize ScreenRecorder::resolveSourceSize() const {
    QScreen *match = nullptr;
    for (QScreen *scr : QGuiApplication::screens()) {
        if (scr->geometry() == m_streamLogical) {
            match = scr;
            break;
        }
    }
    if (!match) {
        match = QGuiApplication::screenAt(m_streamLogical.center());
    }
    if (!match) {
        match = QGuiApplication::primaryScreen();
    }
    const qreal dpr = match ? match->devicePixelRatio() : 1.0;
    const QRect logical = m_streamLogical.isEmpty() && match ? match->geometry() : m_streamLogical;
    return QSize(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
}

bool ScreenRecorder::prepareAudio(QString *error) {
    RecorderSettings &s = m_job.settings;
    const bool wantMic = s.audioMode == RecorderSettings::AudioMic || s.audioMode == RecorderSettings::AudioBoth;
    if (!wantMic || !m_job.testMicSource.isEmpty() || !m_job.testVideoSource.isEmpty()) {
        return true;
    }
    const QList<MicDevice> mics = HardwareProbe::listMicrophones();
    if (mics.isEmpty()) {
        if (s.audioMode == RecorderSettings::AudioMic) {
            *error = QStringLiteral("没有检测到麦克风。请插入麦克风，或在录屏面板把“声音”改成不录麦克风。");
            return false;
        }
        s.audioMode = RecorderSettings::AudioSystem;
        emit notice(QStringLiteral("没有检测到麦克风，本次只录电脑声音。"));
        return true;
    }
    if (!s.micDevice.isEmpty()) {
        const bool present = std::any_of(mics.begin(), mics.end(),
                                         [&](const MicDevice &d) { return d.name == s.micDevice; });
        if (!present) {
            s.micDevice.clear();
            emit notice(QStringLiteral("所选麦克风未连接，已改用系统默认麦克风。"));
        }
    }
    return true;
}

void ScreenRecorder::preparePlan() {
    QSize capture = m_sourceSize;
    if (!m_cropPhysical.isEmpty()) {
        const QRect aligned = alignCropRect(m_cropPhysical, m_sourceSize);
        if (!aligned.isEmpty()) {
            capture = aligned.size();
        }
    }
    if (m_job.hardware.encoders.isEmpty()) {
        m_plan = EncodePlan(); // 没有检测结果：按采集尺寸用 x264
        return;
    }
    m_plan = HardwareProbe::plan(m_job.hardware, capture, m_job.settings.fps,
                                 EncoderKind(m_job.settings.encoder));
    if (m_plan.reduced) {
        emit notice(m_plan.summary);
    }
}

void ScreenRecorder::startSegment() {
    if (m_state != State::Starting && m_state != State::Paused) {
        return;
    }
    QStringList source = m_job.testVideoSource;
    m_segmentFd = QDBusUnixFileDescriptor();
    if (source.isEmpty()) {
        QDBusMessage msg = QDBusMessage::createMethodCall(kPortalService, kPortalPath, kScreenCastIface,
                                                          QStringLiteral("OpenPipeWireRemote"));
        msg.setArguments({QVariant::fromValue(QDBusObjectPath(m_sessionHandle)), QVariantMap()});
        const QDBusMessage reply = QDBusConnection::sessionBus().call(msg, QDBus::Block, 5000);
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
            failWith(QStringLiteral("无法打开 PipeWire 视频流：%1").arg(reply.errorMessage()));
            return;
        }
        m_segmentFd = reply.arguments().first().value<QDBusUnixFileDescriptor>();
        if (!m_segmentFd.isValid()) {
            failWith(QStringLiteral("PipeWire 视频流句柄无效"));
            return;
        }
        source = {QStringLiteral("pipewiresrc"),
                  QStringLiteral("fd=%1").arg(m_segmentFd.fileDescriptor()),
                  QStringLiteral("path=%1").arg(m_nodeId),
                  QStringLiteral("do-timestamp=true"),
                  QStringLiteral("keepalive-time=200"),
                  QStringLiteral("always-copy=true"),
                  QStringLiteral("!"),
                  QStringLiteral("video/x-raw,max-framerate=%1/1")
                      .arg(sourceMaxFramerate(m_plan.outputSize.isEmpty() ? m_job.settings.fps : m_plan.fps))};
    }

    PipelineRequest req;
    req.videoSource = source;
    req.sourceSize = m_sourceSize;
    req.cropPhysical = m_cropPhysical;
    req.settings = m_job.settings;
    req.plan = m_plan;
    req.webrtcDsp = m_job.hardware.encoders.isEmpty() || m_job.hardware.webrtcDsp;
    req.losslessAudio = wantsLoudnessPass(m_job.settings);
    req.systemAudioOverride = m_job.testAudioSource;
    req.micOverride = m_job.testMicSource;
    req.segmentPath = QDir(m_tempDir).filePath(QStringLiteral("seg-%1.mkv").arg(++m_segmentCounter, 4, 10, QLatin1Char('0')));
    if (!m_job.testVideoSource.isEmpty() && m_job.testAudioSource.isEmpty() && m_job.testMicSource.isEmpty()) {
        req.settings.audioMode = RecorderSettings::AudioNone;
    }
    const QStringList args = QStringList{QStringLiteral("-e")} + buildPipelineArgs(req);

    auto *proc = new QProcess(this);
    proc->setProcessChannelMode(QProcess::MergedChannels);
    proc->setProperty("segmentPath", req.segmentPath);
    const int fd = m_segmentFd.isValid() ? m_segmentFd.fileDescriptor() : -1;
    proc->setChildProcessModifier([fd]() {
        if (fd >= 0) {
            const int flags = ::fcntl(fd, F_GETFD);
            if (flags != -1) {
                ::fcntl(fd, F_SETFD, flags & ~FD_CLOEXEC);
            }
        }
    });
    connect(proc, &QProcess::readyRead, this, [this, proc]() {
        m_segmentLog.append(proc->readAll());
        if (m_segmentLog.size() > 16384) {
            m_segmentLog = m_segmentLog.right(8192);
        }
    });
    connect(proc, &QProcess::finished, this, [this, proc](int code, QProcess::ExitStatus st) {
        onSegmentFinished(proc, code, st);
    });
    m_segmentLog.clear();
    m_segmentProc = proc;
    proc->start(QStringLiteral("gst-launch-1.0"), args);
    if (!proc->waitForStarted(3000)) {
        m_segmentProc = nullptr;
        proc->deleteLater();
        failWith(QStringLiteral("无法启动 gst-launch-1.0（请确认已安装 GStreamer）"));
        return;
    }
    m_runTimer.start();
    m_segmentWallTimer.start();
    m_diskTimer->start();
    setState(State::Recording);
}

void ScreenRecorder::stopSegment() {
    if (m_runTimer.isValid()) {
        m_accumulatedMs += m_runTimer.elapsed();
        m_runTimer.invalidate();
    }
    if (!m_segmentProc) {
        return;
    }
    QPointer<QProcess> proc = m_segmentProc;
    proc->setProperty("stopRequested", true);
    ::kill(proc->processId(), SIGINT);
    QTimer::singleShot(10000, this, [proc]() {
        if (proc && proc->state() != QProcess::NotRunning) {
            proc->kill();
        }
    });
}

void ScreenRecorder::onSegmentFinished(QProcess *proc, int exitCode, QProcess::ExitStatus status) {
    m_segmentLog.append(proc->readAll());
    const QString segPath = proc->property("segmentPath").toString();
    const bool requested = proc->property("stopRequested").toBool();
    const bool isCurrent = proc == m_segmentProc;
    if (isCurrent) {
        m_segmentProc = nullptr;
        m_segmentFd = QDBusUnixFileDescriptor();
    }
    proc->deleteLater();

    const QFileInfo fi(segPath);
    const bool usable = fi.exists() && fi.size() >= kMinSegmentBytes;
    if (usable && !m_discarding) {
        m_segments.append(segPath);
    }

    if (!requested && m_state == State::Recording && isCurrent && !usable &&
        m_segments.isEmpty() && m_plan.encoder != EncoderKind::X264 &&
        m_segmentWallTimer.isValid() && m_segmentWallTimer.elapsed() < 8000) {
        // 硬件编码器起不来（驱动/会话数限制等）：自动改用 CPU 编码重来
        const QString failedEncoder = HardwareProbe::encoderLabel(m_plan.encoder);
        QSize capture = m_plan.outputSize;
        if (!m_cropPhysical.isEmpty()) {
            const QRect aligned = alignCropRect(m_cropPhysical, m_sourceSize);
            capture = aligned.isEmpty() ? m_sourceSize : aligned.size();
        } else {
            capture = m_sourceSize;
        }
        HardwareInfo cpuOnly = m_job.hardware;
        m_plan = HardwareProbe::plan(cpuOnly, capture, m_job.settings.fps, EncoderKind::X264);
        m_accumulatedMs = 0;
        m_runTimer.invalidate();
        qWarning("QShot: hardware encoder failed: %s", qPrintable(lastLogLines(m_segmentLog, 3)));
        emit notice(QStringLiteral("%1启动失败，已自动改用 CPU 编码继续录制。").arg(failedEncoder));
        setState(State::Starting);
        QTimer::singleShot(0, this, &ScreenRecorder::startSegment);
        return;
    }

    if (!requested && m_state == State::Recording && isCurrent) {
        // 录制进程意外退出：保存已录内容并报告原因
        if (m_runTimer.isValid()) {
            m_accumulatedMs += m_runTimer.elapsed();
            m_runTimer.invalidate();
        }
        const QString why = lastLogLines(m_segmentLog);
        m_pendingError = QStringLiteral("录制进程意外结束（退出码 %1%2）%3")
                             .arg(exitCode)
                             .arg(status == QProcess::CrashExit ? QStringLiteral("，崩溃") : QString())
                             .arg(why.isEmpty() ? QString() : QStringLiteral("：\n") + why);
        m_finalizeAfterSegment = true;
    }

    if (m_finalizeAfterSegment) {
        m_finalizeAfterSegment = false;
        finalize();
    }
}

void ScreenRecorder::checkDiskSpace() {
    if (m_state != State::Recording && m_state != State::Paused) {
        m_diskTimer->stop();
        return;
    }
    const qint64 outFree = freeBytes(QFileInfo(m_job.outputPath).absolutePath());
    const qint64 tmpFree = freeBytes(m_tempDir);
    qint64 minFree = -1;
    for (qint64 v : {outFree, tmpFree}) {
        if (v >= 0 && (minFree < 0 || v < minFree)) {
            minFree = v;
        }
    }
    if (minFree >= 0 && minFree < kStopMinFreeBytes) {
        // 合并 MP4 还需要和录像差不多大的空间，留出余量后自动停止
        emit notice(QStringLiteral("磁盘空间快满了（剩余 %1 MB），已自动停止录制并保存。").arg(minFree / (1024 * 1024)));
        stop();
    }
}

void ScreenRecorder::pause() {
    if (m_state != State::Recording) {
        return;
    }
    setState(State::Paused);
    stopSegment();
}

void ScreenRecorder::resume() {
    if (m_state != State::Paused) {
        return;
    }
    startSegment();
}

void ScreenRecorder::togglePause() {
    if (m_state == State::Recording) {
        pause();
    } else if (m_state == State::Paused) {
        resume();
    }
}

void ScreenRecorder::stop() {
    switch (m_state) {
    case State::Idle:
    case State::Finalizing:
        return;
    case State::Starting:
        discard();
        return;
    case State::Recording:
        setState(State::Finalizing);
        m_finalizeAfterSegment = true;
        stopSegment();
        if (!m_segmentProc) {
            m_finalizeAfterSegment = false;
            finalize();
        }
        return;
    case State::Paused:
        setState(State::Finalizing);
        if (m_segmentProc) {
            m_finalizeAfterSegment = true; // 暂停时的分段还在收尾
        } else {
            finalize();
        }
        return;
    }
}

void ScreenRecorder::discard() {
    if (m_state == State::Idle || m_state == State::Finalizing) {
        return;
    }
    m_discarding = true;
    if (m_segmentProc) {
        QProcess *proc = m_segmentProc;
        proc->disconnect(this);
        m_segmentProc = nullptr;
        ::kill(proc->processId(), SIGINT);
        if (!proc->waitForFinished(3000)) {
            proc->kill();
            proc->waitForFinished(1000);
        }
        proc->deleteLater();
    }
    m_runTimer.invalidate();
    closePortalSession();
    cleanupTemp();
    m_accumulatedMs = 0;
    m_finalizeAfterSegment = false;
    m_pendingError.clear();
    setState(State::Idle);
    m_discarding = false;
    emit cancelled();
}

void ScreenRecorder::onPortalSessionClosed(const QVariantMap &) {
    // 用户在系统顶栏点了“停止共享”
    m_sessionHandle.clear();
    if (m_state == State::Recording || m_state == State::Paused) {
        stop();
    } else if (m_state == State::Starting) {
        failWith(QStringLiteral("录屏会话已被系统关闭"));
    }
}

void ScreenRecorder::finalize() {
    closePortalSession();
    setState(State::Finalizing);
    if (m_segments.isEmpty()) {
        const QString err = m_pendingError.isEmpty()
            ? QStringLiteral("没有录到任何画面") : m_pendingError;
        cleanupTemp();
        m_pendingError.clear();
        setState(State::Idle);
        emit failed(err);
        return;
    }
    runConcat();
}

QString ScreenRecorder::writeSegmentList() {
    QDir().mkpath(QFileInfo(m_job.outputPath).absolutePath());
    const QString listPath = QDir(m_tempDir).filePath(QStringLiteral("segments.txt"));
    QFile list(listPath);
    if (!list.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return {};
    }
    m_segments.sort();
    for (const QString &seg : m_segments) {
        QString escaped = seg;
        escaped.replace(QLatin1Char('\''), QLatin1String("'\\''"));
        list.write(QStringLiteral("file '%1'\n").arg(escaped).toUtf8());
    }
    list.close();
    return listPath;
}

void ScreenRecorder::runConcat() {
    const QString listPath = writeSegmentList();
    if (listPath.isEmpty()) {
        failWith(QStringLiteral("无法写入分段列表"));
        return;
    }
    if (!wantsLoudnessPass(m_job.settings)) {
        runMux(0, false);
        return;
    }
    // 第一遍：只读声音，量出整段的实际响度
    auto *ff = new QProcess(this);
    ff->setProcessChannelMode(QProcess::MergedChannels);
    connect(ff, &QProcess::finished, this, [this, ff](int, QProcess::ExitStatus) {
        const QByteArray log = ff->readAll();
        ff->deleteLater();
        double lufs = 0;
        runMux(parseMeasuredLoudness(log, &lufs) ? loudnessGainDb(lufs) : 0.0, true);
    });
    connect(ff, &QProcess::errorOccurred, this, [this, ff](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            ff->deleteLater();
            runMux(0, true);
        }
    });
    ff->start(QStringLiteral("ffmpeg"),
              {QStringLiteral("-hide_banner"), QStringLiteral("-nostats"),
               QStringLiteral("-f"), QStringLiteral("concat"), QStringLiteral("-safe"), QStringLiteral("0"),
               QStringLiteral("-i"), listPath, QStringLiteral("-vn"),
               QStringLiteral("-af"), QStringLiteral("loudnorm=I=%1:TP=-1.5:LRA=11:print_format=json").arg(kTargetLufs),
               QStringLiteral("-f"), QStringLiteral("null"), QStringLiteral("-")});
}

void ScreenRecorder::runMux(double gainDb, bool reencodeAudio) {
    const QString listPath = QDir(m_tempDir).filePath(QStringLiteral("segments.txt"));
    auto *ff = new QProcess(this);
    ff->setProcessChannelMode(QProcess::MergedChannels);
    connect(ff, &QProcess::finished, this, [this, ff](int code, QProcess::ExitStatus st) {
        const QByteArray log = ff->readAll();
        ff->deleteLater();
        const QString out = m_job.outputPath;
        const QFileInfo fi(out);
        if (st == QProcess::NormalExit && code == 0 && fi.exists() && fi.size() > 0) {
            const QString warn = m_pendingError;
            cleanupTemp();
            m_pendingError.clear();
            setState(State::Idle);
            emit finished(out);
            if (!warn.isEmpty()) {
                emit failed(warn + QStringLiteral("\n已录制的部分已保存。"));
            }
        } else {
            const QString keep = m_tempDir;
            m_tempDir.clear();
            m_pendingError.clear();
            setState(State::Idle);
            emit failed(QStringLiteral("合并视频失败：%1\n分段文件保留在 %2")
                            .arg(lastLogLines(log), keep));
        }
    });
    QStringList args = {QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"), QStringLiteral("error"),
                        QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("concat"),
                        QStringLiteral("-safe"), QStringLiteral("0"), QStringLiteral("-i"), listPath,
                        QStringLiteral("-c:v"), QStringLiteral("copy")};
    if (reencodeAudio) {
        // 画面原样拷贝；声音整体调到目标响度，限幅防破音，再只编码一次 AAC
        args << QStringLiteral("-af")
             << QStringLiteral("volume=%1dB,alimiter=limit=0.841:level=false:attack=5:release=80")
                    .arg(gainDb, 0, 'f', 2)
             << QStringLiteral("-c:a") << QStringLiteral("aac")
             << QStringLiteral("-b:a") << QString::number(kAacBitrate)
             << QStringLiteral("-ar") << QStringLiteral("48000") << QStringLiteral("-ac") << QStringLiteral("2");
    } else {
        args << QStringLiteral("-c:a") << QStringLiteral("copy");
    }
    args << QStringLiteral("-movflags") << QStringLiteral("+faststart") << m_job.outputPath;
    ff->start(QStringLiteral("ffmpeg"), args);
}

void ScreenRecorder::closePortalSession() {
    if (m_sessionHandle.isEmpty()) {
        return;
    }
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.disconnect(kPortalService, m_sessionHandle, kSessionIface, QStringLiteral("Closed"),
                   this, SLOT(onPortalSessionClosed(QVariantMap)));
    QDBusMessage msg = QDBusMessage::createMethodCall(kPortalService, m_sessionHandle, kSessionIface,
                                                      QStringLiteral("Close"));
    bus.asyncCall(msg);
    m_sessionHandle.clear();
}

void ScreenRecorder::failWith(const QString &message) {
    if (m_segmentProc) {
        m_segmentProc->disconnect(this);
        m_segmentProc->kill();
        m_segmentProc->deleteLater();
        m_segmentProc = nullptr;
    }
    closePortalSession();
    cleanupTemp();
    m_runTimer.invalidate();
    setState(State::Idle);
    emit failed(message);
}

void ScreenRecorder::cleanupTemp() {
    if (!m_tempDir.isEmpty()) {
        QDir(m_tempDir).removeRecursively();
        m_tempDir.clear();
    }
    m_segments.clear();
}

} // namespace qshot

#include "ScreenRecorder.moc"
