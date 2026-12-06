#include "ScreenCapturer.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRandomGenerator>
#include <QScreen>
#include <QTimer>
#include <QUrl>

namespace qshot {

ScreenCapturer::ScreenCapturer(QObject *parent)
    : QObject(parent) {}

void ScreenCapturer::ensurePortalScreenshotPermission() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    QDBusInterface store(QStringLiteral("org.freedesktop.impl.portal.PermissionStore"),
                         QStringLiteral("/org/freedesktop/impl/portal/PermissionStore"),
                         QStringLiteral("org.freedesktop.impl.portal.PermissionStore"),
                         bus);
    if (!store.isValid()) {
        return;
    }
    const QString table = QStringLiteral("screenshot");
    for (const QString &appId : {QStringLiteral("qshot"), QString()}) {
        const QDBusReply<QStringList> current =
            store.call(QStringLiteral("GetPermission"), table, table, appId);
        if (current.isValid() && !current.value().isEmpty()) {
            continue; // 已有 yes/no，尊重现有选择
        }
        store.call(QStringLiteral("SetPermission"), table, true, table, appId,
                   QStringList{QStringLiteral("yes")});
    }
}

CapturedDesktop ScreenCapturer::captureAll(bool includeWindows) {
    CapturedDesktop out;

    const QList<QScreen *> screens = QGuiApplication::screens();
    QRect virtualGeo;
    for (QScreen *scr : screens) {
        virtualGeo = virtualGeo.united(scr->geometry());
    }
    if (virtualGeo.isEmpty() && QGuiApplication::primaryScreen()) {
        virtualGeo = QGuiApplication::primaryScreen()->geometry();
    }
    out.virtualGeometry = virtualGeo;

    if (includeWindows) {
        out.windows = queryVisibleWindows();
    }

    out.image = captureViaPortal();
    if (out.image.isNull()) {
        out.image = captureViaScreenGrab(virtualGeo);
    }
    if (!out.image.isNull() && out.image.format() != QImage::Format_ARGB32_Premultiplied &&
        out.image.format() != QImage::Format_RGB32 &&
        out.image.format() != QImage::Format_ARGB32) {
        out.image = out.image.convertToFormat(QImage::Format_ARGB32);
    }
    return out;
}

QImage ScreenCapturer::captureViaPortal() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return {};
    }

    m_portalFinished = false;
    m_portalCode = 2;
    m_portalUri.clear();

    const QString handleToken = QStringLiteral("qshot_%1")
                                    .arg(QRandomGenerator::global()->generate64(), 0, 16);

    QString senderToken = bus.baseService();
    if (senderToken.startsWith(QLatin1Char(':'))) {
        senderToken.remove(0, 1);
    }
    senderToken.replace(QLatin1Char('.'), QLatin1Char('_'));

    const QString expectedRequestPath =
        QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
            .arg(senderToken, handleToken);

    // Connect BEFORE invoking Screenshot to avoid missing immediate portal responses.
    bus.connect(QStringLiteral("org.freedesktop.portal.Desktop"),
                expectedRequestPath,
                QStringLiteral("org.freedesktop.portal.Request"),
                QStringLiteral("Response"),
                this,
                SLOT(onPortalResponse(uint,QVariantMap)));

    QVariantMap options;
    options.insert(QStringLiteral("interactive"), false);
    options.insert(QStringLiteral("modal"), false);
    options.insert(QStringLiteral("handle_token"), handleToken);

    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.Screenshot"),
        QStringLiteral("Screenshot"));
    msg << QString() << options;

    const QDBusMessage reply = bus.call(msg, QDBus::Block, 1500);
    QString actualPath = expectedRequestPath;
    if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()) {
        const QDBusObjectPath objPath = reply.arguments().first().value<QDBusObjectPath>();
        if (!objPath.path().isEmpty() && objPath.path() != expectedRequestPath) {
            actualPath = objPath.path();
            bus.connect(QStringLiteral("org.freedesktop.portal.Desktop"),
                        actualPath,
                        QStringLiteral("org.freedesktop.portal.Request"),
                        QStringLiteral("Response"),
                        this,
                        SLOT(onPortalResponse(uint,QVariantMap)));
        }
    } else if (reply.type() == QDBusMessage::ErrorMessage) {
        bus.disconnect(QStringLiteral("org.freedesktop.portal.Desktop"),
                       expectedRequestPath,
                       QStringLiteral("org.freedesktop.portal.Request"),
                       QStringLiteral("Response"),
                       this,
                       SLOT(onPortalResponse(uint,QVariantMap)));
        return {};
    }

    if (!m_portalFinished) {
        QEventLoop loop;
        QTimer timeoutTimer;
        timeoutTimer.setSingleShot(true);
        connect(&timeoutTimer, &QTimer::timeout, &loop, &QEventLoop::quit);

        QTimer pollGuard;
        pollGuard.setInterval(10);
        connect(&pollGuard, &QTimer::timeout, &loop, [this, &loop]() {
            if (m_portalFinished) {
                loop.quit();
            }
        });
        timeoutTimer.start(2500);
        pollGuard.start();
        loop.exec();
    }

    bus.disconnect(QStringLiteral("org.freedesktop.portal.Desktop"),
                   expectedRequestPath,
                   QStringLiteral("org.freedesktop.portal.Request"),
                   QStringLiteral("Response"),
                   this,
                   SLOT(onPortalResponse(uint,QVariantMap)));
    if (actualPath != expectedRequestPath) {
        bus.disconnect(QStringLiteral("org.freedesktop.portal.Desktop"),
                       actualPath,
                       QStringLiteral("org.freedesktop.portal.Request"),
                       QStringLiteral("Response"),
                       this,
                       SLOT(onPortalResponse(uint,QVariantMap)));
    }

    if (m_portalCode != 0 || m_portalUri.isEmpty()) {
        return {};
    }

    const QUrl url(m_portalUri);
    const QString localPath = url.isLocalFile() ? url.toLocalFile() : m_portalUri;
    QImage img(localPath);
    // Clean up temporary portal file immediately so ~/Pictures stays clean.
    if (!localPath.isEmpty() && QFile::exists(localPath)) {
        QFile::remove(localPath);
    }
    return img;
}

void ScreenCapturer::onPortalResponse(uint responseCode, const QVariantMap &results) {
    m_portalCode = responseCode;
    m_portalUri = results.value(QStringLiteral("uri")).toString();
    m_portalFinished = true;
}

QImage ScreenCapturer::captureViaScreenGrab(const QRect &virtualGeo) {
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (screens.isEmpty()) {
        return {};
    }
    if (screens.size() == 1) {
        return screens.first()->grabWindow(0).toImage();
    }

    qreal maxDpr = 1.0;
    for (QScreen *scr : screens) {
        maxDpr = qMax(maxDpr, scr->devicePixelRatio());
    }
    QImage canvas(qRound(virtualGeo.width() * maxDpr),
                  qRound(virtualGeo.height() * maxDpr),
                  QImage::Format_ARGB32);
    canvas.fill(Qt::black);
    canvas.setDevicePixelRatio(maxDpr);

    QPainter painter(&canvas);
    for (QScreen *scr : screens) {
        const QPixmap pm = scr->grabWindow(0);
        painter.drawPixmap(scr->geometry().topLeft() - virtualGeo.topLeft(), pm);
    }
    return canvas;
}

QList<DetectedWindow> ScreenCapturer::queryVisibleWindows() {
    QList<DetectedWindow> result;
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return result;
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("dev.avifenesh.ComputerUseLinux.WindowControl"),
        QStringLiteral("/dev/avifenesh/ComputerUseLinux/WindowControl"),
        QStringLiteral("dev.avifenesh.ComputerUseLinux.WindowControl"),
        QStringLiteral("ListWindows"));

    const QDBusMessage reply = bus.call(msg, QDBus::Block, 90);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        return result;
    }

    const QString jsonText = reply.arguments().first().toString();
    const QJsonDocument doc = QJsonDocument::fromJson(jsonText.toUtf8());
    if (!doc.isArray()) {
        return result;
    }

    const qint64 selfPid = QCoreApplication::applicationPid();
    const QJsonArray arr = doc.array();
    // Mutter returns window actors bottom-to-top; iterate in reverse for front-to-back hit-testing.
    for (int i = arr.size() - 1; i >= 0; --i) {
        const QJsonObject obj = arr.at(i).toObject();
        if (obj.value(QStringLiteral("hidden")).toBool(false)) {
            continue;
        }
        if (static_cast<qint64>(obj.value(QStringLiteral("pid")).toDouble(0)) == selfPid) {
            continue;
        }
        const QJsonObject b = obj.value(QStringLiteral("bounds")).toObject();
        const int x = b.value(QStringLiteral("x")).toInt();
        const int y = b.value(QStringLiteral("y")).toInt();
        const int w = b.value(QStringLiteral("width")).toInt();
        const int h = b.value(QStringLiteral("height")).toInt();
        if (w < 24 || h < 24) {
            continue;
        }
        DetectedWindow win;
        win.bounds = QRect(x, y, w, h);
        win.title = obj.value(QStringLiteral("title")).toString();
        win.appId = obj.value(QStringLiteral("app_id")).toString();
        result.append(win);
    }
    return result;
}

} // namespace qshot
