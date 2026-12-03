#include "AppConfig.h"
#include "QShotDaemon.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QIcon>
#include <QProcess>
#include <QTimer>

namespace {

bool sendCommandToRunningDaemon(const QString &method, const QVariantList &args = {}) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return false;
    }
    QDBusInterface iface(QLatin1String(qshot::QShotDaemon::kDBusService),
                         QLatin1String(qshot::QShotDaemon::kDBusPath),
                         QLatin1String(qshot::QShotDaemon::kDBusService),
                         bus);
    if (!iface.isValid()) {
        return false;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QLatin1String(qshot::QShotDaemon::kDBusService),
        QLatin1String(qshot::QShotDaemon::kDBusPath),
        QLatin1String(qshot::QShotDaemon::kDBusService),
        method);
    msg.setArguments(args);
    const QDBusMessage reply = bus.call(msg, QDBus::Block, 1500);
    return reply.type() == QDBusMessage::ReplyMessage;
}

} // namespace

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("qshot"));
    app.setApplicationDisplayName(QStringLiteral("QShot 轻截"));
    app.setApplicationVersion(QStringLiteral("1.0.0"));
    app.setWindowIcon(QIcon(QStringLiteral(":/assets/qshot.svg")));
    app.setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("QShot 轻截 — 原生 Ubuntu / Wayland QQ 风格截图、马赛克、箭头文字标注与贴图工具"));
    parser.addHelpOption();
    parser.addVersionOption();

    parser.addPositionalArgument(
        QStringLiteral("command"),
        QStringLiteral("子命令: gui (默认区域截图) | full (全屏快存) | pin (剪贴板贴图) | settings (设置) | quit (退出守护进程)"));

    QCommandLineOption daemonOpt(
        {QStringLiteral("D"), QStringLiteral("daemon")},
        QStringLiteral("以后台系统托盘驻留模式启动"));
    QCommandLineOption delayOpt(
        {QStringLiteral("d"), QStringLiteral("delay")},
        QStringLiteral("延时截图毫秒数 (例如 3000)"),
        QStringLiteral("ms"),
        QStringLiteral("0"));
    QCommandLineOption outputOpt(
        {QStringLiteral("o"), QStringLiteral("output")},
        QStringLiteral("full 模式下输出图片路径"),
        QStringLiteral("path"));
    QCommandLineOption syncIntegrationOpt(
        QStringLiteral("sync-desktop"),
        QStringLiteral("同步 GNOME 全局快捷键与自启动配置后退出"));

    parser.addOption(daemonOpt);
    parser.addOption(delayOpt);
    parser.addOption(outputOpt);
    parser.addOption(syncIntegrationOpt);
    parser.process(app);

    if (parser.isSet(syncIntegrationOpt)) {
        qshot::AppConfig cfg = qshot::AppConfig::load();
        cfg.save();
        QString err;
        return cfg.applyDesktopIntegration(&err) ? 0 : 1;
    }

    const QStringList posArgs = parser.positionalArguments();
    const QString subcmd = posArgs.isEmpty() ? QStringLiteral("gui") : posArgs.first().toLower();
    const int delayMs = qMax(0, parser.value(delayOpt).toInt());

    if (subcmd == QLatin1String("quit")) {
        sendCommandToRunningDaemon(QStringLiteral("Quit"));
        return 0;
    }

    if (!parser.isSet(daemonOpt)) {
        // Fast IPC path if daemon is already running (~2ms response!)
        if (subcmd == QLatin1String("gui") && sendCommandToRunningDaemon(QStringLiteral("TriggerCapture"), {delayMs})) {
            return 0;
        }
        if (subcmd == QLatin1String("full") &&
            sendCommandToRunningDaemon(QStringLiteral("TriggerFullCapture"), {parser.value(outputOpt)})) {
            return 0;
        }
        if (subcmd == QLatin1String("pin") && sendCommandToRunningDaemon(QStringLiteral("TriggerPinClipboard"))) {
            return 0;
        }
        if (subcmd == QLatin1String("settings") && sendCommandToRunningDaemon(QStringLiteral("OpenSettings"))) {
            return 0;
        }
    }

    qshot::QShotDaemon daemon;
    if (!daemon.registerDBusService()) {
        // Another instance raced us to D-Bus registration; delegate to it.
        if (subcmd == QLatin1String("gui")) {
            sendCommandToRunningDaemon(QStringLiteral("TriggerCapture"), {delayMs});
        }
        return 0;
    }

    if (!parser.isSet(daemonOpt)) {
        QTimer::singleShot(0, &daemon, [&daemon, subcmd, delayMs, outPath = parser.value(outputOpt)]() {
            if (subcmd == QLatin1String("gui")) {
                daemon.TriggerCapture(delayMs);
            } else if (subcmd == QLatin1String("full")) {
                daemon.TriggerFullCapture(outPath);
            } else if (subcmd == QLatin1String("pin")) {
                daemon.TriggerPinClipboard();
            } else if (subcmd == QLatin1String("settings")) {
                daemon.OpenSettings();
            }
        });
    }

    return app.exec();
}
