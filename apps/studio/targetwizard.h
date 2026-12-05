#pragma once

// "Create QNX target": builds the QNX 8.0 VirtualBox target from the QNX SDP installed on this
// PC (mkqnximage), the way the tutorial "From Desktop to Edge" does it: checks what is needed,
// builds the image (2 CPUs, a data partition big enough for recordings), boots it once and
// restarts it (sshd creates its host keys on the first boot), installs the SignalLab programs
// and makes it the target of the Target page.

#include <QDialog>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;

namespace studio {

struct TargetSettings;

class TargetWizard : public QDialog {
    Q_OBJECT
public:
    struct Options {
        QString name = "signallab-qnx";
        QString ip = "192.168.56.10";
        int cpus = 2;
        int ramMb = 1024;
        int dataMb = 512;   // data partition, beyond its contents (recordings, runs)
        QString folder;     // VM working folder (mkqnximage's local/ and output/)
        QString sdp;        // QNX SDP 8.0 folder (qnxsdp-env.bat)
        QString key;        // private SSH key; its .pub goes into the image
    };
    struct Check {
        QString what;
        bool ok = false;
        QString detail;  // what was found, or what to do
    };

    explicit TargetWizard(QWidget* parent = nullptr);
    ~TargetWizard() override;

    // What a target needs on this PC, for these options (also used without the dialog).
    static std::vector<Check> requirements(const Options& o);
    static QString defaultSdp();
    static QString defaultFolder(const QString& name);

    Options options() const;
    void setOptions(const Options& o);
    // Runs every step; true when the target is ready. log gets each line (from a worker thread).
    static bool create(const Options& o, const std::function<void(const QString&)>& log, const std::atomic<bool>& cancel);
    // Without a window: build the target with these options and print the log (--create-target).
    static int runHeadless(const Options& o);

signals:
    void targetCreated();  // the Target page's settings now name the new target

private:
    void refreshChecks();
    void start();
    void appendLog(const QString& line);

    QLineEdit *name_, *ip_, *sdp_, *folder_, *key_;
    QSpinBox *cpus_, *ram_, *data_;
    QLabel* checks_;
    QPushButton *recheckBtn_, *keyBtn_, *createBtn_, *closeBtn_;
    QPlainTextEdit* log_;
    std::shared_ptr<std::atomic<bool>> cancel_;
    bool running_ = false;
};

}  // namespace studio
