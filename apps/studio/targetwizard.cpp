#include "targetwizard.h"

#include "targetlink.h"
#include "theme.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTextStream>
#include <QThread>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <cstdio>
#include <vector>

namespace studio {

namespace {

QString vboxManage() {
    const QString s = TargetSettings::load().vboxManage;
    if (!s.isEmpty() && QFileInfo::exists(s)) return s;
    const QString msi = qEnvironmentVariable("VBOX_MSI_INSTALL_PATH");
    if (!msi.isEmpty() && QFileInfo::exists(QDir(msi).filePath("VBoxManage.exe"))) return QDir(msi).filePath("VBoxManage.exe");
    return TargetLink::detectVBoxManage();
}

QString tool(const QString& name) {
    QString p = QStandardPaths::findExecutable(name);
    if (p.isEmpty()) p = QStandardPaths::findExecutable(name, {"C:/Windows/System32/OpenSSH"});
    return p;
}

bool portOpen(const QString& ip, int port, int ms) {
    QTcpSocket s;
    s.connectToHost(ip, static_cast<quint16>(port));
    const bool ok = s.waitForConnected(ms);
    s.abort();
    return ok;
}

// mkqnximage names the host-only adapter it attaches to (VirtualBox's default one on Windows).
const char* kHostOnly = "VirtualBox Host-Only Ethernet Adapter";

}  // namespace

QString TargetWizard::defaultSdp() {
    const QString env = qEnvironmentVariable("QNX_SDP_DIR");
    if (!env.isEmpty()) return QDir::fromNativeSeparators(env);
    return QDir::homePath() + "/qnx800";
}

QString TargetWizard::defaultFolder(const QString& name) {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("SignalLab/qnx_vm/" + name);
}

std::vector<TargetWizard::Check> TargetWizard::requirements(const Options& o) {
    std::vector<Check> c;
    // VirtualBox and its host-only network
    const QString vb = vboxManage();
    Check vbox{"VirtualBox", false, "not found: install VirtualBox 7 from virtualbox.org"};
    QString hostOnly;
    if (!vb.isEmpty()) {
        const CmdResult v = runProcess(vb, {"--version"}, 15000);
        vbox.ok = v.ok();
        vbox.detail = v.ok() ? "VirtualBox " + v.out.trimmed() : "VBoxManage does not answer: " + v.text().left(120);
        if (v.ok()) hostOnly = runProcess(vb, {"list", "hostonlyifs"}, 15000).out;
    }
    c.push_back(vbox);
    Check net{"Host-only network", false, "VirtualBox has no host-only adapter: File > Tools > Network Manager > Create"};
    const QHostAddress want(o.ip);
    if (!hostOnly.isEmpty()) {
        QString name, ip;
        bool found = false;
        for (const QString& line : hostOnly.split('\n')) {
            const QString l = line.trimmed();
            if (l.startsWith("Name:")) name = l.mid(5).trimmed();
            if (l.startsWith("IPAddress:")) {
                ip = l.mid(10).trimmed();
                if (name == kHostOnly) {
                    found = true;
                    break;
                }
            }
        }
        if (found) {
            const bool same = !want.isNull() && QHostAddress(ip).isInSubnet(want, 24);
            net.ok = same;
            net.detail = same ? QString("%1 (%2)").arg(kHostOnly, ip)
                              : QString("the host-only adapter is %1/24: choose an address in it").arg(ip);
        } else {
            net.detail = QString("'%1' not found (VirtualBox installs it; File > Tools > Network Manager)").arg(kHostOnly);
        }
    }
    c.push_back(net);
    // With Hyper-V, WSL 2 or memory integrity active, VirtualBox runs in a mode in which QNX
    // hangs at the boot loader (README).
    const int hv = windowsHypervisor();
    c.push_back({"Windows hypervisor off", hv == 0,
                 hv < 0    ? QString("cannot tell (PowerShell did not answer)")
                 : hv == 1 ? QString("a hypervisor is active (Hyper-V, WSL 2 or memory integrity): QNX hangs at boot in "
                                     "VirtualBox. ") + kHypervisorFix
                           : QString("off")});
    // QNX SDP with mkqnximage
    const bool env = QFileInfo::exists(QDir(o.sdp).filePath("qnxsdp-env.bat"));
    const bool mk = QFileInfo::exists(QDir(o.sdp).filePath("host/common/bin/mkqnximage.bat"));
    c.push_back({"QNX SDP 8.0", env && mk,
                 env && mk ? QDir::toNativeSeparators(o.sdp)
                 : env    ? "mkqnximage is missing: install the SDP's mkqnximage package (QNX Software Center)"
                          : "not found at " + QDir::toNativeSeparators(o.sdp) +
                                ": install QNX SDP 8.0 with the QNX Software Center, or choose its folder"});
    // The QNX programs SignalLab installs on the target
    const QString bins = TargetLink::detectQnxBinDir();
    c.push_back({"SignalLab QNX programs", !bins.isEmpty(),
                 bins.isEmpty() ? "qnx-x86_64 is missing next to Studio: reinstall SignalLab" : QDir::toNativeSeparators(bins)});
    // OpenSSH (part of Windows 10 and 11)
    const QString ssh = tool("ssh"), keygen = tool("ssh-keygen");
    c.push_back({"OpenSSH client", !ssh.isEmpty() && !keygen.isEmpty(),
                 !ssh.isEmpty() && !keygen.isEmpty() ? QDir::toNativeSeparators(ssh)
                                                     : "ssh.exe not found: Windows Settings > Optional features > OpenSSH Client"});
    // The SSH key the image lets in as root
    const QString key = expandHome(o.key);
    const bool hasKey = QFileInfo::exists(key) && QFileInfo::exists(key + ".pub");
    c.push_back({"SSH key", hasKey, hasKey ? QDir::toNativeSeparators(key) + " (.pub goes into the image)"
                                           : "no key at " + QDir::toNativeSeparators(key) + ": click Create key"});
    // A name, an address and a folder of its own
    bool nameFree = !o.name.isEmpty();
    if (vbox.ok && nameFree) nameFree = !runProcess(vb, {"list", "vms"}, 15000).out.contains("\"" + o.name + "\"");
    const QRegularExpression okName("^[A-Za-z][A-Za-z0-9-]{0,30}$");
    const bool nameValid = okName.match(o.name).hasMatch();
    c.push_back({"VM name", nameFree && nameValid,
                 !nameValid ? "letters, digits and '-', starting with a letter"
                 : nameFree ? o.name
                            : "VirtualBox already has a VM '" + o.name + "': choose another name"});
    const bool ipValid = !want.isNull() && want.protocol() == QAbstractSocket::IPv4Protocol;
    const bool ipFree = ipValid && !portOpen(o.ip, 22, 700);
    c.push_back({"Address", ipValid && ipFree,
                 !ipValid ? "not an IPv4 address" : ipFree ? o.ip : o.ip + " already answers (another VM is running there)"});
    const QDir dir(o.folder);
    const bool spaces = o.folder.contains(' ');
    const bool empty = !dir.exists() || dir.isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot);
    c.push_back({"VM folder", !o.folder.isEmpty() && !spaces && empty,
                 spaces  ? "mkqnximage cannot work in a folder with spaces in its path"
                 : !empty ? "the folder is not empty: choose a new one"
                          : QDir::toNativeSeparators(o.folder)});
    return c;
}

bool TargetWizard::create(const Options& o, const std::function<void(const QString&)>& log, const std::atomic<bool>& cancel) {
    for (const auto& c : requirements(o)) {
        if (!c.ok) {
            log("Not ready: " + c.what + ": " + c.detail);
            return false;
        }
    }
    const QString vb = vboxManage();
    QDir().mkpath(o.folder);
    // 1. Build the image with mkqnximage (in the SDP's environment)
    const QString pub = QDir::fromNativeSeparators(expandHome(o.key) + ".pub");  // bash strips backslashes
    // outside the VM folder: mkqnximage wants an empty one
    const QString script =
        QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("signallab-build-" + o.name + ".cmd");
    {
        QFile f(script);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            log("Cannot write " + script);
            return false;
        }
        QTextStream out(&f);
        out << "@echo off\r\n"
            << "rem Written by SignalLab Studio (Create QNX target). Builds the VirtualBox image.\r\n"
            << "call \"" << QDir::toNativeSeparators(o.sdp) << "\\qnxsdp-env.bat\" >nul || exit /b 1\r\n"
            << "@echo off\r\n"
            << "cd /d \"" << QDir::toNativeSeparators(o.folder) << "\" || exit /b 1\r\n"
            << "call mkqnximage --noprompt --type=vbox --arch=x86_64 --ssh-ident=" << pub << " --sshd-pregen=no "
            << "--hostname=" << o.name << " --ip=" << o.ip << " --cpu=" << o.cpus << " --ram=" << o.ramMb << "M "
            << "--data-size=" << o.dataMb << " --data-inodes=20000\r\n";
    }
    log(QString("Building the QNX image: %1 CPUs, %2 MB RAM, %3 MB for /data, address %4 (a few minutes)…")
            .arg(o.cpus).arg(o.ramMb).arg(o.dataMb).arg(o.ip));
    {
        QProcess p;
        p.setWorkingDirectory(o.folder);
        p.setProcessChannelMode(QProcess::MergedChannels);
        p.start("cmd.exe", {"/c", QDir::toNativeSeparators(script)});
        if (!p.waitForStarted(10000)) {
            log("Cannot start cmd.exe");
            return false;
        }
        QByteArray buf;
        QElapsedTimer t;
        t.start();
        while (p.state() != QProcess::NotRunning) {
            if (cancel.load() || t.elapsed() > 20 * 60 * 1000) {
                p.kill();
                p.waitForFinished(3000);
                log(cancel.load() ? "Cancelled" : "mkqnximage did not finish within 20 minutes");
                return false;
            }
            p.waitForReadyRead(500);
            buf += p.readAll();
            int k;
            while ((k = buf.indexOf('\n')) >= 0) {
                const QString line = QString::fromLocal8Bit(buf.left(k)).trimmed().remove(QRegularExpression("\x1b\\[[0-9;]*m"));
                buf.remove(0, k + 1);
                if (!line.isEmpty()) log("  " + line);
            }
        }
        if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
            log(QString("mkqnximage failed (exit code %1); its log is in %2\\output")
                    .arg(p.exitCode()).arg(QDir::toNativeSeparators(o.folder)));
            return false;
        }
    }
    if (!runProcess(vb, {"showvminfo", o.name, "--machinereadable"}, 15000).ok()) {
        log("The image was built but VirtualBox has no VM '" + o.name + "' (see " + QDir::toNativeSeparators(o.folder) +
            "\\output\\vbox-create.log)");
        return false;
    }
    log("VirtualBox VM '" + o.name + "' created");
    if (cancel.load()) return false;

    // 2. First boot. A new target has a new host key: the old one for this address goes.
    const QString kh = QDir::homePath() + "/.ssh/known_hosts";
    if (QFileInfo::exists(kh)) {
        const CmdResult r = runProcess(tool("ssh-keygen"), {"-R", o.ip, "-f", kh}, 15000);
        if (r.ok() && r.text().contains("found") && !r.text().contains("not found")) log("Removed the old SSH host key of " + o.ip + " from known_hosts");
    }
    TargetSettings s = TargetSettings::load();
    s.host = o.ip;
    s.vm = o.name;
    s.key = o.key;
    if (s.vboxManage.isEmpty()) s.vboxManage = vb;
    if (s.qnxBinDir.isEmpty()) s.qnxBinDir = TargetLink::detectQnxBinDir();
    const TargetLink link(s);
    auto waitSsh = [&](int seconds) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < seconds * 1000 && !cancel.load()) {
            if (portOpen(o.ip, 22, 1500) && link.ssh("echo ok", 10000).ok()) return true;
            QThread::msleep(1000);
        }
        return false;
    };
    auto waitPort = [&](int seconds) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < seconds * 1000 && !cancel.load()) {
            if (portOpen(o.ip, 22, 1500)) return true;
            QThread::msleep(1000);
        }
        return false;
    };
    log("Starting the VM (headless)…");
    CmdResult r = runProcess(vb, {"startvm", o.name, "--type", "headless"}, 120000);
    if (!r.ok()) {
        log("VirtualBox could not start the VM: " + r.text().left(300) +
            "\nIf it says that VT-x / AMD-V is not available, turn off the Windows hypervisor (README).");
        return false;
    }
    if (!waitPort(120)) {
        log("The VM does not answer on " + o.ip + " port 22 after 2 minutes");
        return false;
    }
    // sshd creates its host keys on the first boot and lets nobody in until it restarts.
    if (!waitSsh(20)) {
        log("First boot done (sshd has created its host keys); restarting the VM once…");
        runProcess(vb, {"controlvm", o.name, "reset"}, 60000);
        QThread::msleep(3000);
        if (!waitSsh(150)) {
            log("SSH does not let the key in after the restart: check the key and " + QDir::toNativeSeparators(o.folder) +
                "\\output");
            return false;
        }
    }
    log("SSH login as root works");

    // 3. The SignalLab programs, and the target becomes the Target page's target
    log("Installing the SignalLab programs…");
    r = link.install();
    if (!r.ok()) {
        log("Installing failed: " + r.text().left(400));
        return false;
    }
    s.save();
    r = link.ssh("uname -a; pidin info | head -2 | tail -1; df -k /data | tail -1; " + TargetLink::remoteRoot() +
                 "/bin/signallab-runtime --version");
    log("Target ready:\n" + r.out.trimmed());
    log(QString("The Target page now uses %1 (%2). Start and stop it there.").arg(o.name, o.ip));
    return true;
}

int TargetWizard::runHeadless(const Options& o) {
    std::atomic<bool> cancel{false};
    const bool ok = create(o, [](const QString& line) {
        std::printf("%s\n", line.toUtf8().constData());
        std::fflush(stdout);
    }, cancel);
    return ok ? 0 : 1;
}

TargetWizard::TargetWizard(QWidget* parent) : QDialog(parent), cancel_(std::make_shared<std::atomic<bool>>(false)) {
    setWindowTitle("Create QNX target");
    resize(820, 680);
    auto* intro = new QLabel("Builds a QNX 8.0 virtual machine for SignalLab with the QNX SDP installed on this PC "
                             "(mkqnximage), starts it in VirtualBox, installs the SignalLab programs on it and makes it "
                             "the target of the Target page. Needs VirtualBox, QNX SDP 8.0 and an SSH key.");
    intro->setWordWrap(true);
    intro->setProperty("role", "hint");

    name_ = new QLineEdit("signallab-qnx");
    ip_ = new QLineEdit("192.168.56.10");
    cpus_ = new QSpinBox;
    cpus_->setRange(1, 4);
    cpus_->setValue(2);
    cpus_->setToolTip("2 CPUs: on VirtualBox more virtual CPUs make the timing of a real-time loop worse, not better");
    ram_ = new QSpinBox;
    ram_->setRange(512, 4096);
    ram_->setSingleStep(256);
    ram_->setValue(1024);
    ram_->setSuffix(" MB");
    data_ = new QSpinBox;
    data_->setRange(64, 8192);
    data_->setSingleStep(128);
    data_->setValue(512);
    data_->setSuffix(" MB");
    data_->setToolTip("Room in /data for recordings, tables and run results");
    sdp_ = new QLineEdit(QDir::toNativeSeparators(defaultSdp()));
    folder_ = new QLineEdit(QDir::toNativeSeparators(defaultFolder("signallab-qnx")));
    key_ = new QLineEdit(TargetSettings::load().key);
    auto browse = [this](QLineEdit* e, const QString& title) {
        auto* b = new QPushButton("…");
        b->setAccessibleName("Browse: " + title);
        b->setMaximumWidth(32);
        connect(b, &QPushButton::clicked, this, [this, e, title] {
            const QString d = QFileDialog::getExistingDirectory(this, title, e->text());
            if (!d.isEmpty()) e->setText(QDir::toNativeSeparators(d));
        });
        auto* w = new QWidget;
        auto* h = new QHBoxLayout(w);
        h->setContentsMargins(0, 0, 0, 0);
        h->addWidget(e, 1);
        h->addWidget(b);
        return w;
    };
    connect(name_, &QLineEdit::textEdited, this, [this](const QString& n) {
        folder_->setText(QDir::toNativeSeparators(defaultFolder(n.trimmed())));
    });
    for (auto* e : {name_, ip_, sdp_, folder_, key_}) connect(e, &QLineEdit::editingFinished, this, &TargetWizard::refreshChecks);

    auto* optBox = new QGroupBox("New target");
    auto* f = new QFormLayout(optBox);
    f->addRow("VM name", name_);
    f->addRow("Address", ip_);
    f->addRow("CPUs", cpus_);
    f->addRow("Memory", ram_);
    f->addRow("Data partition", data_);
    f->addRow("QNX SDP folder", browse(sdp_, "QNX SDP 8.0 folder"));
    f->addRow("VM folder", browse(folder_, "Folder for the virtual machine"));
    f->addRow("SSH key", key_);

    checks_ = new QLabel;
    checks_->setTextFormat(Qt::RichText);
    checks_->setWordWrap(true);
    checks_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    recheckBtn_ = new QPushButton("Check again");
    keyBtn_ = new QPushButton("Create key");
    keyBtn_->setToolTip("ssh-keygen -t ed25519: a new key pair without a passphrase, for the target only");
    auto* chkBox = new QGroupBox("What is needed");
    auto* cl = new QVBoxLayout(chkBox);
    cl->addWidget(checks_);
    auto* cb = new QHBoxLayout;
    cb->addWidget(recheckBtn_);
    cb->addWidget(keyBtn_);
    cb->addStretch(1);
    cl->addLayout(cb);

    log_ = new QPlainTextEdit;
    log_->setReadOnly(true);
    log_->setAccessibleName("Create target log");
    QFont mono("Consolas");
    mono.setStyleHint(QFont::Monospace);
    log_->setFont(mono);

    createBtn_ = new QPushButton("Create target");
    createBtn_->setProperty("accent", true);
    closeBtn_ = new QPushButton("Close");
    auto* bb = new QHBoxLayout;
    bb->addStretch(1);
    bb->addWidget(createBtn_);
    bb->addWidget(closeBtn_);

    auto* lay = new QVBoxLayout(this);
    lay->addWidget(intro);
    auto* top = new QHBoxLayout;
    top->addWidget(optBox, 1);
    top->addWidget(chkBox, 1);
    lay->addLayout(top);
    lay->addWidget(log_, 1);
    lay->addLayout(bb);

    connect(recheckBtn_, &QPushButton::clicked, this, &TargetWizard::refreshChecks);
    connect(keyBtn_, &QPushButton::clicked, this, [this] {
        const QString key = expandHome(key_->text().trimmed());
        if (QFileInfo::exists(key)) {
            appendLog("The key " + QDir::toNativeSeparators(key) + " exists already: it is used as it is");
            return;
        }
        QDir().mkpath(QFileInfo(key).absolutePath());
        const CmdResult r = runProcess(tool("ssh-keygen"), {"-t", "ed25519", "-N", "", "-C", "signallab-target", "-f", key}, 30000);
        appendLog(r.ok() ? "Created the SSH key " + QDir::toNativeSeparators(key) : "ssh-keygen failed: " + r.text());
        refreshChecks();
    });
    connect(createBtn_, &QPushButton::clicked, this, &TargetWizard::start);
    connect(closeBtn_, &QPushButton::clicked, this, [this] {
        if (running_) {
            cancel_->store(true);
            appendLog("Cancelling…");
        } else {
            reject();
        }
    });
    refreshChecks();
}

TargetWizard::~TargetWizard() { cancel_->store(true); }

TargetWizard::Options TargetWizard::options() const {
    Options o;
    o.name = name_->text().trimmed();
    o.ip = ip_->text().trimmed();
    o.cpus = cpus_->value();
    o.ramMb = ram_->value();
    o.dataMb = data_->value();
    o.sdp = QDir::fromNativeSeparators(sdp_->text().trimmed());
    o.folder = QDir::fromNativeSeparators(folder_->text().trimmed());
    o.key = key_->text().trimmed();
    return o;
}

void TargetWizard::setOptions(const Options& o) {
    name_->setText(o.name);
    ip_->setText(o.ip);
    cpus_->setValue(o.cpus);
    ram_->setValue(o.ramMb);
    data_->setValue(o.dataMb);
    sdp_->setText(QDir::toNativeSeparators(o.sdp));
    folder_->setText(QDir::toNativeSeparators(o.folder));
    key_->setText(o.key);
    refreshChecks();
}

void TargetWizard::refreshChecks() {
    if (running_) return;
    const auto list = requirements(options());
    QString html;
    bool all = true;
    for (const auto& c : list) {
        all = all && c.ok;
        html += QString("<div><span style='color:%1'>%2</span> <b>%3</b>: %4</div>")
                    .arg((c.ok ? Theme::ok() : Theme::alarm()).name(), c.ok ? "&#10003;" : "&#10007;", c.what.toHtmlEscaped(),
                         c.detail.toHtmlEscaped());
    }
    checks_->setText(html);
    createBtn_->setEnabled(all);
}

void TargetWizard::appendLog(const QString& line) { log_->appendPlainText(line); }

void TargetWizard::start() {
    running_ = true;
    cancel_->store(false);
    for (QWidget* w : {static_cast<QWidget*>(createBtn_), static_cast<QWidget*>(recheckBtn_), static_cast<QWidget*>(keyBtn_)}) w->setEnabled(false);
    closeBtn_->setText("Cancel");
    const Options o = options();
    auto cancel = cancel_;
    QPointer<TargetWizard> self(this);
    auto log = [self](const QString& line) {
        QMetaObject::invokeMethod(qApp, [self, line] {
            if (self) self->appendLog(line);
        }, Qt::QueuedConnection);
    };
    auto* w = new QFutureWatcher<bool>(this);
    connect(w, &QFutureWatcher<bool>::finished, this, [this, w] {
        const bool ok = w->result();
        w->deleteLater();
        running_ = false;
        closeBtn_->setText("Close");
        recheckBtn_->setEnabled(true);
        keyBtn_->setEnabled(true);
        if (ok) {
            appendLog("Done.");
            emit targetCreated();
        } else {
            refreshChecks();
        }
    });
    w->setFuture(QtConcurrent::run([o, log, cancel] { return create(o, log, *cancel); }));
}

}  // namespace studio
