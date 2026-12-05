// Story mode (maintainer tool): plays the codelab's chapters in Studio, at a human pace, on
// the real QNX target, and saves for the documentation and the video
//   - window pictures at the steps the codelab shows (<out>/<name>.png),
//   - events.jsonl: one line per step with its time since the start, a caption and the
//     rectangles of the widgets that step is about (window pixels), for zooms and highlights.
// signallab-studio --story all|target|m01|kill|qnx|p01|rule --story-out DIR

#include "story.h"

#include "datafeed.h"
#include "flowview.h"
#include "livepage.h"
#include "mainwindow.h"
#include "paramform.h"
#include "pipelinepage.h"
#include "plotwidget.h"
#include "project.h"
#include "qnxpage.h"
#include "startpage.h"
#include "targetpage.h"
#include "targetwizard.h"
#include "ui.h"
#include "widgets.h"

#include <nlohmann/json.hpp>

#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QTableWidget>
#include <QThread>
#include <QWindow>

#include <cstdio>
#include <functional>

namespace studio {

namespace {

using nlohmann::json;

class Story {
public:
    Story(MainWindow& w, const QString& out) : w_(w), out_(out) {
        QDir().mkpath(out_);
        log_.setFileName(QDir(out_).filePath("events.jsonl"));
        log_.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
        clock_.start();
    }

    void pump(int ms) {
        QElapsedTimer t;
        t.start();
        do {
            QApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(2);
        } while (t.elapsed() < ms);
    }

    bool waitFor(const std::function<bool()>& f, int ms, const char* what) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < ms) {
            if (f()) return true;
            pump(30);
        }
        const bool ok = f();
        if (!ok) std::printf("story: timed out waiting for %s\n", what);
        return ok;
    }

    // A step: caption for the video, rectangles of the widgets it is about.
    void step(const QString& name, const QString& caption, const std::vector<std::pair<QString, QWidget*>>& marks = {}) {
        json rects = json::object();
        const qreal dpr = w_.devicePixelRatioF();
        for (const auto& [label, wd] : marks) {
            if (!wd || !wd->isVisible()) continue;
            const QPoint p = wd->mapTo(&w_, QPoint(0, 0));
            rects[label.toStdString()] = {qRound(p.x() * dpr), qRound(p.y() * dpr), qRound(wd->width() * dpr),
                                          qRound(wd->height() * dpr)};
        }
        const QRect g = w_.frameGeometry();
        const QRect c = w_.geometry();
        const json line = {{"t", clock_.elapsed() / 1000.0},
                           {"name", name.toStdString()},
                           {"caption", caption.toStdString()},
                           {"window", {qRound(c.x() * dpr), qRound(c.y() * dpr), qRound(c.width() * dpr), qRound(c.height() * dpr)}},
                           {"frame", {qRound(g.x() * dpr), qRound(g.y() * dpr)}},
                           {"rects", rects}};
        log_.write(QByteArray::fromStdString(line.dump() + "\n"));
        log_.flush();
        std::printf("[%7.1f s] %s  %s\n", clock_.elapsed() / 1000.0, qPrintable(name), qPrintable(caption));
        std::fflush(stdout);
    }

    void shot(const QString& name) {
        pump(150);
        w_.grab().save(QDir(out_).filePath(name + ".png"));
    }

    void shotOf(QWidget* wd, const QString& name) {
        pump(150);
        wd->grab().save(QDir(out_).filePath(name + ".png"));
    }

    // The user's name out of the pictures (paths in the wizard): only on widgets that are thrown
    // away afterwards, since a line edit's text is its value.
    static void anonymize(QWidget* root) {
        const QString home = QDir::toNativeSeparators(QDir::homePath());
        const QString user = home.section('\\', -1);
        auto clean = [&](QString t) {
            t.replace(home, "C:\\Users\\you");
            t.replace(QDir::homePath(), "C:/Users/you");
            if (!user.isEmpty()) t.replace(user, "you");
            return t;
        };
        for (auto* l : root->findChildren<QLabel*>()) l->setText(clean(l->text()));
        for (auto* e : root->findChildren<QLineEdit*>()) e->setText(clean(e->text()));
        for (auto* t : root->findChildren<QPlainTextEdit*>()) t->setPlainText(clean(t->toPlainText()));
    }

    QPushButton* button(QWidget* root, const QString& text) {
        for (auto* b : root->findChildren<QPushButton*>()) {
            if (b->text() == text || b->text().startsWith(text)) return b;
        }
        return nullptr;
    }

    QWidget* plot(QWidget* root, const QString& titleStart) {
        for (auto* p : root->findChildren<PlotWidget*>()) {
            if (p->isVisible() && p->title().startsWith(titleStart)) return p;
        }
        return nullptr;
    }

    QGroupBox* box(QWidget* root, const QString& titleStart) {
        for (auto* g : root->findChildren<QGroupBox*>()) {
            if (g->title().startsWith(titleStart)) return g;
        }
        return nullptr;
    }

    QWidget* tile(const QString& caption) {
        for (KpiTile* t : w_.livePage()->tiles()) {
            if (t->caption().compare(caption, Qt::CaseInsensitive) == 0) return t;
        }
        return nullptr;
    }

    QLabel* banner() {
        for (auto* l : w_.livePage()->findChildren<QLabel*>()) {
            if (l->isVisible() && (l->text().contains("ALARM") || l->text().contains("SAFE STATE") || l->text().contains("NO ALARM")))
                return l;
        }
        return nullptr;
    }

    // --- pipeline editing as the codelab does it (the result of each step)
    json& pipe() { return pipe_; }
    void load() { pipe_ = w_.project()->pipeline(); }
    void commit(const QString& selectId) {
        w_.project()->setPipeline(pipe_);
        pump(300);
        w_.pipelinePage()->selectBlock(w_.pipelinePage()->rowOf(selectId));
        pump(500);
    }
    void addAfter(const std::string& after, const json& block) {
        auto& bl = pipe_["blocks"];
        for (std::size_t i = 0; i < bl.size(); ++i) {
            if (bl[i].value("id", "") == after) {
                bl.insert(bl.begin() + static_cast<long>(i) + 1, block);
                return;
            }
        }
        bl.push_back(block);
    }
    void setParam(const std::string& id, const std::string& key, const json& v) {
        for (auto& b : pipe_["blocks"]) {
            if (b.value("id", "") == id) b["params"][key] = v;
        }
    }

    QWidget* blockList() { return w_.pipelinePage()->findChild<QListWidget*>("blockList"); }
    QWidget* settings() { return w_.pipelinePage()->findChild<ParamForm*>(); }

    bool pipelineRun(bool fit) {
        bool done = false;
        auto c = QObject::connect(w_.pipelinePage(), &PipelinePage::runFinished, [&done] { done = true; });
        if (fit) w_.pipelinePage()->learnBaseline();
        else w_.pipelinePage()->runLocal();
        const bool ok = waitFor([&done] { return done; }, 120000, "the local run");
        QObject::disconnect(c);
        pump(500);
        return ok;
    }

    bool deploy(bool qnx) {
        w_.showPage(MainWindow::Live);
        pump(400);
        w_.livePage()->deployTo(!qnx);
        return waitFor([this] { return w_.livePage()->phaseText().startsWith("Running"); }, 120000, "the run to start");
    }

    void endRun() {
        if (w_.livePage()->running()) {
            w_.livePage()->stopRun();
            waitFor([this] { return !w_.livePage()->running(); }, 20000, "the run to stop");
        }
        pump(500);
    }

    MainWindow& w_;
    QString out_;
    QFile log_;
    QElapsedTimer clock_;
    json pipe_;
};

// ---- 00: the target
void chapterTarget(Story& s) {
    MainWindow& w = s.w_;
    w.showPage(MainWindow::Start);
    s.pump(1500);
    s.step("00_start", "SignalLab Studio after installation: examples, pages, the target's state",
           {{"browser", w.browserDock()}});
    s.shot("00_07_start");
    w.showPage(MainWindow::Target);
    s.pump(800);
    if (auto* b = s.button(w.targetPage(), "Check")) b->click();
    s.waitFor([&w] { return w.targetPage()->chain()->nodes().size() > 2 &&
                            w.targetPage()->chain()->nodes()[2].state == ChainView::State::Ok; }, 30000, "the target check");
    s.pump(1000);
    s.step("00_target", "The Target page: Windows PC, VirtualBox, QNX 8.0, the virtual board and the runtime",
           {{"chain", w.targetPage()->chain()}, {"create", s.button(w.targetPage(), "Create QNX target")}});
    s.shot("00_24_target_ready");
    // the wizard's checks (the wizard is not run: the target exists)
    auto* wiz = new TargetWizard(&w);
    wiz->setAttribute(Qt::WA_DeleteOnClose);
    wiz->show();
    s.pump(1500);
    // as for a first target: a free name, address and folder
    for (auto* e : wiz->findChildren<QLineEdit*>()) {
        if (e->text() == "signallab-qnx") {
            e->setText("signallab-qnx-2");
            emit e->editingFinished();
        } else if (e->text() == "192.168.56.10") {
            e->setText("192.168.56.12");
            emit e->editingFinished();
        }
    }
    s.pump(1500);
    for (auto* e : wiz->findChildren<QLineEdit*>()) {
        if (e->text().contains("qnx_vm")) {
            e->setText(e->text().replace("signallab-qnx", "signallab-qnx-2"));
            emit e->editingFinished();
        }
    }
    if (auto* again = s.button(wiz, "Check again")) again->click();
    s.pump(8000);  // the checks
    Story::anonymize(wiz);
    s.step("00_wizard", "Create QNX target checks the PC first: VirtualBox, the hypervisor, the QNX SDP, SSH",
           {{"wizard", wiz}});
    s.shotOf(wiz, "00_21_wizard_checks");
    wiz->close();
    s.pump(500);
}

// ---- 01: Before the Breakdown
void chapterM01(Story& s) {
    MainWindow& w = s.w_;
    PipelinePage* pp = w.pipelinePage();
    w.openExample("plant07_m01_start.slpipe.json");
    w.showPage(MainWindow::Pipeline);
    s.pump(1500);
    s.step("01_starter", "The starter: the recording, the envelope spectrum and the BPFO band energy",
           {{"list", s.blockList()}, {"flow", pp->flowView()}});
    s.shot("01_01_starter");

    s.load();
    s.addAfter("bpfo", {{"id", "warning"}, {"type", "detect.limit"}, {"inputs", {{"in", "bpfo.out"}}},
                        {"params", {{"feature", "band_225_245"}, {"factor", 2}, {"on_frames", 3}, {"off_frames", 6}}}});
    s.commit("warning");
    s.step("01_warning", "Early warning: 2 times the limit learned from healthy data, after 3 frames",
           {{"list", s.blockList()}, {"settings", s.settings()}});
    s.shot("01_02_warning");

    s.addAfter("warning", {{"id", "critical"}, {"type", "detect.limit"}, {"inputs", {{"in", "bpfo.out"}}},
                           {"params", {{"feature", "band_225_245"}, {"factor", 6}, {"on_frames", 3}, {"off_frames", 6}}}});
    s.commit("critical");
    s.step("01_critical", "Critical: 6 times the same limit", {{"list", s.blockList()}, {"settings", s.settings()}});
    s.shot("01_03_critical");

    s.addAfter("critical", {{"id", "crit_led"}, {"type", "output.gpio"}, {"inputs", {{"in", "critical.alarm"}}},
                            {"params", {{"pin", 17}, {"function", "critical LED (red)"}, {"safe_state", "on"}}}});
    s.addAfter("crit_led", {{"id", "buzzer"}, {"type", "output.gpio"}, {"inputs", {{"in", "critical.alarm"}}},
                            {"params", {{"pin", 27}, {"function", "buzzer"}}}});
    s.addAfter("buzzer", {{"id", "warn_led"}, {"type", "output.gpio"}, {"inputs", {{"in", "warning.alarm"}}},
                          {"params", {{"pin", 22}, {"function", "early warning LED (yellow)"}, {"safe_state", "on"}}}});
    s.addAfter("warn_led", {{"id", "drive"}, {"type", "output.pwm"}, {"inputs", {{"in", "critical.alarm"}}}});
    s.commit("crit_led");
    s.step("01_outputs", "Outputs on the virtual I/O board: LEDs, buzzer and the motor drive",
           {{"settings", s.settings()}, {"flow", pp->flowView()}});
    s.shot("01_04_crit_led");
    pp->showDataFlow();
    s.pump(500);
    s.shot("01_05_outputs");

    if (auto* frames = [&]() -> QSpinBox* {
            for (auto* sb : pp->findChildren<QSpinBox*>()) if (sb->suffix() == " frames") return sb;
            return nullptr;
        }()) frames->setValue(290);
    s.pipelineRun(true);
    s.pipelineRun(false);
    pp->showLastRun();
    s.pump(800);
    s.step("01_history", "History on Windows: the BPFO energy and its alarm intervals",
           {{"runrow", s.button(pp, "Learn baseline")}, {"plot", pp->findChild<PlotWidget*>()}});
    s.shot("01_06_run_windows");

    s.setParam("warning", "latch", true);
    s.setParam("critical", "latch", true);
    s.commit("warning");
    s.step("01_latch", "Latch: an alarm stays on until the operator acknowledges it", {{"settings", s.settings()}});
    s.shot("01_07_latch");
    s.pipelineRun(false);
    pp->showLastRun();
    s.pump(800);
    s.shot("01_08_run_latched");

    // live on QNX
    LivePage* lp = w.livePage();
    s.deploy(true);
    s.pump(4000);
    s.step("01_live", "Live on QNX 8.0: the recording replayed at its real rate, healthy bearing",
           {{"deploy", s.button(lp, "Deploy and run")}, {"trend", s.plot(lp, "Monitored")}, {"banner", s.banner()}});
    s.shot("01_09_live_healthy");
    s.waitFor([lp] { return lp->alarmActive(); }, 90000, "the early warning");
    s.pump(1500);
    s.step("01_warn", "Early damage: the early warning, yellow LED on", {{"banner", s.banner()}, {"trend", s.plot(lp, "Monitored")},
                                                                         {"pins", s.box(lp, "Virtual Industrial")}, {"health", s.tile("Health")}});
    s.shot("01_10_live_warning");
    s.pump(20500);  // the advanced damage starts 20.5 s after the early damage
    s.step("01_crit", "Advanced damage: critical alarm, red LED, buzzer, the drive slowed down",
           {{"banner", s.banner()}, {"trend", s.plot(lp, "Monitored")}, {"pins", s.box(lp, "Virtual Industrial")}});
    s.shot("01_11_live_critical");
    s.waitFor([lp] { return !lp->running(); }, 40000, "the end of the recording");
    s.pump(1000);
    s.step("01_end", "The recording ends, the run ends with it", {{"export", s.button(lp, "Export events")}});
    s.shot("01_12_live_ended");
}

// ---- 01.7: the watchdog
void chapterKill(Story& s) {
    MainWindow& w = s.w_;
    LivePage* lp = w.livePage();
    if (w.lastExample() != "plant07_m01_bearing.slpipe.json" && w.project()->name() != "plant07_m01_start") {
        w.openExample("plant07_m01_bearing.slpipe.json");
        s.pump(800);
    }
    s.deploy(true);
    s.pump(6000);
    s.step("01_kill_before", "The runtime is killed with SIGKILL", {{"kill", s.button(lp, "Kill runtime")}});
    lp->killRuntime();
    s.waitFor([lp] { return lp->watchdogTripped(); }, 15000, "the watchdog");
    s.pump(1500);
    s.step("01_kill", "The board's own watchdog puts the outputs into their safe state",
           {{"banner", s.banner()}, {"pins", s.box(lp, "Virtual Industrial")}, {"safety", s.tile("Safety")}});
    s.shot("01_13_kill");
    s.pump(1000);
}

// ---- the QNX page: threads, system log, the runtime as a service, the priority experiment
void chapterQnx(Story& s) {
    MainWindow& w = s.w_;
    LivePage* lp = w.livePage();
    QnxPage* qp = w.qnxPage();
    w.openExample("plant07_m01_bearing.slpipe.json");
    s.pump(800);
    s.deploy(true);
    s.pump(5000);
    w.showPage(MainWindow::Qnx);
    qp->refresh();
    s.waitFor([qp] { return qp->threads()->rowCount() > 2; }, 30000, "the threads");
    s.pump(2500);
    s.step("01_qnx", "On the target: the loop thread at SCHED_FIFO 20 (pidin), the system log (slog2), /dev/signallab",
           {{"threads", qp->threads()}, {"service", s.box(qp, "Runtime as a QNX service")}, {"log", s.box(qp, "System log")}});
    s.shot("01_14_qnx_page");
    s.endRun();
    w.showPage(MainWindow::Qnx);
    s.pump(800);
    s.step("01_priority_setup", "Priority under load: busy SCHED_FIFO 15 threads, the loop at 20 and at 10",
           {{"run", s.button(qp, "Run experiment")}});
    s.shot("01_15_priority_setup");
    qp->runExperiment();
    s.waitFor([qp] { return !qp->experimentRunning(); }, 240000, "the experiment");
    s.pump(1500);
    s.step("01_priority", "Above the load the loop keeps its deadlines; below it the board watchdog takes over",
           {{"run", s.button(qp, "Run experiment")}});
    s.shot("01_15_priority");
    Q_UNUSED(lp);
}

// ---- 02: The Silent Sensor
void chapterP01(Story& s, bool windowsToo) {
    MainWindow& w = s.w_;
    PipelinePage* pp = w.pipelinePage();
    LivePage* lp = w.livePage();
    w.openExample("plant07_p01_pump.slpipe.json");
    w.showPage(MainWindow::Pipeline);
    s.pump(1500);
    for (const auto& [id, name, cap] : std::vector<std::tuple<QString, QString, QString>>{
             {"pump", "02_01_pump", "UDP rows: eight channels with sequence numbers, a 1 s sensor timeout"},
             {"ae", "02_02_model", "A 1-D conv autoencoder from PyTorch, run by SignalLab's own ONNX interpreter"},
             {"advisory", "02_03_advisory", "Maintenance advisory: a limit learned on the model's score, 5 rows to confirm"}}) {
        pp->selectBlock(pp->rowOf(id));
        s.pump(800);
        s.step(name, cap, {{"list", s.blockList()}, {"settings", s.settings()}});
        s.shot(name);
    }
    DataFeed* feed = lp->dataFeed();
    s.deploy(true);
    s.pump(2000);
    s.step("02_waiting", "The runtime waits for the first row; the data feed plays the field device",
           {{"feed", feed}, {"deploy", s.button(lp, "Deploy and run")}});
    s.shot("02_04_waiting");
    feed->start();
    s.waitFor([lp] { return lp->framesReceived() > 30; }, 30000, "rows");
    s.step("02_feed", "Rows arrive over UDP at 10 times the recorded rate", {{"feed", feed}, {"trend", s.plot(lp, "")}});
    // the model's advisory (a short false one comes first, then the real one)
    s.waitFor([lp] { return lp->alarmActive(); }, 90000, "the first advisory");
    s.pump(700);
    s.step("02_false", "The model warns early once: a false alarm. That is why it only advises",
           {{"banner", s.banner()}, {"trend", s.plot(lp, "")}});
    s.shot("02_05b_false");
    s.waitFor([lp] { return !lp->alarmActive(); }, 15000, "the false advisory to clear");
    s.waitFor([lp] { return lp->alarmActive(); }, 30000, "the advisory");
    s.pump(2500);
    s.step("02_advisory", "The valve fault: maintenance advisory, yellow LED",
           {{"banner", s.banner()}, {"pins", s.box(lp, "Virtual Industrial")}, {"health", s.tile("Health")}});
    s.shot("02_05_advisory");
    feed->injectNan();
    s.waitFor([lp] { return lp->safeState().contains("bad data"); }, 10000, "bad data");
    s.pump(800);
    s.step("02_baddata", "One row with a NaN: the runtime's rule brings the safe state, not the model",
           {{"banner", s.banner()}, {"nan", s.button(feed, "Inject NaN")}, {"pins", s.box(lp, "Virtual Industrial")}});
    s.shot("02_06_baddata");
    lp->acknowledge();
    s.waitFor([lp] { return lp->safeState().isEmpty(); }, 10000, "acknowledge");
    s.pump(3000);
    feed->stop();
    s.waitFor([lp] { return lp->safeState().contains("sensor data stopped"); }, 10000, "the sensor timeout");
    s.pump(800);
    s.step("02_timeout", "The sender goes silent: after 1 s the safe state, sensor data stopped",
           {{"banner", s.banner()}, {"stop", s.button(feed, "Stop sending")}, {"safety", s.tile("Safety")}});
    s.shot("02_07_timeout");
    s.endRun();
    s.step("02_end", "The run's events can be exported as CSV", {{"export", s.button(lp, "Export events")}});
    s.shot("02_08_ended");
    if (!windowsToo) return;
    s.deploy(false);
    s.pump(1500);
    feed->start();
    s.waitFor([lp] { return lp->alarmActive(); }, 90000, "the advisory on Windows");
    s.waitFor([lp] { return !lp->alarmActive(); }, 15000, "the false advisory to clear on Windows");
    s.waitFor([lp] { return lp->alarmActive(); }, 30000, "the advisory on Windows");
    s.pump(2000);
    s.step("02_windows", "The same pipeline on the Windows simulator: the same decisions at the same rows",
           {{"banner", s.banner()}, {"target", s.button(lp, "Deploy and run")}});
    s.shot("02_09_windows");
    feed->stop();
    s.endRun();
}

// ---- 03: your own rule (the Formula block)
void chapterRule(Story& s) {
    MainWindow& w = s.w_;
    PipelinePage* pp = w.pipelinePage();
    LivePage* lp = w.livePage();
    w.openExample("plant07_p01_pump.slpipe.json");
    w.showPage(MainWindow::Pipeline);
    s.pump(1200);
    s.load();
    s.addAfter("pump", {{"id", "low_flow"}, {"type", "features.formula"}, {"inputs", {{"in", "pump.out"}}},
                        {"params", {{"expression", "[Volume Flow RateRMS] < 31"}}}});
    s.commit("low_flow");
    s.step("03_formula", "A Formula block: your own rule on the pump's channels, here a low flow",
           {{"list", s.blockList()}, {"settings", s.settings()}});
    s.shot("03_01_formula");
    // a misspelt name: the message says where and what the input has
    s.setParam("low_flow", "expression", "[Volume Flow Rate] < 31");
    s.commit("low_flow");
    s.step("03_error", "A misspelt name: the message says where, and which names the input has",
           {{"status", nullptr}, {"settings", s.settings()}});
    s.shot("03_02_formula_error");
    s.setParam("low_flow", "expression", "[Volume Flow RateRMS] < 31");
    s.addAfter("low_flow", {{"id", "rule"}, {"type", "detect.threshold"}, {"inputs", {{"in", "low_flow.value"}}},
                            {"params", {{"threshold", 0.5}, {"on_frames", 2}, {"latch", true}}}});
    s.addAfter("rule", {{"id", "rule_led"}, {"type", "output.gpio"}, {"inputs", {{"in", "rule.alarm"}}},
                        {"params", {{"pin", 24}, {"function", "low flow LED (blue)"}}}});
    s.commit("rule_led");
    s.step("03_outputs", "The rule latches an alarm and lights its own LED on GPIO24",
           {{"settings", s.settings()}, {"flow", pp->flowView()}});
    s.shot("03_03_rule_outputs");
    pp->showDataFlow();
    s.pump(400);
    s.shot("03_04_flow");
    DataFeed* feed = lp->dataFeed();
    s.deploy(true);
    s.pump(1500);
    feed->start();
    // the rule fires at row 631 (63 s at 10 rows/s), after the model's advisory
    s.waitFor([lp] { return lp->framesReceived() > 640; }, 120000, "the low flow");
    s.pump(1500);
    s.step("03_live", "Live on QNX: the low-flow rule fires in the valve fault, with no false alarm before it",
           {{"pins", s.box(lp, "Virtual Industrial")}, {"banner", s.banner()}});
    s.shot("03_05_rule_live");
    feed->stop();
    s.endRun();
}

}  // namespace

int runStory(MainWindow& w, const QString& chapter, const QString& outDir) {
    quietMode() = true;
    w.startPage()->refreshRecent();  // no recent projects of this user in the pictures
    // 2560 x 1440 pixels at the screen's scale: readable when the video is 1920 x 1080
    const qreal dpr = w.screen() ? w.screen()->devicePixelRatio() : 1.0;
    w.showNormal();
    const QRect avail = w.screen() ? w.screen()->availableGeometry() : QRect(0, 0, 2048, 1152);
    w.setGeometry(avail.x(), avail.y() + 40, qRound(2560 / dpr), qRound(1440 / dpr));
    QApplication::processEvents();
    Story s(w, outDir);
    s.pump(2000);
    const bool all = chapter == "all";
    if (all || chapter == "target") chapterTarget(s);
    if (all || chapter == "m01") chapterM01(s);
    if (all || chapter == "kill") chapterKill(s);
    if (all || chapter == "qnx") chapterQnx(s);
    if (all || chapter == "p01") chapterP01(s, true);
    if (chapter == "p01q") chapterP01(s, false);
    if (all || chapter == "rule") chapterRule(s);
    s.step("end", "");
    return 0;
}

}  // namespace studio
