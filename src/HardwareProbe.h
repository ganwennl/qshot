#pragma once

#include <QDateTime>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QSize>
#include <QString>

namespace qshot {

// 视频编码器：硬件优先，CPU 软件编码兜底
enum class EncoderKind { Auto = 0, Nvenc = 1, Vaapi = 2, X264 = 3 };

struct EncoderBench {
    EncoderKind kind = EncoderKind::X264;
    bool available = false;  // GStreamer 元件存在
    bool working = false;    // 实测能编码
    double fps1080 = 0;      // 1080p 实测吞吐（帧/秒，0 = 未测）
};

struct MicDevice {
    QString name;         // pulsesrc device=
    QString description;  // 显示名
};

struct HardwareInfo {
    QString signature;       // 硬件/软件环境指纹，变化时重新检测
    QString cpuModel;
    int cpuThreads = 1;
    QStringList gpus;
    QList<EncoderBench> encoders;
    bool webrtcDsp = false;  // 麦克风降噪元件
    QDateTime probedAt;
    bool benchmarked = false;

    const EncoderBench *encoder(EncoderKind kind) const;
    QString describe() const;
};

// 根据硬件与录制规格得出的编码方案
struct EncodePlan {
    EncoderKind encoder = EncoderKind::X264;
    QString x264Preset = QStringLiteral("veryfast");
    QSize outputSize;   // 最终视频分辨率（可能已自动降低）
    int fps = 30;
    bool reduced = false;
    QString summary;    // 给用户看的一句话
};

class HardwareProbe : public QObject {
    Q_OBJECT
public:
    explicit HardwareProbe(QObject *parent = nullptr);

    static QString encoderLabel(EncoderKind kind);
    static QString cachePath();
    static QString currentSignature(QStringList *gpusOut = nullptr);
    static HardwareInfo loadCached();       // 无缓存或环境变化时返回 benchmarked=false 的基础信息
    static HardwareInfo detectBasic();      // 只查元件，不测速（很快）
    static HardwareInfo runBenchmark();     // 阻塞，数秒
    static void saveCache(const HardwareInfo &info);
    static QList<MicDevice> listMicrophones();

    static EncodePlan plan(const HardwareInfo &info, const QSize &captureSize, int fps,
                           EncoderKind preference);

    bool isRunning() const { return m_running; }
    void startBenchmark();  // 后台线程测速，完成后发 finished

signals:
    void finished(const qshot::HardwareInfo &info);

private:
    bool m_running = false;
};

} // namespace qshot

Q_DECLARE_METATYPE(qshot::HardwareInfo)
