#include "HardwareProbe.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QtMath>

namespace qshot {

namespace {

constexpr int kBenchFrames = 150;
constexpr double kPx1080 = 1920.0 * 1080.0;

QString elementFor(EncoderKind kind) {
    switch (kind) {
    case EncoderKind::Nvenc: return QStringLiteral("nvh264enc");
    case EncoderKind::Vaapi: return QStringLiteral("vah264enc");
    default: return QStringLiteral("x264enc");
    }
}

bool gstElementExists(const QString &element) {
    QProcess p;
    p.start(QStringLiteral("gst-inspect-1.0"), {QStringLiteral("--exists"), element});
    if (!p.waitForFinished(5000)) {
        p.kill();
        return false;
    }
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

QString readFirstMatch(const QString &path, const QString &key) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    for (const QByteArray &line : f.readAll().split('\n')) {
        const QString l = QString::fromUtf8(line);
        if (l.startsWith(key)) {
            return l.section(QLatin1Char(':'), 1).trimmed();
        }
    }
    return {};
}

QString cpuModelName() {
    const QString m = readFirstMatch(QStringLiteral("/proc/cpuinfo"), QStringLiteral("model name"));
    return m.isEmpty() ? QStringLiteral("CPU") : m;
}

QStringList detectGpus() {
    QStringList out;
    const QDir drm(QStringLiteral("/sys/class/drm"));
    for (const QString &card : drm.entryList({QStringLiteral("card*")}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (card.contains(QLatin1Char('-'))) {
            continue; // card1-HDMI-A-1 之类的接口
        }
        QFile vf(drm.filePath(card + QStringLiteral("/device/vendor")));
        if (!vf.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QString vendor = QString::fromUtf8(vf.readAll()).trimmed().toLower();
        if (vendor == QLatin1String("0x10de")) {
            QString model;
            const QDir gpusDir(QStringLiteral("/proc/driver/nvidia/gpus"));
            for (const QString &g : gpusDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                model = readFirstMatch(gpusDir.filePath(g + QStringLiteral("/information")), QStringLiteral("Model"));
                if (!model.isEmpty()) {
                    break;
                }
            }
            out << (model.isEmpty() ? QStringLiteral("NVIDIA 显卡") : model);
        } else if (vendor == QLatin1String("0x1002")) {
            out << QStringLiteral("AMD 显卡/核显");
        } else if (vendor == QLatin1String("0x8086")) {
            out << QStringLiteral("Intel 显卡/核显");
        }
    }
    out.removeDuplicates();
    return out;
}

QStringList benchSource() {
    // 整屏横向滚动的彩条，比静态桌面更吃编码性能，结果偏保守
    return {QStringLiteral("videotestsrc"), QStringLiteral("num-buffers=%1").arg(kBenchFrames),
            QStringLiteral("pattern=smpte"), QStringLiteral("horizontal-speed=12"), QStringLiteral("!"),
            QStringLiteral("video/x-raw,format=BGRx,width=1920,height=1080,framerate=60/1")};
}

QStringList benchEncoderTail(EncoderKind kind) {
    switch (kind) {
    case EncoderKind::Nvenc:
        return {QStringLiteral("!"), QStringLiteral("nvh264enc"), QStringLiteral("preset=p4"),
                QStringLiteral("tune=high-quality"), QStringLiteral("rc-mode=vbr"), QStringLiteral("const-quality=23"),
                QStringLiteral("gop-size=30"), QStringLiteral("bframes=2"),
                QStringLiteral("!"), QStringLiteral("h264parse")};
    case EncoderKind::Vaapi:
        return {QStringLiteral("!"), QStringLiteral("vapostproc"), QStringLiteral("!"),
                QStringLiteral("video/x-raw(memory:VAMemory),format=NV12"), QStringLiteral("!"),
                QStringLiteral("vah264enc"), QStringLiteral("rate-control=cqp"), QStringLiteral("qpi=23"),
                QStringLiteral("qpp=23"), QStringLiteral("qpb=23"), QStringLiteral("key-int-max=30"),
                QStringLiteral("b-frames=2"), QStringLiteral("!"), QStringLiteral("h264parse")};
    default:
        return {QStringLiteral("!"), QStringLiteral("videoconvert"), QStringLiteral("n-threads=8"),
                QStringLiteral("!"), QStringLiteral("video/x-raw,format=I420"), QStringLiteral("!"),
                QStringLiteral("x264enc"), QStringLiteral("speed-preset=superfast"), QStringLiteral("pass=qual"),
                QStringLiteral("quantizer=23"), QStringLiteral("key-int-max=30"), QStringLiteral("bframes=2"),
                QStringLiteral("threads=0")};
    }
}

// 返回耗时毫秒，失败返回 -1
qint64 timePipeline(const QStringList &args) {
    QProcess p;
    QElapsedTimer t;
    t.start();
    p.start(QStringLiteral("gst-launch-1.0"), QStringList{QStringLiteral("-q")} + args);
    if (!p.waitForFinished(30000)) {
        p.kill();
        p.waitForFinished(1000);
        return -1;
    }
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        return -1;
    }
    return t.elapsed();
}

QSize evenSize(const QSize &s) {
    return QSize(qMax(16, s.width() & ~1), qMax(16, s.height() & ~1));
}

QSize scaledToHeight(const QSize &s, int h) {
    if (s.height() <= h) {
        return s;
    }
    return evenSize(QSize(qRound(double(s.width()) * h / s.height()), h));
}

} // namespace

const EncoderBench *HardwareInfo::encoder(EncoderKind kind) const {
    for (const EncoderBench &b : encoders) {
        if (b.kind == kind) {
            return &b;
        }
    }
    return nullptr;
}

QString HardwareInfo::describe() const {
    QStringList parts;
    parts << QStringLiteral("%1（%2 线程）").arg(cpuModel).arg(cpuThreads);
    if (!gpus.isEmpty()) {
        parts << gpus.join(QStringLiteral(" + "));
    }
    QStringList enc;
    for (const EncoderBench &b : encoders) {
        if (!b.available) {
            continue;
        }
        QString s = HardwareProbe::encoderLabel(b.kind);
        if (benchmarked) {
            s += b.working ? QStringLiteral(" %1 帧/秒@1080p").arg(qRound(b.fps1080))
                           : QStringLiteral(" 不可用");
        }
        enc << s;
    }
    parts << QStringLiteral("编码器：%1").arg(enc.isEmpty() ? QStringLiteral("无") : enc.join(QStringLiteral("；")));
    if (!benchmarked) {
        parts << QStringLiteral("（尚未测速）");
    }
    return parts.join(QStringLiteral(" · "));
}

HardwareProbe::HardwareProbe(QObject *parent)
    : QObject(parent) {
    qRegisterMetaType<HardwareInfo>();
}

QString HardwareProbe::encoderLabel(EncoderKind kind) {
    switch (kind) {
    case EncoderKind::Nvenc: return QStringLiteral("NVIDIA 显卡编码");
    case EncoderKind::Vaapi: return QStringLiteral("核显编码（VA-API）");
    case EncoderKind::X264: return QStringLiteral("CPU 软件编码");
    default: return QStringLiteral("自动");
    }
}

QString HardwareProbe::cachePath() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    return QDir(base.isEmpty() ? QDir::tempPath() : base).filePath(QStringLiteral("qshot/hardware.json"));
}

HardwareInfo HardwareProbe::detectBasic() {
    HardwareInfo info;
    info.cpuModel = cpuModelName();
    info.cpuThreads = qMax(1, QThread::idealThreadCount());
    info.gpus = detectGpus();
    const bool hasParse = gstElementExists(QStringLiteral("h264parse"));
    for (EncoderKind k : {EncoderKind::Nvenc, EncoderKind::Vaapi, EncoderKind::X264}) {
        EncoderBench b;
        b.kind = k;
        b.available = gstElementExists(elementFor(k)) && (k == EncoderKind::X264 || hasParse);
        info.encoders << b;
    }
    info.webrtcDsp = gstElementExists(QStringLiteral("webrtcdsp"));
    QStringList sig;
    sig << info.cpuModel << QString::number(info.cpuThreads) << info.gpus;
    sig << readFirstMatch(QStringLiteral("/proc/driver/nvidia/version"), QStringLiteral("NVRM version"));
    for (const EncoderBench &b : info.encoders) {
        sig << QStringLiteral("%1=%2").arg(int(b.kind)).arg(b.available);
    }
    sig << QStringLiteral("dsp=%1").arg(info.webrtcDsp);
    info.signature = QString::fromLatin1(
        QCryptographicHash::hash(sig.join(QLatin1Char('|')).toUtf8(), QCryptographicHash::Sha1).toHex());
    return info;
}

QString HardwareProbe::currentSignature(QStringList *gpusOut) {
    const HardwareInfo basic = detectBasic();
    if (gpusOut) {
        *gpusOut = basic.gpus;
    }
    return basic.signature;
}

HardwareInfo HardwareProbe::runBenchmark() {
    HardwareInfo info = detectBasic();
    const qint64 base = timePipeline(benchSource() + QStringList{QStringLiteral("!"), QStringLiteral("fakesink")});
    for (EncoderBench &b : info.encoders) {
        if (!b.available) {
            continue;
        }
        const qint64 ms = timePipeline(benchSource() + benchEncoderTail(b.kind) +
                                       QStringList{QStringLiteral("!"), QStringLiteral("fakesink")});
        b.working = ms > 0;
        if (b.working) {
            const double net = qMax<qint64>(50, ms - qMax<qint64>(0, base));
            b.fps1080 = kBenchFrames * 1000.0 / net;
        }
    }
    info.benchmarked = true;
    info.probedAt = QDateTime::currentDateTime();
    return info;
}

void HardwareProbe::saveCache(const HardwareInfo &info) {
    QJsonArray enc;
    for (const EncoderBench &b : info.encoders) {
        enc.append(QJsonObject{{QStringLiteral("kind"), int(b.kind)},
                               {QStringLiteral("available"), b.available},
                               {QStringLiteral("working"), b.working},
                               {QStringLiteral("fps1080"), b.fps1080}});
    }
    const QJsonObject obj{{QStringLiteral("signature"), info.signature},
                          {QStringLiteral("cpuModel"), info.cpuModel},
                          {QStringLiteral("cpuThreads"), info.cpuThreads},
                          {QStringLiteral("gpus"), QJsonArray::fromStringList(info.gpus)},
                          {QStringLiteral("webrtcDsp"), info.webrtcDsp},
                          {QStringLiteral("probedAt"), info.probedAt.toString(Qt::ISODate)},
                          {QStringLiteral("encoders"), enc}};
    QDir().mkpath(QFileInfo(cachePath()).absolutePath());
    QFile f(cachePath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    }
}

HardwareInfo HardwareProbe::loadCached() {
    const HardwareInfo basic = detectBasic();
    QFile f(cachePath());
    if (!f.open(QIODevice::ReadOnly)) {
        return basic;
    }
    const QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
    if (obj.value(QStringLiteral("signature")).toString() != basic.signature) {
        return basic; // 换了硬件/驱动/插件，需要重新测速
    }
    HardwareInfo info = basic;
    info.encoders.clear();
    for (const QJsonValue &v : obj.value(QStringLiteral("encoders")).toArray()) {
        const QJsonObject e = v.toObject();
        EncoderBench b;
        b.kind = EncoderKind(e.value(QStringLiteral("kind")).toInt());
        b.available = e.value(QStringLiteral("available")).toBool();
        b.working = e.value(QStringLiteral("working")).toBool();
        b.fps1080 = e.value(QStringLiteral("fps1080")).toDouble();
        info.encoders << b;
    }
    info.probedAt = QDateTime::fromString(obj.value(QStringLiteral("probedAt")).toString(), Qt::ISODate);
    info.benchmarked = !info.encoders.isEmpty();
    if (!info.benchmarked) {
        return basic;
    }
    return info;
}

QList<MicDevice> HardwareProbe::listMicrophones() {
    QList<MicDevice> out;
    QProcess p;
    p.start(QStringLiteral("pw-dump"), {});
    if (!p.waitForFinished(4000)) {
        p.kill();
        return out;
    }
    const QJsonArray objs = QJsonDocument::fromJson(p.readAllStandardOutput()).array();
    for (const QJsonValue &v : objs) {
        const QJsonObject o = v.toObject();
        if (o.value(QStringLiteral("type")).toString() != QLatin1String("PipeWire:Interface:Node")) {
            continue;
        }
        const QJsonObject props = o.value(QStringLiteral("info")).toObject().value(QStringLiteral("props")).toObject();
        if (!props.value(QStringLiteral("media.class")).toString().startsWith(QLatin1String("Audio/Source"))) {
            continue;
        }
        MicDevice d;
        d.name = props.value(QStringLiteral("node.name")).toString();
        d.description = props.value(QStringLiteral("node.description")).toString();
        if (d.description.isEmpty()) {
            d.description = props.value(QStringLiteral("node.nick")).toString();
        }
        if (d.description.isEmpty()) {
            d.description = d.name;
        }
        if (!d.name.isEmpty()) {
            out << d;
        }
    }
    return out;
}

EncodePlan HardwareProbe::plan(const HardwareInfo &info, const QSize &captureSize, int fps,
                               EncoderKind preference) {
    EncodePlan p;
    const QSize capture = evenSize(captureSize.isEmpty() ? QSize(1920, 1080) : captureSize);
    p.outputSize = capture;
    p.fps = qBound(5, fps, 60);

    auto usable = [&](EncoderKind k) {
        const EncoderBench *b = info.encoder(k);
        return b && b->available && (b->working || !info.benchmarked);
    };
    // 编码吞吐（像素/秒）。未测速时按经验保守估计
    auto capacity = [&](EncoderKind k) -> double {
        const EncoderBench *b = info.encoder(k);
        if (!b || !b->available) {
            return 0;
        }
        if (b->fps1080 > 0) {
            return b->fps1080 * kPx1080;
        }
        if (k == EncoderKind::Nvenc) {
            return 300 * kPx1080;
        }
        if (k == EncoderKind::X264) {
            return info.cpuThreads * 6.0 * kPx1080; // superfast
        }
        return 0; // 核显未测速时不自动选
    };
    auto need = [](const QSize &s, int f) { return double(s.width()) * s.height() * f; };
    auto fmt = [](const QSize &s, int f) { return QStringLiteral("%1×%2 %3 帧").arg(s.width()).arg(s.height()).arg(f); };

    QString note;
    EncoderKind pref = preference;
    if (pref != EncoderKind::Auto && !usable(pref)) {
        note = QStringLiteral("所选的%1不可用，已自动选择。").arg(encoderLabel(pref));
        pref = EncoderKind::Auto;
    }

    // 硬件编码：直接用，不降规格
    for (EncoderKind hw : {EncoderKind::Nvenc, EncoderKind::Vaapi}) {
        const bool wanted = pref == hw ||
            (pref == EncoderKind::Auto && usable(hw) && capacity(hw) >= 1.4 * need(capture, p.fps));
        if (wanted) {
            p.encoder = hw;
            p.summary = QStringLiteral("%1%2 · %3 · 几乎不占 CPU")
                            .arg(note, encoderLabel(hw), fmt(capture, p.fps));
            return p;
        }
    }

    // CPU 软件编码：最多占用约一半 CPU，先换更快的预设，再降帧率、降分辨率
    const double cap = capacity(EncoderKind::X264);
    struct Preset { const char *name; double factor; };
    const Preset presets[] = {{"veryfast", 0.6}, {"superfast", 1.0}, {"ultrafast", 1.6}};
    QList<QPair<QSize, int>> candidates;
    candidates << qMakePair(capture, p.fps);
    if (p.fps > 30) {
        candidates << qMakePair(capture, 30);
    }
    const int baseFps = qMin(p.fps, 30);
    for (int h : {1440, 1080, 720}) {
        const QSize s = scaledToHeight(capture, h);
        if (s != capture) {
            candidates << qMakePair(s, baseFps);
        }
    }
    for (const auto &c : candidates) {
        for (const Preset &pr : presets) {
            if (cap * pr.factor >= 2.0 * need(c.first, c.second)) {
                p.x264Preset = QString::fromLatin1(pr.name);
                p.outputSize = c.first;
                p.reduced = c.first != capture || c.second != p.fps;
                const int load = qBound(1, qRound(100.0 * need(c.first, c.second) / (cap * pr.factor)), 100);
                p.summary = QStringLiteral("%1CPU 软件编码（x264 %2）· %3 · 预计占用约 %4% CPU")
                                .arg(note, p.x264Preset, fmt(c.first, c.second)).arg(load);
                if (p.reduced) {
                    p.summary += QStringLiteral("（性能不足以 %1，已自动降低）").arg(fmt(capture, p.fps));
                }
                p.fps = c.second;
                return p;
            }
        }
    }
    // 实在不够：720p ultrafast 兜底
    p.x264Preset = QStringLiteral("ultrafast");
    p.outputSize = scaledToHeight(capture, 720);
    p.reduced = p.outputSize != capture || baseFps != p.fps;
    p.summary = QStringLiteral("%1CPU 软件编码（x264 ultrafast）· %2 · 电脑性能偏弱，可能会掉帧")
                    .arg(note, fmt(p.outputSize, baseFps));
    p.fps = baseFps;
    return p;
}

void HardwareProbe::startBenchmark() {
    if (m_running) {
        return;
    }
    m_running = true;
    QThread *t = QThread::create([this]() {
        const HardwareInfo info = runBenchmark();
        saveCache(info);
        QMetaObject::invokeMethod(this, [this, info]() {
            m_running = false;
            emit finished(info);
        }, Qt::QueuedConnection);
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start(QThread::LowPriority);
}

} // namespace qshot
