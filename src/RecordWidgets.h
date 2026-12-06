#pragma once

#include "AppConfig.h"
#include "HardwareProbe.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QGroupBox>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QWidget>
#include <functional>

namespace qshot {

// 水印效果预览（16:9 缩略画面）
class WatermarkPreview : public QWidget {
    Q_OBJECT
public:
    explicit WatermarkPreview(QWidget *parent = nullptr);
    void setSettings(const RecorderSettings &s);
    QSize sizeHint() const override { return {320, 180}; }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    RecorderSettings m_settings;
};

// 录屏设置面板（类似“视频录像专家”主界面）
class RecordDialog : public QDialog {
    Q_OBJECT
public:
    RecordDialog(const RecorderSettings &initial, const QString &recordShortcut,
                 const QString &pauseShortcut, const HardwareInfo &hardware, bool probing,
                 QWidget *parent = nullptr);
    RecorderSettings settings() const;
    void setHardwareInfo(const HardwareInfo &info, bool probing);

signals:
    void startRequested(const qshot::RecorderSettings &settings);
    void reprobeRequested();

private:
    void refreshPreview();
    void refreshPlan();
    void reloadMicrophones();
    void pickColor();
    QSize estimatedCaptureSize() const;
    QString validationError() const;

    RecorderSettings m_base;
    QColor m_wmColor;
    QRadioButton *m_fullRadio = nullptr;
    QRadioButton *m_regionRadio = nullptr;
    QComboBox *m_fpsCombo = nullptr;
    QComboBox *m_qualityCombo = nullptr;
    QComboBox *m_audioCombo = nullptr;
    QComboBox *m_micCombo = nullptr;
    QComboBox *m_noiseCombo = nullptr;
    QSlider *m_micVolume = nullptr;
    QLabel *m_micVolumeLabel = nullptr;
    QLabel *m_micHint = nullptr;
    QComboBox *m_encoderCombo = nullptr;
    QLabel *m_hwLabel = nullptr;
    QLabel *m_planLabel = nullptr;
    QPushButton *m_reprobeBtn = nullptr;
    HardwareInfo m_hardware;
    bool m_probing = false;
    QLabel *m_errorLabel = nullptr;
    QPushButton *m_startBtn = nullptr;
    QCheckBox *m_countdownCheck = nullptr;
    QCheckBox *m_controlBarCheck = nullptr;
    QGroupBox *m_wmGroup = nullptr;
    QLineEdit *m_wmText = nullptr;
    QComboBox *m_wmPos = nullptr;
    QSpinBox *m_wmSize = nullptr;
    QPushButton *m_wmColorBtn = nullptr;
    QSlider *m_wmOpacity = nullptr;
    QLabel *m_wmOpacityLabel = nullptr;
    QCheckBox *m_wmTime = nullptr;
    WatermarkPreview *m_preview = nullptr;
    QLineEdit *m_dirEdit = nullptr;
};

// 全屏半透明区域选择层：拖动框选，Enter/双击确认，Esc/右键取消
class RegionSelector : public QWidget {
    Q_OBJECT
public:
    RegionSelector(QScreen *screen, const QRect &initialGlobal, QWidget *parent = nullptr);

signals:
    void regionSelected(const QRect &globalLogical);
    void cancelled();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void confirm();
    void cancel();

    QPoint m_origin;     // 屏幕左上角全局坐标
    qreal m_dpr = 1.0;
    QRect m_sel;         // 本窗口坐标
    QPoint m_pressPos;
    QRect m_pressSel;
    enum class Drag { None, Create, Move } m_drag = Drag::None;
    bool m_done = false;
};

// 3-2-1 倒计时（不接收鼠标，结束后自动关闭）
class CountdownOverlay : public QWidget {
    Q_OBJECT
public:
    CountdownOverlay(QScreen *screen, int seconds, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    int m_remaining;
    QTimer m_timer;
};

// 录制控制条：计时、暂停/继续、停止、放弃、隐藏
class RecordControlBar : public QWidget {
    Q_OBJECT
public:
    explicit RecordControlBar(std::function<qint64()> elapsedFn, QWidget *parent = nullptr);
    void setPaused(bool paused);

signals:
    void pauseToggled();
    void stopClicked();
    void discardClicked();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    void tick();

    std::function<qint64()> m_elapsedFn;
    QLabel *m_dot = nullptr;
    QLabel *m_state = nullptr;
    QLabel *m_time = nullptr;
    QPushButton *m_pauseBtn = nullptr;
    QTimer m_timer;
    bool m_paused = false;
    bool m_blink = false;
};

QString formatDuration(qint64 ms);
QString expandHomePath(const QString &raw);

// 录屏状态图标：托盘、菜单、控制条共用，不同状态外观明显不同
enum class RecordGlyph { Recording, RecordingDim, Paused, Starting, Saving, Pause, Resume, Stop, Discard, Hide };
QIcon recordGlyphIcon(RecordGlyph glyph, int number = 0);

} // namespace qshot
