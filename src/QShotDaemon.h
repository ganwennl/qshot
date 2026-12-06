#pragma once

#include "AppConfig.h"
#include "CaptureOverlay.h"
#include "PinWindow.h"
#include "RecordWidgets.h"
#include "ScreenRecorder.h"
#include "SettingsDialog.h"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QSystemTrayIcon>
#include <QVector>

namespace qshot {

class QShotDaemon : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "com.ganwen.QShot")

public:
    explicit QShotDaemon(QObject *parent = nullptr);
    ~QShotDaemon() override;

    static constexpr const char *kDBusService = "com.ganwen.QShot";
    static constexpr const char *kDBusPath = "/com/ganwen/QShot";

    bool registerDBusService();

public slots:
    Q_SCRIPTABLE void TriggerCapture(int delayMs = 0, const QString &activationId = QString());
    Q_SCRIPTABLE void TriggerFullCapture(const QString &outputPath = QString());
    Q_SCRIPTABLE void TriggerPinClipboard();
    Q_SCRIPTABLE void OpenSettings();
    Q_SCRIPTABLE void OpenRecorder();
    Q_SCRIPTABLE void ToggleRecording();
    Q_SCRIPTABLE void TogglePauseRecording();
    Q_SCRIPTABLE void StopRecording();
    Q_SCRIPTABLE void Quit();

private:
    void setupTrayIcon();
    void updateTrayMenu();
    void executeInteractiveCapture();
    void createPinWindow(const QImage &img, const QRect &logicalRect = {});
    void closeAllPins();
    static QImage readClipboardImageReliable();
    void beginRecording(const RecorderSettings &settings, const QRect &regionGlobal);
    void onRecorderStateChanged(ScreenRecorder::State state);
    void showControlBar();
    void updateTrayIconForRecording();
    bool confirmDiscard();
    void checkShortcutGrabs(const QDateTime &since);

    AppConfig m_config;
    QSystemTrayIcon *m_trayIcon = nullptr;
    QPointer<CaptureOverlay> m_activeOverlay;
    QPointer<SettingsDialog> m_settingsDialog;
    QVector<QPointer<PinWindow>> m_pinWindows;
    ScreenRecorder *m_recorder = nullptr;
    QPointer<RecordDialog> m_recordDialog;
    QPointer<RegionSelector> m_regionSelector;
    QPointer<RecordControlBar> m_controlBar;
    QIcon m_normalTrayIcon;
    QString m_lastVideoPath;
    QTimer *m_trayTooltipTimer = nullptr;
    HardwareProbe *m_hwProbe = nullptr;
    HardwareInfo m_hwInfo;
    QTimer *m_blinkTimer = nullptr;
    bool m_blinkOn = true;
    QDeadlineTimer m_countdownDeadline{QDeadlineTimer::Forever};
    QElapsedTimer m_lastRecordToggle;
    QElapsedTimer m_lastPauseToggle;
};

} // namespace qshot
