#pragma once

#include <QImage>
#include <QList>
#include <QObject>
#include <QRect>
#include <QString>
#include <QVariantMap>

namespace qshot {

struct DetectedWindow {
    QRect bounds; // Logical desktop coordinates
    QString title;
    QString appId;
};

struct CapturedDesktop {
    QImage image;           // Full native physical-pixel screenshot
    QRect virtualGeometry;  // Logical virtual desktop geometry
    QList<DetectedWindow> windows; // Top-to-bottom Z-ordered visible windows
};

class ScreenCapturer : public QObject {
    Q_OBJECT
public:
    explicit ScreenCapturer(QObject *parent = nullptr);

    CapturedDesktop captureAll(bool includeWindows = true);
    static QList<DetectedWindow> queryVisibleWindows();
    // GNOME 门户对非交互截图按应用 ID 记授权，后台服务无焦点时弹不出授权框。
    // 启动时为本程序可能被识别的 ID（qshot 与空 ID）预置“允许”；用户明确拒绝过的不覆盖。
    static void ensurePortalScreenshotPermission();

private slots:
    void onPortalResponse(uint responseCode, const QVariantMap &results);

private:
    QImage captureViaPortal();
    QImage captureViaScreenGrab(const QRect &virtualGeo);

    bool m_portalFinished = false;
    uint m_portalCode = 2;
    QString m_portalUri;
};

} // namespace qshot
