#include "QShotDaemon.h"
#include "ScreenCapturer.h"

#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QScreen>
#include <QStandardPaths>
#include <QSvgRenderer>
#include <QThread>
#include <QTimer>
#include <QUrl>

namespace qshot {

namespace {

QIcon buildMultiSizeSvgIcon() {
    QSvgRenderer renderer(QStringLiteral(":/assets/qshot.svg"));
    QIcon icon;
    for (int px : {16, 22, 24, 32, 48, 64, 128, 256}) {
        QPixmap pm(px, px);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        renderer.render(&p, QRectF(0, 0, px, px));
        icon.addPixmap(pm);
    }
    return icon;
}

} // namespace

QShotDaemon::QShotDaemon(QObject *parent)
    : QObject(parent), m_config(AppConfig::load()) {
    // Ensure config file & GNOME shortcut integration exist on first daemon launch
    if (!QFile::exists(AppConfig::configFilePath())) {
        m_config.save();
        m_config.applyDesktopIntegration();
    }
    ScreenCapturer::ensurePortalScreenshotPermission();

    m_recorder = new ScreenRecorder(this);
    connect(m_recorder, &ScreenRecorder::stateChanged, this, &QShotDaemon::onRecorderStateChanged);
    connect(m_recorder, &ScreenRecorder::countdownStarted, this, [](int seconds) {
        QScreen *scr = QGuiApplication::screenAt(QCursor::pos());
        auto *overlay = new CountdownOverlay(scr, seconds);
        overlay->showFullScreen();
    });
    connect(m_recorder, &ScreenRecorder::finished, this, [this](const QString &path) {
        m_lastVideoPath = path;
        if (m_trayIcon) {
            m_trayIcon->showMessage(QStringLiteral("录屏已保存"),
                                    QStringLiteral("%1\n点击此通知打开所在文件夹").arg(path),
                                    QSystemTrayIcon::Information, 5000);
        }
    });
    connect(m_recorder, &ScreenRecorder::failed, this, [this](const QString &msg) {
        if (m_trayIcon) {
            m_trayIcon->showMessage(QStringLiteral("录屏出错"), msg, QSystemTrayIcon::Warning, 8000);
        }
    });
    connect(m_recorder, &ScreenRecorder::notice, this, [this](const QString &msg) {
        if (m_trayIcon) {
            m_trayIcon->showMessage(QStringLiteral("录屏提示"), msg, QSystemTrayIcon::Information, 6000);
        }
    });

    // 硬件检测：先读缓存（后台线程），没测过速就在空闲时测一次
    m_hwProbe = new HardwareProbe(this);
    connect(m_hwProbe, &HardwareProbe::finished, this, [this](const HardwareInfo &info) {
        m_hwInfo = info;
        if (m_recordDialog) {
            m_recordDialog->setHardwareInfo(info, false);
        }
    });
    {
        QThread *loader = QThread::create([this]() {
            const HardwareInfo info = HardwareProbe::loadCached();
            QMetaObject::invokeMethod(this, [this, info]() {
                if (m_hwInfo.benchmarked) {
                    return;
                }
                m_hwInfo = info;
                if (m_recordDialog) {
                    m_recordDialog->setHardwareInfo(info, m_hwProbe->isRunning());
                }
                if (!info.benchmarked) {
                    QTimer::singleShot(90000, this, [this]() {
                        if (!m_hwInfo.benchmarked && !m_recorder->isActive()) {
                            m_hwProbe->startBenchmark();
                        }
                    });
                }
            }, Qt::QueuedConnection);
        });
        connect(loader, &QThread::finished, loader, &QObject::deleteLater);
        loader->start(QThread::LowPriority);
    }

    m_trayTooltipTimer = new QTimer(this);
    m_trayTooltipTimer->setInterval(1000);
    connect(m_trayTooltipTimer, &QTimer::timeout, this, [this]() {
        if (m_trayIcon && m_recorder->isActive()) {
            m_trayIcon->setToolTip(QStringLiteral("QShot 录屏中 %1%2")
                                       .arg(formatDuration(m_recorder->elapsedMs()),
                                            m_recorder->state() == ScreenRecorder::State::Paused
                                                ? QStringLiteral("（已暂停）") : QString()));
        }
    });

    setupTrayIcon();
}

QShotDaemon::~QShotDaemon() {
    closeAllPins();
    if (m_activeOverlay) {
        m_activeOverlay->close();
    }
}

bool QShotDaemon::registerDBusService() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return false;
    }
    if (!bus.registerService(QLatin1String(kDBusService))) {
        return false;
    }
    return bus.registerObject(QLatin1String(kDBusPath),
                              this,
                              QDBusConnection::ExportScriptableSlots);
}

void QShotDaemon::setupTrayIcon() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        return;
    }
    const QIcon fallback = buildMultiSizeSvgIcon();
    const QIcon trayIcon = QIcon::fromTheme(QStringLiteral("qshot"), fallback);
    m_normalTrayIcon = trayIcon.isNull() ? fallback : trayIcon;
    m_trayIcon = new QSystemTrayIcon(m_normalTrayIcon, this);
    m_trayIcon->setToolTip(QStringLiteral("QShot 轻截 — 截图 (%1)").arg(
        m_config.captureShortcut.isEmpty() ? QStringLiteral("点击截图") : m_config.captureShortcut));

    connect(m_trayIcon, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    if (m_recorder && m_recorder->isActive()) {
                        showControlBar();
                    } else {
                        TriggerCapture(0);
                    }
                }
            });
    connect(m_trayIcon, &QSystemTrayIcon::messageClicked, this, [this]() {
        if (!m_lastVideoPath.isEmpty() && QFileInfo::exists(m_lastVideoPath)) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_lastVideoPath).absolutePath()));
        }
    });

    updateTrayMenu();
    m_trayIcon->show();
}

void QShotDaemon::updateTrayMenu() {
    if (!m_trayIcon) return;

    auto *menu = new QMenu();
    const QString capHint = m_config.captureShortcut.isEmpty()
        ? QString()
        : QStringLiteral(" (%1)").arg(m_config.captureShortcut);
    const QString pinHint = m_config.pinShortcut.isEmpty()
        ? QString()
        : QStringLiteral(" (%1)").arg(m_config.pinShortcut);

    auto *actCap = menu->addAction(QStringLiteral("区域截图%1").arg(capHint));
    connect(actCap, &QAction::triggered, this, [this]() { TriggerCapture(0); });

    auto *actDelay = menu->addAction(QStringLiteral("延时 3 秒截图（截取菜单/弹窗）"));
    connect(actDelay, &QAction::triggered, this, [this]() { TriggerCapture(3000); });

    auto *actFull = menu->addAction(QStringLiteral("全屏快存并复制"));
    connect(actFull, &QAction::triggered, this, [this]() { TriggerFullCapture(); });

    auto *actPin = menu->addAction(QStringLiteral("剪贴板贴图%1").arg(pinHint));
    connect(actPin, &QAction::triggered, this, &QShotDaemon::TriggerPinClipboard);

    menu->addSeparator();

    const QString recHint = m_config.recordShortcut.isEmpty()
        ? QString() : QStringLiteral(" (%1)").arg(m_config.recordShortcut);
    const QString recPauseHint = m_config.recordPauseShortcut.isEmpty()
        ? QString() : QStringLiteral(" (%1)").arg(m_config.recordPauseShortcut);
    const ScreenRecorder::State recState = m_recorder ? m_recorder->state() : ScreenRecorder::State::Idle;
    if (recState == ScreenRecorder::State::Recording || recState == ScreenRecorder::State::Paused) {
        auto *actPause = menu->addAction((recState == ScreenRecorder::State::Paused
                                              ? QStringLiteral("继续录制%1") : QStringLiteral("暂停录制%1"))
                                             .arg(recPauseHint));
        connect(actPause, &QAction::triggered, this, &QShotDaemon::TogglePauseRecording);
        auto *actStop = menu->addAction(QStringLiteral("停止录制并保存%1").arg(recHint));
        connect(actStop, &QAction::triggered, this, &QShotDaemon::StopRecording);
        auto *actDiscard = menu->addAction(QStringLiteral("放弃本次录制"));
        connect(actDiscard, &QAction::triggered, this, [this]() { m_recorder->discard(); });
        auto *actBar = menu->addAction(QStringLiteral("显示录制控制条"));
        connect(actBar, &QAction::triggered, this, &QShotDaemon::showControlBar);
    } else if (recState == ScreenRecorder::State::Finalizing) {
        menu->addAction(QStringLiteral("正在保存录像..."))->setEnabled(false);
    } else if (recState == ScreenRecorder::State::Starting) {
        auto *actCancel = menu->addAction(QStringLiteral("取消录屏"));
        connect(actCancel, &QAction::triggered, this, [this]() { m_recorder->discard(); });
    } else {
        auto *actRec = menu->addAction(QStringLiteral("录屏...%1").arg(recHint));
        connect(actRec, &QAction::triggered, this, &QShotDaemon::OpenRecorder);
    }
    auto *actVideoDir = menu->addAction(QStringLiteral("打开录像保存目录"));
    connect(actVideoDir, &QAction::triggered, this, [this]() {
        const QString dir = m_config.recorder.videoDirectory.isEmpty()
            ? RecorderSettings::defaultVideoDirectory() : m_config.recorder.videoDirectory;
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });

    menu->addSeparator();

    auto *actDir = menu->addAction(QStringLiteral("打开截图保存目录"));
    connect(actDir, &QAction::triggered, this, [this]() {
        const QString dir = m_config.saveDirectory.isEmpty()
            ? AppConfig::defaultSaveDirectory()
            : m_config.saveDirectory;
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });

    auto *actSettings = menu->addAction(QStringLiteral("快捷键与偏好设置..."));
    connect(actSettings, &QAction::triggered, this, &QShotDaemon::OpenSettings);

    menu->addSeparator();

    auto *actQuit = menu->addAction(QStringLiteral("退出 QShot"));
    connect(actQuit, &QAction::triggered, this, &QShotDaemon::Quit);

    QMenu *oldMenu = m_trayIcon->contextMenu();
    m_trayIcon->setContextMenu(menu);
    if (oldMenu) {
        oldMenu->deleteLater();
    }
    if (!m_recorder || !m_recorder->isActive()) {
        m_trayIcon->setToolTip(QStringLiteral("QShot 轻截 — 区域截图%1").arg(capHint));
    }
}

void QShotDaemon::TriggerCapture(int delayMs, const QString &activationId) {
    if (!activationId.isEmpty()) {
        qputenv("XDG_ACTIVATION_TOKEN", activationId.toUtf8());
    }
    if (m_activeOverlay) {
        m_activeOverlay->raise();
        m_activeOverlay->activateWindow();
        return;
    }
    if (delayMs > 0) {
        QTimer::singleShot(delayMs, this, &QShotDaemon::executeInteractiveCapture);
    } else {
        executeInteractiveCapture();
    }
}

void QShotDaemon::executeInteractiveCapture() {
    if (m_activeOverlay) {
        return;
    }

    ScreenCapturer capturer;
    const CapturedDesktop desktop = capturer.captureAll(m_config.smartWindowSnap);
    if (desktop.image.isNull()) {
        if (m_trayIcon) {
            m_trayIcon->showMessage(QStringLiteral("QShot 截图失败"),
                                    QStringLiteral("系统截图门户拒绝了请求，请在 设置→隐私→截图 中允许 QShot 后重试"),
                                    QSystemTrayIcon::Warning, 2500);
        }
        return;
    }

    QScreen *targetScreen = QGuiApplication::screenAt(QCursor::pos());
    if (!targetScreen) {
        targetScreen = QGuiApplication::primaryScreen();
    }

    m_activeOverlay = new CaptureOverlay(desktop, m_config, targetScreen);

    connect(m_activeOverlay, &CaptureOverlay::configStyleChanged, this,
            [this](const QColor &color, int sizePreset) {
                m_config.defaultColor = color;
                m_config.sizePreset = sizePreset;
                m_config.save();
            });

    connect(m_activeOverlay, &CaptureOverlay::pinRequested, this,
            [this](const QImage &img, const QRect &globalLogical) {
                createPinWindow(img, globalLogical);
            });

    m_activeOverlay->showFullScreen();
    m_activeOverlay->raise();
    m_activeOverlay->activateWindow();
}

void QShotDaemon::TriggerFullCapture(const QString &outputPath) {
    ScreenCapturer capturer;
    const CapturedDesktop desktop = capturer.captureAll(false);
    if (desktop.image.isNull()) {
        return;
    }

    QString target = outputPath.trimmed();
    if (target.isEmpty()) {
        const QString dir = m_config.saveDirectory.isEmpty()
            ? AppConfig::defaultSaveDirectory()
            : m_config.saveDirectory;
        QDir().mkpath(dir);
        target = QDir(dir).filePath(
            QStringLiteral("QShot_Full_%1.png")
                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
    } else {
        QDir().mkpath(QFileInfo(target).absolutePath());
    }

    QImage clean = desktop.image;
    clean.setDevicePixelRatio(1.0);
    clean.save(target);
    CaptureOverlay::copyImageToSystemClipboard(clean);

    if (m_trayIcon) {
        m_trayIcon->showMessage(QStringLiteral("QShot 全屏截图已完成"),
                                QStringLiteral("已复制到剪贴板并保存至 %1").arg(target),
                                QSystemTrayIcon::Information, 2200);
    }
}

QImage QShotDaemon::readClipboardImageReliable() {
    if (QClipboard *cb = QGuiApplication::clipboard()) {
        const QImage img = cb->image(QClipboard::Clipboard);
        if (!img.isNull()) {
            return img;
        }
    }

    // Wayland unfocused fallback using wl-paste
    const QString wlPasteBin = QStandardPaths::findExecutable(QStringLiteral("wl-paste"));
    if (!wlPasteBin.isEmpty() && !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
        QProcess proc;
        proc.start(wlPasteBin, {QStringLiteral("--no-newline"), QStringLiteral("--type"), QStringLiteral("image/png")});
        if (proc.waitForFinished(1200) && proc.exitCode() == 0) {
            const QByteArray raw = proc.readAllStandardOutput();
            QImage decoded = QImage::fromData(raw);
            if (!decoded.isNull()) {
                return decoded;
            }
        }
    }
    return {};
}

void QShotDaemon::TriggerPinClipboard() {
    const QImage img = readClipboardImageReliable();
    if (img.isNull()) {
        if (m_trayIcon) {
            m_trayIcon->showMessage(QStringLiteral("QShot 贴图提示"),
                                    QStringLiteral("当前剪贴板中没有可贴图的图片，请先截图或复制图片"),
                                    QSystemTrayIcon::Information, 2000);
        }
        return;
    }
    createPinWindow(img);
}

void QShotDaemon::createPinWindow(const QImage &img, const QRect &logicalRect) {
    auto *pin = new PinWindow(img, logicalRect, m_config.saveDirectory);
    connect(pin, &PinWindow::closeAllPinsRequested, this, &QShotDaemon::closeAllPins);
    m_pinWindows.append(pin);

    if (logicalRect.isEmpty()) {
        if (QScreen *scr = QGuiApplication::primaryScreen()) {
            const QRect sg = scr->availableGeometry();
            pin->move(sg.center() - QPoint(pin->width() / 2, pin->height() / 2));
        }
    }
    pin->show();
    pin->raise();
    pin->activateWindow();
}

void QShotDaemon::closeAllPins() {
    for (QPointer<PinWindow> &pw : m_pinWindows) {
        if (pw) {
            pw->close();
        }
    }
    m_pinWindows.clear();
}

void QShotDaemon::OpenSettings() {
    if (m_settingsDialog) {
        m_settingsDialog->raise();
        m_settingsDialog->activateWindow();
        return;
    }
    m_settingsDialog = new SettingsDialog(m_config);
    m_settingsDialog->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(m_settingsDialog, &SettingsDialog::configSaved, this, [this](const AppConfig &updated) {
        m_config = updated;
        updateTrayMenu();
    });
    m_settingsDialog->show();
    m_settingsDialog->raise();
    m_settingsDialog->activateWindow();
}

void QShotDaemon::OpenRecorder() {
    if (m_recorder->isActive()) {
        showControlBar();
        return;
    }
    if (m_recordDialog) {
        m_recordDialog->raise();
        m_recordDialog->activateWindow();
        return;
    }
    if (m_hwInfo.encoders.isEmpty()) {
        m_hwInfo = HardwareProbe::detectBasic();
    }
    if (!m_hwInfo.benchmarked && !m_hwProbe->isRunning()) {
        m_hwProbe->startBenchmark();
    }
    m_recordDialog = new RecordDialog(m_config.recorder, m_config.recordShortcut, m_config.recordPauseShortcut,
                                      m_hwInfo, m_hwProbe->isRunning());
    m_recordDialog->setAttribute(Qt::WA_DeleteOnClose, true);
    connect(m_recordDialog, &RecordDialog::reprobeRequested, this, [this]() {
        if (!m_hwProbe->isRunning()) {
            m_hwProbe->startBenchmark();
        }
        if (m_recordDialog) {
            m_recordDialog->setHardwareInfo(m_hwInfo, true);
        }
    });
    connect(m_recordDialog, &RecordDialog::startRequested, this, [this](const RecorderSettings &s) {
        m_config.recorder = s;
        m_config.save();
        if (!s.regionMode) {
            // 等设置窗口关闭、画面刷新后再开始
            QTimer::singleShot(250, this, [this, s]() { beginRecording(s, QRect()); });
            return;
        }
        QTimer::singleShot(250, this, [this, s]() {
            QScreen *scr = QGuiApplication::screenAt(QCursor::pos());
            if (!scr) {
                scr = QGuiApplication::primaryScreen();
            }
            m_regionSelector = new RegionSelector(scr, s.lastRegion);
            connect(m_regionSelector, &RegionSelector::regionSelected, this, [this, s](const QRect &region) {
                RecorderSettings updated = s;
                updated.lastRegion = region;
                m_config.recorder.lastRegion = region;
                m_config.save();
                QTimer::singleShot(150, this, [this, updated, region]() { beginRecording(updated, region); });
            });
            m_regionSelector->showFullScreen();
            m_regionSelector->raise();
            m_regionSelector->activateWindow();
        });
    });
    m_recordDialog->show();
    m_recordDialog->raise();
    m_recordDialog->activateWindow();
}

void QShotDaemon::beginRecording(const RecorderSettings &settings, const QRect &regionGlobal) {
    RecordJob job;
    job.settings = settings;
    job.regionLogical = regionGlobal;
    if (m_hwInfo.encoders.isEmpty()) {
        m_hwInfo = HardwareProbe::loadCached();
    }
    job.hardware = m_hwInfo;
    if (!m_recorder->start(job)) {
        if (m_trayIcon) {
            m_trayIcon->showMessage(QStringLiteral("录屏"), QStringLiteral("已有录制在进行中"),
                                    QSystemTrayIcon::Information, 2000);
        }
    }
}

void QShotDaemon::ToggleRecording() {
    switch (m_recorder->state()) {
    case ScreenRecorder::State::Idle:
        OpenRecorder();
        break;
    case ScreenRecorder::State::Starting:
        m_recorder->discard();
        break;
    case ScreenRecorder::State::Recording:
    case ScreenRecorder::State::Paused:
        m_recorder->stop();
        break;
    case ScreenRecorder::State::Finalizing:
        break;
    }
}

void QShotDaemon::TogglePauseRecording() {
    m_recorder->togglePause();
}

void QShotDaemon::StopRecording() {
    m_recorder->stop();
}

void QShotDaemon::showControlBar() {
    if (!m_recorder->isActive() || m_recorder->state() == ScreenRecorder::State::Starting ||
        m_recorder->state() == ScreenRecorder::State::Finalizing) {
        return;
    }
    if (!m_controlBar) {
        m_controlBar = new RecordControlBar([this]() { return m_recorder->elapsedMs(); });
        m_controlBar->setAttribute(Qt::WA_DeleteOnClose, true);
        connect(m_controlBar, &RecordControlBar::pauseToggled, this, &QShotDaemon::TogglePauseRecording);
        connect(m_controlBar, &RecordControlBar::stopClicked, this, &QShotDaemon::StopRecording);
        connect(m_controlBar, &RecordControlBar::discardClicked, this, [this]() { m_recorder->discard(); });
    }
    m_controlBar->setPaused(m_recorder->state() == ScreenRecorder::State::Paused);
    m_controlBar->show();
    m_controlBar->raise();
}

void QShotDaemon::onRecorderStateChanged(ScreenRecorder::State state) {
    const bool active = state == ScreenRecorder::State::Recording || state == ScreenRecorder::State::Paused;
    if (active) {
        if (m_controlBar) {
            m_controlBar->setPaused(state == ScreenRecorder::State::Paused);
        } else if (m_config.recorder.showControlBar) {
            showControlBar();
        }
        m_trayTooltipTimer->start();
    } else {
        m_trayTooltipTimer->stop();
        if (m_controlBar && state != ScreenRecorder::State::Starting) {
            m_controlBar->close();
        }
    }
    updateTrayIconForRecording();
    updateTrayMenu();
    if (m_trayIcon && state == ScreenRecorder::State::Finalizing) {
        m_trayIcon->setToolTip(QStringLiteral("QShot 正在保存录像..."));
    }
}

void QShotDaemon::updateTrayIconForRecording() {
    if (!m_trayIcon) {
        return;
    }
    const ScreenRecorder::State st = m_recorder->state();
    if (st != ScreenRecorder::State::Recording && st != ScreenRecorder::State::Paused) {
        m_trayIcon->setIcon(m_normalTrayIcon);
        return;
    }
    QIcon icon;
    for (int px : {16, 22, 24, 32, 48, 64}) {
        QPixmap pm = m_normalTrayIcon.pixmap(px, px);
        if (pm.isNull()) {
            pm = QPixmap(px, px);
            pm.fill(Qt::transparent);
        }
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal d = px * 0.5;
        const QRectF dot(px - d, px - d, d, d);
        p.setPen(QPen(Qt::white, qMax(1.0, px / 16.0)));
        p.setBrush(st == ScreenRecorder::State::Paused ? QColor(0xF5, 0x9E, 0x0B) : QColor(0xEF, 0x44, 0x44));
        p.drawEllipse(dot.adjusted(0.5, 0.5, -0.5, -0.5));
        p.end();
        icon.addPixmap(pm);
    }
    m_trayIcon->setIcon(icon);
}

void QShotDaemon::Quit() {
    if (m_recorder && m_recorder->isActive()) {
        m_recorder->stop();
        // 等待保存完成后再退出
        connect(m_recorder, &ScreenRecorder::stateChanged, this, [](ScreenRecorder::State st) {
            if (st == ScreenRecorder::State::Idle) {
                QCoreApplication::quit();
            }
        });
        return;
    }
    closeAllPins();
    if (m_activeOverlay) {
        m_activeOverlay->close();
    }
    QCoreApplication::quit();
}

} // namespace qshot
