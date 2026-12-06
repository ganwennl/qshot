#pragma once

#include "AppConfig.h"
#include "HardwareProbe.h"

#include <QDBusUnixFileDescriptor>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QRect>
#include <QSize>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <functional>

namespace qshot {

// 一次录制任务
struct RecordJob {
    RecorderSettings settings;
    QRect regionLogical;     // 空 = 录整个屏幕；否则为全局逻辑坐标
    QString outputPath;      // 最终 MP4 路径
    HardwareInfo hardware;   // 硬件检测结果，用于自动选择编码器和规格

    // 仅测试用：非空时跳过系统门户，直接使用给定的 GStreamer 源元件（及其画面尺寸）
    QStringList testVideoSource;
    QSize testVideoSize;
    QStringList testAudioSource;  // 替代“电脑声音”
    QStringList testMicSource;    // 替代麦克风
};

// 生成一段录制所用的 gst-launch-1.0 参数（每个元素一个 argv，值内空格无需转义）
struct PipelineRequest {
    QStringList videoSource;   // 例如 {"pipewiresrc", "fd=5", "path=42", ...}
    QSize sourceSize;          // 源画面物理像素尺寸
    QRect cropPhysical;        // 空 = 不裁剪
    RecorderSettings settings;
    EncodePlan plan;           // outputSize 为空时按采集尺寸、x264 编码
    bool webrtcDsp = true;     // 有降噪元件
    bool losslessAudio = false; // 分段内声音存无损 FLAC，留给保存时统一响度后再编码一次 AAC
    QStringList systemAudioOverride; // 非空时替代电脑声音 pulsesrc（测试用）
    QStringList micOverride;         // 非空时替代麦克风 pulsesrc（测试用）
    QString segmentPath;
};

class ScreenRecorder : public QObject {
    Q_OBJECT
public:
    enum class State { Idle, Starting, Recording, Paused, Finalizing };
    Q_ENUM(State)

    explicit ScreenRecorder(QObject *parent = nullptr);
    ~ScreenRecorder() override;

    static QStringList buildPipelineArgs(const PipelineRequest &req, QSize *outputSize = nullptr);
    static QRect alignCropRect(const QRect &crop, const QSize &bounds);
    static QString sanitizeOverlayText(const QString &text);
    static QString restoreTokenPath();
    static int watermarkMaxFontPx(const QString &text, bool withTime, int frameWidth);
    static QString uniqueOutputPath(const QString &dir, const QDateTime &when);
    static qint64 freeBytes(const QString &path);
    // 是否在保存时做响度统一（只在录了麦克风且开启“人声增强”时）
    static bool wantsLoudnessPass(const RecorderSettings &s);
    // 从 ffmpeg loudnorm 的输出里取实测响度（LUFS）；取不到或是静音时返回 false
    static bool parseMeasuredLoudness(const QByteArray &ffmpegLog, double *lufs);
    // 把实测响度拉到 YouTube 的 -14 LUFS 所需的增益（dB），限制在安全范围内
    static double loudnessGainDb(double measuredLufs);
    // 源头限帧：让系统最多按这个帧率送画面，避免高刷屏把多余的帧送进来再丢
    static int sourceMaxFramerate(int targetFps);

    bool start(const RecordJob &job);
    void pause();
    void resume();
    void togglePause();
    void stop();     // 停止并保存
    void discard();  // 放弃本次录制

    State state() const { return m_state; }
    bool isActive() const { return m_state != State::Idle; }
    qint64 elapsedMs() const;
    EncodePlan plan() const { return m_plan; }
    QString outputPath() const { return m_job.outputPath; }

signals:
    void stateChanged(qshot::ScreenRecorder::State state);
    void finished(const QString &path);
    void failed(const QString &message);
    void cancelled();
    void countdownStarted(int seconds);
    void notice(const QString &message);   // 非致命提示（如自动改用 CPU 编码）

private slots:
    void onPortalSessionClosed(const QVariantMap &details);
    void checkDiskSpace();

private:
    void setState(State s);
    void portalRequest(const QString &method, const QList<QVariant> &leadingArgs,
                       QVariantMap options,
                       std::function<void(uint, const QVariantMap &)> onResponse);
    void onSessionCreated(uint code, const QVariantMap &results);
    void onSourcesSelected(uint code, const QVariantMap &results);
    void onStarted(uint code, const QVariantMap &results);
    void startSegment();
    void stopSegment();
    void onSegmentFinished(QProcess *proc, int exitCode, QProcess::ExitStatus status);
    void finalize();
    void runConcat();
    void runMux(double gainDb, bool reencodeAudio);
    QString writeSegmentList();
    void closePortalSession();
    void failWith(const QString &message);
    void cleanupTemp();
    QSize resolveSourceSize() const;
    void preparePlan();
    bool prepareAudio(QString *error);

    State m_state = State::Idle;
    RecordJob m_job;
    QString m_tempDir;
    QString m_sessionHandle;
    quint32 m_nodeId = 0;
    QRect m_streamLogical;
    QSize m_sourceSize;
    QRect m_cropPhysical;
    QStringList m_segments;
    QPointer<QProcess> m_segmentProc;
    QDBusUnixFileDescriptor m_segmentFd;
    QByteArray m_segmentLog;
    int m_segmentCounter = 0;
    EncodePlan m_plan;
    QElapsedTimer m_segmentWallTimer;
    QTimer *m_diskTimer = nullptr;
    bool m_finalizeAfterSegment = false;
    bool m_discarding = false;
    QString m_pendingError;
    qint64 m_accumulatedMs = 0;
    QElapsedTimer m_runTimer;
};

} // namespace qshot
