#include "livepage.h"
#include "signallab/sdk/params.hpp"

#include "linkview.h"

#include "console.h"
#include "datafeed.h"
#include "pinheader.h"
#include "plotwidget.h"
#include "project.h"
#include "targetpage.h"
#include "theme.h"
#include "ui.h"
#include "widgets.h"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"

#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace studio {

using nlohmann::json;

namespace {

QDoubleSpinBox* spin(double lo, double hi, double v, double step, const QString& suffix, int decimals = 2) {
    auto* s = new QDoubleSpinBox;
    s->setRange(lo, hi);
    s->setDecimals(decimals);
    s->setSingleStep(step);
    s->setValue(v);
    s->setSuffix(suffix);
    s->setMaximumWidth(110);
    return s;
}

}  // namespace

LivePage::LivePage(Project* project, TargetPage* target, QWidget* parent)
    : QWidget(parent), project_(project), target_(target) {
    auto* heading = new QLabel("Live");
    heading->setProperty("role", "heading");

    targetCombo_ = new QComboBox;
    targetCombo_->addItem("QNX 8.0 target (VirtualBox)");
    targetCombo_->addItem("Windows simulator (no QNX)");
    deployBtn_ = new QPushButton("Deploy and run");
    deployBtn_->setProperty("accent", true);
    stopBtn_ = new QPushButton("Stop");
    ackBtn_ = new QPushButton("Acknowledge alarm");
    recordBtn_ = new QPushButton("● Record sensor");
    exportBtn_ = new QPushButton("Export events…");
    exportBtn_->setToolTip("Saves every event of the run (time, kind, text) as a CSV file");
    phase_ = new QLabel("Not running");
    phase_->setProperty("role", "hint");
    // Which pipeline Deploy sends: the project open in Studio (Browser > PROJECT)
    projectName_ = new QLabel;
    projectName_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QFont bold = projectName_->font();
    bold.setBold(true);
    projectName_->setFont(bold);
    auto* bar = new QHBoxLayout;
    bar->addWidget(new QLabel("Project"));
    bar->addWidget(projectName_);
    bar->addSpacing(12);
    bar->addWidget(new QLabel("Run on"));
    bar->addWidget(targetCombo_);
    bar->addWidget(deployBtn_);
    bar->addWidget(stopBtn_);
    bar->addWidget(ackBtn_);
    bar->addWidget(recordBtn_);
    bar->addWidget(exportBtn_);
    bar->addStretch(1);
    phase_->setWordWrap(true);

    // Plots
    vib_ = new PlotWidget;
    vib_->setTitle("Vibration (last frame)");
    vib_->setXLabel("s");
    vib_->setYLabel("g");
    vib_->addSeries("acceleration", Theme::signal());
    spec_ = new PlotWidget;
    spec_->setTitle("Spectrum (last frame)");
    spec_->setXLabel("Hz");
    spec_->setYLabel("g");
    spec_->setLogY(true);
    spec_->addSeries("amplitude", Theme::warn());
    trend_ = new PlotWidget;
    trend_->setTitle("Anomaly score");
    trend_->setXLabel("s");
    trend_->setXWindow(60);
    trend_->addSeries("score", Theme::target());
    speed_ = new PlotWidget;
    speed_->setTitle("Fan speed");
    speed_->setXLabel("s");
    speed_->setYLabel("rpm");
    speed_->setXWindow(60);
    speed_->addSeries("rpm", Theme::ok());
    rulPlot_ = new PlotWidget;
    rulPlot_->setTitle("Remaining useful life");
    rulPlot_->setXLabel("s");
    rulPlot_->setYLabel("s");
    rulPlot_->setXWindow(120);
    rulPlot_->addSeries("RUL", Theme::warn());
    rulPlot_->addSeries("lower bound", Theme::muted());
    rulPlot_->addSeries("upper bound", Theme::muted());

    auto* plots = new QSplitter(Qt::Vertical);
    auto* topRow = new QSplitter(Qt::Horizontal);
    topRow->addWidget(vib_);
    topRow->addWidget(spec_);
    plots->addWidget(topRow);
    plots->addWidget(trend_);
    auto* bottomRow = new QSplitter(Qt::Horizontal);
    bottomRow->addWidget(speed_);
    bottomRow->addWidget(rulPlot_);
    plots->addWidget(bottomRow);
    plotTop_ = topRow;
    plotBottom_ = bottomRow;
    plots->setStretchFactor(0, 3);
    plots->setStretchFactor(1, 3);
    plots->setStretchFactor(2, 2);

    // Right panel
    alarm_ = new QLabel("NO ALARM");
    alarm_->setAlignment(Qt::AlignCenter);
    alarm_->setMinimumHeight(36);

    tHealth_ = new KpiTile("Health");
    tRul_ = new KpiTile("Remaining life");
    tReaction_ = new KpiTile("Alarm reaction");
    tSafety_ = new KpiTile("Safety");
    tLoop_ = new KpiTile("Loop time");
    tJitter_ = new KpiTile("Jitter");
    auto* tiles = new QWidget;
    auto* tg = new QGridLayout(tiles);
    tg->setContentsMargins(0, 0, 0, 0);
    tg->setSpacing(6);
    tg->addWidget(tHealth_, 0, 0);
    tg->addWidget(tRul_, 0, 1);
    tg->addWidget(tReaction_, 0, 2);
    tg->addWidget(tSafety_, 1, 0);
    tg->addWidget(tLoop_, 1, 1);
    tg->addWidget(tJitter_, 1, 2);
    platform_ = new QLabel("Not running");
    platform_->setProperty("role", "caption");

    pins_ = new PinHeader;
    link_ = new LinkView;
    auto* pinBox = new QGroupBox("Virtual Industrial I/O Board");
    pinBox->setToolTip("signallab-vboard on the QNX target: GPIO, PWM and a watchdog behind a Raspberry Pi pin header");
    auto* pl = new QVBoxLayout(pinBox);
    pl->addWidget(link_);
    pl->addWidget(pins_, 1);

    imbalance_ = spin(0, 5, 0.5, 0.05, " g");
    bearing_ = spin(0, 5, 0.3, 0.05, " g");
    wear_ = spin(0, 1, 0.002, 0.001, " g/s", 4);
    growth_ = spin(0, 1, 0.03, 0.005, " /s", 3);
    stall_ = spin(0.1, 60, 2, 0.5, " s", 1);
    duty_ = spin(0, 100, 83.3, 5, " %", 1);
    auto* scBox = new QGroupBox("Fault scenarios (simulated plant)");
    scenarioBox_ = scBox;
    auto* sg = new QGridLayout(scBox);
    sg->setHorizontalSpacing(6);
    sg->setColumnStretch(6, 1);  // spare width goes here, so each cell stays compact
    auto addCell = [&](int row, int col, const QString& name, QDoubleSpinBox* s, const QString& cmd, const QString& tip) {
        auto* b = new QPushButton("Apply");
        b->setMaximumWidth(72);
        b->setAccessibleName("Apply " + name.toLower());
        b->setToolTip("Apply " + name.toLower() + " to the simulated plant");
        auto* l = new QLabel(name);
        l->setToolTip(tip);
        s->setToolTip(tip);
        sg->addWidget(l, row, col * 3);
        sg->addWidget(s, row, col * 3 + 1);
        sg->addWidget(b, row, col * 3 + 2);
        fanControls_ << l << s << b;
        connect(b, &QPushButton::clicked, this, [this, s, cmd] { boardCommand(QString("%1 %2").arg(cmd).arg(s->value())); });
    };
    addCell(0, 0, "Imbalance", imbalance_, "imbalance", "residual rotor imbalance at full speed (healthy: 0.05 g)");
    addCell(0, 1, "Bearing defect", bearing_, "bearing", "outer-race defect: impulses at BPFO = 3.52 x shaft speed");
    addCell(1, 0, "Wear rate", wear_, "wear_rate", "the bearing defect grows by this much per second");
    addCell(1, 1, "Wear growth", growth_, "wear_growth", "relative growth of the wear per second (exponential degradation)");
    addCell(2, 0, "Sensor stall", stall_, "sensor_stall", "the accelerometer stops delivering data for this long");
    addCell(2, 1, "PWM duty", duty_, "duty", "fan PWM duty set directly on the board");
    auto* repair = new QPushButton("Repair (healthy fan)");
    repair->setToolTip("new fan: imbalance 0.05 g, no bearing defect, no wear");
    killBtn_ = new QPushButton("Kill runtime (watchdog test)");
    killBtn_->setToolTip("QNX only: kills signallab-runtime with SIGKILL; the board's watchdog must bring the outputs "
                         "into their safe state on its own");
    sg->addWidget(repair, 3, 0, 1, 3);
    fanControls_ << repair;
    sg->addWidget(killBtn_, 3, 3, 1, 3);
    connect(repair, &QPushButton::clicked, this, [this] { boardCommand("reset"); });
    connect(killBtn_, &QPushButton::clicked, this, &LivePage::killRuntime);

    auto* right = new QWidget;
    right->setMaximumWidth(500);
    right->setMinimumWidth(380);
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->setSpacing(6);
    rl->addWidget(alarm_);
    rl->addWidget(tiles);
    rl->addWidget(platform_);
    rl->addWidget(pinBox, 1);

    auto* leftCol = new QWidget;
    auto* lc = new QVBoxLayout(leftCol);
    lc->setContentsMargins(0, 0, 0, 0);
    timeline_ = new EventTimeline;
    lc->addWidget(plots, 1);
    lc->addWidget(timeline_);
    feed_ = new DataFeed(project_);
    lc->addWidget(feed_);
    lc->addWidget(scBox);

    // Live tuning: thresholds and limits of the running pipeline, without redeploying
    auto* tuneBox = new QGroupBox("Tune while running");
    tuneBox->setObjectName("tuneBox");
    auto* th = new QHBoxLayout(tuneBox);
    tuneParam_ = new QComboBox;
    tuneParam_->setMinimumWidth(220);
    tuneParam_->setToolTip("Parameters the running pipeline can change without a redeploy (thresholds, limits, "
                           "delays); the runtime applies them between two steps");
    tuneValue_ = new QDoubleSpinBox;
    tuneValue_->setRange(-1e12, 1e12);
    tuneValue_->setDecimals(4);
    tuneBtn_ = new QPushButton("Apply");
    tuneBtn_->setAccessibleName("Apply the parameter value");
    th->addWidget(tuneParam_, 1);
    th->addWidget(tuneValue_);
    th->addWidget(tuneBtn_);
    connect(tuneParam_, &QComboBox::currentIndexChanged, this, [this] {
        const QStringList p = tuneParam_->currentData().toStringList();
        if (p.size() == 3) tuneValue_->setValue(p[2].toDouble());
    });
    connect(tuneBtn_, &QPushButton::clicked, this, [this] {
        const QStringList p = tuneParam_->currentData().toStringList();
        if (p.size() == 3) tune(p[0], p[1], tuneValue_->value());
    });
    lc->addWidget(tuneBox);

    auto* split = new QSplitter(Qt::Horizontal);
    split->addWidget(leftCol);
    split->addWidget(right);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 1);
    split->setChildrenCollapsible(false);
    split->setSizes({1100, 440});
    plots->setSizes({300, 230, 200});
    plots->setChildrenCollapsible(false);

    auto* lay = new QVBoxLayout(this);
    lay->addWidget(heading);
    lay->addLayout(bar);
    lay->addWidget(phase_);
    lay->addWidget(split, 1);

    sock_ = new QTcpSocket(this);
    retry_ = new QTimer(this);
    retry_->setInterval(500);
    connect(retry_, &QTimer::timeout, this, [this] {
        if (sock_->state() == QAbstractSocket::UnconnectedState) sock_->connectToHost(host_, 5170);
        if (connectClock_.elapsed() > 60000) {
            retry_->stop();
            setPhase("Could not connect to the runtime (see the Target page log)", Theme::alarm());
            setRunning(false);
        }
    });
    connect(sock_, &QTcpSocket::connected, this, [this] {
        retry_->stop();
        setPhase("Connected", Theme::ok());
        feed_->setRunActive(true);  // the runtime listens: its source waits for the rows
    });
    connect(sock_, &QTcpSocket::readyRead, this, &LivePage::onReadyRead);
    connect(sock_, &QTcpSocket::disconnected, this, [this] {
        if (!retry_->isActive()) {
            setRunning(false);
            if (recFile_.isOpen()) toggleRecording();
        }
    });

    connect(deployBtn_, &QPushButton::clicked, this, &LivePage::deploy);
    connect(stopBtn_, &QPushButton::clicked, this, &LivePage::stop);
    connect(ackBtn_, &QPushButton::clicked, this, [this] { sendJson({{"cmd", "ack"}}); });
    ackBtn_->setText("Acknowledge");
    ackBtn_->setToolTip("Clears a latched alarm and leaves the safe state");
    connect(recordBtn_, &QPushButton::clicked, this, &LivePage::toggleRecording);
    connect(exportBtn_, &QPushButton::clicked, this, [this] {
        const QString name = (project_->name().isEmpty() ? QString("run") : project_->name()) + "_events_" +
                             QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss") + ".csv";
        const QString p = QFileDialog::getSaveFileName(this, "Export events", name, "CSV files (*.csv)");
        if (p.isEmpty()) return;
        if (exportEvents(p)) setPhase(QString("%1 events saved to %2").arg(eventLog_.size()).arg(p), Theme::ok());
        else setPhase("Cannot write " + p, Theme::alarm());
    });
    connect(feed_, &DataFeed::event, this, [this](const QString& text, int kind) {
        addEvent(text, kind, static_cast<int>(kind == static_cast<int>(EventTimeline::Kind::Fault) ? ConsoleLevel::Warn : ConsoleLevel::Info));
    });
    connect(project_, &Project::pipelineChanged, this, [this] { feed_->configure(project_->pipeline()); });
    feed_->configure(project_->pipeline());
    connect(project_, &Project::pipelineChanged, this, &LivePage::updatePinRoles);
    // The fan's fault scenarios only for a pipeline on the simulated fan (before a run too)
    auto showScenarios = [this] {
        if (!scenarioBox_ || running_) return;
        bool fanModel = false;
        for (const auto& b : project_->pipeline()["blocks"]) {
            const std::string t = b.value("type", "");
            fanModel = fanModel || t == "source.accel" || t == "source.tach";
        }
        scenarioBox_->setTitle(fanModel ? "Fault scenarios (simulated plant)" : "Safety test (virtual I/O board)");
        for (QWidget* w : fanControls_) w->setVisible(fanModel);
    };
    connect(project_, &Project::pipelineChanged, this, showScenarios);
    showScenarios();
    auto showProject = [this] {
        projectName_->setText(project_->name());
        projectName_->setToolTip("Deploy and run sends this pipeline (the project open in Studio)" +
                                 (project_->path().isEmpty() ? QString() : " · " + project_->path()));
    };
    connect(project_, &Project::pipelineChanged, this, showProject);
    connect(project_, &Project::loaded, this, showProject);
    showProject();
    setRunning(false);
    updatePinRoles();
    setPhase("Not running. Deploy the pipeline to start.", Theme::muted());
    alarm_->setStyleSheet(QString("background:%1; color:%2; border-radius:6px; font-size:16pt; font-weight:700;").arg(Theme::neutralBg().name(), Theme::muted().name()));
}

LivePage::~LivePage() {
    if (local_) {
        local_->kill();
        local_->waitForFinished(2000);
    }
}

void LivePage::deployTo(bool local) {
    targetCombo_->setCurrentIndex(local ? 1 : 0);
    deploy();
}

void LivePage::setPhase(const QString& text, const QColor& color) {
    phase_->setText(text);
    phase_->setStyleSheet(QString("color: %1;").arg(color.name()));
    const ConsoleLevel level = color == Theme::alarm() ? ConsoleLevel::Error
                               : color == Theme::warn() ? ConsoleLevel::Warn
                               : color == Theme::ok()   ? ConsoleLevel::Good
                                                        : ConsoleLevel::Info;
    emit message(text, static_cast<int>(level));
}

void LivePage::addEvent(const QString& text, int kind, int consoleLevel) {
    timeline_->add(lastT_, text, static_cast<EventTimeline::Kind>(kind));
    eventLog_.push_back({lastT_, QDateTime::currentDateTime(), kind, text});
    emit message(QString("Live t=%1 s: %2").arg(lastT_, 0, 'f', 1).arg(text), consoleLevel);
}

bool LivePage::exportEvents(const QString& path) const {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return false;
    QTextStream out(&f);
    static const char* kinds[] = {"info", "fault", "alarm", "safe", "good"};
    out << "t_s,time,kind,event\n";
    for (const auto& e : eventLog_) {
        QString text = e.text;
        text.replace('"', "\"\"");
        out << QString::number(e.t, 'f', 2) << ',' << e.when.toString(Qt::ISODateWithMs) << ','
            << (e.kind >= 0 && e.kind < 5 ? kinds[e.kind] : "info") << ",\"" << text << "\"\n";
    }
    return f.error() == QFile::NoError;
}

QList<KpiTile*> LivePage::tiles() const { return {tHealth_, tRul_, tReaction_, tSafety_, tLoop_, tJitter_}; }

void LivePage::applyScenario(const QString& name) {
    if (name == "imbalance") boardCommand(QString("imbalance %1").arg(imbalance_->value()));
    else if (name == "bearing") boardCommand(QString("bearing %1").arg(bearing_->value()));
    else if (name == "wear") {
        boardCommand(QString("wear_rate %1").arg(wear_->value()));
        boardCommand(QString("wear_growth %1").arg(growth_->value()));
    } else if (name == "sensor_stall") boardCommand(QString("sensor_stall %1").arg(stall_->value()));
    else if (name == "duty") boardCommand(QString("duty %1").arg(duty_->value()));
    else if (name == "reset") boardCommand("reset");
}

QString LivePage::phaseText() const { return phase_->text(); }

void LivePage::setRunning(bool running) {
    running_ = running;
    if (!running) feed_->setRunActive(false);
    link_->setRunning(running, mode_ == Mode::Local ? QString("Windows") : QString("QNX 8.0"));
    deployBtn_->setEnabled(!running);
    targetCombo_->setEnabled(!running);
    stopBtn_->setEnabled(running);
    ackBtn_->setEnabled(running);
    recordBtn_->setEnabled(running);
}

void LivePage::updatePinRoles() {
    QMap<int, PinHeader::Role> roles;
    for (const auto& p : signallab::engine::pipeline_pins(signallab::blocks::builtin_registry(), project_->pipeline())) {
        const QString label = toQ(p.function);
        const QColor c = p.gpio == 18 || p.gpio == 23 ? Theme::target() : p.output ? Theme::alarm() : Theme::signal();
        roles[p.gpio] = {label.left(22), c};
    }
    pins_->setRoles(roles);
}

void LivePage::updateBanner() {
    if (watchdogTripped_ && killed_) {
        alarm_->setText("RUNTIME KILLED · WATCHDOG → SAFE STATE");
        alarm_->setStyleSheet(QString("background:%1; color:%2; border-radius:6px; font-size:13pt; font-weight:800;").arg(Theme::warn().name(), Theme::onAlarm().name()));
    } else if (!safe_.isEmpty()) {
        alarm_->setText("SAFE STATE · " + safe_.toUpper());
        alarm_->setStyleSheet(QString("background:%1; color:%2; border-radius:6px; font-size:13pt; font-weight:800;").arg(Theme::warn().name(), Theme::onAlarm().name()));
    } else if (alarmOn_) {
        alarm_->setText("ALARM");
        alarm_->setStyleSheet(QString("background:%1; color:%2; border-radius:6px; font-size:16pt; font-weight:800;").arg(Theme::alarm().name(), Theme::onAlarm().name()));
    } else {
        alarm_->setText(due_ ? "NO ALARM · MAINTENANCE DUE" : "NO ALARM");
        alarm_->setStyleSheet(due_ ? QString("background:%1; color:%2; border-radius:6px; font-size:14pt; font-weight:700;").arg(Theme::warnBg().name(), Theme::warn().name())
                                   : QString("background:%1; color:%2; border-radius:6px; font-size:16pt; font-weight:700;").arg(Theme::okBg().name(), Theme::ok().name()));
    }
}

void LivePage::killRuntime() {
    if (mode_ != Mode::Qnx || !running_) {
        setPhase("The watchdog test needs a run on QNX (on Windows the board lives inside the runtime).", Theme::warn());
        return;
    }
    killed_ = true;
    retry_->stop();
    addEvent("Runtime killed (SIGKILL)", static_cast<int>(EventTimeline::Kind::Fault), static_cast<int>(ConsoleLevel::Warn));
    const TargetLink link(target_->settings());
    setPhase("Killing signallab-runtime with SIGKILL; watching the board…", Theme::warn());
    auto* w = new QFutureWatcher<CmdResult>(this);
    connect(w, &QFutureWatcher<CmdResult>::finished, this, [this, w] {
        w->deleteLater();
        pollBoardAfterKill(8);
    });
    w->setFuture(QtConcurrent::run([link] { return link.ssh("slay -s KILL -f signallab-runtime"); }));
}

void LivePage::pollBoardAfterKill(int attempts) {
    const TargetLink link(target_->settings());
    auto* w = new QFutureWatcher<CmdResult>(this);
    connect(w, &QFutureWatcher<CmdResult>::finished, this, [this, w, attempts] {
        const CmdResult r = w->result();
        w->deleteLater();
        try {
            const json s = json::parse(r.out.toStdString());
            onBoard({{"type", "board"}, {"status", s}});
        } catch (const std::exception&) {
        }
        if (watchdogTripped_) {
            setPhase("Runtime killed. The board watchdog put the outputs into their safe state on its own.", Theme::warn());
            setRunning(false);
            emit status("Target: runtime killed, board in safe state", false);
        } else if (attempts > 0) {
            QTimer::singleShot(250, this, [this, attempts] { pollBoardAfterKill(attempts - 1); });
        } else {
            setPhase("Runtime killed, but the board watchdog did not trip (is it armed?)", Theme::alarm());
            setRunning(false);
        }
    });
    w->setFuture(QtConcurrent::run([link] { return link.ssh("cat /dev/vboard/status", 8000); }));
}

void LivePage::deploy() {
    // Close whatever is left of a previous run before starting a new one.
    retry_->stop();
    sock_->abort();
    if (local_ && local_->state() != QProcess::NotRunning) {
        local_->kill();
        local_->waitForFinished(2000);
    }

    // Reset the views
    for (auto* p : {vib_, spec_, trend_, speed_, rulPlot_}) p->clearData();
    alarmRegions_.clear();
    alarmOn_ = false;
    safe_.clear();
    rul_ = -1;
    due_ = false;
    watchdogTripped_ = false;
    killed_ = false;
    for (KpiTile* t : tiles()) t->reset();
    timeline_->clear();
    eventLog_.clear();
    eventWas_.clear();
    feed_->configure(project_->pipeline());
    lastT_ = 0;
    dueAnnounced_ = false;
    updateBanner();
    t0_ = -1;
    maxProc_ = maxJitter_ = 0;
    frames_ = 0;
    buffer_.clear();

    // Pipeline file with learned values
    mode_ = targetCombo_->currentIndex() == 0 ? Mode::Qnx : Mode::Local;
    json pipeline = project_->pipelineForRun();
    // On QNX the recordings and tables the pipeline reads are copied to <root>/data (when
    // missing there or of another size) and the pipeline names them there.
    const QStringList dataFiles = mode_ == Mode::Qnx ? TargetLink::rewriteDataPaths(pipeline) : QStringList();
    const QString name = project_->name().isEmpty() ? "pipeline" : project_->name();
    const QString tmp = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(name + ".slpipe.json");
    {
        std::ofstream out(fromQ(tmp));
        out << pipeline.dump(2) << "\n";
    }
    const TargetSettings s = target_->settings();
    const bool fit = project_->needsFit();
    feed_->setHost(mode_ == Mode::Local ? QString("127.0.0.1") : s.host);
    setRunning(true);
    connectClock_.restart();

    if (mode_ == Mode::Local) {
        if (local_) {
            local_->kill();
            local_->waitForFinished(2000);
            local_->deleteLater();
        }
        local_ = new QProcess(this);
        QStringList args = {"live", tmp, "--board", "sim", "--port", "5170", "--prio", "1"};
        if (fit) args << "--fit" << QString::number(s.fitFrames);
        local_->start(TargetLink::localRuntime(), args);
        if (!local_->waitForStarted(3000)) {
            setPhase("Cannot start " + TargetLink::localRuntime(), Theme::alarm());
            setRunning(false);
            return;
        }
        host_ = "127.0.0.1";
        setPhase(fit ? "Learning a healthy baseline on the Windows simulator…" : "Starting on the Windows simulator…", Theme::warn());
        retry_->start();
        return;
    }

    host_ = s.host;
    setPhase("Deploying to " + s.host + (dataFiles.isEmpty() ? QString("…") : QString(" (with the data files)…")), Theme::warn());
    const TargetLink link(s);
    auto* w = new QFutureWatcher<CmdResult>(this);
    connect(w, &QFutureWatcher<CmdResult>::finished, this, [this, w, fit] {
        const CmdResult r = w->result();
        w->deleteLater();
        if (!r.ok()) {
            setPhase("Deploy failed: " + r.text().left(300), Theme::alarm());
            setRunning(false);
            return;
        }
        setPhase(fit ? "Learning a healthy baseline on QNX…" : "Starting on QNX…", Theme::warn());
        connectClock_.restart();
        retry_->start();
    });
    w->setFuture(QtConcurrent::run([link, tmp, s, fit, dataFiles]() -> CmdResult {
        const QString root = TargetLink::remoteRoot();
        CmdResult probe = link.ssh("test -x " + root + "/bin/signallab-runtime && test -x " + root + "/bin/signallab-vboard && echo ok");
        if (!probe.ok() && probe.code != 1) return probe;  // target not reachable
        // Always install the local build, so the target never runs an older version. If the
        // local QNX builds are not available, keep using what is already installed.
        CmdResult inst = link.install();
        if (!inst.ok() && !probe.out.contains("ok")) return inst;
        // The runtime leaves root once set up (docs/adr/009): its run folder must be writable for it.
        link.ssh("slay -f signallab-runtime 2>/dev/null; slay -f signallab-vboard 2>/dev/null; mkdir -p " + root + "/projects " +
                 root + "/runs && chmod 777 " + root + "/runs && rm -f " + root + "/runs/live_summary.json");
        const CmdResult data = link.uploadData(dataFiles);
        if (!data.ok()) return data;
        CmdResult up = link.scp({tmp}, root + "/projects");
        if (!up.ok()) return up;
        const QString remote = root + "/projects/" + QFileInfo(tmp).fileName();
        return link.ssh("(" + root + "/bin/signallab-vboard > " + root + "/vboard.log 2>&1 < /dev/null &); sleep 0.5; "
                        "(" + root + "/bin/signallab-runtime live " + remote + " --prio " + QString::number(s.priority) +
                        (fit ? " --fit " + QString::number(s.fitFrames) : QString()) + " --out " + root + "/runs > " + root +
                        "/runtime.log 2>&1 < /dev/null &); echo started");
    }));
}

void LivePage::stop() {
    if (sock_->state() == QAbstractSocket::ConnectedState) {
        sendJson({{"cmd", "stop"}});
        setPhase("Stopping…", Theme::warn());
    } else {
        retry_->stop();
        setRunning(false);
        if (local_) local_->kill();
        setPhase("Stopped", Theme::muted());
    }
}

void LivePage::sendJson(const json& msg) {
    if (sock_->state() == QAbstractSocket::ConnectedState) sock_->write(QByteArray::fromStdString(msg.dump() + "\n"));
}

void LivePage::boardCommand(const QString& line) {
    if (sock_->state() != QAbstractSocket::ConnectedState) {
        setPhase("Not connected: deploy first", Theme::warn());
        return;
    }
    sendJson({{"cmd", "board"}, {"line", fromQ(line)}});
    const QStringList w = line.split(' ', Qt::SkipEmptyParts);
    const QString v = w.size() > 1 ? w[1] : QString();
    QString text = line;
    if (w.value(0) == "imbalance") text = QString("Imbalance %1 g").arg(v);
    else if (w.value(0) == "bearing") text = QString("Bearing defect %1 g").arg(v);
    else if (w.value(0) == "wear_rate") text = QString("Wear rate %1 g/s").arg(v);
    else if (w.value(0) == "wear_growth") text = QString("Wear growth %1 /s").arg(v);
    else if (w.value(0) == "sensor_stall") text = QString("Sensor stall %1 s").arg(v);
    else if (w.value(0) == "duty") text = QString("PWM duty %1 %").arg(v);
    else if (w.value(0) == "reset") {
        text = "Repaired: healthy fan";
        dueAnnounced_ = false;
    }
    addEvent(text, static_cast<int>(w.value(0) == "reset" ? EventTimeline::Kind::Good : EventTimeline::Kind::Fault),
             static_cast<int>(ConsoleLevel::Info));
}

void LivePage::onReadyRead() {
    buffer_ += sock_->readAll();
    int nl;
    while ((nl = buffer_.indexOf('\n')) >= 0) {
        const QByteArray line = buffer_.left(nl);
        buffer_.remove(0, nl + 1);
        if (line.trimmed().isEmpty()) continue;
        try {
            handle(json::parse(line.constData(), line.constData() + line.size()));
        } catch (const std::exception& e) {
            setPhase(QString("Bad message from runtime: %1").arg(e.what()), Theme::alarm());
        }
    }
}

void LivePage::handle(const json& msg) {
    const std::string type = msg.value("type", "");
    if (type == "hello") onHello(msg);
    else if (type == "frame") onFrame(msg);
    else if (type == "board") onBoard(msg);
    else if (type == "summary") onSummary(msg);
    else if (type == "reply" && msg.value("cmd", "") == "set") {
        if (msg.value("ok", false)) {
            tuneReply_ = "ok";
            // the project keeps the value, so the next deploy has it too
            nlohmann::json p = project_->pipeline();
            for (auto& b : p["blocks"]) {
                if (b.value("id", "") == fromQ(tuneBlock_)) b["params"][fromQ(tuneKey_)] = tuneSent_;
            }
            project_->setPipeline(p);
            postConsole(ConsoleLevel::Good, QString("Live: %1.%2 = %3 (kept in the project)").arg(tuneBlock_, tuneKey_).arg(tuneSent_));
            fillTunables();
        } else {
            tuneReply_ = toQ(msg.value("error", "refused"));
            postConsole(ConsoleLevel::Error, "Live: " + tuneReply_);
        }
    } else if (type == "reply" && !msg.value("ok", true)) {
        setPhase("Command failed: " + toQ(msg.value("error", "")), Theme::alarm());
    }
}

void LivePage::tune(const QString& block, const QString& param, double value) {
    tuneReply_.clear();
    tuneBlock_ = block;
    tuneKey_ = param;
    tuneSent_ = value;
    sendJson({{"cmd", "set"}, {"block", fromQ(block)}, {"param", fromQ(param)}, {"value", value}});
}

void LivePage::fillTunables() {
    const QString keep = tuneParam_->currentText();
    tuneParam_->blockSignals(true);
    tuneParam_->clear();
    const auto& reg = signallab::blocks::builtin_registry();
    for (const auto& b : project_->pipeline()["blocks"]) {
        const std::string type = b.value("type", "");
        if (!reg.has(type)) continue;
        const auto params = signallab::sdk::resolve_params(b.value("id", ""), reg.info(type).params, b.value("params", nlohmann::json::object()));
        for (const auto& spec : reg.info(type).params) {
            if (!spec.tunable || !params.contains(spec.key) || !params[spec.key].is_number()) continue;
            const QString id = toQ(b.value("id", ""));
            tuneParam_->addItem(QString("%1 · %2 (%3)").arg(id, toQ(spec.key), toQ(spec.label)),
                                QStringList{id, toQ(spec.key), QString::number(params[spec.key].get<double>(), 'g', 12)});
        }
    }
    const int k = tuneParam_->findText(keep);
    tuneParam_->setCurrentIndex(k >= 0 ? k : 0);
    tuneParam_->blockSignals(false);
    const QStringList p = tuneParam_->currentData().toStringList();
    if (p.size() == 3) tuneValue_->setValue(p[2].toDouble());
    tuneBtn_->setEnabled(running() && tuneParam_->count() > 0);
}

void LivePage::onHello(const json& msg) {
    period_ = msg.value("frame_period_s", 0.0);
    if (msg.contains("learned")) {
        json l = project_->learned();
        for (auto it = msg["learned"].begin(); it != msg["learned"].end(); ++it) l[it.key()] = it.value();
        project_->setLearned(l);
    }
    fillTunables();
    frameRef_.clear();
    specRef_.clear();
    scoreRef_.clear();
    rpmRef_.clear();
    eventRefs_.clear();
    rulRef_.clear();
    dueRef_.clear();
    haveThreshold_ = false;

    // Which block feeds the threshold alarm, and with what threshold?
    std::string thresholdInput;
    std::string rpmBlock;
    std::vector<std::string> alarmBlocks;
    // Learned limits (detect.limit): the first one's value is the plotted score; every limit
    // on the same input is drawn as a line (e.g. a warning and a critical level).
    std::string limitBlock, limitInput;
    std::vector<std::pair<double, QString>> limitLines;
    for (const auto& b : project_->pipeline()["blocks"]) {
        const std::string t = b.value("type", ""), id = b.value("id", "");
        if (t == "detect.threshold") {
            if (!haveThreshold_) {
                thresholdInput = b.value("inputs", json::object()).value("in", "");
                threshold_ = b.value("params", json::object()).value("threshold", 1.0);
                haveThreshold_ = true;
            }
            alarmBlocks.push_back(id);
        }
        if (t == "detect.limit") {
            alarmBlocks.push_back(id);
            const std::string in = b.value("inputs", json::object()).value("in", "");
            if (limitBlock.empty()) limitBlock = id, limitInput = in;
            const json l = project_->learned().value(id, json());
            if (in == limitInput && l.is_object()) {
                const double factor = b.value("params", json::object()).value("factor", 4.0 / 3.0);
                const double v = l.contains("quantile_value") ? factor * l.value("quantile_value", 0.0) : l.value("limit", 0.0);
                limitLines.push_back({v, QString("%1 limit %2").arg(toQ(id)).arg(v, 0, 'g', 4)});
            }
        }
        if (t == "source.tach") rpmBlock = id;
        if (t == "prognosis.rul" && rulRef_.empty()) {
            rulRef_ = id + ".out";
            dueRef_ = id + ".due";
            rulHorizon_ = b.value("params", json::object()).value("horizon_s", 86400.0);
        }
    }
    // A learned limit is what the page plots when there is one; a threshold block next to it
    // (e.g. on lost rows of a data link) still raises its own alarm events.
    if (!limitBlock.empty()) haveThreshold_ = false;
    // The health tile relates the monitored value to the lowest learned limit on it.
    healthLimit_ = 0;
    healthLimitName_.clear();
    for (const auto& l : limitLines) {
        if (l.first > 0 && (healthLimit_ <= 0 || l.first < healthLimit_)) {
            healthLimit_ = l.first;
            healthLimitName_ = l.second.section(' ', 0, 0);
        }
    }
    bool fanModel = false;  // the simulated fan: its fault scenarios apply
    for (const auto& b : project_->pipeline()["blocks"]) {
        const std::string t = b.value("type", "");
        fanModel = fanModel || t == "source.accel" || t == "source.tach";
    }
    const json safety = msg.value("safety", json::object());
    safetyConfig_ = QString("timeout %1 ms · watchdog %2")
                        .arg(safety.value("sensor_timeout_ms", 0.0), 0, 'f', 0)
                        .arg(safety.value("watchdog_ms", 0.0) > 0 ? QString("%1 ms").arg(safety.value("watchdog_ms", 0.0), 0, 'f', 0)
                                                                : QString("off"));
    tSafety_->set("Normal", safetyConfig_, KpiTile::State::Good);
    tRul_->set("–", rulRef_.empty() ? QString("no prognosis block") : QString("waiting for a trend"), KpiTile::State::Idle);
    tReaction_->set("–", "inject a fault to measure", KpiTile::State::Idle);
    rulPlot_->setTitle(rulRef_.empty() ? "Remaining useful life (no prognosis block)" : "Remaining useful life  " + toQ(rulRef_));
    for (const auto& p : msg["ports"]) {
        const std::string ref = p.value("ref", ""), t = p.value("type", "");
        if (t == "frame" && frameRef_.empty()) {
            frameRef_ = ref;
            frameRate_ = p.value("rate", 1.0);
            frameStride_ = p.value("stride", 1);
        } else if (t == "spectrum" && specRef_.empty()) {
            specRef_ = ref;
            specRate_ = p.value("rate", 1.0);
        } else if (t == "scalar") {
            if (!rpmBlock.empty() && ref.rfind(rpmBlock + ".", 0) == 0) rpmRef_ = ref;
            else if (!limitBlock.empty() && !haveThreshold_) {
                if (ref == limitBlock + ".value") scoreRef_ = ref;
            } else if (ref == thresholdInput || scoreRef_.empty()) scoreRef_ = ref;
        } else if (t == "event") {
            const std::string block = ref.substr(0, ref.find('.'));
            if (std::find(alarmBlocks.begin(), alarmBlocks.end(), block) != alarmBlocks.end()) eventRefs_.push_back(ref);
        }
    }
    eventWas_.assign(eventRefs_.size(), 0);
    const bool byLimit = !limitBlock.empty() && !haveThreshold_;
    trend_->setTitle((byLimit ? "Monitored value  " : "Anomaly score  ") + toQ(scoreRef_));
    if (byLimit) trend_->setHLines(limitLines);
    else trend_->setHLines(haveThreshold_ ? std::vector<std::pair<double, QString>>{{threshold_, QString("alarm threshold %1").arg(threshold_)}}
                                          : std::vector<std::pair<double, QString>>{});
    // Plots the pipeline has nothing for stay hidden (a pump without a tachometer or prognosis).
    vib_->setTitle(frameRef_.empty() ? QString("Signal (last frame)") : "Signal (last frame)  " + toQ(frameRef_));
    plotTop_->setVisible(!frameRef_.empty() || !specRef_.empty());
    speed_->setVisible(!rpmRef_.empty());
    rulPlot_->setVisible(!rulRef_.empty());
    plotBottom_->setVisible(!rpmRef_.empty() || !rulRef_.empty());
    // Fault scenarios exist only for the virtual board; a pipeline fed by files has none.
    board_ = msg.value("board", std::string("none")) != "none";
    if (scenarioBox_) {
        // A pipeline fed by recorded data or a stream keeps only the watchdog test.
        scenarioBox_->setVisible(board_);
        scenarioBox_->setTitle(fanModel ? "Fault scenarios (simulated plant)" : "Safety test (virtual I/O board)");
        for (QWidget* w : fanControls_) w->setVisible(fanModel);
    }
    const json pf = msg.value("platform", json::object());
    platform_->setText(QString("Running on %1 %2 · %3").arg(toQ(pf.value("system", "")), toQ(pf.value("processor", "")),
                                                          toQ(msg.value("board", ""))));
    addEvent("Running on " + toQ(pf.value("system", "")), static_cast<int>(EventTimeline::Kind::Good),
             static_cast<int>(ConsoleLevel::Good));
    setPhase(QString("Running '%1': one step = %2 ms").arg(toQ(msg.value("pipeline", ""))).arg(period_ * 1000, 0, 'f', 1),
             Theme::ok());
    // The status bar's right side is the target's connection; whether a run is live is shown
    // in one place only (the navigation's run state), so the two never disagree.
    if (!localMode()) emit status(QString("Target %1: connected").arg(toQ(pf.value("system", ""))), true);
}

void LivePage::onFrame(const json& msg) {
    ++frames_;
    link_->frameReceived();
    const double t = msg.value("t", 0.0);
    if (t0_ < 0) t0_ = t;
    const double tr = t - t0_;
    const json& ports = msg["ports"];

    if (!frameRef_.empty() && ports.contains(frameRef_)) {
        const auto v = ports[frameRef_]["v"].get<std::vector<double>>();
        vib_->setUniform(0, v, 0.0, static_cast<double>(frameStride_) / frameRate_);
        if (recFile_.isOpen() && frameStride_ == 1) {
            QTextStream out(&recFile_);
            for (double x : v) out << QString::number(x, 'g', 9) << "\n";
            recSamples_ += v.size();
            recordBtn_->setText(QString("■ Stop recording (%1 s)").arg(recSamples_ / frameRate_, 0, 'f', 1));
        }
    }
    if (!specRef_.empty() && ports.contains(specRef_)) {
        spec_->setUniform(0, ports[specRef_]["v"].get<std::vector<double>>(), 0.0, specRate_);
    }
    lastT_ = tr;
    if (!scoreRef_.empty() && ports.contains(scoreRef_)) {
        const double score = ports[scoreRef_]["v"].get<double>();
        trend_->append(0, tr, score);
        if (healthLimit_ > 0) {
            // learned limits: the value as a multiple of the lowest limit (1.00 = at the limit)
            const double ratio = score / healthLimit_;
            tHealth_->set(QString("%1×").arg(ratio, 0, 'f', ratio < 10 ? 2 : 1),
                          QString("of the %1 limit (%2)").arg(healthLimitName_).arg(healthLimit_, 0, 'g', 3),
                          alarmOn_ ? KpiTile::State::Alarm : KpiTile::State::Good);
        } else {
            tHealth_->set(QString::number(score, 'f', score < 10 ? 2 : 1),
                          haveThreshold_ ? QString("anomaly score · alarm at %1").arg(threshold_) : QString("anomaly score"),
                          alarmOn_ ? KpiTile::State::Alarm : KpiTile::State::Good);
        }
    }
    if (!rpmRef_.empty() && ports.contains(rpmRef_)) speed_->append(0, tr, ports[rpmRef_]["v"].get<double>());
    if (!rulRef_.empty() && ports.contains(rulRef_)) {
        const auto v = ports[rulRef_]["v"].get<std::vector<double>>();  // rul, low, high, health, rate
        rul_ = v[0];
        if (v[0] < rulHorizon_) {
            rulPlot_->append(0, tr, v[0]);
            rulPlot_->append(1, tr, v[1]);
            rulPlot_->append(2, tr, std::min(v[2], 3 * v[0] + 30));  // keep a wide band from flattening the curve
            rulPlot_->setYRange(0, std::max(30.0, 2.0 * v[0]));
            tRul_->set(QString("%1 s").arg(v[0], 0, 'f', 0),
                       QString("%1 – %2 s · health %3").arg(v[1], 0, 'f', 0)
                           .arg(v[2] >= rulHorizon_ ? QString("∞") : QString::number(v[2], 'f', 0)).arg(v[3], 0, 'g', 3),
                       due_ ? KpiTile::State::Warn : KpiTile::State::Normal);
        } else {
            tRul_->set("No trend", QString("health %1 · no degradation").arg(v[3], 0, 'g', 3), KpiTile::State::Good);
        }
    }
    if (!dueRef_.empty() && ports.contains(dueRef_)) {
        const bool due = ports[dueRef_].value("active", false);
        if (due && !due_ && !dueAnnounced_) {
            dueAnnounced_ = true;
            addEvent("Maintenance due", static_cast<int>(EventTimeline::Kind::Safe), static_cast<int>(ConsoleLevel::Warn));
        }
        due_ = due;
    }

    bool any = false;
    for (std::size_t i = 0; i < eventRefs_.size(); ++i) {
        const std::string& e = eventRefs_[i];
        if (!ports.contains(e)) {  // a port is sent when it changes or at the decimated rate
            any = any || (i < eventWas_.size() && eventWas_[i]);
            continue;
        }
        const bool on = ports[e].value("active", false);
        any = any || on;
        if (i < eventWas_.size() && on != static_cast<bool>(eventWas_[i])) {
            const QString block = toQ(e.substr(0, e.find('.')));
            if (on) addEvent("ALARM raised: " + block, static_cast<int>(EventTimeline::Kind::Alarm), static_cast<int>(ConsoleLevel::Alarm));
            else addEvent("Alarm cleared: " + block, static_cast<int>(EventTimeline::Kind::Good), static_cast<int>(ConsoleLevel::Good));
            eventWas_[i] = on ? 1 : 0;
        }
    }
    if (any && !alarmOn_) alarmStart_ = tr;
    if (!any && alarmOn_) alarmRegions_.push_back({alarmStart_, tr});
    alarmOn_ = any;
    auto regions = alarmRegions_;
    if (alarmOn_) regions.push_back({alarmStart_, tr});
    trend_->setRegions(regions);
    speed_->setRegions(regions);
    const QString safe = toQ(msg.value("safe", ""));
    if (safe != safe_) {
        if (safe.isEmpty()) addEvent("Safe state left", static_cast<int>(EventTimeline::Kind::Good), static_cast<int>(ConsoleLevel::Good));
        else addEvent("SAFE STATE: " + safe, static_cast<int>(EventTimeline::Kind::Safe), static_cast<int>(ConsoleLevel::Warn));
        safe_ = safe;
        if (safe_.isEmpty()) tSafety_->set("Normal", safetyConfig_, KpiTile::State::Good);
        else tSafety_->set("Safe state", safe_, KpiTile::State::Warn);
    }
    updateBanner();

    if (!msg.value("data", true)) return;  // a step without sensor data: no timing to show
    const double proc = msg.value("proc_us", 0.0);
    const double jitter = std::fabs(msg.value("interval_us", 0.0) - period_ * 1e6) / 1000.0;
    if (msg.value("step", 0) > 2) {
        maxProc_ = std::max(maxProc_, proc);
        maxJitter_ = std::max(maxJitter_, jitter);
    }
    const int misses = msg.value("misses", 0);
    tLoop_->set(QString("%1 µs").arg(proc, 0, 'f', 0),
                QString("max %1 µs of %2 ms · %3 misses").arg(maxProc_, 0, 'f', 0).arg(period_ * 1000, 0, 'f', 0).arg(misses),
                misses > 0 ? KpiTile::State::Warn : KpiTile::State::Good);
    tJitter_->set(QString("%1 ms").arg(jitter, 0, 'f', 2), QString("max %1 ms · step %2").arg(maxJitter_, 0, 'f', 2).arg(msg.value("step", 0)),
                  KpiTile::State::Normal);
}

void LivePage::onBoard(const json& msg) {
    const json& s = msg["status"];
    pins_->setStates(toQ(s.value("pins", "")));
    const bool tripped = s.value("watchdog_tripped", false);
    if (tripped && !watchdogTripped_) {
        addEvent("Board watchdog tripped", static_cast<int>(EventTimeline::Kind::Safe), static_cast<int>(ConsoleLevel::Warn));
    }
    watchdogTripped_ = tripped;
    if (watchdogTripped_) {
        tSafety_->set("Watchdog", "outputs held in their safe state", KpiTile::State::Warn);
        updateBanner();
    }
    if (s.contains("reaction_ms") && s["reaction_ms"].is_number()) {
        tReaction_->set(QString("%1 ms").arg(s["reaction_ms"].get<double>(), 0, 'f', 0),
                        QString("fault → GPIO%1 high (board clock)").arg(s.value("alarm_pin", 17)), KpiTile::State::Good);
    } else if (s.value("inject_pending", false)) {
        tReaction_->set("…", "fault injected, waiting for the alarm", KpiTile::State::Normal);
    }
}

void LivePage::onSummary(const json& s) {
    const json pu = s.value("processing_us", json());
    const json dv = s.value("abs_period_deviation_us", json());
    QString text = QString("Run ended: %1 steps in %2 s, %3, deadline misses %4")
                       .arg(s.value("steps", 0)).arg(s.value("duration_s", 0.0), 0, 'f', 1)
                       .arg(toQ(s.value("priority", ""))).arg(s.value("deadline_misses", 0));
    if (pu.is_object()) text += QString(", processing p99 %1 µs").arg(pu.value("p99", 0.0), 0, 'f', 0);
    if (dv.is_object()) text += QString(", timing deviation p99 %1 ms").arg(dv.value("p99", 0.0) / 1000.0, 0, 'f', 2);
    const json se = s.value("safe_events", json::array());
    if (se.is_array() && !se.empty()) text += QString(", safe-state events %1").arg(se.size());
    text += ". Outputs left in their safe state.";
    addEvent("Run ended", static_cast<int>(EventTimeline::Kind::Info), static_cast<int>(ConsoleLevel::Info));
    setPhase(text, Theme::muted());
    setRunning(false);
}

void LivePage::toggleRecording() {
    if (recFile_.isOpen()) {
        recFile_.close();
        recordBtn_->setText("● Record sensor");
        const QString path = recFile_.fileName();
        if (recSamples_ > 0) emit recordingSaved(path);
        return;
    }
    if (frameStride_ != 1 || frameRef_.empty()) {
        inform(this, "Record", "This pipeline does not stream a full-resolution sensor frame.");
        return;
    }
    const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("SignalLab/recordings");
    QDir().mkpath(dir);
    recFile_.setFileName(QDir(dir).filePath(QString("%1_%2.csv").arg(project_->name(), QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"))));
    if (!recFile_.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    QTextStream out(&recFile_);
    out << "# SignalLab recording of " << toQ(frameRef_) << ", fs=" << frameRate_ << "\n" << "accel_g\n";
    recSamples_ = 0;
    recordBtn_->setText("■ Stop recording");
}

}  // namespace studio
