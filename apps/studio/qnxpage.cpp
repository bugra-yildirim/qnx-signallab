#include "qnxpage.h"
#include <algorithm>
#include <QTabWidget>
#include <QFile>
#include <QFileDialog>
#include "traceview.h"

#include "console.h"
#include "project.h"
#include "targetlink.h"
#include "targetpage.h"
#include "theme.h"

#include <QDir>
#include <QFont>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <fstream>

namespace studio {

using nlohmann::json;

namespace {

QString policyName(QChar c) {
    if (c == 'f') return "FIFO";
    if (c == 'r') return "round robin";
    if (c == 'o') return "other";
    if (c == 's') return "sporadic";
    return QString(c);
}

QString card(const QnxPage::Run& r, bool aboveLoad) {
    const QString head = QString("<div style='font-size:12pt; font-weight:700;'>Runtime at priority %1 (%2 the load)</div>")
                             .arg(r.priority).arg(aboveLoad ? "above" : "below");
    if (!r.error.isEmpty()) return head + "<p>" + r.error.toHtmlEscaped() + "</p>";
    auto row = [](const QString& k, const QString& v) {
        return QString("<tr><td style='color:" + Theme::muted().name() + "; padding-right:12px;'>%1</td><td><b>%2</b></td></tr>").arg(k, v);
    };
    QString t = "<table>";
    t += row("Alarm reaction", !r.injected        ? QString("– (recorded data: no fault injected)")
                               : r.reactionMs >= 0 ? QString("%1 ms").arg(r.reactionMs, 0, 'f', 0)
                                                   : QString("none"));
    t += row("Longest gap between frames", r.maxGapMs >= 1000 ? QString("%1 s").arg(r.maxGapMs / 1000.0, 0, 'f', 1)
                                                             : QString("%1 ms").arg(r.maxGapMs, 0, 'f', 0));
    t += row("Deadline misses", QString::number(r.misses));
    t += row("Board watchdog", r.watchdogTrips > 0 ? QString("tripped: outputs in their safe state") : QString("not needed"));
    t += row("Safe state", r.safe.isEmpty() ? QString("–") : r.safe);
    t += "</table>";
    return head + t;
}

}  // namespace

QnxPage::QnxPage(Project* project, TargetPage* target, QWidget* parent)
    : QWidget(parent), project_(project), target_(target) {
    auto* heading = new QLabel("QNX");
    heading->setProperty("role", "heading");
    auto* hint = new QLabel("What runs on the QNX 8.0 target: the SignalLab threads with their scheduling, the "
                            "system log, and a priority experiment that shows why the real-time loop's priority matters.");
    hint->setProperty("role", "hint");
    hint->setWordWrap(true);

    // Threads
    threads_ = new QTableWidget(0, 5);
    threads_->setHorizontalHeaderLabels({"Process", "Thread", "Scheduling", "Priority", "State"});
    threads_->verticalHeader()->setVisible(false);
    threads_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    threads_->setSelectionMode(QAbstractItemView::NoSelection);
    threads_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    threads_->horizontalHeader()->setStretchLastSection(true);
    refreshBtn_ = new QPushButton("Refresh");
    auto* thBox = new QGroupBox("Threads on the target (pidin)");
    auto* tl = new QVBoxLayout(thBox);
    tl->addWidget(threads_, 1);
    auto* thHint = new QLabel("rt-loop runs the pipeline; telemetry and control talk to Studio below it; resmgr is "
                              "the virtual board's resource manager. Threads appear while a run is live.");
    thHint->setProperty("role", "hint");
    thHint->setWordWrap(true);
    tl->addWidget(thHint);
    tl->addWidget(refreshBtn_, 0, Qt::AlignLeft);

    // Log
    log_ = new QPlainTextEdit;
    log_->setReadOnly(true);
    QFont mono("Consolas");
    mono.setPointSizeF(9);
    log_->setFont(mono);
    log_->setLineWrapMode(QPlainTextEdit::NoWrap);
    auto* logBox = new QGroupBox("System log (slog2info)");
    auto* ll = new QVBoxLayout(logBox);
    ll->addWidget(log_);

    // The runtime as a QNX service: its resource manager and its privileges
    service_ = new QPlainTextEdit;
    service_->setReadOnly(true);
    service_->setFont(mono);
    service_->setLineWrapMode(QPlainTextEdit::NoWrap);
    devAckBtn_ = new QPushButton("Acknowledge via devctl");
    devAckBtn_->setToolTip("signallab-ctl ack on the target: devctl(DCMD_SIGNALLAB_ACK) on /dev/signallab/ctl, without Studio's connection");
    auto* svBox = new QGroupBox("Runtime as a QNX service (/dev/signallab)");
    auto* sl = new QVBoxLayout(svBox);
    auto* svHint = new QLabel("While a run is live the runtime is a resource manager: any program on the target can read "
                              "its health or send commands. It runs as an ordinary user that keeps only the ability to set "
                              "priorities.");
    svHint->setProperty("role", "hint");
    svHint->setWordWrap(true);
    sl->addWidget(svHint);
    sl->addWidget(service_, 1);
    sl->addWidget(devAckBtn_, 0, Qt::AlignLeft);

    // Experiment
    auto spin = [](int lo, int hi, int v, const QString& suffix) {
        auto* s = new QSpinBox;
        s->setRange(lo, hi);
        s->setValue(v);
        s->setSuffix(suffix);
        return s;
    };
    loadThreads_ = spin(1, 16, 4, " threads");
    loadPrio_ = spin(1, 60, 15, "");
    loadSeconds_ = spin(3, 30, 9, " s");
    highPrio_ = spin(1, 60, 20, "");
    lowPrio_ = spin(1, 60, 10, "");
    runBtn_ = new QPushButton("Run experiment");
    runBtn_->setProperty("accent", true);
    status_ = new QLabel;
    status_->setWordWrap(true);
    status_->setProperty("role", "hint");
    verdict_ = new QLabel;
    verdict_->setWordWrap(true);
    verdict_->hide();
    results_ = new QTableWidget(1, 2);  // two cards side by side
    results_->horizontalHeader()->setVisible(false);
    results_->verticalHeader()->setVisible(false);
    results_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    results_->verticalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    results_->setShowGrid(false);
    results_->setSelectionMode(QAbstractItemView::NoSelection);
    results_->setFocusPolicy(Qt::NoFocus);
    for (int c = 0; c < 2; ++c) {
        auto* l = new QLabel;
        l->setTextFormat(Qt::RichText);
        l->setWordWrap(true);
        l->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        l->setMargin(12);
        results_->setCellWidget(0, c, l);
    }
    results_->setMinimumHeight(175);  // room for the six result rows of each card
    results_->hide();

    auto* exBox = new QGroupBox("Priority under load");
    auto* el = new QVBoxLayout(exBox);
    auto* exHint = new QLabel("Busy threads at a fixed SCHED_FIFO priority load the CPU (with the simulated fan a rotor "
                              "imbalance is injected too). The project's pipeline runs twice on the target: with its loop "
                              "above the load and below it. Stops a live run; takes about a minute.");
    exHint->setWordWrap(true);
    exHint->setProperty("role", "hint");
    el->addWidget(exHint);
    auto* g = new QGridLayout;
    g->addWidget(new QLabel("Load"), 0, 0);
    g->addWidget(loadThreads_, 0, 1);
    g->addWidget(new QLabel("at priority"), 0, 2);
    g->addWidget(loadPrio_, 0, 3);
    g->addWidget(new QLabel("for"), 0, 4);
    g->addWidget(loadSeconds_, 0, 5);
    g->addWidget(new QLabel("Runtime priority"), 1, 0);
    g->addWidget(highPrio_, 1, 1);
    g->addWidget(new QLabel("vs"), 1, 2);
    g->addWidget(lowPrio_, 1, 3);
    g->addWidget(runBtn_, 1, 5);
    g->setColumnStretch(6, 1);
    el->addLayout(g);
    el->addWidget(status_);
    el->addWidget(verdict_);
    el->addWidget(results_, 10);
    el->addStretch(1);  // keeps the controls together while there are no results

    auto* top = new QSplitter(Qt::Horizontal);
    top->addWidget(thBox);
    top->addWidget(svBox);
    top->setStretchFactor(0, 2);
    top->setStretchFactor(1, 3);
    // Timing trace: the QNX system profiler around the loop
    auto* trBox = new QWidget;
    auto* trl = new QVBoxLayout(trBox);
    auto* trHint = new QLabel("tracelogger records every scheduling decision of the target for two seconds while a run is "
                              "live. The view shows one step of the loop: when rt-loop became ready (the sensor data "
                              "arrived), when it ran, when the step was done, and what else had the CPUs.");
    trHint->setWordWrap(true);
    trHint->setProperty("role", "hint");
    captureBtn_ = new QPushButton("Capture 2 s");
    captureBtn_->setProperty("accent", true);
    captureBtn_->setToolTip("tracelogger -s 2 on the target (kernel calls and interrupts filtered out), copied back and read here");
    loadTraceBtn_ = new QPushButton("Open .kev…");
    stepSpin_ = new QSpinBox;
    stepSpin_->setPrefix("Step ");
    stepSpin_->setEnabled(false);
    slowestBtn_ = new QPushButton("Slowest step");
    slowestBtn_->setEnabled(false);
    traceStatus_ = new QLabel("No trace yet.");
    traceStatus_->setWordWrap(true);
    traceStatus_->setProperty("role", "hint");
    traceView_ = new TraceView;
    auto* trRow = new QHBoxLayout;
    trRow->addWidget(captureBtn_);
    trRow->addWidget(loadTraceBtn_);
    trRow->addSpacing(16);
    trRow->addWidget(stepSpin_);
    trRow->addWidget(slowestBtn_);
    trRow->addStretch(1);
    trl->addWidget(trHint);
    trl->addLayout(trRow);
    trl->addWidget(traceStatus_);
    trl->addWidget(traceView_, 1);
    bottomTabs_ = new QTabWidget;
    bottomTabs_->addTab(exBox, "Priority under load");
    bottomTabs_->addTab(trBox, "Timing trace");

    auto* split = new QSplitter(Qt::Vertical);
    split->addWidget(top);
    split->addWidget(logBox);
    split->addWidget(bottomTabs_);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 1);
    split->setStretchFactor(2, 3);

    auto* lay = new QVBoxLayout(this);
    lay->addWidget(heading);
    lay->addWidget(hint);
    lay->addWidget(split, 1);

    connect(refreshBtn_, &QPushButton::clicked, this, &QnxPage::refresh);
    connect(devAckBtn_, &QPushButton::clicked, this, &QnxPage::acknowledgeViaDevctl);
    connect(runBtn_, &QPushButton::clicked, this, &QnxPage::runExperiment);
    connect(captureBtn_, &QPushButton::clicked, this, &QnxPage::captureTrace);
    connect(loadTraceBtn_, &QPushButton::clicked, this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Open a QNX trace", QString(), "QNX traces (*.kev)");
        if (!p.isEmpty()) loadTrace(p);
    });
    connect(stepSpin_, &QSpinBox::valueChanged, this, [this](int v) { traceView_->showStep(v - 1); });
    connect(slowestBtn_, &QPushButton::clicked, this, [this] {
        const int k = slowestStep();
        if (k >= 0) stepSpin_->setValue(k + 1);
    });
    connect(&traceWatcher_, &QFutureWatcher<TraceResult>::finished, this, [this] {
        trace_ = traceWatcher_.result();
        captureBtn_->setEnabled(true);
        showTrace();
        emit traceFinished();
    });
    connect(&watcher_, &QFutureWatcher<Experiment>::finished, this, [this] {
        result_ = watcher_.result();
        runBtn_->setEnabled(true);
        bottomTabs_->setCurrentIndex(0);
        showExperiment();
        refresh();
        emit experimentFinished();
    });
    // While the page is visible, threads and log follow the target every few seconds.
    auto* timer = new QTimer(this);
    timer->setInterval(3000);
    connect(timer, &QTimer::timeout, this, [this] {
        if (isVisible() && !experimentRunning()) refresh();
    });
    timer->start();
    status_->setText("Not run yet.");
}

bool QnxPage::experimentRunning() const { return watcher_.isRunning(); }
bool QnxPage::traceRunning() const { return traceWatcher_.isRunning(); }

namespace {

QnxPage::TraceResult readTrace(std::string bytes) {
    QnxPage::TraceResult r;
    r.bytes = std::move(bytes);
    std::string why;
    if (!kev::parse(r.bytes, &r.trace, &why)) {
        r.error = QString::fromStdString(why);
        return r;
    }
    r.loop = kev::analyse(r.trace);
    return r;
}

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, static_cast<std::size_t>(q * static_cast<double>(v.size() - 1) + 0.5))];
}

}  // namespace

void QnxPage::captureTrace() {
    if (traceRunning()) return;
    captureBtn_->setEnabled(false);
    traceStatus_->setText("Capturing two seconds on the target…");
    const TargetLink link(target_->settings());
    traceWatcher_.setFuture(QtConcurrent::run([link]() -> TraceResult {
        TraceResult r;
        const CmdResult cap = link.ssh("pidin -f n | grep -q signallab-runtime || { echo 'no live run: start one on the Live page'; exit 3; }; "
                                       "tracelogger -s 2 -n 0 -F 1 -F 2 -f /tmp/signallab.kev >/dev/null 2>&1 && "
                                       "test -s /tmp/signallab.kev",
                                       30000);
        if (cap.code != 0) {
            r.error = cap.out.trimmed().isEmpty() ? "tracelogger failed: " + cap.err.trimmed() : cap.out.trimmed();
            return r;
        }
        const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("signallab-trace");
        QDir().mkpath(dir);
        const CmdResult got = link.fetch({"/tmp/signallab.kev"}, dir);
        QFile f(QDir(dir).filePath("signallab.kev"));
        if (got.code != 0 || !f.open(QIODevice::ReadOnly)) {
            r.error = "cannot copy the trace back: " + got.err.trimmed();
            return r;
        }
        const QByteArray b = f.readAll();
        return readTrace(std::string(b.constData(), static_cast<std::size_t>(b.size())));
    }));
}

bool QnxPage::loadTrace(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray b = f.readAll();
    trace_ = readTrace(std::string(b.constData(), static_cast<std::size_t>(b.size())));
    showTrace();
    emit traceFinished();
    return trace_.error.isEmpty();
}

int QnxPage::slowestStep() const {
    int best = -1;
    for (std::size_t i = 0; i < trace_.loop.steps.size(); ++i) {
        const auto& s = trace_.loop.steps[i];
        if (s.processing >= 0 && (best < 0 || s.processing > trace_.loop.steps[static_cast<std::size_t>(best)].processing)) best = static_cast<int>(i);
    }
    return best;
}

QString QnxPage::traceSummary() const {
    if (!trace_.error.isEmpty()) return "Trace: " + trace_.error;
    const auto& t = trace_.trace;
    if (t.events == 0) return "No trace yet.";
    if (!trace_.loop.found) {
        return QString("%1 events over %2 s on %3 CPUs, but no rt-loop thread of signallab-runtime: was a run live?")
            .arg(t.events).arg(t.duration, 0, 'f', 2).arg(t.cpus);
    }
    std::vector<double> lat, proc, busy;
    int pre = 0, mig = 0;
    for (const auto& s : trace_.loop.steps) {
        if (s.latency >= 0) lat.push_back(s.latency * 1e6);
        if (s.processing >= 0) proc.push_back(s.processing * 1e6);
        busy.push_back(s.busy * 1e6);
        pre += s.preemptions;
        mig += s.migrations;
    }
    return QString("%1 events, %2 s, %3 CPUs. %4 steps of rt-loop: wake-up latency (ready → running) median %5 µs, "
                   "max %6 µs; work after the wake-up median %7 µs, max %8 µs; CPU time per step median %9 µs; "
                   "%10 preemptions, %11 CPU changes.")
        .arg(t.events).arg(t.duration, 0, 'f', 2).arg(t.cpus).arg(trace_.loop.steps.size())
        .arg(percentile(lat, 0.5), 0, 'f', 1).arg(percentile(lat, 1.0), 0, 'f', 1)
        .arg(percentile(proc, 0.5), 0, 'f', 1).arg(percentile(proc, 1.0), 0, 'f', 1)
        .arg(percentile(busy, 0.5), 0, 'f', 1).arg(pre).arg(mig);
}

void QnxPage::showTrace() {
    traceStatus_->setText(traceSummary());
    traceView_->setTrace(&trace_.trace, &trace_.loop);
    const int n = static_cast<int>(trace_.loop.steps.size());
    stepSpin_->blockSignals(true);
    stepSpin_->setRange(n > 0 ? 1 : 0, std::max(n, 0));
    stepSpin_->setSuffix(QString(" of %1").arg(n));
    stepSpin_->setEnabled(n > 0);
    slowestBtn_->setEnabled(n > 0);
    const int k = slowestStep();
    stepSpin_->setValue(k >= 0 ? k + 1 : 0);
    stepSpin_->blockSignals(false);
    traceView_->showStep(k);
    if (bottomTabs_) bottomTabs_->setCurrentIndex(1);
}
QString QnxPage::logText() const { return log_->toPlainText(); }
QString QnxPage::serviceText() const { return service_->toPlainText(); }

void QnxPage::acknowledgeViaDevctl() {
    const TargetLink link(target_->settings());
    const QString R = TargetLink::remoteRoot();
    auto* w = new QFutureWatcher<CmdResult>(this);
    connect(w, &QFutureWatcher<CmdResult>::finished, this, [this, w] {
        const CmdResult r = w->result();
        w->deleteLater();
        postConsole(r.ok() ? ConsoleLevel::Good : ConsoleLevel::Warn, "QNX: signallab-ctl ack: " + r.text().trimmed().left(160));
        refresh();
    });
    w->setFuture(QtConcurrent::run([link, R] { return link.ssh(R + "/bin/signallab-ctl ack", 8000); }));
}

void QnxPage::refresh() {
    if (refreshing_) return;
    refreshing_ = true;
    const TargetLink link(target_->settings());
    struct Out {
        CmdResult threads, log, service;
    };
    auto* w = new QFutureWatcher<Out>(this);
    connect(w, &QFutureWatcher<Out>::finished, this, [this, w] {
        const Out o = w->result();
        w->deleteLater();
        refreshing_ = false;
        threads_->setRowCount(0);
        if (o.threads.ok()) {
            for (const QString& line : o.threads.out.split('\n', Qt::SkipEmptyParts)) {
                const QStringList f = line.simplified().split(' ');
                if (f.size() < 6 || f[0] == "pid") continue;
                const QString prio = f[4];
                const QChar pol = prio.isEmpty() ? QChar() : prio.back();
                const int r = threads_->rowCount();
                threads_->insertRow(r);
                const QString thread = f[3] == f[2] ? QString("thread %1").arg(f[2]) : f[3];
                const QString cells[5] = {f[1], thread, policyName(pol), prio.left(prio.size() - 1), f[5]};
                for (int c = 0; c < 5; ++c) {
                    auto* it = new QTableWidgetItem(cells[c]);
                    if (f[3] == "rt-loop") it->setForeground(Theme::signal());
                    threads_->setItem(r, c, it);
                }
            }
        }
        if (o.service.ok()) service_->setPlainText(o.service.out);
        if (o.log.ok()) {
            log_->setPlainText(o.log.out);
            log_->moveCursor(QTextCursor::End);
        } else if (!o.log.text().isEmpty()) {
            log_->setPlainText("Target not reachable: " + o.log.text().left(200));
        }
        emit refreshed();
    });
    const QString R = TargetLink::remoteRoot();
    w->setFuture(QtConcurrent::run([link, R]() -> Out {
        Out o;
        o.service = link.ssh(
            "if [ -e /dev/signallab/health ]; then "
            "echo '$ cat /dev/signallab/health'; cat /dev/signallab/health; echo; "
            "echo '$ signallab-ctl status'; " + R + "/bin/signallab-ctl status; echo; "
            "echo '$ pidin -p signallab-runtime users'; pidin -p signallab-runtime users | cut -c1-80; echo; "
            "echo '$ pidin -p signallab-runtime abilities  (R = root, N = non-root allowed, L = locked)'; "
            "pidin -p signallab-runtime abilities | grep -E ' (priority|spawn|fork|setuid|setgid|pathspace|signal|reboot) '; "
            "else echo 'No live run: /dev/signallab exists while signallab-runtime live runs on the target.'; fi",
            8000);
        o.threads = link.ssh("for p in signallab-runtime signallab-vboard signallab-load; do "
                             "pidin -P $p -f aNbhpJ 2>/dev/null; done", 8000);
        o.log = link.ssh("slog2info 2>/dev/null | grep -i signallab | tail -n 80", 8000);
        return o;
    }));
}

void QnxPage::runExperiment() {
    if (experimentRunning()) return;
    // The simulated fan (an accelerometer source): learned on the target in each run (--fit 20),
    // a rotor imbalance injected under the load. Recorded data (a recording or table source):
    // the project's learned values, its files copied to the target, nothing injected.
    bool accel = false, recorded = false;
    for (const auto& b : project_->pipeline()["blocks"]) {
        const std::string t = b.value("type", "");
        accel = accel || t == "source.accel";
        recorded = recorded || t == "source.recording" || t == "source.table" || t == "source.rows";
    }
    if (!accel && !recorded) {
        status_->setText("The experiment needs a pipeline with an accelerometer or a recording source (fan_monitor, "
                         "plant07_m01_bearing).");
        return;
    }
    json pipeline = accel ? project_->pipeline() : project_->pipelineForRun();
    const QStringList dataFiles = accel ? QStringList() : TargetLink::rewriteDataPaths(pipeline);
    const int fitFrames = accel ? 20 : (project_->needsFit() ? target_->settings().fitFrames : 0);
    injected_ = accel;
    runBtn_->setEnabled(false);
    verdict_->hide();
    results_->hide();
    status_->setText("Preparing the target…");
    const TargetSettings ts = target_->settings();
    const int threads = loadThreads_->value(), loadPrio = loadPrio_->value(), loadSec = loadSeconds_->value();
    const std::vector<int> prios = {highPrio_->value(), lowPrio_->value()};
    const QString tmp = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("experiment.slpipe.json");
    {
        std::ofstream out(tmp.toStdString());
        out << pipeline.dump(2) << "\n";
    }
    QPointer<QLabel> statusLabel(status_);
    auto say = [statusLabel](const QString& text) {
        QMetaObject::invokeMethod(statusLabel, [statusLabel, text] {
            if (statusLabel) statusLabel->setText(text);
        });
    };
    watcher_.setFuture(QtConcurrent::run([=]() -> Experiment {
        Experiment ex;
        const TargetLink link(ts);
        const QString R = TargetLink::remoteRoot();
        if (!link.installedBuildIsCurrent()) {
            say("Installing the QNX programs…");
            const CmdResult inst = link.install();
            if (!inst.ok()) {
                ex.error = "cannot install the QNX programs: " + inst.text().left(300);
                return ex;
            }
        }
        const CmdResult data = link.uploadData(dataFiles);
        if (!data.ok()) {
            ex.error = data.text().left(300);
            return ex;
        }
        const CmdResult up = link.scp({tmp}, R + "/projects");
        if (!up.ok()) {
            ex.error = "cannot reach the target: " + up.text().left(300);
            return ex;
        }
        // Board clock: the board starts at 0; the baseline (20 frames) is learned in the first
        // ~3.5 s; the load starts at 6 s and the fault is injected in the middle of it.
        const double loadAt = 6.0;
        const double inject = 1.0 + loadAt + loadSec * 0.5;
        const double duration = loadAt + loadSec + 5.0;
        for (std::size_t k = 0; k < prios.size(); ++k) {
            const int p = prios[k];
            const QString file = QString("experiment_%1").arg(p);  // per run: kept for a look on the target
            Run run;
            run.priority = p;
            run.injected = accel;
            say(QString("Run %1 of 2: runtime at SCHED_FIFO %2, load of %3 threads at %4 from %5 s for %6 s%7…")
                    .arg(k + 1).arg(p).arg(threads).arg(loadPrio).arg(loadAt).arg(loadSec)
                    .arg(accel ? QString(", imbalance at %1 s").arg(inject, 0, 'f', 1) : QString()));
            const QString cmd =
                "for p in signallab-runtime signallab-vboard signallab-load; do slay -f $p 2>/dev/null; done; sleep 0.5; "
                "mkdir -p " + R + "/runs; rm -f " + R + "/runs/" + file + ".json; "
                "(" + R + "/bin/signallab-vboard > " + R + "/vboard.log 2>&1 < /dev/null &); sleep 0.5; " +
                (accel ? "echo 'after " + QString::number(inject, 'f', 2) + " imbalance 0.5' > /dev/vboard/ctl; " : QString()) +
                "(" + R + "/bin/signallab-runtime live " + R + "/projects/experiment.slpipe.json --prio " + QString::number(p) +
                (fitFrames > 0 ? " --fit " + QString::number(fitFrames) : QString()) + " --duration " + QString::number(duration) +
                " --port 0 > " + R + "/runs/" + file + ".json 2> " + R +
                "/runs/" + file + ".err < /dev/null &); "
                // the load waits by itself (--after): a background shell sleep would keep this ssh
                // session open, and the load would then starve sshd before it can close it
                "(" + R + "/bin/signallab-load --after " + QString::number(loadAt) + " --threads " + QString::number(threads) +
                " --prio " + QString::number(loadPrio) + " --seconds " + QString::number(loadSec) +
                " > /dev/null 2>&1 < /dev/null &); echo started";
            const CmdResult start = link.ssh(cmd, 20000);
            if (!start.ok()) {
                run.error = "start failed: " + start.text().left(300);
                ex.runs.push_back(run);
                continue;
            }
            QThread::msleep(static_cast<unsigned long>((loadAt + loadSec + 4.0) * 1000));
            CmdResult out;
            for (int i = 0; i < 40; ++i) {
                // the summary is written when the runtime ends: a starved run ends later than planned
                out = link.ssh("pidin -f n | grep -q signallab-runtime && exit 1; test -s " + R + "/runs/" + file + ".json && cat " + R +
                                   "/runs/" + file + ".json",
                               20000);
                if (out.ok()) break;
                QThread::msleep(1000);
            }
            try {
                const json s = json::parse(out.out.toStdString());
                run.steps = s.value("steps", 0LL);
                run.misses = s.value("deadline_misses", 0LL);
                if (s.contains("interval_us") && s["interval_us"].is_object()) run.maxGapMs = s["interval_us"].value("max", 0.0) / 1000.0;
                if (s.contains("safe_events") && s["safe_events"].is_array() && !s["safe_events"].empty()) {
                    run.safe = QString::fromStdString(s["safe_events"][0].value("cause", ""));
                }
                const json b = s.value("board_status", json::object());
                if (b.contains("reaction_ms") && b["reaction_ms"].is_number()) run.reactionMs = b["reaction_ms"].get<double>();
                run.watchdogTrips = b.value("watchdog_trips", 0);
            } catch (const std::exception&) {
                run.error = "no result from the runtime: " + out.text().left(300);
            }
            ex.runs.push_back(run);
        }
        return ex;
    }));
}

void QnxPage::showExperiment() {
    if (!result_.error.isEmpty()) {
        status_->setText(result_.error);
        return;
    }
    status_->setText(QString("Load: %1 busy threads at SCHED_FIFO %2 for %3 s%4.")
                         .arg(loadThreads_->value()).arg(loadPrio_->value()).arg(loadSeconds_->value())
                         .arg(injected_ ? QString("; rotor imbalance injected in the middle of the load (on the board's clock)")
                                        : QString("; the pipeline plays recorded data, nothing is injected")));
    for (std::size_t k = 0; k < result_.runs.size() && k < 2; ++k) {
        auto* l = qobject_cast<QLabel*>(results_->cellWidget(0, static_cast<int>(k)));
        const bool above = result_.runs[k].priority > loadPrio_->value();
        l->setText(card(result_.runs[k], above));
        const bool good = result_.runs[k].error.isEmpty() && (!result_.runs[k].injected || result_.runs[k].reactionMs >= 0) &&
                          result_.runs[k].misses == 0;
        l->setStyleSheet(QString("background:%1; border-radius:6px;").arg(good ? Theme::okBg().name() : Theme::warnBg().name()));
    }
    results_->show();
    if (result_.runs.size() == 2 && result_.runs[0].error.isEmpty() && result_.runs[1].error.isEmpty()) {
        const Run& hi = result_.runs[0];
        const Run& lo = result_.runs[1];
        QString text = hi.injected ? QString("Above the load the loop keeps its deadlines: alarm in %1. ")
                                         .arg(hi.reactionMs >= 0 ? QString("%1 ms").arg(hi.reactionMs, 0, 'f', 0) : QString("—"))
                                   : QString("Above the load the loop keeps its deadlines: %1 misses in %2 steps. ")
                                         .arg(hi.misses).arg(hi.steps);
        text += QString("Below it the loop gets no CPU for %1 s").arg(lo.maxGapMs / 1000.0, 0, 'f', 1);
        text += lo.watchdogTrips > 0 ? QString(", and the board watchdog puts the outputs into their safe state on its own.")
                                     : QString(".");
        verdict_->setText(text);
        verdict_->setStyleSheet(QString("background:%1; color:%2; font-size:12pt; font-weight:600; padding:8px 12px; border-radius:6px;").arg(Theme::accentDeep().name(), Theme::onAccent().name()));
        verdict_->show();
    }
}

}  // namespace studio
