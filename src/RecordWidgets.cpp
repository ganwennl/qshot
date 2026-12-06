#include "RecordWidgets.h"

#include <QButtonGroup>
#include <QColorDialog>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QtMath>
#include <QScreen>
#include <QStandardItemModel>
#include <QStorageInfo>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

namespace qshot {

QString expandHomePath(const QString &raw) {
    QString p = raw.trimmed();
    if (p == QLatin1String("~")) {
        return QDir::homePath();
    }
    if (p.startsWith(QLatin1String("~/"))) {
        p = QDir::homePath() + p.mid(1);
    }
    return p;
}

QIcon recordGlyphIcon(RecordGlyph glyph, int number) {
    QIcon icon;
    for (int px : {16, 20, 22, 24, 32, 48, 64}) {
        QPixmap pm(px, px);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal s = px;
        const QRectF disc(s * 0.06, s * 0.06, s * 0.88, s * 0.88);
        const qreal ring = qMax(1.0, s / 16.0);
        auto drawDisc = [&](const QColor &fill) {
            p.setPen(QPen(Qt::white, ring));
            p.setBrush(fill);
            p.drawEllipse(disc.adjusted(ring / 2, ring / 2, -ring / 2, -ring / 2));
        };
        auto bars = [&](const QColor &c, qreal scale) {
            const qreal w = s * 0.13 * scale;
            const qreal h = s * 0.42 * scale;
            const QPointF c0 = disc.center();
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawRoundedRect(QRectF(c0.x() - w * 1.5, c0.y() - h / 2, w, h), w * 0.3, w * 0.3);
            p.drawRoundedRect(QRectF(c0.x() + w * 0.5, c0.y() - h / 2, w, h), w * 0.3, w * 0.3);
        };
        auto triangle = [&](const QColor &c, qreal scale) {
            const QPointF c0 = disc.center();
            const qreal h = s * 0.44 * scale;
            QPolygonF tri;
            tri << QPointF(c0.x() - h * 0.38, c0.y() - h / 2) << QPointF(c0.x() + h * 0.55, c0.y())
                << QPointF(c0.x() - h * 0.38, c0.y() + h / 2);
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawPolygon(tri);
        };
        switch (glyph) {
        case RecordGlyph::Recording:
        case RecordGlyph::RecordingDim: {
            // 录制中：红色实心圆 + 白色内点（标准“录制”符号），闪烁时变暗
            drawDisc(glyph == RecordGlyph::Recording ? QColor(0xEF, 0x44, 0x44) : QColor(0x99, 0x1B, 0x1B));
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            const qreal d = s * 0.30;
            p.drawEllipse(QRectF(disc.center().x() - d / 2, disc.center().y() - d / 2, d, d));
            break;
        }
        case RecordGlyph::Paused:
            // 暂停中：琥珀色圆 + 两道竖条
            drawDisc(QColor(0xF5, 0x9E, 0x0B));
            bars(Qt::white, 1.0);
            break;
        case RecordGlyph::Starting: {
            // 准备中/倒计时：灰蓝色圆 + 数字（无数字时画沙漏点）
            drawDisc(QColor(0x47, 0x55, 0x69));
            p.setPen(Qt::white);
            if (number > 0) {
                QFont f(QStringLiteral("Noto Sans CJK SC"));
                f.setBold(true);
                f.setPixelSize(qMax(7, int(s * 0.58)));
                p.setFont(f);
                p.drawText(disc, Qt::AlignCenter, QString::number(number));
            } else {
                p.setPen(Qt::NoPen);
                p.setBrush(Qt::white);
                const qreal d = s * 0.12;
                for (int i = -1; i <= 1; ++i) {
                    p.drawEllipse(QRectF(disc.center().x() + i * d * 1.7 - d / 2, disc.center().y() - d / 2, d, d));
                }
            }
            break;
        }
        case RecordGlyph::Saving: {
            // 保存中：蓝色圆 + 向下箭头
            drawDisc(QColor(0x25, 0x63, 0xEB));
            const QPointF c0 = disc.center();
            p.setPen(QPen(Qt::white, qMax(1.2, s * 0.09), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawLine(QPointF(c0.x(), c0.y() - s * 0.22), QPointF(c0.x(), c0.y() + s * 0.12));
            p.drawLine(QPointF(c0.x() - s * 0.14, c0.y() - s * 0.01), QPointF(c0.x(), c0.y() + s * 0.13));
            p.drawLine(QPointF(c0.x() + s * 0.14, c0.y() - s * 0.01), QPointF(c0.x(), c0.y() + s * 0.13));
            p.drawLine(QPointF(c0.x() - s * 0.18, c0.y() + s * 0.24), QPointF(c0.x() + s * 0.18, c0.y() + s * 0.24));
            break;
        }
        case RecordGlyph::Pause:
            bars(Qt::white, 1.5);
            break;
        case RecordGlyph::Resume:
            triangle(QColor(0x4A, 0xDE, 0x80), 1.5);
            break;
        case RecordGlyph::Stop: {
            const qreal d = s * 0.52;
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawRoundedRect(QRectF((s - d) / 2, (s - d) / 2, d, d), d * 0.15, d * 0.15);
            break;
        }
        case RecordGlyph::Discard: {
            p.setPen(QPen(QColor(0xFC, 0xA5, 0xA5), qMax(1.2, s * 0.1), Qt::SolidLine, Qt::RoundCap));
            const qreal m = s * 0.28;
            p.drawLine(QPointF(m, m), QPointF(s - m, s - m));
            p.drawLine(QPointF(s - m, m), QPointF(m, s - m));
            break;
        }
        case RecordGlyph::Hide:
            p.setPen(QPen(Qt::white, qMax(1.2, s * 0.1), Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(s * 0.25, s * 0.62), QPointF(s * 0.75, s * 0.62));
            break;
        }
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}

QString formatDuration(qint64 ms) {
    const qint64 total = qMax<qint64>(0, ms / 1000);
    return QStringLiteral("%1:%2:%3")
        .arg(total / 3600, 2, 10, QLatin1Char('0'))
        .arg((total / 60) % 60, 2, 10, QLatin1Char('0'))
        .arg(total % 60, 2, 10, QLatin1Char('0'));
}

// ---------------------------------------------------------------- WatermarkPreview

WatermarkPreview::WatermarkPreview(QWidget *parent)
    : QWidget(parent) {
    setMinimumSize(240, 135);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void WatermarkPreview::setSettings(const RecorderSettings &s) {
    m_settings = s;
    update();
}

void WatermarkPreview::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const int w = width();
    const int h = qMin(height(), w * 9 / 16);
    const QRect frame((width() - h * 16 / 9) / 2, 0, h * 16 / 9, h);
    QLinearGradient g(frame.topLeft(), frame.bottomRight());
    g.setColorAt(0, QColor(0x33, 0x41, 0x55));
    g.setColorAt(1, QColor(0x1E, 0x29, 0x3B));
    p.fillRect(frame, g);
    // 模拟桌面窗口
    p.fillRect(frame.adjusted(frame.width() / 8, frame.height() / 6, -frame.width() / 4, -frame.height() / 4),
               QColor(0xF1, 0xF5, 0xF9));
    p.fillRect(QRect(frame.left() + frame.width() / 8, frame.top() + frame.height() / 6,
                     frame.width() * 5 / 8, frame.height() / 14),
               QColor(0xCB, 0xD5, 0xE1));

    const RecorderSettings &s = m_settings;
    QString text = s.watermarkText.trimmed();
    if (s.watermarkWithTime) {
        text = (text.isEmpty() ? QString() : text + QLatin1Char(' ')) + QStringLiteral("2026-12-06 09:30:00");
    }
    if (!s.watermarkEnabled || text.isEmpty()) {
        p.setPen(QColor(255, 255, 255, 140));
        p.drawText(frame, Qt::AlignCenter, s.watermarkEnabled ? QStringLiteral("请输入水印文字")
                                                              : QStringLiteral("未启用文字水印"));
        return;
    }
    const qreal scale = frame.height() / 1080.0;
    QFont f(QStringLiteral("Noto Sans CJK SC"));
    f.setBold(true);
    f.setPixelSize(qMax(6, qRound(s.watermarkFontSize * scale)));
    const int pad = qMax(3, qRound(24 * scale));
    const QFontMetrics fm(f);
    const QSize ts(fm.horizontalAdvance(text), fm.height());
    QPoint pos;
    switch (s.watermarkPosition) {
    case RecorderSettings::TopLeft: pos = QPoint(frame.left() + pad, frame.top() + pad); break;
    case RecorderSettings::TopRight: pos = QPoint(frame.right() - pad - ts.width(), frame.top() + pad); break;
    case RecorderSettings::BottomLeft: pos = QPoint(frame.left() + pad, frame.bottom() - pad - ts.height()); break;
    case RecorderSettings::Center: pos = frame.center() - QPoint(ts.width() / 2, ts.height() / 2); break;
    default: pos = QPoint(frame.right() - pad - ts.width(), frame.bottom() - pad - ts.height()); break;
    }
    QPainterPath path;
    path.addText(QPointF(pos.x(), pos.y() + fm.ascent()), f, text);
    const int alpha = qBound(26, qRound(s.watermarkOpacity * 2.55), 255);
    p.setClipRect(frame);
    p.strokePath(path, QPen(QColor(0, 0, 0, alpha * 3 / 4), qMax(1.0, 2.0 * scale * 2)));
    QColor c = s.watermarkColor;
    c.setAlpha(alpha);
    p.fillPath(path, c);
}

// ---------------------------------------------------------------- MicLevelMeter

MicLevelMeter::MicLevelMeter(QWidget *parent)
    : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(14);
}

MicLevelMeter::~MicLevelMeter() {
    stop();
}

bool MicLevelMeter::parsePeakDb(const QByteArray &line, double *db) {
    static const QRegularExpression re(QStringLiteral("peak=\\(GValueArray\\)<\\s*(-?inf|-?[0-9.]+)"));
    const QRegularExpressionMatch m = re.match(QString::fromLatin1(line));
    if (!m.hasMatch()) {
        return false;
    }
    const QString v = m.captured(1);
    bool ok = true;
    const double d = v.contains(QLatin1String("inf")) ? -100.0 : v.toDouble(&ok);
    if (!ok) {
        return false;
    }
    if (db) {
        *db = qBound(-100.0, d, 20.0);
    }
    return true;
}

int MicLevelMeter::verdict(double peakDb) {
    if (peakDb < -50) {
        return 0;
    }
    if (peakDb < -24) {
        return 1;
    }
    return peakDb > -1.5 ? 3 : 2;
}

void MicLevelMeter::setGainPercent(int percent) {
    m_gainDb = 20.0 * std::log10(qBound(50, percent, 300) / 100.0);
}

void MicLevelMeter::start(const QString &device) {
    if (m_running && device == m_device) {
        return;
    }
    stop();
    m_device = device;
    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_proc, &QProcess::readyRead, this, &MicLevelMeter::onOutput);
    QStringList args = {QStringLiteral("-m"), QStringLiteral("pulsesrc"), QStringLiteral("client-name=QShot")};
    if (!device.isEmpty()) {
        QString d = device;
        d.remove(QLatin1Char('"'));
        args << QStringLiteral("device=\"%1\"").arg(d);
    }
    args << QStringLiteral("!") << QStringLiteral("audioconvert")
         << QStringLiteral("!") << QStringLiteral("audio/x-raw,channels=1")
         << QStringLiteral("!") << QStringLiteral("level") << QStringLiteral("interval=80000000")
         << QStringLiteral("post-messages=true")
         << QStringLiteral("!") << QStringLiteral("fakesink") << QStringLiteral("sync=false");
    m_proc->start(QStringLiteral("gst-launch-1.0"), args);
    m_running = true;
    m_peakDb = m_holdDb = -100;
    m_holdTicks = 0;
    update();
}

void MicLevelMeter::stop() {
    if (m_proc) {
        m_proc->disconnect(this);
        m_proc->kill();
        m_proc->waitForFinished(500);
        delete m_proc;
        m_proc = nullptr;
    }
    m_buffer.clear();
    m_running = false;
    m_peakDb = m_holdDb = -100;
    if (m_verdict != -1) {
        m_verdict = -1;
        emit verdictChanged(-1);
    }
    update();
}

void MicLevelMeter::onOutput() {
    m_buffer.append(m_proc->readAll());
    bool got = false;
    double latest = -100;
    int nl;
    while ((nl = m_buffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_buffer.left(nl);
        m_buffer.remove(0, nl + 1);
        double db = 0;
        if (line.contains("level,") && parsePeakDb(line, &db)) {
            latest = got ? qMax(latest, db) : db;
            got = true;
        }
    }
    if (m_buffer.size() > 65536) {
        m_buffer.clear();
    }
    if (!got) {
        return;
    }
    latest += m_gainDb;
    m_peakDb = qMax(latest, m_peakDb - 3.0); // 快升慢降
    if (latest >= m_holdDb || ++m_holdTicks > 25) {
        m_holdDb = latest;
        m_holdTicks = 0;
    }
    const int v = verdict(m_holdDb);
    if (v != m_verdict) {
        m_verdict = v;
        emit verdictChanged(v);
    }
    update();
}

void MicLevelMeter::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 2.5, -0.5, -2.5);
    p.setPen(QColor(0x94, 0xA3, 0xB8));
    p.setBrush(QColor(0xE2, 0xE8, 0xF0));
    p.drawRoundedRect(r, 3, 3);
    if (!m_running) {
        return;
    }
    // -60 dB ~ 0 dB 映射到整条
    const double frac = qBound(0.0, (m_peakDb + 60.0) / 60.0, 1.0);
    if (frac <= 0) {
        return;
    }
    const int v = verdict(m_peakDb);
    const QColor fill = v == 3 ? QColor(0xDC, 0x26, 0x26) : (v == 1 ? QColor(0xD9, 0x77, 0x06) : QColor(0x16, 0xA3, 0x4A));
    QRectF bar = r.adjusted(1, 1, -1, -1);
    bar.setWidth(bar.width() * frac);
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawRoundedRect(bar, 2, 2);
}

// ---------------------------------------------------------------- RecordDialog

RecordDialog::RecordDialog(const RecorderSettings &initial, const QString &recordShortcut,
                           const QString &pauseShortcut, const HardwareInfo &hardware, bool probing,
                           QWidget *parent)
    : QDialog(parent), m_base(initial), m_wmColor(initial.watermarkColor), m_hardware(hardware),
      m_probing(probing) {
    setWindowTitle(QStringLiteral("QShot 录屏"));

    auto *main = new QVBoxLayout(this);
    main->setSpacing(10);
    auto *columns = new QHBoxLayout();
    columns->setSpacing(12);
    auto *leftCol = new QVBoxLayout();
    auto *rightCol = new QVBoxLayout();
    columns->addLayout(leftCol, 1);
    columns->addLayout(rightCol, 1);
    main->addLayout(columns);

    // ---- 录制设置
    auto *basic = new QGroupBox(QStringLiteral("录制设置"), this);
    auto *form = new QFormLayout(basic);

    auto *rangeRow = new QWidget(basic);
    auto *rangeLay = new QHBoxLayout(rangeRow);
    rangeLay->setContentsMargins(0, 0, 0, 0);
    m_fullRadio = new QRadioButton(QStringLiteral("整个屏幕"), rangeRow);
    m_regionRadio = new QRadioButton(QStringLiteral("选择区域"), rangeRow);
    (initial.regionMode ? m_regionRadio : m_fullRadio)->setChecked(true);
    rangeLay->addWidget(m_fullRadio);
    rangeLay->addWidget(m_regionRadio);
    rangeLay->addStretch(1);
    form->addRow(QStringLiteral("录制范围："), rangeRow);

    m_fpsCombo = new QComboBox(basic);
    for (int fps : {15, 24, 30, 60}) {
        m_fpsCombo->addItem(QStringLiteral("%1 帧/秒").arg(fps), fps);
    }
    m_fpsCombo->setCurrentIndex(qMax(0, m_fpsCombo->findData(initial.fps)));
    form->addRow(QStringLiteral("帧率："), m_fpsCombo);

    m_qualityCombo = new QComboBox(basic);
    m_qualityCombo->addItems({QStringLiteral("标准（文件小）"), QStringLiteral("高清（推荐）"),
                              QStringLiteral("超清（文件大）")});
    m_qualityCombo->setCurrentIndex(qBound(0, initial.quality, 2));
    form->addRow(QStringLiteral("画质："), m_qualityCombo);

    m_countdownCheck = new QCheckBox(QStringLiteral("开始前倒计时 3 秒"), basic);
    m_countdownCheck->setChecked(initial.countdown);
    m_controlBarCheck = new QCheckBox(QStringLiteral("显示录制控制条"), basic);
    m_controlBarCheck->setToolTip(QStringLiteral("录整个屏幕时控制条会被录进画面，可点“隐藏”"));
    m_controlBarCheck->setChecked(initial.showControlBar);
    form->addRow(QString(), m_countdownCheck);
    form->addRow(QString(), m_controlBarCheck);

    auto *dirRow = new QWidget(basic);
    auto *dirLay = new QHBoxLayout(dirRow);
    dirLay->setContentsMargins(0, 0, 0, 0);
    m_dirEdit = new QLineEdit(initial.videoDirectory.isEmpty() ? RecorderSettings::defaultVideoDirectory()
                                                               : initial.videoDirectory, dirRow);
    auto *browse = new QPushButton(QStringLiteral("…"), dirRow);
    browse->setToolTip(QStringLiteral("选择文件夹"));
    browse->setFixedWidth(36);
    auto *openDir = new QPushButton(QStringLiteral("打开"), dirRow);
    openDir->setFixedWidth(QFontMetrics(openDir->font()).horizontalAdvance(openDir->text()) + 24);
    m_dirEdit->setCursorPosition(0);
    m_dirEdit->setToolTip(m_dirEdit->text());
    dirLay->addWidget(m_dirEdit, 1);
    dirLay->addWidget(browse);
    dirLay->addWidget(openDir);
    connect(browse, &QPushButton::clicked, this, [this]() {
        const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("选择录像保存目录"), m_dirEdit->text());
        if (!d.isEmpty()) {
            m_dirEdit->setText(d);
        }
    });
    connect(openDir, &QPushButton::clicked, this, [this]() {
        QDir().mkpath(m_dirEdit->text());
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_dirEdit->text()));
    });
    form->addRow(QStringLiteral("保存到："), dirRow);
    leftCol->addWidget(basic);

    // ---- 声音
    auto *audioGroup = new QGroupBox(QStringLiteral("声音"), this);
    auto *audioForm = new QFormLayout(audioGroup);
    m_audioCombo = new QComboBox(audioGroup);
    m_audioCombo->addItems({QStringLiteral("不录声音"), QStringLiteral("电脑声音"),
                            QStringLiteral("麦克风"), QStringLiteral("电脑声音 + 麦克风")});
    m_audioCombo->setCurrentIndex(qBound(0, initial.audioMode, 3));
    audioForm->addRow(QStringLiteral("录制："), m_audioCombo);

    auto *micRow = new QWidget(audioGroup);
    auto *micLay = new QHBoxLayout(micRow);
    micLay->setContentsMargins(0, 0, 0, 0);
    m_micCombo = new QComboBox(micRow);
    m_micCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_micCombo->setMinimumContentsLength(14);
    m_micCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto *micRefresh = new QPushButton(QStringLiteral("刷新"), micRow);
    micLay->addWidget(m_micCombo, 1);
    micLay->addWidget(micRefresh);
    audioForm->addRow(QStringLiteral("麦克风："), micRow);
    connect(micRefresh, &QPushButton::clicked, this, &RecordDialog::reloadMicrophones);

    m_noiseCombo = new QComboBox(audioGroup);
    m_noiseCombo->addItems({QStringLiteral("关闭"), QStringLiteral("标准（推荐）"),
                            QStringLiteral("强"), QStringLiteral("极强（嘈杂环境）")});
    m_noiseCombo->setCurrentIndex(qBound(0, initial.noiseSuppression, 3));
    m_noiseCombo->setToolTip(QStringLiteral("WebRTC 语音降噪：滤掉风扇、空调、键盘等背景噪音，只作用于麦克风"));
    audioForm->addRow(QStringLiteral("降噪："), m_noiseCombo);

    auto *volRow = new QWidget(audioGroup);
    auto *volLay = new QHBoxLayout(volRow);
    volLay->setContentsMargins(0, 0, 0, 0);
    m_micVolume = new QSlider(Qt::Horizontal, volRow);
    m_micVolume->setRange(50, 300);
    m_micVolume->setSingleStep(10);
    m_micVolume->setPageStep(25);
    m_micVolume->setValue(initial.micVolume);
    m_micVolumeLabel = new QLabel(volRow);
    m_micVolumeLabel->setMinimumWidth(QFontMetrics(font()).horizontalAdvance(QStringLiteral("300%")) + 4);
    volLay->addWidget(m_micVolume, 1);
    volLay->addWidget(m_micVolumeLabel);
    audioForm->addRow(QStringLiteral("麦克风音量："), volRow);

    auto *meterRow = new QWidget(audioGroup);
    auto *meterLay = new QHBoxLayout(meterRow);
    meterLay->setContentsMargins(0, 0, 0, 0);
    m_micMeter = new MicLevelMeter(meterRow);
    m_micMeterLabel = new QLabel(meterRow);
    // 预留最长文案的宽度，文字变化时不挤动布局
    m_micMeterLabel->setMinimumWidth(QFontMetrics(font()).horizontalAdvance(QStringLiteral("太大，会破音")) + 4);
    meterLay->addWidget(m_micMeter, 1);
    meterLay->addWidget(m_micMeterLabel);
    audioForm->addRow(QStringLiteral("试音："), meterRow);
    connect(m_micMeter, &MicLevelMeter::verdictChanged, this, [this](int v) {
        static const char *texts[] = {"没有声音", "偏小", "合适", "太大，会破音"};
        m_micMeterLabel->setText(v < 0 ? QString() : QString::fromUtf8(texts[qBound(0, v, 3)]));
        m_micMeterLabel->setStyleSheet(v == 2 ? QStringLiteral("color: #15803D;")
                                              : (v == 3 ? QStringLiteral("color: #DC2626;")
                                                        : QStringLiteral("color: #B45309;")));
    });

    m_voiceCheck = new QCheckBox(QStringLiteral("人声增强（响度统一到 YouTube 标准）"), audioGroup);
    m_voiceCheck->setChecked(initial.voiceEnhance);
    m_voiceCheck->setToolTip(QStringLiteral("录了麦克风时，保存前把整段声音调到 -14 LUFS 并限幅防破音，\n"
                                            "说话声小也不用自己调音量；保存会多花几秒到几十秒。"));
    audioForm->addRow(QString(), m_voiceCheck);

    m_micHint = new QLabel(audioGroup);
    m_micHint->setWordWrap(true);
    m_micHint->setStyleSheet(QStringLiteral("color: #B45309; font-size: 12px;"));
    audioForm->addRow(m_micHint);
    leftCol->addWidget(audioGroup);
    leftCol->addStretch(1);

    // ---- 文字水印
    m_wmGroup = new QGroupBox(QStringLiteral("文字水印"), this);
    m_wmGroup->setCheckable(true);
    m_wmGroup->setChecked(initial.watermarkEnabled);
    auto *wmLay = new QVBoxLayout(m_wmGroup);
    auto *wmForm = new QFormLayout();
    m_wmText = new QLineEdit(initial.watermarkText, m_wmGroup);
    m_wmText->setPlaceholderText(QStringLiteral("例如：仅供内部学习使用"));
    m_wmText->setMaxLength(80);
    wmForm->addRow(QStringLiteral("文字："), m_wmText);
    m_wmPos = new QComboBox(m_wmGroup);
    m_wmPos->addItems({QStringLiteral("左上角"), QStringLiteral("右上角"), QStringLiteral("左下角"),
                       QStringLiteral("右下角"), QStringLiteral("正中间")});
    m_wmPos->setCurrentIndex(qBound(0, initial.watermarkPosition, 4));
    wmForm->addRow(QStringLiteral("位置："), m_wmPos);
    auto *styleRow = new QWidget(m_wmGroup);
    auto *styleLay = new QHBoxLayout(styleRow);
    styleLay->setContentsMargins(0, 0, 0, 0);
    m_wmSize = new QSpinBox(styleRow);
    m_wmSize->setRange(10, 120);
    m_wmSize->setValue(initial.watermarkFontSize);
    m_wmSize->setSuffix(QStringLiteral(" 号"));
    m_wmSize->setToolTip(QStringLiteral("以 1080p 画面为基准，4K 录制时自动等比放大"));
    m_wmColorBtn = new QPushButton(styleRow);
    m_wmColorBtn->setFixedWidth(64);
    m_wmColorBtn->setToolTip(QStringLiteral("水印颜色"));
    connect(m_wmColorBtn, &QPushButton::clicked, this, &RecordDialog::pickColor);
    styleLay->addWidget(m_wmSize, 1);
    styleLay->addWidget(new QLabel(QStringLiteral("颜色"), styleRow));
    styleLay->addWidget(m_wmColorBtn);
    wmForm->addRow(QStringLiteral("字号："), styleRow);
    auto *opRow = new QWidget(m_wmGroup);
    auto *opLay = new QHBoxLayout(opRow);
    opLay->setContentsMargins(0, 0, 0, 0);
    m_wmOpacity = new QSlider(Qt::Horizontal, opRow);
    m_wmOpacity->setRange(10, 100);
    m_wmOpacity->setValue(initial.watermarkOpacity);
    m_wmOpacityLabel = new QLabel(opRow);
    m_wmOpacityLabel->setMinimumWidth(QFontMetrics(font()).horizontalAdvance(QStringLiteral("100%")) + 4);
    opLay->addWidget(m_wmOpacity, 1);
    opLay->addWidget(m_wmOpacityLabel);
    wmForm->addRow(QStringLiteral("不透明度："), opRow);
    m_wmTime = new QCheckBox(QStringLiteral("附加实时日期时间"), m_wmGroup);
    m_wmTime->setChecked(initial.watermarkWithTime);
    wmForm->addRow(QString(), m_wmTime);
    wmLay->addLayout(wmForm);
    m_preview = new WatermarkPreview(m_wmGroup);
    wmLay->addWidget(m_preview);
    rightCol->addWidget(m_wmGroup);

    // ---- 性能
    auto *perfGroup = new QGroupBox(QStringLiteral("性能（自动检测硬件）"), this);
    auto *perfForm = new QFormLayout(perfGroup);
    auto *encRow = new QWidget(perfGroup);
    auto *encLay = new QHBoxLayout(encRow);
    encLay->setContentsMargins(0, 0, 0, 0);
    m_encoderCombo = new QComboBox(encRow);
    for (EncoderKind k : {EncoderKind::Auto, EncoderKind::Nvenc, EncoderKind::Vaapi, EncoderKind::X264}) {
        m_encoderCombo->addItem(k == EncoderKind::Auto ? QStringLiteral("自动（推荐）") : HardwareProbe::encoderLabel(k),
                                int(k));
    }
    m_encoderCombo->setCurrentIndex(qMax(0, m_encoderCombo->findData(initial.encoder)));
    m_reprobeBtn = new QPushButton(QStringLiteral("重新检测"), encRow);
    encLay->addWidget(m_encoderCombo, 1);
    encLay->addWidget(m_reprobeBtn);
    perfForm->addRow(QStringLiteral("编码方式："), encRow);
    connect(m_reprobeBtn, &QPushButton::clicked, this, &RecordDialog::reprobeRequested);
    m_hwLabel = new QLabel(perfGroup);
    m_hwLabel->setWordWrap(true);
    m_hwLabel->setStyleSheet(QStringLiteral("color: #64748B; font-size: 12px;"));
    m_hwLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    perfForm->addRow(m_hwLabel);
    m_planLabel = new QLabel(perfGroup);
    m_planLabel->setWordWrap(true);
    m_planLabel->setStyleSheet(QStringLiteral("font-size: 12px;"));
    perfForm->addRow(QStringLiteral("本次方案："), m_planLabel);
    rightCol->addWidget(perfGroup);
    rightCol->addStretch(1);

    auto *hint = new QLabel(
        QStringLiteral("快捷键：%1 开始/停止录制，%2 暂停/继续。录制中也可点托盘图标或控制条操作。"
                       "首次录制系统会询问要录哪个屏幕，选择后会记住。")
            .arg(recordShortcut.isEmpty() ? QStringLiteral("（未设置）") : recordShortcut,
                 pauseShortcut.isEmpty() ? QStringLiteral("（未设置）") : pauseShortcut),
        this);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: #64748B; font-size: 12px;"));
    main->addWidget(hint);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setStyleSheet(QStringLiteral("color: #DC2626; font-weight: bold;"));
    m_errorLabel->hide();
    main->addWidget(m_errorLabel);

    auto *buttons = new QDialogButtonBox(this);
    auto *startBtn = buttons->addButton(QStringLiteral("● 开始录制"), QDialogButtonBox::AcceptRole);
    m_startBtn = startBtn;
    startBtn->setDefault(true);
    startBtn->setStyleSheet(QStringLiteral("QPushButton { color: white; background: #E11D48; border-radius: 4px; padding: 5px 16px; font-weight: bold; }"
                                           "QPushButton:hover { background: #BE123C; }"
                                           "QPushButton:disabled { background: #FDA4AF; }"));
    buttons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
        const QString err = validationError();
        if (!err.isEmpty()) {
            m_errorLabel->setText(err);
            m_errorLabel->show();
            return;
        }
        emit startRequested(settings());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    main->addWidget(buttons);

    auto refresh = [this]() { refreshPreview(); };
    connect(m_wmGroup, &QGroupBox::toggled, this, refresh);
    connect(m_wmText, &QLineEdit::textChanged, this, refresh);
    connect(m_wmPos, &QComboBox::currentIndexChanged, this, refresh);
    connect(m_wmSize, &QSpinBox::valueChanged, this, refresh);
    connect(m_wmOpacity, &QSlider::valueChanged, this, refresh);
    connect(m_wmTime, &QCheckBox::toggled, this, refresh);
    connect(m_micVolume, &QSlider::valueChanged, this, refresh);
    connect(m_audioCombo, &QComboBox::currentIndexChanged, this, refresh);
    connect(m_micCombo, &QComboBox::currentIndexChanged, this, [this]() { syncMicMeter(); });
    connect(this, &QDialog::finished, this, [this]() { m_micMeter->stop(); });
    connect(m_dirEdit, &QLineEdit::textChanged, this, refresh);
    auto plan = [this]() { refreshPlan(); };
    connect(m_fpsCombo, &QComboBox::currentIndexChanged, this, plan);
    connect(m_encoderCombo, &QComboBox::currentIndexChanged, this, plan);
    connect(m_fullRadio, &QRadioButton::toggled, this, plan);

    reloadMicrophones();
    refreshPreview();
    setHardwareInfo(hardware, probing);
}

void RecordDialog::showEvent(QShowEvent *event) {
    QDialog::showEvent(event);
    syncMicMeter();
}

void RecordDialog::syncMicMeter() {
    if (!m_micMeter || !m_audioCombo || !m_micCombo) {
        return;
    }
    const int mode = m_audioCombo->currentIndex();
    const bool micUsed = mode == RecorderSettings::AudioMic || mode == RecorderSettings::AudioBoth;
    m_micMeter->setGainPercent(m_micVolume->value());
    if (micUsed && isVisible() && m_micCombo->property("micCount").toInt() > 0) {
        m_micMeter->start(m_micCombo->currentData().toString());
    } else {
        m_micMeter->stop();
    }
}

void RecordDialog::reloadMicrophones() {
    const QString current = m_micCombo->count() > 0 ? m_micCombo->currentData().toString() : m_base.micDevice;
    m_micCombo->clear();
    m_micCombo->addItem(QStringLiteral("系统默认麦克风"), QString());
    const QList<MicDevice> mics = HardwareProbe::listMicrophones();
    for (const MicDevice &d : mics) {
        m_micCombo->addItem(d.description, d.name);
    }
    int idx = m_micCombo->findData(current);
    if (idx < 0 && !current.isEmpty()) {
        m_micCombo->addItem(QStringLiteral("%1（未连接）").arg(current), current);
        idx = m_micCombo->count() - 1;
    }
    m_micCombo->setCurrentIndex(qMax(0, idx));
    m_micCombo->setProperty("micCount", mics.size());
    refreshPreview();
}

void RecordDialog::setHardwareInfo(const HardwareInfo &info, bool probing) {
    m_hardware = info;
    m_probing = probing;
    for (int i = 0; i < m_encoderCombo->count(); ++i) {
        const EncoderKind k = EncoderKind(m_encoderCombo->itemData(i).toInt());
        if (k == EncoderKind::Auto) {
            continue;
        }
        const EncoderBench *b = info.encoder(k);
        const bool ok = b && b->available && (b->working || !info.benchmarked);
        if (auto *model = qobject_cast<QStandardItemModel *>(m_encoderCombo->model())) {
            if (QStandardItem *item = model->item(i)) {
                item->setEnabled(ok);
            }
        }
    }
    m_reprobeBtn->setEnabled(!probing);
    m_reprobeBtn->setText(probing ? QStringLiteral("检测中...") : QStringLiteral("重新检测"));
    QString text = info.describe();
    if (probing) {
        text += QStringLiteral("\n正在测试编码速度，约需 10 秒...");
    }
    m_hwLabel->setText(text);
    refreshPlan();
    refreshPreview();
}

QSize RecordDialog::estimatedCaptureSize() const {
    QScreen *scr = QGuiApplication::primaryScreen();
    const qreal dpr = scr ? scr->devicePixelRatio() : 1.0;
    QRect logical = scr ? scr->geometry() : QRect(0, 0, 1920, 1080);
    if (m_regionRadio->isChecked() && m_base.lastRegion.width() >= 16 && m_base.lastRegion.height() >= 16) {
        logical = m_base.lastRegion;
    }
    return QSize(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
}

void RecordDialog::refreshPlan() {
    if (!m_planLabel) {
        return;
    }
    const EncodePlan plan = HardwareProbe::plan(m_hardware, estimatedCaptureSize(),
                                                m_fpsCombo->currentData().toInt(),
                                                EncoderKind(m_encoderCombo->currentData().toInt()));
    QString text = plan.summary;
    if (m_regionRadio->isChecked()) {
        text += QStringLiteral("\n（按上次选区估算，实际以框选大小为准）");
    }
    m_planLabel->setText(text);
    m_planLabel->setStyleSheet(plan.reduced ? QStringLiteral("font-size: 12px; color: #B45309;")
                                            : QStringLiteral("font-size: 12px; color: #15803D;"));
}

RecorderSettings RecordDialog::settings() const {
    RecorderSettings s = m_base;
    s.regionMode = m_regionRadio->isChecked();
    s.fps = m_fpsCombo->currentData().toInt();
    s.quality = m_qualityCombo->currentIndex();
    s.audioMode = m_audioCombo->currentIndex();
    s.micDevice = m_micCombo->currentData().toString();
    s.noiseSuppression = m_noiseCombo->currentIndex();
    s.micVolume = m_micVolume->value();
    s.voiceEnhance = m_voiceCheck->isChecked();
    s.encoder = m_encoderCombo->currentData().toInt();
    s.countdown = m_countdownCheck->isChecked();
    s.showControlBar = m_controlBarCheck->isChecked();
    const QString dir = expandHomePath(m_dirEdit->text());
    s.videoDirectory = dir.isEmpty() ? RecorderSettings::defaultVideoDirectory() : QDir::cleanPath(dir);
    s.watermarkEnabled = m_wmGroup->isChecked();
    s.watermarkText = m_wmText->text().trimmed();
    s.watermarkPosition = m_wmPos->currentIndex();
    s.watermarkFontSize = m_wmSize->value();
    s.watermarkColor = m_wmColor;
    s.watermarkOpacity = m_wmOpacity->value();
    s.watermarkWithTime = m_wmTime->isChecked();
    return s;
}

void RecordDialog::refreshPreview() {
    m_wmOpacityLabel->setText(QStringLiteral("%1%").arg(m_wmOpacity->value()));
    m_micVolumeLabel->setText(QStringLiteral("%1%").arg(m_micVolume->value()));
    m_wmColorBtn->setStyleSheet(QStringLiteral("QPushButton { background: %1; border: 1px solid #94A3B8; border-radius: 3px; min-height: 20px; }")
                                    .arg(m_wmColor.name()));
    const int mode = m_audioCombo->currentIndex();
    const bool micUsed = mode == RecorderSettings::AudioMic || mode == RecorderSettings::AudioBoth;
    m_micCombo->setEnabled(micUsed);
    m_noiseCombo->setEnabled(micUsed && (!m_hardware.benchmarked || m_hardware.webrtcDsp));
    m_micVolume->setEnabled(micUsed);
    m_voiceCheck->setEnabled(micUsed);
    syncMicMeter();
    QStringList hints;
    if (micUsed && m_micCombo->property("micCount").toInt() == 0) {
        hints << QStringLiteral("未检测到麦克风，插上后点“刷新”。");
    }
    if (micUsed && m_hardware.benchmarked && !m_hardware.webrtcDsp) {
        hints << QStringLiteral("缺少降噪组件（gstreamer1.0-plugins-bad），降噪不可用。");
    }
    m_micHint->setText(hints.join(QLatin1Char('\n')));
    m_micHint->setVisible(!hints.isEmpty());
    m_preview->setSettings(settings());

    if (m_errorLabel && m_startBtn) {
        const QString err = validationError();
        m_errorLabel->setText(err);
        m_errorLabel->setVisible(!err.isEmpty());
        m_startBtn->setEnabled(err.isEmpty());
        m_startBtn->setToolTip(err);
    }
}

QString RecordDialog::validationError() const {
    // 防呆：开始前把会导致录制失败或白录的设置拦下来
    if (m_wmGroup->isChecked() && m_wmText->text().trimmed().isEmpty() && !m_wmTime->isChecked()) {
        return QStringLiteral("已勾选文字水印但没有填写文字：请填写，或勾选“附加实时日期时间”，或取消水印。");
    }
    const QString dir = expandHomePath(m_dirEdit->text());
    if (dir.isEmpty() || !QDir::isAbsolutePath(dir)) {
        return QStringLiteral("保存目录必须是完整路径，例如 %1").arg(RecorderSettings::defaultVideoDirectory());
    }
    QString probe = dir;
    while (!QFileInfo::exists(probe)) {
        const QString parent = QFileInfo(probe).absolutePath();
        if (parent == probe) {
            break;
        }
        probe = parent;
    }
    const QFileInfo pi(probe);
    if (!pi.isDir() || !pi.isWritable()) {
        return QStringLiteral("保存目录无法写入：%1").arg(dir);
    }
    QStorageInfo storage(probe);
    if (storage.isValid() && storage.bytesAvailable() < 1024LL * 1024 * 1024) {
        return QStringLiteral("保存目录所在磁盘只剩 %1 MB，至少需要 1024 MB。").arg(storage.bytesAvailable() / (1024 * 1024));
    }
    const int mode = m_audioCombo->currentIndex();
    if (mode == RecorderSettings::AudioMic && m_micCombo->property("micCount").toInt() == 0) {
        return QStringLiteral("没有检测到麦克风：请插上麦克风后点“刷新”，或把“录制”改成不含麦克风的选项。");
    }
    return {};
}

void RecordDialog::pickColor() {
    const QColor c = QColorDialog::getColor(m_wmColor, this, QStringLiteral("水印颜色"));
    if (c.isValid()) {
        m_wmColor = c;
        refreshPreview();
    }
}

// ---------------------------------------------------------------- RegionSelector

RegionSelector::RegionSelector(QScreen *screen, const QRect &initialGlobal, QWidget *parent)
    : QWidget(parent) {
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_DeleteOnClose, true);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::CrossCursor);
    QScreen *scr = screen ? screen : QGuiApplication::primaryScreen();
    if (scr) {
        setScreen(scr);
        m_origin = scr->geometry().topLeft();
        m_dpr = scr->devicePixelRatio();
        setGeometry(scr->geometry());
        const QRect local = initialGlobal.translated(-m_origin).intersected(QRect(QPoint(0, 0), scr->geometry().size()));
        if (local.width() >= 32 && local.height() >= 32) {
            m_sel = local;
        }
    }
}

void RegionSelector::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(rect(), QColor(0, 0, 0, 110));
    if (!m_sel.isEmpty()) {
        p.fillRect(m_sel, Qt::transparent);
    }
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setRenderHint(QPainter::Antialiasing, true);

    QFont f(QStringLiteral("Noto Sans CJK SC"));
    f.setPixelSize(15);
    p.setFont(f);
    const QString tip = QStringLiteral("拖动框选录制区域 · 框内拖动可移动 · Enter / 双击 开始录制 · Esc / 右键 取消");
    const QFontMetrics fm(f);
    const QRect tipRect(width() / 2 - fm.horizontalAdvance(tip) / 2 - 14, 24,
                        fm.horizontalAdvance(tip) + 28, fm.height() + 14);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(15, 23, 42, 220));
    p.drawRoundedRect(tipRect, 8, 8);
    p.setPen(Qt::white);
    p.drawText(tipRect, Qt::AlignCenter, tip);

    if (m_sel.isEmpty()) {
        return;
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0xE1, 0x1D, 0x48), 2));
    p.drawRect(QRectF(m_sel).adjusted(-1, -1, 1, 1));

    const QString sizeText = QStringLiteral("%1 × %2").arg(qRound(m_sel.width() * m_dpr) & ~1)
                                 .arg(qRound(m_sel.height() * m_dpr) & ~1);
    const QRect badge(m_sel.left(), qMax(0, m_sel.top() - fm.height() - 12),
                      fm.horizontalAdvance(sizeText) + 16, fm.height() + 8);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xE1, 0x1D, 0x48));
    p.drawRoundedRect(badge, 4, 4);
    p.setPen(Qt::white);
    p.drawText(badge, Qt::AlignCenter, sizeText);
}

void RegionSelector::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::RightButton) {
        cancel();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        return;
    }
    m_pressPos = event->position().toPoint();
    m_pressSel = m_sel;
    m_drag = (!m_sel.isEmpty() && m_sel.contains(m_pressPos)) ? Drag::Move : Drag::Create;
}

void RegionSelector::mouseMoveEvent(QMouseEvent *event) {
    const QPoint pos = event->position().toPoint();
    if (m_drag == Drag::Create) {
        m_sel = QRect(m_pressPos, pos).normalized().intersected(rect());
        update();
    } else if (m_drag == Drag::Move) {
        QRect moved = m_pressSel.translated(pos - m_pressPos);
        moved.moveLeft(qBound(0, moved.left(), width() - moved.width()));
        moved.moveTop(qBound(0, moved.top(), height() - moved.height()));
        m_sel = moved;
        update();
    } else {
        setCursor(!m_sel.isEmpty() && m_sel.contains(pos) ? Qt::SizeAllCursor : Qt::CrossCursor);
    }
}

void RegionSelector::mouseReleaseEvent(QMouseEvent *) {
    if (m_drag == Drag::Create && (m_sel.width() < 32 || m_sel.height() < 32)) {
        // 防呆：误点或太小的框不算，保留上一次的选区
        m_sel = m_pressSel;
        update();
    }
    m_drag = Drag::None;
}

void RegionSelector::mouseDoubleClickEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && !m_sel.isEmpty()) {
        confirm();
    }
}

void RegionSelector::keyPressEvent(QKeyEvent *event) {
    switch (event->key()) {
    case Qt::Key_Escape:
        cancel();
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (!m_sel.isEmpty()) {
            confirm();
        }
        return;
    default:
        QWidget::keyPressEvent(event);
    }
}

void RegionSelector::confirm() {
    if (m_done) {
        return;
    }
    m_done = true;
    const QRect global = m_sel.translated(m_origin);
    hide();
    emit regionSelected(global);
    close();
}

void RegionSelector::cancel() {
    if (m_done) {
        return;
    }
    m_done = true;
    hide();
    emit cancelled();
    close();
}

// ---------------------------------------------------------------- CountdownOverlay

CountdownOverlay::CountdownOverlay(QScreen *screen, int seconds, QWidget *parent)
    : QWidget(parent), m_remaining(qMax(1, seconds)) {
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                   Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_DeleteOnClose, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    QScreen *scr = screen ? screen : QGuiApplication::primaryScreen();
    if (scr) {
        setScreen(scr);
        setGeometry(scr->geometry());
    }
    m_timer.setInterval(1000);
    connect(&m_timer, &QTimer::timeout, this, [this]() {
        if (--m_remaining <= 0) {
            m_timer.stop();
            close();
            return;
        }
        update();
    });
    m_timer.start();
}

void CountdownOverlay::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(rect(), Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setRenderHint(QPainter::Antialiasing, true);
    const int d = 180;
    const QRect circle(width() / 2 - d / 2, height() / 2 - d / 2, d, d);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(15, 23, 42, 200));
    p.drawEllipse(circle);
    QFont f(QStringLiteral("Noto Sans CJK SC"));
    f.setPixelSize(96);
    f.setBold(true);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(circle, Qt::AlignCenter, QString::number(m_remaining));
    QFont sf(QStringLiteral("Noto Sans CJK SC"));
    sf.setPixelSize(16);
    p.setFont(sf);
    p.drawText(QRect(0, circle.bottom() + 12, width(), 30), Qt::AlignHCenter | Qt::AlignTop,
               QStringLiteral("即将开始录制"));
}

// ---------------------------------------------------------------- RecordControlBar

RecordControlBar::RecordControlBar(std::function<qint64()> elapsedFn, QWidget *parent)
    : QWidget(parent), m_elapsedFn(std::move(elapsedFn)) {
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setWindowTitle(QStringLiteral("QShot 录屏控制"));

    auto *lay = new QHBoxLayout(this);
    lay->setContentsMargins(14, 8, 10, 8);
    lay->setSpacing(8);
    m_dot = new QLabel(this);
    m_dot->setFixedSize(16, 16);
    m_state = new QLabel(this);
    m_state->setStyleSheet(QStringLiteral("color: #FCA5A5; font-weight: bold;"));
    m_state->setMinimumWidth(QFontMetrics(m_state->font()).horizontalAdvance(QStringLiteral("已暂停")) + 6);
    m_state->setText(QStringLiteral("录制中"));
    m_time = new QLabel(QStringLiteral("00:00:00"), this);
    QFont tf(QStringLiteral("Noto Sans Mono"));
    tf.setPixelSize(16);
    tf.setBold(true);
    m_time->setFont(tf);
    m_time->setStyleSheet(QStringLiteral("color: white;"));

    const QString btnCss = QStringLiteral(
        "QPushButton { color: white; background: rgba(255,255,255,0.12); border: none; border-radius: 5px; padding: 4px 10px; }"
        "QPushButton:hover { background: rgba(255,255,255,0.25); }");
    m_pauseBtn = new QPushButton(QStringLiteral("暂停"), this);
    auto *stopBtn = new QPushButton(QStringLiteral("停止"), this);
    auto *discardBtn = new QPushButton(QStringLiteral("放弃"), this);
    auto *hideBtn = new QPushButton(QStringLiteral("隐藏"), this);
    for (QPushButton *b : {m_pauseBtn, stopBtn, discardBtn, hideBtn}) {
        b->setStyleSheet(btnCss);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
    }
    stopBtn->setStyleSheet(btnCss + QStringLiteral("QPushButton { background: #E11D48; } QPushButton:hover { background: #BE123C; }"));
    m_pauseBtn->setIcon(recordGlyphIcon(RecordGlyph::Pause));
    stopBtn->setIcon(recordGlyphIcon(RecordGlyph::Stop));
    discardBtn->setIcon(recordGlyphIcon(RecordGlyph::Discard));
    hideBtn->setIcon(recordGlyphIcon(RecordGlyph::Hide));
    for (QPushButton *b : {m_pauseBtn, stopBtn, discardBtn, hideBtn}) {
        b->setIconSize(QSize(14, 14));
    }
    m_pauseBtn->setToolTip(QStringLiteral("暂停 / 继续录制"));
    stopBtn->setToolTip(QStringLiteral("停止并保存"));
    hideBtn->setToolTip(QStringLiteral("隐藏控制条，可从托盘图标重新显示"));
    discardBtn->setToolTip(QStringLiteral("放弃本次录制，不保存文件"));

    lay->addWidget(m_dot);
    lay->addWidget(m_state);
    lay->addWidget(m_time);
    lay->addSpacing(6);
    lay->addWidget(m_pauseBtn);
    lay->addWidget(stopBtn);
    lay->addWidget(discardBtn);
    lay->addWidget(hideBtn);

    connect(m_pauseBtn, &QPushButton::clicked, this, &RecordControlBar::pauseToggled);
    connect(stopBtn, &QPushButton::clicked, this, &RecordControlBar::stopClicked);
    connect(discardBtn, &QPushButton::clicked, this, &RecordControlBar::discardClicked);
    connect(hideBtn, &QPushButton::clicked, this, &QWidget::hide);

    m_timer.setInterval(500);
    connect(&m_timer, &QTimer::timeout, this, &RecordControlBar::tick);
    m_timer.start();
    tick();
    adjustSize();
}

void RecordControlBar::setPaused(bool paused) {
    m_paused = paused;
    m_pauseBtn->setText(paused ? QStringLiteral("继续") : QStringLiteral("暂停"));
    m_pauseBtn->setIcon(recordGlyphIcon(paused ? RecordGlyph::Resume : RecordGlyph::Pause));
    m_state->setText(paused ? QStringLiteral("已暂停") : QStringLiteral("录制中"));
    m_state->setStyleSheet(paused ? QStringLiteral("color: #FCD34D; font-weight: bold;")
                                  : QStringLiteral("color: #FCA5A5; font-weight: bold;"));
    tick();
}

void RecordControlBar::tick() {
    m_blink = !m_blink;
    m_time->setText(formatDuration(m_elapsedFn ? m_elapsedFn() : 0));
    const RecordGlyph g = m_paused ? RecordGlyph::Paused
                                   : (m_blink ? RecordGlyph::Recording : RecordGlyph::RecordingDim);
    m_dot->setPixmap(recordGlyphIcon(g).pixmap(16, 16));
}

void RecordControlBar::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(15, 23, 42, 235));
    p.drawRoundedRect(rect(), 10, 10);
}

void RecordControlBar::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && windowHandle()) {
        windowHandle()->startSystemMove();
    }
}

} // namespace qshot
