#pragma once

#include "AppConfig.h"

#include <QDBusUnixFileDescriptor>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QRect>
#include <QSize>
#include <QStringList>
#include <QVariantMap>
#include <functional>

namespace qshot {

// 一次录制任务
struct RecordJob {
    RecorderSettings settings;
    QRect regionLogical;     // 空 = 录整个屏幕；否则为全局逻辑坐标
    QString outputPath;      // 最终 MP4 路径

    // 仅测试用：非空时跳过系统门户，直接使用给定的 GStreamer 源元件（及其画面尺寸）
    QStringList testVideoSource;
    QSize testVideoSize;
    QStringList testAudioSource;
};

// 生成一段录制所用的 gst-launch-1.0 参数（每个元素一个 argv，值内空格无需转义）
struct PipelineRequest {
    QStringList videoSource;   // 例如 {"pipewiresrc", "fd=5", "path=42", ...}
    QSize sourceSize;          // 源画面物理像素尺寸
    QRect cropPhysical;        // 空 = 不裁剪
    RecorderSettings settings;
    QStringList audioOverride; // 非空时替代 pulsesrc（测试用）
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

    bool start(const RecordJob &job);
    void pause();
    void resume();
    void togglePause();
    void stop();     // 停止并保存
    void discard();  // 放弃本次录制

    State state() const { return m_state; }
    bool isActive() const { return m_state != State::Idle; }
    qint64 elapsedMs() const;
    QString outputPath() const { return m_job.outputPath; }

signals:
    void stateChanged(qshot::ScreenRecorder::State state);
    void finished(const QString &path);
    void failed(const QString &message);
    void cancelled();
    void countdownStarted(int seconds);

private slots:
    void onPortalSessionClosed(const QVariantMap &details);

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
    void closePortalSession();
    void failWith(const QString &message);
    void cleanupTemp();
    QSize resolveSourceSize() const;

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
    bool m_finalizeAfterSegment = false;
    bool m_discarding = false;
    QString m_pendingError;
    qint64 m_accumulatedMs = 0;
    QElapsedTimer m_runTimer;
};

} // namespace qshot
