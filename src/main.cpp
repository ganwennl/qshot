#include "AppConfig.h"
#include "HardwareProbe.h"
#include "QShotDaemon.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QProcess>
#include <QSvgRenderer>
#include <QTextStream>
#include <QTimer>

namespace {

bool renderHicolorIcons(const QString &hicolorRoot) {
    QSvgRenderer renderer(QStringLiteral(":/assets/qshot.svg"));
    if (!renderer.isValid()) {
        return false;
    }
    for (int px : {16, 22, 24, 32, 48, 64, 96, 128, 256, 512}) {
        const QString dirPath = QDir(hicolorRoot).filePath(QStringLiteral("%1x%1/apps").arg(px));
        QDir().mkpath(dirPath);
        QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        {
            QPainter painter(&img);
            painter.setRenderHint(QPainter::Antialiasing, true);
            renderer.render(&painter, QRectF(0, 0, px, px));
        }
        if (!img.save(QDir(dirPath).filePath(QStringLiteral("qshot.png")), "PNG")) {
            return false;
        }
    }
    return true;
}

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
    QGuiApplication::setDesktopFileName(QStringLiteral("qshot"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("qshot"), QIcon(QStringLiteral(":/assets/qshot.svg"))));
    app.setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("QShot 轻截 — 原生 Ubuntu / Wayland QQ 风格截图、马赛克、箭头文字标注与贴图工具"));
    parser.addHelpOption();
    parser.addVersionOption();

    parser.addPositionalArgument(
        QStringLiteral("command"),
        QStringLiteral("子命令: gui (默认区域截图) | full (全屏快存) | pin (剪贴板贴图) | record (录屏 开始/停止) | "
                       "record-pause (录屏 暂停/继续) | record-stop (停止录屏并保存) | settings (设置) | quit (退出守护进程)"));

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
    QCommandLineOption renderIconsOpt(
        QStringLiteral("render-icons"),
        QStringLiteral("生成多尺寸 PNG 应用图标至指定 hicolor 目录"),
        QStringLiteral("dir"));

    QCommandLineOption probeOpt(
        QStringLiteral("probe-hardware"),
        QStringLiteral("检测 CPU/显卡与录屏编码速度，打印各分辨率的自动录制方案后退出"));
    parser.addOption(probeOpt);
    parser.addOption(daemonOpt);
    parser.addOption(delayOpt);
    parser.addOption(outputOpt);
    parser.addOption(syncIntegrationOpt);
    parser.addOption(renderIconsOpt);
    parser.process(app);

    if (parser.isSet(renderIconsOpt)) {
        return renderHicolorIcons(parser.value(renderIconsOpt)) ? 0 : 1;
    }

    if (parser.isSet(probeOpt)) {
        const qshot::HardwareInfo info = qshot::HardwareProbe::runBenchmark();
        qshot::HardwareProbe::saveCache(info);
        QTextStream out(stdout);
        out << info.describe() << "\n";
        const QList<QPair<QSize, int>> specs = {
            {QSize(1920, 1080), 30}, {QSize(1920, 1080), 60}, {QSize(2560, 1440), 60},
            {QSize(3840, 2160), 30}, {QSize(3840, 2160), 60}};
        for (const auto &spec : specs) {
            const qshot::EncodePlan p = qshot::HardwareProbe::plan(info, spec.first, spec.second, qshot::EncoderKind::Auto);
            out << QStringLiteral("%1×%2 %3 帧 → %4\n").arg(spec.first.width()).arg(spec.first.height())
                       .arg(spec.second).arg(p.summary);
        }
        const qshot::EncodePlan cpu = qshot::HardwareProbe::plan(info, QSize(3840, 2160), 60, qshot::EncoderKind::X264);
        out << QStringLiteral("强制 CPU，3840×2160 60 帧 → %1\n").arg(cpu.summary);
        out << QStringLiteral("麦克风：%1 个；降噪组件：%2\n")
                   .arg(qshot::HardwareProbe::listMicrophones().size())
                   .arg(info.webrtcDsp ? QStringLiteral("可用") : QStringLiteral("缺失"));
        return 0;
    }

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

    const QString activationId = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");

    if (!parser.isSet(daemonOpt)) {
        // Fast IPC path if daemon is already running (~2ms response!)
        if (subcmd == QLatin1String("gui") &&
            sendCommandToRunningDaemon(QStringLiteral("TriggerCapture"), {delayMs, activationId})) {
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
        if (subcmd == QLatin1String("record") && sendCommandToRunningDaemon(QStringLiteral("ToggleRecording"))) {
            return 0;
        }
        if (subcmd == QLatin1String("record-pause") &&
            sendCommandToRunningDaemon(QStringLiteral("TogglePauseRecording"))) {
            return 0;
        }
        if (subcmd == QLatin1String("record-stop") && sendCommandToRunningDaemon(QStringLiteral("StopRecording"))) {
            return 0;
        }
        if (subcmd == QLatin1String("record-pause") || subcmd == QLatin1String("record-stop")) {
            return 0; // 后台没有在录制，无需启动
        }
    }

    qshot::QShotDaemon daemon;
    if (!daemon.registerDBusService()) {
        // Another instance raced us to D-Bus registration; delegate to it.
        if (subcmd == QLatin1String("gui")) {
            sendCommandToRunningDaemon(QStringLiteral("TriggerCapture"), {delayMs, activationId});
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
            } else if (subcmd == QLatin1String("record")) {
                daemon.OpenRecorder();
            }
        });
    }

    return app.exec();
}
