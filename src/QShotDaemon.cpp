#include "QShotDaemon.h"
#include "ScreenCapturer.h"

#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QScreen>
#include <QStandardPaths>
#include <QSvgRenderer>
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
    m_trayIcon = new QSystemTrayIcon(trayIcon.isNull() ? fallback : trayIcon, this);
    m_trayIcon->setToolTip(QStringLiteral("QShot 轻截 — 截图 (%1)").arg(
        m_config.captureShortcut.isEmpty() ? QStringLiteral("点击截图") : m_config.captureShortcut));

    connect(m_trayIcon, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    TriggerCapture(0);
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
    m_trayIcon->setToolTip(QStringLiteral("QShot 轻截 — 区域截图%1").arg(capHint));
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

void QShotDaemon::Quit() {
    closeAllPins();
    if (m_activeOverlay) {
        m_activeOverlay->close();
    }
    QCoreApplication::quit();
}

} // namespace qshot
