#pragma once

#include "AppConfig.h"

#include <QCheckBox>
#include <QDialog>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QList>
#include <QPair>

namespace qshot {

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(const AppConfig &initialConfig, QWidget *parent = nullptr);

    AppConfig updatedConfig() const { return m_result; }
    // 防呆：重复、缺少修饰键的快捷键；返回空串表示没问题
    static QString shortcutProblem(const QList<QPair<QString, QString>> &named);

signals:
    void configSaved(const AppConfig &config);

private slots:
    void browseSaveDirectory();
    void onAccept();

private:
    AppConfig m_result;
    QKeySequenceEdit *m_captureEdit = nullptr;
    QKeySequenceEdit *m_secondaryCaptureEdit = nullptr;
    QKeySequenceEdit *m_pinEdit = nullptr;
    QKeySequenceEdit *m_recordEdit = nullptr;
    QKeySequenceEdit *m_recordPauseEdit = nullptr;
    QLineEdit *m_saveDirEdit = nullptr;
    QCheckBox *m_autoCopyCheck = nullptr;
    QCheckBox *m_smartWinCheck = nullptr;
    QCheckBox *m_magnifierCheck = nullptr;
    QCheckBox *m_autostartCheck = nullptr;
};

} // namespace qshot
