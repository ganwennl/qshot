#include "AppConfig.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace qshot {

namespace {

QString runGSettings(const QStringList &args, bool *okOut = nullptr) {
    QProcess proc;
    proc.start(QStringLiteral("gsettings"), args);
    if (!proc.waitForFinished(2500)) {
        if (okOut) *okOut = false;
        return {};
    }
    const bool ok = (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0);
    if (okOut) *okOut = ok;
    return QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
}

QStringList parseGSettingsStringArray(const QString &raw) {
    QString trimmed = raw.trimmed();
    if (trimmed.startsWith(QLatin1String("@as "))) {
        trimmed = trimmed.mid(4).trimmed();
    }
    if (trimmed == QLatin1String("[]") || trimmed.isEmpty()) {
        return {};
    }
    QStringList items;
    static const QRegularExpression re(QStringLiteral("'([^']*)'"));
    auto it = re.globalMatch(trimmed);
    while (it.hasNext()) {
        const auto match = it.next();
        const QString val = match.captured(1);
        if (!val.isEmpty()) {
            items.append(val);
        }
    }
    return items;
}

QString formatGSettingsStringArray(const QStringList &items) {
    if (items.isEmpty()) {
        return QStringLiteral("@as []");
    }
    QStringList quoted;
    quoted.reserve(items.size());
    for (const QString &item : items) {
        QString escaped = item;
        escaped.replace(QLatin1Char('\''), QLatin1String("\\'"));
        quoted.append(QStringLiteral("'%1'").arg(escaped));
    }
    return QStringLiteral("[%1]").arg(quoted.join(QStringLiteral(", ")));
}

} // namespace

QString AppConfig::configFilePath() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    return QDir(base).filePath(QStringLiteral("qshot/config.json"));
}

QString AppConfig::defaultSaveDirectory() {
    QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (pictures.isEmpty()) {
        pictures = QDir::home().filePath(QStringLiteral("Pictures"));
    }
    return QDir(pictures).filePath(QStringLiteral("Screenshots"));
}

QString RecorderSettings::defaultVideoDirectory() {
    QString movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (movies.isEmpty()) {
        movies = QDir::home().filePath(QStringLiteral("Videos"));
    }
    return QDir(movies).filePath(QStringLiteral("QShot"));
}

QString AppConfig::executableCommandPath() {
    const QString localBin = QDir::home().filePath(QStringLiteral(".local/bin/qshot"));
    if (QFileInfo::exists(localBin)) {
        return localBin;
    }
    const QString appPath = QCoreApplication::applicationFilePath();
    return appPath.isEmpty() ? localBin : appPath;
}

AppConfig AppConfig::load() {
    AppConfig cfg;
    cfg.saveDirectory = defaultSaveDirectory();
    cfg.recorder.videoDirectory = RecorderSettings::defaultVideoDirectory();

    QFile file(configFilePath());
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return cfg;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        return cfg;
    }

    const QJsonObject obj = doc.object();
    if (obj.contains(QStringLiteral("captureShortcut"))) {
        cfg.captureShortcut = obj.value(QStringLiteral("captureShortcut")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("secondaryCaptureShortcut"))) {
        cfg.secondaryCaptureShortcut = obj.value(QStringLiteral("secondaryCaptureShortcut")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("pinShortcut"))) {
        cfg.pinShortcut = obj.value(QStringLiteral("pinShortcut")).toString().trimmed();
    }
    const QString savedDir = obj.value(QStringLiteral("saveDirectory")).toString().trimmed();
    if (!savedDir.isEmpty()) {
        cfg.saveDirectory = savedDir;
    }
    cfg.autoCopyOnSave = obj.value(QStringLiteral("autoCopyOnSave")).toBool(true);
    cfg.showMagnifier = obj.value(QStringLiteral("showMagnifier")).toBool(true);
    cfg.smartWindowSnap = obj.value(QStringLiteral("smartWindowSnap")).toBool(true);
    cfg.autostart = obj.value(QStringLiteral("autostart")).toBool(true);

    const QColor loadedColor(obj.value(QStringLiteral("defaultColor")).toString(QStringLiteral("#FF3B30")));
    if (loadedColor.isValid()) {
        cfg.defaultColor = loadedColor;
    }
    cfg.sizePreset = qBound(0, obj.value(QStringLiteral("sizePreset")).toInt(1), 2);
    if (obj.contains(QStringLiteral("recordShortcut"))) {
        cfg.recordShortcut = obj.value(QStringLiteral("recordShortcut")).toString().trimmed();
    }
    if (obj.contains(QStringLiteral("recordPauseShortcut"))) {
        cfg.recordPauseShortcut = obj.value(QStringLiteral("recordPauseShortcut")).toString().trimmed();
        // 旧默认值 Ctrl+Alt+Space 在 GNOME 上无法注册，迁移到新默认值
        if (cfg.recordPauseShortcut == QLatin1String("Ctrl+Alt+Space")) {
            cfg.recordPauseShortcut = QStringLiteral("Ctrl+Alt+E");
        }
    }

    const QJsonObject rec = obj.value(QStringLiteral("recorder")).toObject();
    RecorderSettings &r = cfg.recorder;
    r.regionMode = rec.value(QStringLiteral("regionMode")).toBool(r.regionMode);
    const QJsonObject region = rec.value(QStringLiteral("lastRegion")).toObject();
    r.lastRegion = QRect(region.value(QStringLiteral("x")).toInt(), region.value(QStringLiteral("y")).toInt(),
                         region.value(QStringLiteral("w")).toInt(), region.value(QStringLiteral("h")).toInt());
    const int fps = rec.value(QStringLiteral("fps")).toInt(r.fps);
    r.fps = (fps == 15 || fps == 24 || fps == 30 || fps == 60) ? fps : 30;
    r.quality = qBound(0, rec.value(QStringLiteral("quality")).toInt(r.quality), 2);
    r.audioMode = qBound(0, rec.value(QStringLiteral("audioMode")).toInt(r.audioMode), 3);
    r.micDevice = rec.value(QStringLiteral("micDevice")).toString();
    r.noiseSuppression = qBound(0, rec.value(QStringLiteral("noiseSuppression")).toInt(r.noiseSuppression), 3);
    r.micVolume = qBound(50, rec.value(QStringLiteral("micVolume")).toInt(r.micVolume), 300);
    r.encoder = qBound(0, rec.value(QStringLiteral("encoder")).toInt(r.encoder), 3);
    r.countdown = rec.value(QStringLiteral("countdown")).toBool(r.countdown);
    r.showControlBar = rec.value(QStringLiteral("showControlBar")).toBool(r.showControlBar);
    const QString videoDir = rec.value(QStringLiteral("videoDirectory")).toString().trimmed();
    if (!videoDir.isEmpty()) {
        r.videoDirectory = videoDir;
    }
    r.watermarkEnabled = rec.value(QStringLiteral("watermarkEnabled")).toBool(r.watermarkEnabled);
    r.watermarkText = rec.value(QStringLiteral("watermarkText")).toString();
    r.watermarkPosition = qBound(0, rec.value(QStringLiteral("watermarkPosition")).toInt(r.watermarkPosition), 4);
    r.watermarkFontSize = qBound(10, rec.value(QStringLiteral("watermarkFontSize")).toInt(r.watermarkFontSize), 120);
    const QColor wmColor(rec.value(QStringLiteral("watermarkColor")).toString(QStringLiteral("#FFFFFF")));
    if (wmColor.isValid()) {
        r.watermarkColor = wmColor;
    }
    r.watermarkOpacity = qBound(10, rec.value(QStringLiteral("watermarkOpacity")).toInt(r.watermarkOpacity), 100);
    r.watermarkWithTime = rec.value(QStringLiteral("watermarkWithTime")).toBool(r.watermarkWithTime);
    return cfg;
}

bool AppConfig::save() const {
    const QString path = configFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject obj;
    obj.insert(QStringLiteral("captureShortcut"), captureShortcut);
    obj.insert(QStringLiteral("secondaryCaptureShortcut"), secondaryCaptureShortcut);
    obj.insert(QStringLiteral("pinShortcut"), pinShortcut);
    obj.insert(QStringLiteral("saveDirectory"), saveDirectory.isEmpty() ? defaultSaveDirectory() : saveDirectory);
    obj.insert(QStringLiteral("autoCopyOnSave"), autoCopyOnSave);
    obj.insert(QStringLiteral("showMagnifier"), showMagnifier);
    obj.insert(QStringLiteral("smartWindowSnap"), smartWindowSnap);
    obj.insert(QStringLiteral("autostart"), autostart);
    obj.insert(QStringLiteral("defaultColor"), defaultColor.name(QColor::HexRgb));
    obj.insert(QStringLiteral("sizePreset"), qBound(0, sizePreset, 2));
    obj.insert(QStringLiteral("recordShortcut"), recordShortcut);
    obj.insert(QStringLiteral("recordPauseShortcut"), recordPauseShortcut);

    const RecorderSettings &r = recorder;
    QJsonObject rec;
    rec.insert(QStringLiteral("regionMode"), r.regionMode);
    rec.insert(QStringLiteral("lastRegion"), QJsonObject{
        {QStringLiteral("x"), r.lastRegion.x()}, {QStringLiteral("y"), r.lastRegion.y()},
        {QStringLiteral("w"), r.lastRegion.width()}, {QStringLiteral("h"), r.lastRegion.height()}});
    rec.insert(QStringLiteral("fps"), r.fps);
    rec.insert(QStringLiteral("quality"), r.quality);
    rec.insert(QStringLiteral("audioMode"), r.audioMode);
    rec.insert(QStringLiteral("micDevice"), r.micDevice);
    rec.insert(QStringLiteral("noiseSuppression"), r.noiseSuppression);
    rec.insert(QStringLiteral("micVolume"), r.micVolume);
    rec.insert(QStringLiteral("encoder"), r.encoder);
    rec.insert(QStringLiteral("countdown"), r.countdown);
    rec.insert(QStringLiteral("showControlBar"), r.showControlBar);
    rec.insert(QStringLiteral("videoDirectory"),
               r.videoDirectory.isEmpty() ? RecorderSettings::defaultVideoDirectory() : r.videoDirectory);
    rec.insert(QStringLiteral("watermarkEnabled"), r.watermarkEnabled);
    rec.insert(QStringLiteral("watermarkText"), r.watermarkText);
    rec.insert(QStringLiteral("watermarkPosition"), r.watermarkPosition);
    rec.insert(QStringLiteral("watermarkFontSize"), r.watermarkFontSize);
    rec.insert(QStringLiteral("watermarkColor"), r.watermarkColor.name(QColor::HexRgb));
    rec.insert(QStringLiteral("watermarkOpacity"), r.watermarkOpacity);
    rec.insert(QStringLiteral("watermarkWithTime"), r.watermarkWithTime);
    obj.insert(QStringLiteral("recorder"), rec);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    file.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    return true;
}

QString AppConfig::qtShortcutToGnome(const QString &portableShortcut) {
    const QKeySequence seq(portableShortcut.trimmed(), QKeySequence::PortableText);
    const QString canonical = seq.toString(QKeySequence::PortableText).trimmed();
    if (canonical.isEmpty()) {
        return {};
    }
    // Use only the first chord if multiple were recorded
    const QString firstChord = canonical.section(QLatin1String(", "), 0, 0);
    const QStringList parts = firstChord.split(QLatin1Char('+'), Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        return {};
    }

    QString out;
    for (int i = 0; i < parts.size() - 1; ++i) {
        const QString mod = parts.at(i).trimmed();
        if (mod.compare(QLatin1String("Ctrl"), Qt::CaseInsensitive) == 0 ||
            mod.compare(QLatin1String("Control"), Qt::CaseInsensitive) == 0) {
            out += QLatin1String("<Control>");
        } else if (mod.compare(QLatin1String("Alt"), Qt::CaseInsensitive) == 0) {
            out += QLatin1String("<Alt>");
        } else if (mod.compare(QLatin1String("Shift"), Qt::CaseInsensitive) == 0) {
            out += QLatin1String("<Shift>");
        } else if (mod.compare(QLatin1String("Meta"), Qt::CaseInsensitive) == 0 ||
                   mod.compare(QLatin1String("Super"), Qt::CaseInsensitive) == 0) {
            out += QLatin1String("<Super>");
        }
    }

    QString mainToken = parts.last().trimmed();
    if (mainToken.size() == 1 && mainToken.at(0).isLetterOrNumber()) {
        mainToken = mainToken.toLower();
    } else if (mainToken.compare(QLatin1String("Space"), Qt::CaseInsensitive) == 0) {
        mainToken = QStringLiteral("space");
    } else if (mainToken.compare(QLatin1String("Esc"), Qt::CaseInsensitive) == 0) {
        mainToken = QStringLiteral("Escape");
    } else if (mainToken.compare(QLatin1String("PgUp"), Qt::CaseInsensitive) == 0) {
        mainToken = QStringLiteral("Page_Up");
    } else if (mainToken.compare(QLatin1String("PgDown"), Qt::CaseInsensitive) == 0) {
        mainToken = QStringLiteral("Page_Down");
    } else if (mainToken.compare(QLatin1String("Del"), Qt::CaseInsensitive) == 0) {
        mainToken = QStringLiteral("Delete");
    } else if (mainToken.compare(QLatin1String("Ins"), Qt::CaseInsensitive) == 0) {
        mainToken = QStringLiteral("Insert");
    }
    out += mainToken;
    return out;
}

QString AppConfig::gnomeShortcutToQt(const QString &gnomeBinding) {
    QString raw = gnomeBinding.trimmed();
    if (raw.isEmpty()) {
        return {};
    }
    QStringList parts;
    static const QRegularExpression modRe(QStringLiteral("<([^>]+)>"));
    auto it = modRe.globalMatch(raw);
    while (it.hasNext()) {
        const QString mod = it.next().captured(1);
        if (mod.compare(QLatin1String("Control"), Qt::CaseInsensitive) == 0 ||
            mod.compare(QLatin1String("Primary"), Qt::CaseInsensitive) == 0 ||
            mod.compare(QLatin1String("Ctrl"), Qt::CaseInsensitive) == 0) {
            parts.append(QStringLiteral("Ctrl"));
        } else if (mod.compare(QLatin1String("Alt"), Qt::CaseInsensitive) == 0) {
            parts.append(QStringLiteral("Alt"));
        } else if (mod.compare(QLatin1String("Shift"), Qt::CaseInsensitive) == 0) {
            parts.append(QStringLiteral("Shift"));
        } else if (mod.compare(QLatin1String("Super"), Qt::CaseInsensitive) == 0 ||
                   mod.compare(QLatin1String("Meta"), Qt::CaseInsensitive) == 0) {
            parts.append(QStringLiteral("Meta"));
        }
    }
    raw.remove(modRe);
    QString mainToken = raw.trimmed();
    if (mainToken.size() == 1 && mainToken.at(0).isLetter()) {
        mainToken = mainToken.toUpper();
    } else if (mainToken.compare(QLatin1String("space"), Qt::CaseInsensitive) == 0) {
        mainToken = QStringLiteral("Space");
    }
    if (!mainToken.isEmpty()) {
        parts.append(mainToken);
    }
    const QKeySequence seq(parts.join(QLatin1Char('+')), QKeySequence::PortableText);
    return seq.toString(QKeySequence::PortableText);
}

bool AppConfig::applyDesktopIntegration(QString *errorOut) const {
    QString err1;
    QString err2;
    const bool ok1 = syncAutostartFile(&err1);
    const bool ok2 = syncGnomeShortcuts(&err2);
    if (!ok1 || !ok2) {
        if (errorOut) {
            *errorOut = !err1.isEmpty() ? err1 : err2;
        }
        return false;
    }
    return true;
}

bool AppConfig::syncAutostartFile(QString *errorOut) const {
    const QString systemdService = QDir::home().filePath(QStringLiteral(".config/systemd/user/qshot.service"));
    if (QFile::exists(systemdService)) {
        QProcess systemctl;
        systemctl.start(QStringLiteral("systemctl"),
                        {QStringLiteral("--user"),
                         autostart ? QStringLiteral("enable") : QStringLiteral("disable"),
                         QStringLiteral("qshot.service")});
        systemctl.waitForFinished(2000);
        // Remove duplicate XDG autostart desktop file when managed by systemd user service
        const QString dupDesktop = QDir::home().filePath(QStringLiteral(".config/autostart/qshot.desktop"));
        if (QFile::exists(dupDesktop)) {
            QFile::remove(dupDesktop);
        }
        return true;
    }

    const QString autostartDir = QDir::home().filePath(QStringLiteral(".config/autostart"));
    const QString desktopPath = QDir(autostartDir).filePath(QStringLiteral("qshot.desktop"));
    if (!autostart) {
        if (QFile::exists(desktopPath) && !QFile::remove(desktopPath)) {
            if (errorOut) *errorOut = QStringLiteral("无法移除开机自启文件: %1").arg(desktopPath);
            return false;
        }
        return true;
    }

    QDir().mkpath(autostartDir);
    QFile file(desktopPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (errorOut) *errorOut = QStringLiteral("无法写入开机自启文件: %1").arg(desktopPath);
        return false;
    }
    const QString cmd = executableCommandPath();
    const QString content = QStringLiteral(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=QShot 轻截\n"
        "GenericName=截图与贴图工具\n"
        "Comment=QQ 风格截图、马赛克、箭头文字标注与贴图工具\n"
        "Exec=%1 --daemon\n"
        "Icon=qshot\n"
        "StartupWMClass=qshot\n"
        "Terminal=false\n"
        "Categories=Utility;\n"
        "StartupNotify=false\n"
        "X-GNOME-Autostart-enabled=true\n").arg(cmd);
    file.write(content.toUtf8());
    return true;
}

bool AppConfig::syncGnomeShortcuts(QString *errorOut) const {
    const QString mediaSchema = QStringLiteral("org.gnome.settings-daemon.plugins.media-keys");
    bool ok = false;
    const QString rawList = runGSettings({QStringLiteral("get"), mediaSchema, QStringLiteral("custom-keybindings")}, &ok);
    if (!ok) {
        // Non-GNOME desktop: skip silently without failing save
        return true;
    }

    QStringList paths = parseGSettingsStringArray(rawList);

    // Clean stale custom-flameshot entry if its executable no longer exists
    const QString staleFlameshotPath = QStringLiteral("/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/custom-flameshot/");
    if (paths.contains(staleFlameshotPath)) {
        const QString cmdRaw = runGSettings({
            QStringLiteral("get"),
            QStringLiteral("org.gnome.settings-daemon.plugins.media-keys.custom-keybinding:%1").arg(staleFlameshotPath),
            QStringLiteral("command")
        });
        QString cleaned = cmdRaw;
        cleaned.remove(QLatin1Char('\''));
        const QString bin = cleaned.section(QLatin1Char(' '), 0, 0);
        if (!bin.isEmpty() && !QFileInfo::exists(bin)) {
            paths.removeAll(staleFlameshotPath);
        }
    }

    struct BindingSpec {
        QString slug;
        QString name;
        QString command;
        QString gnomeAccel;
    };

    const QString binPath = executableCommandPath();
    const QList<BindingSpec> specs = {
        {QStringLiteral("qshot-capture"), QStringLiteral("QShot 截图"),
         QStringLiteral("%1 gui").arg(binPath), qtShortcutToGnome(captureShortcut)},
        {QStringLiteral("qshot-capture-alt"), QStringLiteral("QShot 备用截图"),
         QStringLiteral("%1 gui").arg(binPath), qtShortcutToGnome(secondaryCaptureShortcut)},
        {QStringLiteral("qshot-pin"), QStringLiteral("QShot 贴图"),
         QStringLiteral("%1 pin").arg(binPath), qtShortcutToGnome(pinShortcut)},
        {QStringLiteral("qshot-record"), QStringLiteral("QShot 录屏 开始/停止"),
         QStringLiteral("%1 record").arg(binPath), qtShortcutToGnome(recordShortcut)},
        {QStringLiteral("qshot-record-pause"), QStringLiteral("QShot 录屏 暂停/继续"),
         QStringLiteral("%1 record-pause").arg(binPath), qtShortcutToGnome(recordPauseShortcut)},
    };

    for (const BindingSpec &spec : specs) {
        const QString entryPath = QStringLiteral("/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/%1/").arg(spec.slug);
        if (spec.gnomeAccel.isEmpty()) {
            paths.removeAll(entryPath);
            continue;
        }
        if (!paths.contains(entryPath)) {
            paths.append(entryPath);
        }
        const QString itemSchema = QStringLiteral("org.gnome.settings-daemon.plugins.media-keys.custom-keybinding:%1").arg(entryPath);
        bool okName = false, okCmd = false, okBind = false;
        runGSettings({QStringLiteral("set"), itemSchema, QStringLiteral("name"), spec.name}, &okName);
        runGSettings({QStringLiteral("set"), itemSchema, QStringLiteral("command"), spec.command}, &okCmd);
        runGSettings({QStringLiteral("set"), itemSchema, QStringLiteral("binding"), spec.gnomeAccel}, &okBind);
        if (!okName || !okCmd || !okBind) {
            if (errorOut) *errorOut = QStringLiteral("写入 GNOME 快捷键 %1 失败").arg(spec.name);
            return false;
        }
    }

    bool okWriteList = false;
    runGSettings({QStringLiteral("set"), mediaSchema, QStringLiteral("custom-keybindings"), formatGSettingsStringArray(paths)}, &okWriteList);
    if (!okWriteList) {
        if (errorOut) *errorOut = QStringLiteral("更新 GNOME 自定义快捷键列表失败");
        return false;
    }
    return true;
}

} // namespace qshot
