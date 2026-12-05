#pragma once

// Editor dock for a Python block's code: syntax colours, Apply (re-reads the block's settings
// through Python), and editing in an external editor with the file watched.

#include <nlohmann/json.hpp>

#include <QWidget>

class QFileSystemWatcher;
class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace studio {

class Project;

class PythonEditor : public QWidget {
    Q_OBJECT
public:
    explicit PythonEditor(Project* project, QWidget* parent = nullptr);
    void open(int row);  // the block at this row of the project's pipeline
    int row() const { return row_; }
    QString code() const;
    void setCode(const QString& code);
    void apply();  // describe through Python, then hand the code to the pipeline

signals:
    // spec: the block's description from Python, as JSON text (nlohmann::json cannot be a signal
    // argument here: Qt's metatype check trips over json's implicit conversions on Windows).
    void applied(int row, const QString& code, const QString& specJson);

private:
    void openExternally();

    Project* project_;
    int row_ = -1;
    QString name_;
    QLabel* title_;
    QLabel* status_;
    QPlainTextEdit* edit_;
    QPushButton *apply_, *revert_, *external_;
    QFileSystemWatcher* watcher_;
    QString externalPath_;
};

}  // namespace studio
