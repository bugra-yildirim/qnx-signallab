#pragma once

// Target page: the QNX virtual machine and the programs installed on it.

#include "targetlink.h"

#include <QWidget>

#include <vector>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;

namespace studio {

// The chain from this PC to the program on the target, one status light per link.
class ChainView : public QWidget {
    Q_OBJECT
public:
    enum class State { Unknown, Ok, Warn, Fail };
    struct Node {
        QString title, detail;
        State state = State::Unknown;
    };
    explicit ChainView(QWidget* parent = nullptr);
    void setNodes(std::vector<Node> nodes);
    const std::vector<Node>& nodes() const { return nodes_; }
    QSize sizeHint() const override { return {900, 92}; }
    QSize minimumSizeHint() const override { return {600, 92}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::vector<Node> nodes_;
};

class TargetPage : public QWidget {
    Q_OBJECT
public:
    explicit TargetPage(QWidget* parent = nullptr);

    TargetSettings settings() const;
    void reloadSettings();  // after Preferences changed them
    ChainView* chain() const { return chain_; }
    void openCreateWizard();  // Create QNX target

signals:
    void status(const QString& text, bool ok);

public slots:
    void check();

private:
    // `after` (optional) runs in the UI thread with the result, before the status check.
    void runTask(const QString& title, std::function<CmdResult(const TargetLink&)> task,
                 std::function<void(const CmdResult&)> after = {});
    void startVm(bool discardState);
    void log(const QString& text);
    void setBusy(bool busy);

    QLineEdit *host_, *key_, *vm_, *vbox_, *bins_;
    bool hypervisorLogged_ = false;
    QSpinBox *prio_, *fit_;
    QLabel *vmState_, *conn_, *qnxInfo_, *programs_;
    QPushButton *startVm_, *stopVm_, *checkBtn_, *installBtn_, *createBtn_;
    QPlainTextEdit* log_;
    ChainView* chain_;
};

}  // namespace studio
