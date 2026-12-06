#pragma once

#include <QColor>
#include <QKeySequence>
#include <QMap>
#include <QRect>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

namespace qshot {

// 截图标注每种工具各自记住的样式（键为 ToolType 数值）
struct ToolStyle {
    QColor color;
    int sizePreset = 1;
    bool filled = false;
};

// 录屏设置（录屏面板中修改，单独保存在 config.json 的 recorder 节点）
struct RecorderSettings {
    enum AudioMode { AudioNone = 0, AudioSystem = 1, AudioMic = 2, AudioBoth = 3 };
    enum WatermarkPos { TopLeft = 0, TopRight = 1, BottomLeft = 2, BottomRight = 3, Center = 4 };

    bool regionMode = false;     // false = 整个屏幕，true = 自选区域
    QRect lastRegion;            // 上次选区（全局逻辑坐标）
    int fps = 30;
    int quality = 1;             // 0 标准 / 1 高清 / 2 超清
    int audioMode = AudioSystem;
    QString micDevice;           // 空 = 系统默认麦克风
    int noiseSuppression = 1;    // 0 关闭 / 1 标准 / 2 强 / 3 极强
    int micVolume = 100;         // 麦克风音量百分比 50~300
    bool voiceEnhance = true;    // 录麦克风时，保存前把整体响度统一到 YouTube 标准（-14 LUFS）
    int encoder = 0;             // EncoderKind：0 自动 / 1 NVIDIA / 2 核显 / 3 CPU
    bool countdown = true;
    bool showControlBar = true;
    QString videoDirectory;

    bool watermarkEnabled = false;
    QString watermarkText;
    int watermarkPosition = BottomRight;
    int watermarkFontSize = 28;  // 以 1080p 画面为基准的像素字号，按实际分辨率等比缩放
    QColor watermarkColor = QColor(0xFF, 0xFF, 0xFF);
    int watermarkOpacity = 70;   // 10~100
    bool watermarkWithTime = false;

    static QString defaultVideoDirectory();
};

struct AppConfig {
    QString captureShortcut = QStringLiteral("Ctrl+Alt+A");
    QString secondaryCaptureShortcut;
    QString pinShortcut = QStringLiteral("Ctrl+Alt+P");
    QString recordShortcut = QStringLiteral("Ctrl+Alt+R");
    QString recordPauseShortcut = QStringLiteral("Ctrl+Alt+E");
    QString saveDirectory;
    bool autoCopyOnSave = true;
    bool showMagnifier = true;
    bool smartWindowSnap = true;
    bool autostart = true;
    QColor defaultColor = QColor(0xFF, 0x3B, 0x30);
    int sizePreset = 1; // 0 = Small, 1 = Medium, 2 = Large
    QMap<int, ToolStyle> toolStyles;
    RecorderSettings recorder;

    static QString configFilePath();
    static QString defaultSaveDirectory();
    static QString executableCommandPath();

    static AppConfig load();
    bool save() const;

    static QString qtShortcutToGnome(const QString &portableShortcut);
    static QString gnomeShortcutToQt(const QString &gnomeBinding);

    // 防呆：检查快捷键与系统（GNOME 窗口管理/Shell/媒体键/其他自定义快捷键）是否撞车
    struct SystemShortcut {
        QString name;      // gsettings 键名，例如 "org.gnome.desktop.wm.keybindings close"
        QString portable;  // Qt PortableText，例如 "Alt+F4"
    };
    static QList<SystemShortcut> parseSystemShortcuts(const QString &gsettingsListing);
    static QList<SystemShortcut> systemShortcuts();
    static QStringList shortcutConflicts(const QString &portable, const QList<SystemShortcut> &system);
    // 从 gsd-media-keys 日志里找出 since 之后抢键失败的 QShot 快捷键（返回 slug，如 qshot-record）
    static QStringList failedShortcutGrabs(const QDateTime &since);
    static QString shortcutSlugName(const QString &slug);

    bool applyDesktopIntegration(QString *errorOut = nullptr) const;
    bool syncGnomeShortcuts(QString *errorOut = nullptr) const;
    bool syncAutostartFile(QString *errorOut = nullptr) const;
};

} // namespace qshot
