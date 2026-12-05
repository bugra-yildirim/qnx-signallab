#include "targetpage.h"

#include "targetwizard.h"
#include "theme.h"
#include "ui.h"

#include "signallab/build_info.hpp"

#include <QDateTime>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <functional>

namespace studio {

namespace {
QLabel* valueLabel() {
    auto* l = new QLabel("–");
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->setWordWrap(true);
    return l;
}
}  // namespace

ChainView::ChainView(QWidget* parent) : QWidget(parent) {
    setNodes({{"Windows PC", "SignalLab Studio " + QString::fromStdString(signallab::build_info().version), State::Ok},
              {"VirtualBox", "not checked", State::Unknown},
              {"QNX 8.0", "not checked", State::Unknown},
              {"signallab-vboard", "virtual I/O board", State::Unknown},
              {"signallab-runtime", "real-time loop", State::Unknown}});
}

void ChainView::setNodes(std::vector<Node> nodes) {
    nodes_ = std::move(nodes);
    update();
}

void ChainView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const int n = static_cast<int>(nodes_.size());
    if (n == 0) return;
    const double gap = 28;
    const double w = (width() - gap * (n - 1) - 2) / n;
    const double h = 64, top = (height() - h) / 2;
    auto color = [](State s) {
        switch (s) {
            case State::Ok: return Theme::ok();
            case State::Warn: return Theme::warn();
            case State::Fail: return Theme::alarm();
            default: return Theme::muted();
        }
    };
    QFont bold = font();
    bold.setBold(true);
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.9);
    for (int i = 0; i < n; ++i) {
        const QRectF r(1 + i * (w + gap), top, w, h);
        const QColor c = color(nodes_[static_cast<std::size_t>(i)].state);
        p.setPen(QPen(c.darker(150), 1.2));
        p.setBrush(Theme::panel());
        p.drawRoundedRect(r, 6, 6);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(QPointF(r.left() + 14, r.top() + 18), 6, 6);
        p.setPen(Theme::text());
        p.setFont(bold);
        p.drawText(QRectF(r.left() + 26, r.top() + 6, r.width() - 32, 24), Qt::AlignLeft | Qt::AlignVCenter,
                   p.fontMetrics().elidedText(nodes_[static_cast<std::size_t>(i)].title, Qt::ElideRight, static_cast<int>(r.width() - 32)));
        p.setPen(Theme::muted());
        p.setFont(small);
        p.drawText(QRectF(r.left() + 10, r.top() + 30, r.width() - 16, 30), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
                   nodes_[static_cast<std::size_t>(i)].detail);
        if (i + 1 < n) {  // link to the next node, coloured like it
            const QColor lc = color(nodes_[static_cast<std::size_t>(i + 1)].state);
            p.setPen(QPen(lc, 2));
            const double y = r.center().y(), x0 = r.right() + 3, x1 = r.right() + gap - 3;
            p.drawLine(QPointF(x0, y), QPointF(x1, y));
            p.drawLine(QPointF(x1, y), QPointF(x1 - 6, y - 4));
            p.drawLine(QPointF(x1, y), QPointF(x1 - 6, y + 4));
        }
    }
}

TargetPage::TargetPage(QWidget* parent) : QWidget(parent) {
    const TargetSettings s = TargetSettings::load();
    auto* heading = new QLabel("Target");
    heading->setProperty("role", "heading");
    auto* hint = new QLabel("The QNX 8.0 target runs in VirtualBox on this PC. Studio starts it, installs the SignalLab "
                            "programs over SSH and checks that everything answers.");
    hint->setProperty("role", "hint");
    hint->setWordWrap(true);

    host_ = new QLineEdit(s.host);
    key_ = new QLineEdit(s.key);
    vm_ = new QLineEdit(s.vm);
    vbox_ = new QLineEdit(s.vboxManage);
    bins_ = new QLineEdit(s.qnxBinDir);
    bins_->setPlaceholderText("folder with the QNX builds (signallab-runtime, -vboard, -load)");
    prio_ = new QSpinBox;
    prio_->setRange(1, 254);
    prio_->setValue(s.priority);
    prio_->setPrefix("SCHED_FIFO ");
    fit_ = new QSpinBox;
    fit_->setRange(2, 10000);
    fit_->setValue(s.fitFrames);
    fit_->setSuffix(" frames");

    auto* cfgBox = new QGroupBox("Connection");
    auto* cfg = new QFormLayout(cfgBox);
    cfg->addRow("Target address", host_);
    cfg->addRow("SSH key", key_);
    cfg->addRow("VirtualBox VM", vm_);
    cfg->addRow("VBoxManage.exe", vbox_);
    cfg->addRow("QNX programs", bins_);
    cfg->addRow("Runtime priority", prio_);
    cfg->addRow("Learn baseline from", fit_);

    vmState_ = valueLabel();
    conn_ = valueLabel();
    qnxInfo_ = valueLabel();
    programs_ = valueLabel();
    auto* stBox = new QGroupBox("Status");
    auto* st = new QFormLayout(stBox);
    st->addRow("Virtual machine", vmState_);
    st->addRow("SSH", conn_);
    st->addRow("QNX", qnxInfo_);
    st->addRow("SignalLab on target", programs_);

    startVm_ = new QPushButton("Start VM");
    stopVm_ = new QPushButton("Stop VM");
    checkBtn_ = new QPushButton("Check");
    installBtn_ = new QPushButton("Install / update programs");
    installBtn_->setProperty("accent", true);
    createBtn_ = new QPushButton("Create QNX target…");
    createBtn_->setToolTip("Builds a new QNX 8.0 virtual machine with the QNX SDP on this PC (mkqnximage), installs the "
                           "programs and makes it the target");
    auto* btns = new QHBoxLayout;
    btns->addWidget(startVm_);
    btns->addWidget(stopVm_);
    btns->addWidget(checkBtn_);
    btns->addWidget(installBtn_);
    btns->addStretch();
    btns->addWidget(createBtn_);

    log_ = new QPlainTextEdit;
    log_->setAccessibleName("Target check log");
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(2000);
    QFont mono("Consolas");
    mono.setStyleHint(QFont::Monospace);
    log_->setFont(mono);

    auto* cols = new QHBoxLayout;
    cols->addWidget(cfgBox, 1);
    cols->addWidget(stBox, 1);

    chain_ = new ChainView;

    auto* lay = new QVBoxLayout(this);
    lay->addWidget(heading);
    lay->addWidget(hint);
    lay->addWidget(chain_);
    lay->addLayout(cols);
    lay->addLayout(btns);
    lay->addWidget(log_, 1);

    for (auto* e : {host_, key_, vm_, vbox_, bins_}) connect(e, &QLineEdit::editingFinished, this, [this] { settings().save(); });
    connect(prio_, &QSpinBox::valueChanged, this, [this] { settings().save(); });
    connect(fit_, &QSpinBox::valueChanged, this, [this] { settings().save(); });

    connect(startVm_, &QPushButton::clicked, this, [this] { startVm(false); });
    connect(stopVm_, &QPushButton::clicked, this, [this] {
        runTask("Stop VM", [](const TargetLink& t) { return t.vbox({"controlvm", t.settings().vm, "poweroff"}); });
    });
    connect(checkBtn_, &QPushButton::clicked, this, &TargetPage::check);
    connect(createBtn_, &QPushButton::clicked, this, &TargetPage::openCreateWizard);
    connect(installBtn_, &QPushButton::clicked, this, [this] {
        runTask("Install programs", [](const TargetLink& t) { return t.install(); });
    });
}

void TargetPage::startVm(bool discardState) {
    const QString title = discardState ? "Start VM (saved state discarded)" : "Start VM";
    runTask(
        title,
        [discardState](const TargetLink& t) {
            // With the Windows hypervisor on, QNX hangs at boot: say so instead of waiting
            if (windowsHypervisor() == 1) {
                CmdResult hv;
                hv.err = QString("the Windows hypervisor is on: QNX hangs at boot in VirtualBox. ") + kHypervisorFix;
                return hv;
            }
            if (discardState) {
                const CmdResult d = t.vbox({"discardstate", t.settings().vm});
                if (!d.ok()) return d;
            }
            CmdResult r = t.vbox({"startvm", t.settings().vm, "--type", "headless"}, 60000);
            if (!r.ok()) return r;
            // Wait for SSH (QNX boots in a few seconds)
            for (int i = 0; i < 30; ++i) {
                QThread::msleep(1000);
                const CmdResult s = t.ssh("uname -a", 8000);
                if (s.ok()) return s;
            }
            CmdResult fail;
            fail.err = "the VM started but SSH did not answer within 30 s";
            return fail;
        },
        [this, discardState](const CmdResult& r) {
            if (discardState || r.ok() || !savedStateMismatch(r) || quietMode()) return;
            const auto b = QMessageBox::question(
                this, "Start VM",
                "VirtualBox cannot resume the VM from its saved state: the state was saved with other settings "
                "(for example while the Windows hypervisor was on).\n\n"
                "Discard the saved state and start the VM fresh? QNX boots again from its disk; the VM and its "
                "files are kept, only what was running in it is lost.",
                QMessageBox::Yes | QMessageBox::No);
            if (b == QMessageBox::Yes) QTimer::singleShot(0, this, [this] { startVm(true); });
        });
}

void TargetPage::openCreateWizard() {
    TargetWizard wiz(this);
    connect(&wiz, &TargetWizard::targetCreated, this, [this] {
        reloadSettings();
        log("New QNX target " + settings().vm + " at " + settings().host);
        check();
    });
    wiz.exec();
}

void TargetPage::reloadSettings() {
    const TargetSettings s = TargetSettings::load();
    host_->setText(s.host);
    key_->setText(s.key);
    vm_->setText(s.vm);
    vbox_->setText(s.vboxManage);
    bins_->setText(s.qnxBinDir);
}

TargetSettings TargetPage::settings() const {
    TargetSettings s;
    s.host = host_->text().trimmed();
    s.key = key_->text().trimmed();
    s.vm = vm_->text().trimmed();
    s.vboxManage = vbox_->text().trimmed();
    s.qnxBinDir = bins_->text().trimmed();
    s.priority = prio_->value();
    s.fitFrames = fit_->value();
    return s;
}

void TargetPage::log(const QString& text) {
    log_->appendPlainText(QString("[%1] %2").arg(QDateTime::currentDateTime().toString("HH:mm:ss"), text));
}

void TargetPage::setBusy(bool busy) {
    for (auto* b : {startVm_, stopVm_, checkBtn_, installBtn_, createBtn_}) b->setEnabled(!busy);
}

void TargetPage::runTask(const QString& title, std::function<CmdResult(const TargetLink&)> task,
                         std::function<void(const CmdResult&)> after) {
    setBusy(true);
    log(title + "…");
    const TargetLink link(settings());
    auto* w = new QFutureWatcher<CmdResult>(this);
    connect(w, &QFutureWatcher<CmdResult>::finished, this, [this, w, title, after] {
        const CmdResult r = w->result();
        log(QString("%1: %2%3").arg(title, r.ok() ? "done" : "FAILED", r.text().isEmpty() ? "" : "\n" + r.text()));
        setBusy(false);
        w->deleteLater();
        check();
        if (after) after(r);
    });
    w->setFuture(QtConcurrent::run([link, task] { return task(link); }));
}

void TargetPage::check() {
    setBusy(true);
    const TargetLink link(settings());
    struct Info {
        QString vm;
        CmdResult ssh;
        int hypervisor = -1;  // asked only when SSH does not answer
    };
    auto* w = new QFutureWatcher<Info>(this);
    connect(w, &QFutureWatcher<Info>::finished, this, [this, w] {
        const Info i = w->result();
        w->deleteLater();
        setBusy(false);
        using S = ChainView::State;
        auto nodes = chain_->nodes();
        nodes[1].detail = i.vm.isEmpty() ? QString("VM not found") : settings().vm + ": " + i.vm;
        nodes[1].state = i.vm == "running" ? S::Ok : i.vm.isEmpty() ? S::Fail : S::Warn;
        if (!i.ssh.ok()) {
            nodes[2].detail = i.hypervisor == 1   ? QString("Windows hypervisor on: QNX hangs at boot (see the log)")
                              : i.vm == "running" ? QString("no SSH answer yet (QNX may still be booting)")
                                                  : QString("not running");
            if (i.hypervisor == 1 && !hypervisorLogged_) {
                log(QString("The Windows hypervisor is on: QNX hangs at boot in VirtualBox. ") + kHypervisorFix);
                hypervisorLogged_ = true;
            }
            nodes[2].state = S::Fail;
            nodes[3].state = nodes[4].state = S::Unknown;
            nodes[3].detail = "virtual I/O board";
            nodes[4].detail = "real-time loop";
        } else {
            const QStringList ls = i.ssh.out.split('\n');
            const QStringList uname = ls.value(0).simplified().split(' ');
            nodes[2].detail = QString("%1 %2 · ssh ok").arg(uname.value(1), uname.value(2));
            nodes[2].state = S::Ok;
            const bool board = ls.value(3).trimmed() == "running";
            nodes[3].detail = board ? "running" : "stopped (starts with a live run)";
            nodes[3].state = board ? S::Ok : S::Warn;
            const QString v = ls.value(2).trimmed();
            const QString want = QString::fromStdString(signallab::build_info().version);
            if (v.isEmpty() || v.startsWith("none")) {
                nodes[4].detail = "not installed";
                nodes[4].state = S::Warn;
            } else {
                nodes[4].detail = v == want ? v + " installed" : v + " installed (Studio is " + want + ")";
                nodes[4].state = v == want ? S::Ok : S::Warn;
            }
        }
        chain_->setNodes(nodes);
        vmState_->setText(i.vm.isEmpty() ? "not found (check the VM name and VBoxManage path)" : i.vm);
        vmState_->setStyleSheet(QString("color: %1;").arg(i.vm == "running" ? Theme::ok().name() : Theme::warn().name()));
        if (!i.ssh.ok()) {
            conn_->setText("no answer: " + i.ssh.text().left(200));
            conn_->setStyleSheet(QString("color: %1;").arg(Theme::alarm().name()));
            qnxInfo_->setText("–");
            programs_->setText("–");
            emit status("Target not reachable", false);
            return;
        }
        const QStringList lines = i.ssh.out.split('\n');
        conn_->setText("connected as root");
        conn_->setStyleSheet(QString("color: %1;").arg(Theme::ok().name()));
        qnxInfo_->setText(lines.value(0).trimmed() + "\n" + lines.value(1).trimmed());
        const QString ver = lines.value(2).trimmed();
        const QString board = lines.value(3).trimmed();
        programs_->setText(ver.isEmpty() || ver.startsWith("none") ? "not installed — click Install"
                                                                    : "signallab-runtime " + ver + (board == "running" ? ", virtual board running" : ""));
        programs_->setStyleSheet(QString("color: %1;").arg(ver.isEmpty() || ver.startsWith("none") ? Theme::warn().name() : Theme::ok().name()));
        emit status("Target " + settings().host + ": " + (ver.isEmpty() || ver.startsWith("none") ? "programs not installed" : "ready"),
                    !(ver.isEmpty() || ver.startsWith("none")));
    });
    w->setFuture(QtConcurrent::run([link]() -> Info {
        Info i;
        i.vm = link.vmState();
        const QString r = TargetLink::remoteRoot();
        i.ssh = link.ssh("uname -a; pidin info | head -2 | tail -1; "
                         "(" + r + "/bin/signallab-runtime --version 2>/dev/null || echo none); "
                         "(test -e /dev/vboard/status && echo running || echo stopped)",
                         10000);
        if (!i.ssh.ok()) i.hypervisor = windowsHypervisor();
        return i;
    }));
}

}  // namespace studio
