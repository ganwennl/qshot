#pragma once

#include <QColor>
#include <QKeySequence>
#include <QRect>
#include <QString>

namespace qshot {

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
    RecorderSettings recorder;

    static QString configFilePath();
    static QString defaultSaveDirectory();
    static QString executableCommandPath();

    static AppConfig load();
    bool save() const;

    static QString qtShortcutToGnome(const QString &portableShortcut);
    static QString gnomeShortcutToQt(const QString &gnomeBinding);

    bool applyDesktopIntegration(QString *errorOut = nullptr) const;
    bool syncGnomeShortcuts(QString *errorOut = nullptr) const;
    bool syncAutostartFile(QString *errorOut = nullptr) const;
};

} // namespace qshot
