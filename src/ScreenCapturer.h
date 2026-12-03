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
