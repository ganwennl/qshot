#include "SettingsDialog.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace qshot {

SettingsDialog::SettingsDialog(const AppConfig &initialConfig, QWidget *parent)
    : QDialog(parent), m_result(initialConfig) {
    setWindowTitle(QStringLiteral("QShot 轻截 — 快捷键与偏好设置"));
    setMinimumWidth(500);

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(12);

    // Group 1: Global Hotkeys
    auto *hotkeyGroup = new QGroupBox(QStringLiteral("全局快捷键（直接同步至 Ubuntu / GNOME Wayland 系统级热键）"), this);
    auto *hotkeyForm = new QFormLayout(hotkeyGroup);
    hotkeyForm->setSpacing(8);

    auto makeShortcutRow = [this](QKeySequenceEdit *&editOut,
                                  const QString &initial,
                                  const QString &presetLabel,
                                  const QString &presetVal) {
        auto *row = new QWidget(this);
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(6);

        editOut = new QKeySequenceEdit(QKeySequence(initial, QKeySequence::PortableText), row);
        editOut->setMaximumSequenceLength(1);
        hl->addWidget(editOut, 1);

        if (!presetLabel.isEmpty()) {
            auto *presetBtn = new QPushButton(presetLabel, row);
            connect(presetBtn, &QPushButton::clicked, this, [editOut, presetVal]() {
                editOut->setKeySequence(QKeySequence(presetVal, QKeySequence::PortableText));
            });
            hl->addWidget(presetBtn);
        }

        auto *clearBtn = new QPushButton(QStringLiteral("清空"), row);
        connect(clearBtn, &QPushButton::clicked, editOut, &QKeySequenceEdit::clear);
        hl->addWidget(clearBtn);
        return row;
    };

    hotkeyForm->addRow(
        QStringLiteral("主截图快捷键："),
        makeShortcutRow(m_captureEdit, initialConfig.captureShortcut,
                        QStringLiteral("默认 Ctrl+Alt+A"), QStringLiteral("Ctrl+Alt+A")));

    hotkeyForm->addRow(
        QStringLiteral("备用截图快捷键："),
        makeShortcutRow(m_secondaryCaptureEdit, initialConfig.secondaryCaptureShortcut,
                        QStringLiteral("设为 F1"), QStringLiteral("F1")));

    hotkeyForm->addRow(
        QStringLiteral("剪贴板贴图快捷键："),
        makeShortcutRow(m_pinEdit, initialConfig.pinShortcut,
                        QStringLiteral("设为 F3"), QStringLiteral("F3")));

    hotkeyForm->addRow(
        QStringLiteral("录屏 开始/停止："),
        makeShortcutRow(m_recordEdit, initialConfig.recordShortcut,
                        QStringLiteral("默认 Ctrl+Alt+R"), QStringLiteral("Ctrl+Alt+R")));

    hotkeyForm->addRow(
        QStringLiteral("录屏 暂停/继续："),
        makeShortcutRow(m_recordPauseEdit, initialConfig.recordPauseShortcut,
                        QStringLiteral("默认 Ctrl+Alt+Space"), QStringLiteral("Ctrl+Alt+Space")));

    auto *tipLabel = new QLabel(
        QStringLiteral("提示：截图内部支持快捷键 1~9 切换矩形/椭圆/箭头/直线/画笔/荧光笔/马赛克/序号/文字，"
                       "C 复制色值，P 贴图，Ctrl+Z 撤销，Enter 或双击完成复制。"),
        hotkeyGroup);
    tipLabel->setWordWrap(true);
    tipLabel->setStyleSheet(QStringLiteral("color: #64748B; font-size: 12px;"));
    hotkeyForm->addRow(tipLabel);

    mainLayout->addWidget(hotkeyGroup);

    // Group 2: General & Storage
    auto *genGroup = new QGroupBox(QStringLiteral("常规与保存设置"), this);
    auto *genLayout = new QVBoxLayout(genGroup);
    genLayout->setSpacing(8);

    auto *dirRow = new QHBoxLayout();
    dirRow->addWidget(new QLabel(QStringLiteral("默认保存目录："), genGroup));
    m_saveDirEdit = new QLineEdit(initialConfig.saveDirectory, genGroup);
    dirRow->addWidget(m_saveDirEdit, 1);
    auto *browseBtn = new QPushButton(QStringLiteral("浏览..."), genGroup);
    connect(browseBtn, &QPushButton::clicked, this, &SettingsDialog::browseSaveDirectory);
    dirRow->addWidget(browseBtn);
    genLayout->addLayout(dirRow);

    m_autoCopyCheck = new QCheckBox(QStringLiteral("保存图片或贴图时同时复制到系统剪贴板"), genGroup);
    m_autoCopyCheck->setChecked(initialConfig.autoCopyOnSave);
    genLayout->addWidget(m_autoCopyCheck);

    m_smartWinCheck = new QCheckBox(QStringLiteral("截图前自动高亮并吸附鼠标下方的窗口（类似 QQ 截图）"), genGroup);
    m_smartWinCheck->setChecked(initialConfig.smartWindowSnap);
    genLayout->addWidget(m_smartWinCheck);

    m_magnifierCheck = new QCheckBox(QStringLiteral("选区时显示像素级坐标与 RGB / HEX 取色放大镜"), genGroup);
    m_magnifierCheck->setChecked(initialConfig.showMagnifier);
    genLayout->addWidget(m_magnifierCheck);

    m_autostartCheck = new QCheckBox(QStringLiteral("登录桌面时自动后台启动（驻留系统托盘，毫秒级唤起截图）"), genGroup);
    m_autostartCheck->setChecked(initialConfig.autostart);
    genLayout->addWidget(m_autostartCheck);

    mainLayout->addWidget(genGroup);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Save)->setText(QStringLiteral("保存并立即生效"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::onAccept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(buttons);
}

void SettingsDialog::browseSaveDirectory() {
    const QString chosen = QFileDialog::getExistingDirectory(
        this,
        QStringLiteral("选择默认截图保存文件夹"),
        m_saveDirEdit->text().trimmed().isEmpty() ? AppConfig::defaultSaveDirectory() : m_saveDirEdit->text());
    if (!chosen.isEmpty()) {
        m_saveDirEdit->setText(chosen);
    }
}

void SettingsDialog::onAccept() {
    m_result.captureShortcut = m_captureEdit->keySequence().toString(QKeySequence::PortableText).trimmed();
    m_result.secondaryCaptureShortcut = m_secondaryCaptureEdit->keySequence().toString(QKeySequence::PortableText).trimmed();
    m_result.pinShortcut = m_pinEdit->keySequence().toString(QKeySequence::PortableText).trimmed();
    m_result.recordShortcut = m_recordEdit->keySequence().toString(QKeySequence::PortableText).trimmed();
    m_result.recordPauseShortcut = m_recordPauseEdit->keySequence().toString(QKeySequence::PortableText).trimmed();
    // 录屏参数在录屏面板里改，这里以磁盘上最新的为准，避免覆盖
    m_result.recorder = AppConfig::load().recorder;
    m_result.saveDirectory = m_saveDirEdit->text().trimmed().isEmpty()
        ? AppConfig::defaultSaveDirectory()
        : m_saveDirEdit->text().trimmed();
    m_result.autoCopyOnSave = m_autoCopyCheck->isChecked();
    m_result.smartWindowSnap = m_smartWinCheck->isChecked();
    m_result.showMagnifier = m_magnifierCheck->isChecked();
    m_result.autostart = m_autostartCheck->isChecked();

    if (!m_result.save()) {
        QMessageBox::warning(this, QStringLiteral("保存失败"), QStringLiteral("无法写入配置文件 ~/.config/qshot/config.json"));
        return;
    }

    QString err;
    if (!m_result.applyDesktopIntegration(&err)) {
        QMessageBox::warning(this, QStringLiteral("桌面集成提示"), err);
    }

    emit configSaved(m_result);
    accept();
}

} // namespace qshot
