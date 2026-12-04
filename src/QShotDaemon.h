#pragma once

#include "AppConfig.h"
#include "CaptureOverlay.h"
#include "PinWindow.h"
#include "SettingsDialog.h"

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
    Q_SCRIPTABLE void Quit();

private:
    void setupTrayIcon();
    void updateTrayMenu();
    void executeInteractiveCapture();
    void createPinWindow(const QImage &img, const QRect &logicalRect = {});
    void closeAllPins();
    static QImage readClipboardImageReliable();

    AppConfig m_config;
    QSystemTrayIcon *m_trayIcon = nullptr;
    QPointer<CaptureOverlay> m_activeOverlay;
    QPointer<SettingsDialog> m_settingsDialog;
    QVector<QPointer<PinWindow>> m_pinWindows;
};

} // namespace qshot
