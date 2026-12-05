#pragma once

// File → Preferences (Ctrl+,): the settings that otherwise live on several pages or only in
// environment variables, in one dialog. Saved in QSettings when the dialog is accepted.

#include <QDialog>

class QLineEdit;
class QLabel;
class QComboBox;

namespace studio {

class PreferencesDialog : public QDialog {
    Q_OBJECT
public:
    explicit PreferencesDialog(QWidget* parent = nullptr);
    void save();  // writes the fields (also called by accept())
    void accept() override;

signals:
    void targetSettingsChanged();
    void layoutResetRequested();

private:
    QLineEdit *python_, *host_, *key_, *vm_, *vbox_, *bins_;
    QLabel* pythonFound_;
    QComboBox* appearance_;

public:
    // "dark" or "light" (QSettings appearance), read at start
    static QString appearance();
};

}  // namespace studio
