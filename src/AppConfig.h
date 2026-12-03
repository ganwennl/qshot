#pragma once

#include <QColor>
#include <QKeySequence>
#include <QString>

namespace qshot {

struct AppConfig {
    QString captureShortcut = QStringLiteral("Ctrl+Alt+A");
    QString secondaryCaptureShortcut;
    QString pinShortcut = QStringLiteral("Ctrl+Alt+P");
    QString saveDirectory;
    bool autoCopyOnSave = true;
    bool showMagnifier = true;
    bool smartWindowSnap = true;
    bool autostart = true;
    QColor defaultColor = QColor(0xFF, 0x3B, 0x30);
    int sizePreset = 1; // 0 = Small, 1 = Medium, 2 = Large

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
