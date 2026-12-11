// Automated UI self-test: drives Studio through its widgets the way a user would and checks
// the results. Run with `signallab-studio --selftest [--qnx]` (CTest: studio_selftest).
//
// Covered: every example; every setting of every block (extremes, each option, invalid
// text, restore); every input combo; adding and removing every catalogue block; moving and
// renaming blocks; local run and baseline learning; project save/load; workspace analysis;
// live run on the Windows simulator (and on QNX with --qnx): faults, alarm, recording,
// acknowledge, stop; target check; data-flow diagram; threshold suggestion; spectrogram;
// start page; workbench shell (toolstrip, navigation, shortcuts, browser, console); live tiles
// and event timeline; AI blocks in Python (shipped models, local run, training, Python = C++,
// and with --qnx Windows = QNX for the Python-trained models); Learner; real data (NASA IMS).

#include "selftest.h"
#include "accessibility.h"

#include "analysis.h"
#include "applog.h"
#include "batch.h"
#include "comparepage.h"
#include "preferences.h"
#include "console.h"
#include "datafeed.h"
#include "filterpage.h"
#include "importer.h"
#include "learner.h"
#include "learnerpage.h"
#include "flowview.h"
#include "linkview.h"
#include "livepage.h"
#include "mainwindow.h"
#include "paramform.h"
#include "pinspage.h"
#include "plotwidget.h"
#include "pipelinepage.h"
#include "pythonblocks.h"
#include "projectbrowser.h"
#include "shell.h"
#include "qnxpage.h"
#include "project.h"
#include "report.h"
#include "spectrogram.h"
#include "startpage.h"
#include "targetpage.h"
#include "tutorial.h"
#include "ui.h"
#include "widgets.h"
#include "workspacepage.h"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/build_info.hpp"
#include "signallab/sdk/params.hpp"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QMap>
#include <QMenu>
#include <QTimer>
#include <set>
#include <QDateTime>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QShortcut>
#include <QToolButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>
#include <QThread>
#include <QTreeWidget>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

namespace studio {

namespace {

struct Report {
    int pass = 0, fail = 0;
    void check(bool ok, const QString& what) {
        (ok ? pass : fail)++;
        std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.toUtf8().constData());
        std::fflush(stdout);
    }
};

void pump(int ms) {
    QElapsedTimer t;
    t.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    } while (t.elapsed() < ms);
}

bool waitFor(const std::function<bool()>& f, int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        if (f()) return true;
        pump(20);
    }
    return f();
}

QPushButton* button(QWidget* root, const QString& text) {
    for (auto* b : root->findChildren<QPushButton*>()) {
        if (b->text() == text) return b;
    }
    return nullptr;
}

// The Pipeline page's run button: "Run on Windows (simulated board)" or, for pipelines that read
// files, "Run on Windows".
QPushButton* runButton(QWidget* root) {
    for (auto* b : root->findChildren<QPushButton*>()) {
        if (b->text().startsWith("Run on Windows")) return b;
    }
    return nullptr;
}

// Pipeline with every parameter resolved (defaults filled in): two pipelines that differ
// only in whether a default value is written out compare equal.
nlohmann::json semantic(const nlohmann::json& pipeline) {
    nlohmann::json p = pipeline;
    const auto& reg = signallab::blocks::builtin_registry();
    for (auto& b : p["blocks"]) {
        const std::string type = b.value("type", "");
        if (!reg.has(type)) continue;
        try {
            b["params"] = signallab::sdk::resolve_params(b.value("id", ""), reg.info(type).params,
                                                         b.value("params", nlohmann::json::object()));
        } catch (const std::exception&) {
            // leave as is: an invalid pipeline then differs from the valid original
        }
    }
    return p;
}

QString statusText(PipelinePage* page) {
    // The validation label is the one starting with ✓ or ✗
    for (auto* l : page->findChildren<QLabel*>()) {
        const QString t = l->text();
        if (t.startsWith(QChar(0x2713)) || t.startsWith(QChar(0x2717))) return t;
    }
    return QString();
}

// Exercises every editor of the currently shown settings form.
void exerciseForm(Report& r, PipelinePage* page, Project* project, const QString& where) {
    auto* form = page->findChild<ParamForm*>();
    const nlohmann::json before = semantic(project->pipeline());
    // every change saved, as the user would with Save: the engine checks each value
    auto save = [page] {
        page->applyEdits();
        pump(15);
    };
    auto editors = [form] {
        std::vector<QWidget*> v;
        for (auto* w : form->findChildren<QWidget*>()) {
            if (qobject_cast<QAbstractSpinBox*>(w) || qobject_cast<QComboBox*>(w) || qobject_cast<QCheckBox*>(w) ||
                qobject_cast<QLineEdit*>(w)) {
                if (!qobject_cast<QAbstractSpinBox*>(w->parentWidget()) && !w->isHidden() && !w->signalsBlocked()) v.push_back(w);
            }
        }
        return v;
    };
    const std::size_t n = editors().size();
    for (std::size_t i = 0; i < n; ++i) {
        auto ed = editors();
        if (i >= ed.size()) {
            r.check(false, where + ": settings form lost editors after a change");
            return;
        }
        QWidget* w = ed[i];
        const QString name = w->toolTip().left(40);
        if (auto* d = qobject_cast<QDoubleSpinBox*>(w)) {
            const double orig = d->value();
            d->setValue(d->maximum());
            save();
            d = qobject_cast<QDoubleSpinBox*>(editors().at(i));
            d->setValue(d->minimum());
            save();
            d = qobject_cast<QDoubleSpinBox*>(editors().at(i));
            d->setValue(orig);
            save();
        } else if (auto* s = qobject_cast<QSpinBox*>(w)) {
            const int orig = s->value();
            for (int v : {s->maximum(), s->minimum(), (s->minimum() + s->maximum()) / 2, orig}) {
                s = qobject_cast<QSpinBox*>(editors().at(i));
                s->setValue(v);
                save();
            }
        } else if (auto* c = qobject_cast<QComboBox*>(w)) {
            const int orig = c->currentIndex();
            for (int k = 0; k < c->count(); ++k) {
                c = qobject_cast<QComboBox*>(editors().at(i));
                c->setCurrentIndex(k);
                save();
            }
            c = qobject_cast<QComboBox*>(editors().at(i));
            c->setCurrentIndex(orig);
            save();
        } else if (auto* b = qobject_cast<QCheckBox*>(w)) {
            b->toggle();
            save();
            b = qobject_cast<QCheckBox*>(editors().at(i));
            b->toggle();
            save();
        } else if (auto* e = qobject_cast<QLineEdit*>(w)) {
            const QString orig = e->text();
            e->setText(orig.contains(',') ? "1, 2, x" : "no_such_feature");
            emit e->editingFinished();
            save();
            e = qobject_cast<QLineEdit*>(editors().at(i));
            e->setText(orig);
            emit e->editingFinished();
            save();
        }
        (void)name;
    }
    r.check(semantic(project->pipeline()) == before, where + QString(": %1 settings changed and restored").arg(n));
}

}  // namespace

int runSelfTest(MainWindow& w, bool qnx) {
    quietMode() = true;
    w.startPage()->refreshRecent();  // built before quiet mode: drop this user's recent projects
    Report r;
    Project* project = w.project();
    PipelinePage* pipe = w.pipelinePage();
    w.show();
    w.showPage(MainWindow::Pipeline);
    pump(200);

    // ---- 1. Every example opens and validates
    const QDir ex(MainWindow::examplesDir());
    for (const auto& f : ex.entryList({"*.slpipe.json"}, QDir::Files, QDir::Name)) {
        const bool opened = w.openExample(f);
        pump(50);
        const QString problem = opened ? pipe->validate() : QString("not opened");
        if (opened && problem.contains("cannot open")) {
            // its recorded data is not on this PC (the installer brings only the Plant 07 demo data)
            std::printf("SKIP  example %s: its data is not on this PC (python/tools/get_ims_data.py, "
                        "get_project_data.py, or the installer's demo data)\n", f.toUtf8().constData());
            std::fflush(stdout);
            continue;
        }
        r.check(opened && problem.isEmpty(), "example " + f + " opens and is valid: " + statusText(pipe).left(80));
    }
    // An example as opened is unchanged: closing would not ask to save (verification F-032)
    r.check(!project->modified(), "an opened example is not marked as changed");
    // Every button of the Live page has a name of its own (screen readers; verification F-027)
    {
        QMap<QString, int> names;
        for (auto* b : w.livePage()->findChildren<QPushButton*>()) {
            const QString n = b->accessibleName().isEmpty() ? b->text() : b->accessibleName();
            if (!n.isEmpty()) ++names[n];
        }
        QStringList dup;
        for (auto it = names.begin(); it != names.end(); ++it) if (it.value() > 1) dup << it.key();
        r.check(dup.isEmpty(), "Live page buttons have distinct accessible names" + (dup.isEmpty() ? QString() : ": " + dup.join(", ")));
    }
    // ---- U26: order tracking on the simulated fan. The protective PWM halves the speed after
    // the injected imbalance: the 1x line moves in the waterfall and stays put in the order map.
    {
        w.openExample("fan_orders.slpipe.json");
        pump(50);
        bool done = false;
        auto c = QObject::connect(pipe, &PipelinePage::runFinished, [&] { done = true; });
        runButton(pipe)->click();
        const bool ran = waitFor([&] { return done; }, 60000);
        QObject::disconnect(c);
        bool orders = false, timeOrders = true;
        double rowOrders = 0, rowHz = 0, step = 0;
        const auto om = pipe->lastRunMap("orders.out", &orders, &rowOrders, &step);
        const auto wf = pipe->lastRunMap("spec.out", &timeOrders, &rowHz);
        auto peakRow = [](const std::vector<std::vector<float>>& m, double t0, double t1, double dt) {
            std::vector<double> sum;
            for (std::size_t c = 0; c < m.size(); ++c) {
                const double t = static_cast<double>(c + 1) * dt;
                if (t < t0 || t > t1) continue;
                sum.resize(m[c].size(), 0.0);
                for (std::size_t k = 0; k < m[c].size(); ++k) sum[k] += m[c][k];
            }
            std::size_t best = 1;
            for (std::size_t k = 1; k < sum.size(); ++k) if (sum[k] > sum[best]) best = k;
            return static_cast<double>(best);
        };
        const double o1 = peakRow(om, 4, 14, step) * rowOrders, o2 = peakRow(om, 25, 1e9, step) * rowOrders;
        const double f1 = peakRow(wf, 4, 14, step) * rowHz, f2 = peakRow(wf, 25, 1e9, step) * rowHz;
        r.check(ran && orders && !timeOrders && !om.empty() && std::fabs(o1 - 1) < 0.07 && std::fabs(o2 - 1) < 0.07 && f2 < 0.7 * f1,
                QString("fan_orders: order map keeps 1x at order %1 then %2 while the waterfall's line moves from %3 Hz to %4 Hz "
                        "(protective slow-down)").arg(o1, 0, 'f', 3).arg(o2, 0, 'f', 3).arg(f1, 0, 'f', 1).arg(f2, 0, 'f', 1));
        // the speed from the vibration alone against the plant's speed (3000 rpm x duty: 83.3 % and
        // the protective 40 %) and against the tachometer, which counts pulses and is quantised
        const auto est = pipe->lastRunSeries("speed.rpm"), tach = pipe->lastRunSeries("tach.rpm");
        double worstFast = 0, worstSlow = 0, tachSlow = 0;
        for (std::size_t i = 0; i < est.size() && i < tach.size(); ++i) {
            const double t = static_cast<double>(i + 1) * pipe->lastRunPeriod();
            if (t > 3 && t < 14) worstFast = std::max(worstFast, std::fabs(est[i] - 2499.0) / 2499.0);
            if (t > 22) {
                worstSlow = std::max(worstSlow, std::fabs(est[i] - 1200.0) / 1200.0);
                tachSlow = std::max(tachSlow, std::fabs(tach[i] - 1200.0) / 1200.0);
            }
        }
        r.check(!est.empty() && worstFast < 0.002 && worstSlow < 0.002,
                QString("fan_orders: speed from the vibration alone within %1 % of the plant at 2499 rpm and %2 % at 1200 rpm "
                        "(the tachometer: %3 %)").arg(worstFast * 100, 0, 'f', 2).arg(worstSlow * 100, 0, 'f', 2).arg(tachSlow * 100, 0, 'f', 2));
        r.check(pipe->showSignal("orders.out (order map)") && pipe->resultMapWidget() && pipe->resultMapWidget()->columns() > 10,
                "fan_orders: the order map is shown in Last run");
    }
    // ---- U30: editing on the data-flow diagram (connect, refuse, disconnect, remove, undo)
    {
        w.openExample("fan_live.slpipe.json");
        pump(60);
        const nlohmann::json before = project->pipeline();
        const auto& bl = before["blocks"];
        int target = -1, source = -1;
        std::string port;
        for (int i = 0; i < static_cast<int>(bl.size()) && target < 0; ++i) {
            if (!bl[i].contains("inputs")) continue;
            for (auto it = bl[i]["inputs"].begin(); it != bl[i]["inputs"].end(); ++it) {
                const std::string ref = it.value().get<std::string>();
                for (int j = 0; j < i; ++j) {
                    if (ref.rfind(bl[j].value("id", "") + ".", 0) == 0) target = i, source = j, port = it.key();
                }
                if (target >= 0) break;
            }
        }
        auto* flow = pipe->flowView();
        pipe->disconnectInput(target, QString::fromStdString(port));
        pump(60);
        const bool open = project->pipeline()["blocks"][target]["inputs"][port] == "" && !pipe->validate().isEmpty();
        const QString err = pipe->connectBlocks(source, target, 0);
        pump(60);
        const QString backwards = pipe->connectBlocks(target, source, 0);
        pump(60);
        const bool reconnected = err.isEmpty() && project->pipeline()["blocks"][target]["inputs"][port] == bl[target]["inputs"][port] &&
                                 pipe->validate().isEmpty() && flow->edgeCount() > 0;
        const int blocks = static_cast<int>(project->pipeline()["blocks"].size());
        emit flow->removeRequested(target);
        pump(60);
        const bool removed = static_cast<int>(project->pipeline()["blocks"].size()) == blocks - 1;
        project->undo();
        pump(60);
        const bool restored = project->pipeline()["blocks"].size() == bl.size();
        r.check(target >= 0 && open && backwards.contains("loop") && reconnected && removed && restored,
                QString("data-flow editing: %1.%2 disconnected and connected again by dragging, a loop refused (%3), "
                        "a block removed from the diagram and restored by undo")
                    .arg(QString::fromStdString(bl[std::max(target, 0)].value("id", ""))).arg(QString::fromStdString(port))
                    .arg(backwards.left(60)));

        // A block connected to the output of a block below it moves below that block (user trial:
        // an output added under "warning" could not take "critical.alarm").
        const nlohmann::json saved = project->pipeline();
        nlohmann::json p = saved;
        int at = -1;
        for (int i = 0; i < static_cast<int>(p["blocks"].size()); ++i) {
            if (p["blocks"][i].value("id", "") == "bands") at = i + 1;
        }
        p["blocks"].insert(p["blocks"].begin() + std::max(at, 0),
                           nlohmann::json{{"id", "late"}, {"type", "output.gpio"}, {"params", {{"pin", 22}}}, {"inputs", {{"in", ""}}}});
        project->setPipeline(p);
        pump(60);
        auto rowOf = [&](const std::string& id) {
            const auto& b = project->pipeline()["blocks"];
            for (int i = 0; i < static_cast<int>(b.size()); ++i) if (b[i].value("id", "") == id) return i;
            return -1;
        };
        const int lateBefore = rowOf("late"), alarmRow = rowOf("alarm");
        const QString lateErr = pipe->connectBlocks(alarmRow, lateBefore, 0);
        pump(60);
        const int lateAfter = rowOf("late");
        const QString lateValid = pipe->validate();
        const bool moved = lateErr.isEmpty() && lateBefore < alarmRow && lateAfter > rowOf("alarm") &&
                           project->pipeline()["blocks"][lateAfter]["inputs"]["in"] == "alarm.alarm" && lateValid.isEmpty();
        project->setPipeline(saved);
        pump(60);
        const bool back = semantic(project->pipeline()) == semantic(saved);
        r.check(at > 0 && moved && back,
                QString("connecting a later output: 'late' (row %1) took alarm.alarm (row %2) and moved to row %3; %4; restored %5")
                    .arg(lateBefore).arg(alarmRow).arg(lateAfter)
                    .arg(!lateErr.isEmpty() ? lateErr : lateValid.isEmpty() ? QString("valid") : lateValid.left(80)).arg(back));
    }

    // ---- Formula block: added from the catalogue, valid with a formula over the features, and a
    // misspelt name is reported with the names the input has
    {
        const nlohmann::json saved = project->pipeline();
        pipe->selectBlock(pipe->rowOf("stats"));
        pump(30);
        const int row = pipe->insertBlock("features.formula", nlohmann::json{{"expression", "rms * 2 + crest"}});
        pump(60);
        const bool wired = row >= 0 && project->pipeline()["blocks"][row]["inputs"]["in"] == "stats.out";
        const QString ok = pipe->validate();
        pipe->setBlockParams(row, nlohmann::json{{"expression", "rms * 2 + crets"}});
        pump(60);
        const QString err = pipe->validate();
        project->setPipeline(saved);
        pump(60);
        r.check(wired && ok.isEmpty() && err.contains("unknown name 'crets'") && err.contains("crest"),
                "formula block: added after 'stats', valid, a misspelt name reported: " + err.left(90));
    }

    // ---- Up/down never puts a block above a block it takes data from
    {
        const nlohmann::json saved = project->pipeline();
        auto* list = pipe->findChild<QListWidget*>();
        QPushButton* up = nullptr;
        for (auto* b : pipe->findChildren<QPushButton*>()) if (b->text() == QString::fromUtf8("\u25B2")) up = b;
        list->setCurrentRow(pipe->rowOf("spec"));  // takes hp.out, the block right above it
        pump(30);
        if (up) up->click();
        pump(60);
        const bool refused = up && semantic(project->pipeline()) == semantic(saved);
        r.check(refused, "up/down: a block is not moved above the block it takes data from");
    }

    // ---- Live page: the fan's fault scenarios only for a pipeline on the simulated fan, already
    // before a run (user trial: they showed for the bearing until Deploy)
    {
        auto fanBox = [&] {
            for (auto* g : w.livePage()->findChildren<QGroupBox*>()) {
                if (g->title().startsWith("Fault scenarios") || g->title().startsWith("Safety test")) return g->title();
            }
            return QString();
        };
        const QString fan = fanBox();
        const bool m01 = w.openExample("plant07_m01_bearing.slpipe.json");
        pump(60);
        const QString bearing = fanBox();
        w.openExample("fan_live.slpipe.json");
        pump(60);
        r.check(fan.startsWith("Fault scenarios") && m01 && bearing.startsWith("Safety test"),
                "Live page: fault scenarios for the fan, only the safety test for the bearing (" + bearing + ")");
    }

    // ---- U30: every control has an accessible name (screen readers)
    {
        pump(100);  // the names are given after the widgets are shown
        nameControls(&w);  // and for the pages not shown yet (as the next show would)
        const QStringList unnamed = unnamedControls(&w);
        for (int i = 0; i < std::min<int>(unnamed.size(), 40); ++i) std::printf("      unnamed: %s\n", qPrintable(unnamed[i]));
        r.check(unnamed.isEmpty(), QString("accessible names: %1 of %2 controls without a name").arg(unnamed.size()).arg(controlCount(&w)));
    }

    // ---- U28: a QNX trace read without the SDP: the loop's steps on the CPUs. The trace is a
    // capture of the development target, kept outside the public repository (QNX licence: no
    // published timing results): Documents\SignalLab\data\traces or SIGNALLAB_DATA.
    const QString kev = project->resolveDataFile("traces/qnx_loop.kev");
    if (!QFileInfo(kev).isAbsolute()) {
        std::printf("SKIP  timing trace from a .kev file (no traces/qnx_loop.kev in the data folders)\n");
    } else {
        QnxPage* qp = w.qnxPage();
        const bool ok = qp->loadTrace(kev);
        const auto& tr = qp->traceResult();
        bool sane = !tr.loop.steps.empty();
        for (const auto& st : tr.loop.steps) {
            sane = sane && st.latency > 0 && st.latency < 1e-3 && st.processing > st.latency && st.end - st.begin > 0.1 && st.cpu >= 0;
        }
        r.check(ok && tr.loop.found && tr.trace.cpus == 4 && tr.loop.steps.size() == 3 && tr.trace.threadName(tr.loop.pid, tr.loop.tid) == "rt-loop" && sane,
                "timing trace read from a .kev file: " + qp->traceSummary().left(150));
    }
    {
        const QString about = MainWindow::aboutText();
        r.check(about.contains(QString::fromStdString(signallab::build_info().version)) && about.contains(QT_VERSION_STR) &&
                    about.contains("LGPL-3.0") && about.contains("BSD-3-Clause") && about.contains("signallab.pipeline/1"),
                "About: Studio, Qt and pipeline-format versions and the licences");
    }

    // ---- 2. Every setting of every block (fan_live), restored afterwards
    w.openExample("fan_live.slpipe.json");
    pump(50);
    auto* list = pipe->findChild<QListWidget*>();
    for (int row = 0; row < list->count(); ++row) {
        list->setCurrentRow(row);
        pump(30);
        exerciseForm(r, pipe, project, "block " + list->item(row)->text().simplified());
    }
    r.check(pipe->validate().isEmpty(), "fan_live valid again after editing every setting");

    // ---- 2b. Settings are applied by Save (or by selecting another block), not at every change
    {
        const int hp = pipe->rowOf("hp");
        list->setCurrentRow(hp);
        pump(30);
        auto* form = pipe->findChild<ParamForm*>();
        QSpinBox* order = nullptr;
        for (auto* sb : form->findChildren<QSpinBox*>()) if (!order && sb->isVisibleTo(pipe)) order = sb;
        const nlohmann::json before = project->pipeline();
        const int was = order ? order->value() : 0;
        if (order) order->setValue(was == order->maximum() ? was - 1 : was + 1);
        pump(30);
        const bool held = project->pipeline() == before && pipe->hasUnsavedEdits();
        QPushButton* saveBtn = nullptr;
        for (auto* b : pipe->findChildren<QPushButton*>()) if (b->text() == "Save") saveBtn = b;
        if (saveBtn) saveBtn->click();
        pump(30);
        const bool saved = project->pipeline() != before && !pipe->hasUnsavedEdits();
        // an edit left unsaved is applied when another block is selected
        if (order) order->setValue(was);
        list->setCurrentRow(hp == 0 ? 1 : 0);
        pump(30);
        const bool onSelect = semantic(project->pipeline()) == semantic(before) && !pipe->hasUnsavedEdits();
        r.check(order && held && saveBtn && saved && onSelect,
                QString("settings: a change waits for Save (%1), Save applies it (%2), selecting another block applies it (%3)")
                    .arg(held).arg(saved).arg(onSelect));
    }

    // ---- 3. Input combos
    {
        const nlohmann::json before = project->pipeline();
        int combos = 0;
        // Every change commits the pipeline, and the page rebuilds its form through a queued
        // refresh; the old selectors are deleted later. Fixed waits decided which form the check
        // saw, so a slow debug build cycled one block's selector and "restored" another's
        // (verification F-002). Run the queued refresh and the deletions before each look.
        auto settle = [] {
            pump(15);
            for (int i = 0; i < 10; ++i) {
                QCoreApplication::sendPostedEvents();
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                QApplication::processEvents();
            }
        };
        for (int row = 0; row < list->count(); ++row) {
            list->setCurrentRow(row);
            settle();
            QGroupBox* inputsBox = nullptr;
            for (auto* g : pipe->findChildren<QGroupBox*>()) if (g->title() == "Inputs") inputsBox = g;
            if (!inputsBox) continue;
            // Only the selectors a user sees (an old one is hidden and signal-blocked until deleted).
            auto liveCombos = [&] {
                QList<QComboBox*> v;
                for (auto* c : inputsBox->findChildren<QComboBox*>()) {
                    if (!c->signalsBlocked() && !c->isHidden()) v.push_back(c);
                }
                return v;
            };
            const int n = static_cast<int>(liveCombos().size());
            for (int ci = 0; ci < n; ++ci) {
                auto cs = liveCombos();
                if (ci >= cs.size()) break;
                const QString orig = cs[ci]->currentData().toString();  // restored by value, not position
                const int count = cs[ci]->count();
                for (int k = 0; k < count; ++k) {
                    cs = liveCombos();
                    if (ci >= cs.size()) break;
                    cs[ci]->setCurrentIndex(k);
                    settle();
                }
                cs = liveCombos();
                if (ci < cs.size()) cs[ci]->setCurrentIndex(cs[ci]->findData(orig));
                settle();
                ++combos;
            }
        }
        r.check(project->pipeline() == before, QString("%1 input selectors cycled through every option and restored").arg(combos));
    }

    // ---- 4. Add and remove every catalogue block
    {
        auto* tree = pipe->findChild<QTreeWidget*>();
        auto* add = button(pipe, QString::fromUtf8("Add ▸"));
        auto* rm = button(pipe, "Remove");
        const int base = list->count();
        int added = 0, ok = 0;
        for (int c = 0; c < tree->topLevelItemCount(); ++c) {
            for (int k = 0; k < tree->topLevelItem(c)->childCount(); ++k) {
                list->setCurrentRow(list->count() - 1);
                tree->setCurrentItem(tree->topLevelItem(c)->child(k));
                add->click();
                pump(30);
                ++added;
                const bool grew = list->count() == base + 1;
                rm->click();
                pump(30);
                if (grew && list->count() == base) ++ok;
            }
        }
        r.check(added > 0 && ok == added, QString("added and removed %1/%2 catalogue blocks").arg(ok).arg(added));
        r.check(pipe->validate().isEmpty(), "pipeline still valid after add/remove");
    }

    // ---- 5. Move and rename
    {
        const nlohmann::json before = project->pipeline();
        list->setCurrentRow(3);
        pump(20);
        button(pipe, QString::fromUtf8("▼"))->click();
        pump(30);
        button(pipe, QString::fromUtf8("▲"))->click();
        pump(30);
        r.check(project->pipeline() == before, "move down + move up restores the order");

        list->setCurrentRow(2);  // hp
        pump(20);
        QLineEdit* id = nullptr;
        for (auto* e : pipe->findChildren<QLineEdit*>()) if (e->text() == "hp") id = e;
        r.check(id != nullptr, "block id field shows 'hp'");
        if (id) {
            id->setText("highpass");
            emit id->editingFinished();
            pump(40);
            const std::string dump = project->pipeline().dump();
            r.check(dump.find("\"highpass.out\"") != std::string::npos && dump.find("\"hp.out\"") == std::string::npos,
                    "rename updates every reference (hp.out -> highpass.out)");
            for (auto* e : pipe->findChildren<QLineEdit*>()) if (e->text() == "highpass") id = e;
            id->setText("bad.id");
            emit id->editingFinished();
            pump(40);
            r.check(project->pipeline().dump().find("bad.id") == std::string::npos, "invalid id 'bad.id' is refused");
            for (auto* e : pipe->findChildren<QLineEdit*>()) if (e->text() == "highpass" || e->text() == "bad.id") id = e;
            id->setText("hp");
            emit id->editingFinished();
            pump(40);
        }
        r.check(project->pipeline() == before, "pipeline identical after rename and rename back");
    }

    // ---- 6. Local run and baseline learning
    {
        bool done = false;
        auto c = QObject::connect(pipe, &PipelinePage::runFinished, [&] { done = true; });
        button(pipe, "Learn baseline")->click();
        r.check(waitFor([&] { return done; }, 30000), "learn baseline finishes");
        r.check(!project->learned().empty() && !project->needsFit(), "baseline learned for every fittable block");
        done = false;
        runButton(pipe)->click();
        r.check(waitFor([&] { return done; }, 60000), "local run finishes");
        r.check(statusText(pipe).contains("Last run") && statusText(pipe).contains("1 alarm"),
                "local run with injected imbalance raises one alarm: " + statusText(pipe).mid(statusText(pipe).indexOf("Last run")));
        QObject::disconnect(c);
    }

    // ---- 6b. Data-flow diagram and threshold suggestion (fan_monitor)
    {
        w.openExample("fan_monitor.slpipe.json");
        pump(80);
        const int blocks = static_cast<int>(project->pipeline()["blocks"].size());
        int wires = 0;
        for (const auto& b : project->pipeline()["blocks"]) wires += static_cast<int>(b.value("inputs", nlohmann::json::object()).size());
        FlowView* flow = pipe->flowView();
        r.check(flow->nodeCount() == blocks && flow->edgeCount() == wires && flow->columnCount() >= 5,
                QString("data flow: %1 blocks, %2 wires in %3 columns").arg(flow->nodeCount()).arg(flow->edgeCount()).arg(flow->columnCount()));

        int alarmRow = -1;
        for (int i = 0; i < blocks; ++i) if (project->pipeline()["blocks"][i].value("id", "") == "alarm") alarmRow = i;
        bool done = false;
        auto c = QObject::connect(pipe, &PipelinePage::runFinished, [&] { done = true; });
        runButton(pipe)->click();
        r.check(waitFor([&] { return done; }, 60000), "fan_monitor local run finishes");
        QObject::disconnect(c);
        list->setCurrentRow(alarmRow);
        pump(80);
        const double s = pipe->suggestedThreshold();
        // Healthy Mahalanobis scores are about sqrt(2) with spread; the example's threshold is 8.
        r.check(std::isfinite(s) && s > 1 && s < 20, QString("threshold suggested from the healthy part: %1").arg(s));
        auto* apply = button(pipe, "Apply suggestion");
        r.check(apply && apply->isVisible(), "'Apply suggestion' is shown for the threshold block");
        if (apply) apply->click();
        pump(80);
        const double now = project->pipeline()["blocks"][alarmRow].value("params", nlohmann::json::object()).value("threshold", 1.0);
        r.check(std::abs(now - s) < 1e-9, QString("applied: threshold is now %1").arg(now));
        list->setCurrentRow(0);  // not a threshold block: no suggestion
        pump(40);
        r.check(apply && !apply->isVisible() && std::isnan(pipe->suggestedThreshold()), "no suggestion for other blocks");
        w.openExample("fan_live.slpipe.json");
        pump(80);
    }

    // ---- 7. Project save and load
    {
        const QString path = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("selftest.slproj");
        const nlohmann::json pipeBefore = project->pipeline(), learnedBefore = project->learned();
        project->save(path);
        project->load(path);
        pump(50);
        r.check(project->pipeline() == pipeBefore && project->learned() == learnedBefore, "project save/load round trip");
    }

    // ---- 8. Workspace
    {
        const QString csv = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("selftest_rec.csv");
        QFile f(csv);
        f.open(QIODevice::WriteOnly | QIODevice::Text);
        QTextStream out(&f);
        out << "# test signal, fs=3200\ntime,accel\n";
        for (int i = 0; i < 3200 * 4; ++i) out << i / 3200.0 << "," << std::sin(2 * 3.14159265358979 * 41.7 * i / 3200.0) << "\n";
        f.close();
        w.showPage(MainWindow::Workspace);
        w.workspacePage()->openRecording(csv);
        pump(100);
        QString stats;
        for (auto* l : w.workspacePage()->findChildren<QLabel*>()) if (l->text().startsWith("Visible")) stats = l->text();
        r.check(stats.contains("dominant 41") || stats.contains("dominant 42"), "workspace finds the 41.7 Hz tone: " + stats.left(90));
        r.check(stats.contains("RMS 0.70"), "workspace RMS of a unit sine is 0.707");
        const Spectrogram* sg = w.workspacePage()->spectrogram();
        r.check(sg->columns() > 40 && sg->bins() == 257, QString("spectrogram: %1 time columns x %2 bins").arg(sg->columns()).arg(sg->bins()));
    }

    // ---- 9. Live run (Windows simulator, optionally QNX)
    for (bool onQnx : {false, true}) {
        if (onQnx && !qnx) continue;
        const QString where = onQnx ? "QNX" : "Windows simulator";
        LivePage* live = w.livePage();
        w.showPage(MainWindow::Live);
        live->deployTo(!onQnx);
        r.check(waitFor([&] { return live->framesReceived() > 5; }, onQnx ? 60000 : 30000),
                where + ": live frames arrive (" + live->phaseText().left(70) + ")");
        r.check(live->phaseText().startsWith("Running"), where + ": status shows the running pipeline: " + live->phaseText().left(60));
        r.check(live->link()->framesPerSecond() > 0 && !live->link()->stalled(),
                QString("%1: the connection view shows data flowing (%2 frames/s)").arg(where).arg(live->link()->framesPerSecond(), 0, 'f', 1));
        r.check(!live->alarmActive(), where + ": no alarm on the healthy fan");
        // Live tuning (U25): a threshold changes on the running target and stays in the project
        {
            QString thr;
            double before = 0;
            for (const auto& b : project->pipeline()["blocks"]) {
                if (b.value("type", "") == "detect.threshold" && thr.isEmpty()) {
                    thr = QString::fromStdString(b.value("id", ""));
                    before = b.value("params", nlohmann::json::object()).value("threshold", 1.0);
                }
            }
            if (!thr.isEmpty()) {
                live->tune(thr, "threshold", before + 1.25);
                const bool ok = waitFor([&] { return !live->lastTuneReply().isEmpty(); }, 10000) && live->lastTuneReply() == "ok";
                double kept = 0;
                for (const auto& b : project->pipeline()["blocks"]) {
                    if (QString::fromStdString(b.value("id", "")) == thr) kept = b["params"].value("threshold", 0.0);
                }
                live->tune(thr, "latch", 1);  // not tunable: refused with a reason
                const bool refused = waitFor([&] { return !live->lastTuneReply().isEmpty(); }, 10000) &&
                                     live->lastTuneReply().contains("cannot change while running");
                live->tune(thr, "threshold", before);
                waitFor([&] { return !live->lastTuneReply().isEmpty(); }, 10000);
                r.check(ok && std::fabs(kept - (before + 1.25)) < 1e-12 && refused,
                        where + QString(": %1.threshold tuned while running (%2 -> %3, kept in the project); a non-tunable one refused")
                                    .arg(thr).arg(before).arg(before + 1.25));
            }
        }
        bool saved = false;
        QString recPath;
        auto c = QObject::connect(live, &LivePage::recordingSaved, [&](const QString& p) { saved = true; recPath = p; });
        live->record(true);
        live->sendBoardCommand("imbalance 0.5");
        r.check(waitFor([&] { return live->alarmActive(); }, 10000), where + ": imbalance raises the alarm");
        pump(1500);
        {
            bool faultShown = false, alarmShown = false;
            const int n = live->timeline()->count();
            r.check(n >= 3, QString("%1: event timeline has %2 events, last: %3").arg(where).arg(n).arg(live->timeline()->last()));
            for (KpiTile* t : live->tiles()) {
                if (t->value() != QString::fromUtf8("–")) faultShown = true;
                if (t->state() == KpiTile::State::Alarm) alarmShown = true;
            }
            r.check(faultShown && alarmShown, where + ": KPI tiles show values and the alarm state");
        }
        live->record(false);
        r.check(waitFor([&] { return saved; }, 3000) && QFileInfo(recPath).size() > 1000, where + ": sensor recording saved");
        QObject::disconnect(c);
        live->sendBoardCommand("imbalance 0.05");
        pump(300);
        r.check(live->alarmActive(), where + ": latched alarm stays raised after repair");
        if (onQnx) {
            // The runtime as a QNX service: /dev/signallab, devctl, least privilege (docs/adr/009)
            QnxPage* qp = w.qnxPage();
            bool refreshed = false;
            auto rc = QObject::connect(qp, &QnxPage::refreshed, [&] { refreshed = true; });
            qp->refresh();
            waitFor([&] { return refreshed; }, 20000);
            QObject::disconnect(rc);
            const QString sv = qp->serviceText();
            r.check(sv.contains("state=alarm") && sv.contains("runtime uid     1000") && sv.contains("priority") && sv.contains("RNL"),
                    "QNX: /dev/signallab serves the run; the runtime runs as uid 1000 with only the priority ability: " +
                        sv.section('\n', 1, 1).left(80));
            pump(1500);  // the repaired fan's score falls below the threshold
            qp->acknowledgeViaDevctl();
            r.check(waitFor([&] { return !live->alarmActive(); }, 10000), "QNX: devctl(DCMD_SIGNALLAB_ACK) through signallab-ctl clears the latched alarm");
            // U28: QNX system profiler around the loop (tracelogger on the target)
            bool traced = false;
            auto tc = QObject::connect(qp, &QnxPage::traceFinished, [&] { traced = true; });
            qp->captureTrace();
            waitFor([&] { return traced; }, 60000);
            QObject::disconnect(tc);
            const auto& tr = qp->traceResult();
            int measured = 0;
            for (const auto& st : tr.loop.steps) measured += st.latency >= 0 && st.processing > 0 ? 1 : 0;
            r.check(traced && tr.error.isEmpty() && tr.loop.found && tr.loop.steps.size() >= 8 && measured >= 8,
                    "QNX: tracelogger capture of the live loop: " + qp->traceSummary().left(150));
        }
        live->stopRun();
        r.check(waitFor([&] { return !live->running(); }, 15000), where + ": stop ends the run: " + live->phaseText().left(90));
        pump(500);
    }

    // ---- 9c. Plant 07 / P-01 ("The Silent Sensor"): the Live page's data feed sends the rows of
    // SKAB valve1/1 over UDP; an injected NaN and then a silent sender each bring the safe state,
    // and the run's events export as CSV. Skipped without the SKAB data (get_project_data.py skab).
    for (bool onQnx : {false, true}) {
        if (onQnx && !qnx) continue;
        const QString where = onQnx ? "P-01 on QNX" : "P-01 on the Windows simulator";
        const bool opened = w.openExample("plant07_p01_pump.slpipe.json");
        pump(80);
        LivePage* live = w.livePage();
        DataFeed* feed = live->dataFeed();
        r.check(opened && feed->available(), where + ": the data feed is offered for a source.udp_rows pipeline");
        if (!opened || !QFileInfo::exists(feed->table())) {
            std::printf("SKIP  %s data feed (no SKAB data: python/tools/get_project_data.py skab)\n", where.toUtf8().constData());
            continue;
        }
        w.showPage(MainWindow::Live);
        r.check(!feed->start() && !feed->sending(), where + ": the data feed does not start without a run waiting for it");
        live->deployTo(!onQnx);
        // the runtime waits for the first row (start_timeout_s); the feed starts once it listens
        // (each result first, then its message: the message shows the state after the wait)
        bool ok = waitFor([&] { return live->phaseText().startsWith("Running"); }, onQnx ? 60000 : 30000);
        r.check(ok, where + ": the runtime is up and waits for data: " + live->phaseText().left(60));
        r.check(feed->start(), where + ": the data feed starts");
        ok = waitFor([&] { return live->framesReceived() > 20; }, 20000) && live->safeState().isEmpty();
        r.check(ok, QString("%1: rows arrive, outputs normal (%2 frames, %3 rows sent)").arg(where).arg(live->framesReceived()).arg(feed->rowsSent()));
        feed->injectNan();
        ok = waitFor([&] { return live->safeState().contains("bad data"); }, 5000);
        r.check(ok, where + ": an injected NaN brings the safe state: " + live->safeState());
        live->acknowledge();
        ok = waitFor([&] { return live->safeState().isEmpty(); }, 5000);
        r.check(ok, where + ": acknowledge leaves the safe state");
        feed->stop();
        ok = waitFor([&] { return live->safeState().contains("sensor data stopped"); }, 5000);
        r.check(ok, where + ": a silent sender brings the safe state: " + live->safeState());
        // started again, the feed begins at the first row of the table (user trial: it went on from
        // where it had stopped)
        const std::size_t stoppedAt = feed->nextRow();
        const bool again = feed->start();
        const std::size_t restartedAt = feed->nextRow();
        feed->stop();
        r.check(again && stoppedAt > 20 && restartedAt <= 5,
                QString("%1: Start feed again begins at row 1 (stopped at row %2, restarted at row %3)")
                    .arg(where).arg(stoppedAt).arg(restartedAt));
        const QString csv = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("selftest_events.csv");
        QStringList lines;
        if (live->exportEvents(csv)) {
            QFile ef(csv);
            if (ef.open(QIODevice::ReadOnly | QIODevice::Text)) lines = QString::fromUtf8(ef.readAll()).split('\n', Qt::SkipEmptyParts);
        }
        r.check(lines.size() == live->eventCount() + 1 && lines.value(0) == "t_s,time,kind,event" &&
                    lines.filter("INJECTED FAULT").size() == 1 && lines.filter("sensor data stopped").size() >= 1,
                QString("%1: %2 events exported as CSV").arg(where).arg(lines.size() - 1));
        live->stopRun();
        waitFor([&] { return !live->running(); }, 10000);
    }
    w.openExample("fan_live.slpipe.json");
    pump(80);

    // ---- 9d. Plant 07 / M-01 on QNX ("Before the Breakdown"): deploy copies the recording the
    // pipeline reads to the target (once; the same size is not copied again) and it plays there.
    if (qnx) {
        const bool opened = w.openExample("plant07_m01_bearing.slpipe.json");
        pump(80);
        const QString rec = project->resolveDataFile("ims_m01_scenario.csv");
        if (!opened || !QFileInfo::exists(rec)) {
            std::printf("SKIP  M-01 on QNX (no ims_m01_scenario.csv: python/tools/get_ims_data.py --scenario)\n");
        } else {
            LivePage* live = w.livePage();
            w.showPage(MainWindow::Live);
            live->deployTo(false);
            bool ok = waitFor([&] { return live->framesReceived() > 5; }, 120000);
            r.check(ok, "M-01 on QNX: the recording is copied and plays (" + live->phaseText().left(70) + ")");
            ok = live->safeState().isEmpty() && !live->alarmActive();
            r.check(ok, "M-01 on QNX: healthy start, no alarm, outputs normal");
            live->stopRun();
            waitFor([&] { return !live->running(); }, 10000);
        }
        w.openExample("fan_live.slpipe.json");
        pump(80);
    }

    // ---- 9b. Unreachable target (e.g. the VM is off): deploy must fail with a clear message
    // and the window must keep responding while ssh waits for its connect timeout.
    {
        auto* tp = w.findChild<TargetPage*>();
        LivePage* live = w.livePage();
        QLineEdit* host = nullptr;
        for (auto* e : tp->findChildren<QLineEdit*>()) if (e->text() == tp->settings().host) host = e;
        r.check(host != nullptr, "target address field found");
        if (host) {
            const QString saved = host->text();
            host->setText("192.0.2.1");  // TEST-NET-1: never routed (setText does not persist it)
            w.showPage(MainWindow::Live);
            live->deployTo(false);
            QElapsedTimer clock;
            clock.start();
            qint64 last = 0, worst = 0;
            const bool failed = waitFor([&] {
                worst = std::max(worst, clock.elapsed() - last);
                last = clock.elapsed();
                return !live->running();
            }, 40000);
            r.check(failed && live->phaseText().startsWith("Deploy failed"),
                    "unreachable target: deploy fails with a message: " + live->phaseText().left(90));
            r.check(worst < 1000, QString("unreachable target: window stays responsive (longest stall %1 ms)").arg(worst));
            host->setText(saved);
        }
    }

    // ---- 10. Target check (QNX only)
    if (qnx) {
        auto* tp = w.findChild<TargetPage*>();
        w.showPage(MainWindow::Target);
        // Deploy installs the local build, so the target must now report this build's version.
        const QString expected = "signallab-runtime " + QString::fromStdString(signallab::build_info().version);
        tp->check();
        QString programs;
        waitFor([&] {
            for (auto* l : tp->findChildren<QLabel*>()) if (l->text().startsWith("signallab-runtime")) programs = l->text();
            return programs.startsWith(expected);
        }, 20000);
        r.check(programs.startsWith(expected), "target page reports the deployed build (" + expected + "): " + programs);
    }


    // ---- 11. Filter design: response, errors, pipeline round trip, applied to the recording
    {
        auto* f = w.filterPage();
        w.showPage(MainWindow::Filters);
        FilterSpec lp;
        lp.kind = "lowpass";
        lp.order = 4;
        lp.f1 = 200;
        f->setSpec(lp);
        const auto& d1 = f->design();
        r.check(d1.error.empty() && d1.edges3dB.size() == 1 && std::fabs(d1.edges3dB[0] - 200) < 1.5,
                QString("Butterworth low-pass 200 Hz: -3 dB at %1 Hz").arg(d1.edges3dB.empty() ? -1 : d1.edges3dB[0]));
        FilterSpec bp;
        bp.kind = "bandpass";
        bp.f1 = 800;
        bp.f2 = 1500;
        f->setSpec(bp);
        const auto& d2 = f->design();
        r.check(d2.edges3dB.size() == 2 && std::fabs(d2.edges3dB[0] - 800) < 2 && std::fabs(d2.edges3dB[1] - 1500) < 2,
                "Butterworth band-pass 800-1500 Hz: -3 dB at both edges");
        FilterSpec fir;
        fir.type = "filter.fir";
        fir.kind = "lowpass";
        fir.taps = 63;
        fir.f1 = 300;
        f->setSpec(fir);
        r.check(std::fabs(f->design().latencyMs - 31.0 / 3200.0 * 1000.0) < 0.05,
                QString("FIR 63 taps: linear-phase delay %1 ms (expected 9.69)").arg(f->design().latencyMs, 0, 'f', 3));
        FilterSpec bad = lp;
        bad.f1 = 2000;  // above Nyquist at 3200 Hz
        f->setSpec(bad);
        r.check(!f->design().error.empty(), "cut-off above Nyquist is reported: " + QString::fromStdString(f->design().error).left(70));
        bool applied = false;
        for (auto* l : f->findChildren<QLabel*>()) applied = applied || l->text().startsWith("Recording:");
        r.check(applied, "filter is applied to the Workspace recording");

        w.openExample("fan_live.slpipe.json");
        pump(80);
        const nlohmann::json before = project->pipeline();
        pipe->selectBlock(0);  // after 'accel'
        pump(30);
        lp.f1 = 1000;
        f->setSpec(lp);
        const int row = f->addToPipeline();
        pump(80);
        const auto& nb = project->pipeline()["blocks"][row];
        r.check(row == 1 && nb.value("type", "") == "filter.butterworth" &&
                    nb["params"].value("cutoff_hz", 0.0) == 1000.0 && nb["inputs"].value("in", "") == "accel.out",
                "'Add to pipeline' inserts the designed filter after the selected block, wired to it");
        r.check(pipe->validate().isEmpty(), "pipeline still valid with the new filter");
        pipe->selectBlock(row);
        pump(40);
        lp.order = 6;
        f->setSpec(lp);
        r.check(f->updateSelected(), "'Update selected filter' accepts the selected filter block");
        pump(80);
        r.check(project->pipeline()["blocks"][row]["params"].value("order", 0) == 6, "the filter block now has order 6");
        f->setSpec(FilterSpec{});
        r.check(f->loadSelected() && f->spec().order == 6 && f->spec().f1 == 1000.0, "'Edit selected filter' loads it back");
        project->setPipeline(before);
        pump(80);
    }

    // ---- 12. Pins: conflicts and safe states through the table
    {
        w.openExample("fan_monitor.slpipe.json");
        pump(80);
        auto* pins = w.pinsPage();
        w.showPage(MainWindow::Pins);
        pins->refresh();
        pump(50);
        QTableWidget* t = pins->table();
        r.check(t->rowCount() == 7 && pins->conflicts().isEmpty(),
                QString("fan_monitor uses 7 pins without conflicts (%1 rows)").arg(t->rowCount()));
        {
            int unnamed = 0;  // screen readers name a cell by its text or its accessible text (V10.1)
            for (int i = 0; i < t->rowCount(); ++i) {
                for (int c = 0; c < t->columnCount(); ++c) {
                    const QTableWidgetItem* it = t->item(i, c);
                    if (!it || (it->text().isEmpty() && it->data(Qt::AccessibleTextRole).toString().isEmpty())) ++unnamed;
                }
            }
            r.check(unnamed == 0, QString("every cell of the pin table has a name (%1 without)").arg(unnamed));
        }
        auto rowOf = [&](const QString& block) {
            for (int i = 0; i < t->rowCount(); ++i) if (t->item(i, 2) && t->item(i, 2)->text() == block) return i;
            return -1;
        };
        const nlohmann::json before = project->pipeline();
        const int buzzer = rowOf("buzzer");
        auto* combo = buzzer >= 0 ? qobject_cast<QComboBox*>(t->cellWidget(buzzer, 0)) : nullptr;
        r.check(combo != nullptr, "the buzzer's GPIO can be chosen in the table");
        if (combo) {
            combo->setCurrentIndex(combo->findData(17));
            pump(120);
            r.check(!pins->conflicts().isEmpty() && pins->conflicts().first().contains("GPIO17"),
                    "putting the buzzer on GPIO17 shows a conflict: " + (pins->conflicts().isEmpty() ? QString() : pins->conflicts().first()));
            r.check(pipe->validate().contains("GPIO17 is used twice"), "the engine refuses the conflicting pipeline");
            auto* c2 = qobject_cast<QComboBox*>(t->cellWidget(rowOf("buzzer"), 0));
            c2->setCurrentIndex(c2->findData(27));
            pump(120);
            r.check(pins->conflicts().isEmpty() && pipe->validate().isEmpty(), "moving it back to GPIO27 clears the conflict");
        }
        const int led = rowOf("led");
        auto* safe = led >= 0 ? qobject_cast<QComboBox*>(t->cellWidget(led, 5)) : nullptr;
        if (safe) {
            safe->setCurrentIndex(0);  // off = the default: removed from the file
            pump(120);
            bool has = false;
            for (const auto& b : project->pipeline()["blocks"]) {
                if (b.value("id", "") == "led") has = b.value("params", nlohmann::json::object()).contains("safe_state");
            }
            r.check(!has, "LED safe state 'off' is the default and not written to the file");
        }
        project->setPipeline(before);
        pump(80);
    }

    // ---- 13. Predictive maintenance live: RUL, maintenance due, sensor stall -> safe state, ack
    for (bool onQnx : {false, true}) {
        if (onQnx && !qnx) continue;
        const QString where = onQnx ? "QNX" : "Windows simulator";
        LivePage* live = w.livePage();
        w.openExample("fan_monitor.slpipe.json");
        pump(80);
        w.showPage(MainWindow::Live);
        live->deployTo(!onQnx);
        r.check(waitFor([&] { return live->framesReceived() > 5; }, onQnx ? 60000 : 30000),
                where + ": fan_monitor runs (" + live->phaseText().left(60) + ")");
        r.check(!live->alarmActive() && live->rulSeconds() >= 3600 && live->safeState().isEmpty(),
                where + QString(": healthy fan: no alarm, no end of life in sight (RUL %1 s)").arg(live->rulSeconds()));
        live->sendBoardCommand("wear_rate 0.01");
        live->sendBoardCommand("wear_growth 0.05");
        const bool finite = waitFor([&] { return live->rulSeconds() >= 0 && live->rulSeconds() < 3600; }, 40000);
        r.check(finite, where + QString(": bearing wear gives a finite RUL (%1 s)").arg(live->rulSeconds(), 0, 'f', 1));
        r.check(waitFor([&] { return live->alarmActive(); }, 30000), where + ": the Mahalanobis detector raises the alarm");
        r.check(waitFor([&] { return live->maintenanceDue(); }, 40000), where + ": maintenance becomes due before failure");
        live->sendBoardCommand("sensor_stall 2");
        const bool safe = waitFor([&] { return live->safeState().contains("sensor"); }, 4000);
        r.check(safe, where + ": sensor stall puts the outputs in their safe state: " + live->safeState());
        pump(2500);
        live->sendBoardCommand("reset");
        // As an operator does: acknowledge, and again while the sensor is still silent (an
        // acknowledge during the stall is rightly followed by another sensor timeout; on the VM a
        // board command can reach the board a second or two late).
        QElapsedTimer ackClock;
        int acks = 0;
        const bool left = waitFor([&] {
            if (live->safeState().isEmpty()) return true;
            if (acks == 0 || ackClock.elapsed() > 1000) {
                live->acknowledge();
                ackClock.start();
                ++acks;
            }
            return false;
        }, 8000);
        r.check(left, where + QString(": acknowledge leaves the safe state once data flows (%1 acknowledge(s))").arg(acks));
        r.check(waitFor([&] { return !live->maintenanceDue() && live->rulSeconds() >= 3600; }, 10000),
                where + ": after the repair the RUL trend is cleared and maintenance is no longer due");
        live->acknowledge();  // the alarm may have latched again before the repaired data arrived
        r.check(waitFor([&] { return !live->alarmActive(); }, 5000), where + ": no alarm on the repaired fan");
        if (onQnx) {
            live->killRuntime();
            r.check(waitFor([&] { return live->watchdogTripped(); }, 8000),
                    "QNX: after SIGKILL of the runtime the board watchdog applies the safe outputs on its own");
            r.check(waitFor([&] { return !live->running(); }, 5000), "QNX: the page shows the run as ended");
        } else {
            live->stopRun();
            r.check(waitFor([&] { return !live->running(); }, 15000), where + ": stop ends the run");
        }
        pump(500);
    }

    // ---- 14. Compare Windows and QNX
    {
        auto* c = w.comparePage();
        w.showPage(MainWindow::Compare);
        c->run(qnx);
        r.check(waitFor([&] { return !c->running(); }, 240000), "comparison finishes");
        pump(100);
        const auto& res = c->result();
        r.check(res.error.isEmpty() && res.win.steps > 100, QString("Windows run traced %1 steps").arg(res.win.steps));
        if (qnx) {
            bool allAgree = res.qnxError.isEmpty() && !res.diffs.empty();
            double worst = 0;
            for (const auto& d : res.diffs) {
                const double rel = d.scale > 0 ? d.maxAbs / d.scale : 0;
                worst = std::max(worst, rel);
                allAgree = allAgree && !d.missing && rel <= 1e-9;
            }
            r.check(allAgree, QString("QNX and Windows agree on all %1 outputs (worst %2 of range) %3")
                                  .arg(res.diffs.size()).arg(worst, 0, 'g', 3).arg(res.qnxError));
            r.check(c->statusText().startsWith("Windows and QNX agree"), "status: " + c->statusText().left(80));
            r.check(c->bannerText().startsWith("WINDOWS = QNX"), "verdict banner: " + c->bannerText().left(60));
        }
    }

    // ---- 15. QNX page: priority experiment, threads, system log (QNX only)
    if (qnx) {
        auto* q = w.qnxPage();
        w.openExample("fan_monitor.slpipe.json");
        pump(80);
        w.showPage(MainWindow::Qnx);
        q->runExperiment();
        r.check(waitFor([&] { return !q->experimentRunning(); }, 240000), "priority experiment finishes");
        pump(100);  // the result is stored by the (queued) finished signal
        const auto& exp = q->experiment();
        r.check(exp.error.isEmpty() && exp.runs.size() == 2, "both runs completed: " + exp.error);
        if (exp.runs.size() == 2) {
            const auto& hi = exp.runs[0];
            const auto& lo = exp.runs[1];
            r.check(hi.error.isEmpty() && hi.reactionMs >= 0 && hi.reactionMs < 1000 && hi.misses == 0,
                    QString("above the load: alarm in %1 ms, %2 deadline misses").arg(hi.reactionMs, 0, 'f', 0).arg(hi.misses));
            r.check(lo.error.isEmpty() && lo.maxGapMs > 5000 && lo.watchdogTrips > 0,
                    QString("below the load: no CPU for %1 s, board watchdog tripped %2 time(s)")
                        .arg(lo.maxGapMs / 1000.0, 0, 'f', 1).arg(lo.watchdogTrips));
        }
        bool refreshed = false;
        auto c = QObject::connect(q, &QnxPage::refreshed, [&] { refreshed = true; });
        q->refresh();
        r.check(waitFor([&] { return refreshed; }, 20000), "threads and log refresh");
        QObject::disconnect(c);
        bool resmgr = false;
        for (int i = 0; i < q->threads()->rowCount(); ++i) {
            resmgr = resmgr || (q->threads()->item(i, 1) && q->threads()->item(i, 1)->text() == "resmgr" &&
                                q->threads()->item(i, 3)->text() == "30" && q->threads()->item(i, 2)->text() == "FIFO");
        }
        r.check(resmgr, "pidin shows the virtual board's resmgr thread at FIFO 30");
        r.check(q->logText().contains("alarm.alarm raised") && q->logText().contains("imbalance 0.5"),
                "slog2 has the injected fault and the alarm");
    }

    // ---- 16. Start page
    {
        StartPage* start = w.startPage();
        w.showPage(MainWindow::Start);
        pump(50);
        bool noRecent = false;
        for (auto* l : start->findChildren<QLabel*>()) noRecent = noRecent || l->text().startsWith("No saved projects");
        r.check(noRecent, "start page: no recent projects in test mode");
        QPushButton* example = nullptr;
        QPushButton* compare = nullptr;
        for (auto* b : start->findChildren<QPushButton*>()) {
            if (b->text().startsWith("fan_basic\n")) example = b;
            if (b->text().startsWith("Compare\n")) compare = b;
        }
        r.check(example && compare && button(start, "Run on QNX 8.0") && button(start, "Open project…"),
                "start page: examples, shortcuts, demo and open buttons");
        if (example) example->click();
        pump(80);
        r.check(w.currentPage() == MainWindow::Pipeline && project->pipeline().dump().find("csv") != std::string::npos,
                "start page: an example card opens the example in the pipeline editor");
        w.showPage(MainWindow::Start);
        if (compare) compare->click();
        pump(40);
        r.check(w.currentPage() == MainWindow::Compare, "start page: shortcut opens its page");
    }

    // ---- 18. AI blocks written in Python
    {
        int shipped = 0;
        QString iforest, classifier;
        for (const auto& f : python::blockFiles()) {
            if (f.example && f.block.is_object() && f.model.is_object()) ++shipped;
            if (f.name == "isolation_forest.slblock.py") iforest = f.path;
            if (f.name == "fault_classifier.slblock.py") classifier = f.path;
        }
        r.check(shipped >= 4, QString("%1 example Python blocks ship with their settings and a trained model").arg(shipped));
        w.openExample("fan_monitor.slpipe.json");
        pump(80);
        w.showPage(MainWindow::Pipeline);
        pipe->selectBlock(pipe->rowOf("features"));
        pump(30);
        const int rowIf = pipe->addPythonBlock(iforest);
        pump(80);
        pipe->selectBlock(rowIf);
        pump(30);
        const int rowCl = pipe->addPythonBlock(classifier);
        pump(80);
        const auto& bl = project->pipeline()["blocks"];
        const std::string idIf = rowIf >= 0 ? bl[rowIf].value("id", "") : "", idCl = rowCl >= 0 ? bl[rowCl].value("id", "") : "";
        r.check(idIf == "isolation_forest" && idCl == "fault_classifier" && project->learned().contains(idIf) &&
                    project->learned().contains(idCl),
                "Python blocks added after 'features' with their trained models");
        pipe->selectBlock(rowCl);
        pump(40);
        r.check(pipe->pythonStatus().contains("Python = C++"), "the block shows its model and the Python = C++ check: " +
                                                                   pipe->pythonStatus().left(80));
        r.check(pipe->validate().isEmpty(), "pipeline with the AI blocks is valid: " + statusText(pipe).left(60));

        bool done = false;
        auto c = QObject::connect(pipe, &PipelinePage::runFinished, [&] { done = true; });
        runButton(pipe)->click();
        r.check(waitFor([&] { return done; }, 60000), "local run with the AI blocks finishes");
        QObject::disconnect(c);
        const auto score = pipe->lastRunSeries("isolation_forest.value");
        const auto cls = pipe->lastRunSeries("fault_classifier.value");
        const double period = pipe->lastRunPeriod();
        double before = 0, after = 0;
        int nb = 0, na = 0, healthy = 0, imbalance = 0;
        for (std::size_t i = 0; i < score.size() && i < cls.size(); ++i) {
            const double t = static_cast<double>(i + 1) * period;
            if (t > 3 && t < 14) {
                before += score[i];
                ++nb;
                healthy += cls[i] == 0 ? 1 : 0;
            } else if (t > 18) {
                after += score[i];
                ++na;
                imbalance += cls[i] == 1 ? 1 : 0;
            }
        }
        before /= std::max(nb, 1);
        after /= std::max(na, 1);
        r.check(nb > 10 && na > 10 && after > before + 0.05,
                QString("Isolation Forest score rises with the imbalance: %1 -> %2").arg(before, 0, 'f', 3).arg(after, 0, 'f', 3));
        r.check(healthy >= nb * 9 / 10 && imbalance >= na * 9 / 10,
                QString("classifier: healthy %1/%2 before, imbalance %3/%4 after the fault").arg(healthy).arg(nb).arg(imbalance).arg(na));

        const python::Check pc = python::check();
        if (pc.ok) {
            QString message;
            bool trained = false, ok = false;
            auto t = QObject::connect(pipe, &PipelinePage::trainingFinished, [&](bool good, const QString& m) {
                trained = true;
                ok = good;
                message = m;
            });
            pipe->trainPython(rowCl);
            const bool finished = waitFor([&] { return trained; }, 240000);
            r.check(finished && ok, QString("retraining the classifier in Python (%1): %2")
                                        .arg(finished ? "finished" : "no result").arg(message.isEmpty() ? pipe->pythonStatus() : message).left(160));
            QObject::disconnect(t);
            const auto model = project->learned().value(idCl, nlohmann::json());
            r.check(model.is_object() && model["trained"]["check"].value("ok", false),
                    "the retrained model matches Python in the C++ engine");
        } else {
            std::printf("SKIP  training (%s)\n", pc.text.toUtf8().constData());
        }

        if (qnx) {
            auto* cp = w.comparePage();
            w.showPage(MainWindow::Compare);
            cp->run(true);
            r.check(waitFor([&] { return !cp->running(); }, 300000), "comparison with the AI blocks finishes");
            pump(100);  // the result is stored by the (queued) finished signal
            int aiOutputs = 0, aiAgree = 0;
            for (const auto& d : cp->result().diffs) {
                if (d.ref.rfind("isolation_forest.", 0) != 0 && d.ref.rfind("fault_classifier.", 0) != 0) continue;
                ++aiOutputs;
                if (!d.missing && d.values > 0 && d.maxAbs <= 1e-9 * std::max(1.0, d.scale)) ++aiAgree;
            }
            r.check(aiOutputs >= 4 && aiAgree == aiOutputs,
                    QString("QNX runs the Python-trained models: %1 of %2 AI outputs agree with Windows").arg(aiAgree).arg(aiOutputs));
        }
        w.openExample("fan_live.slpipe.json");
        pump(50);
    }

    // ---- 19. Learner and real data
    {
        const python::Check pc = python::check();
        LearnerPage* lp = w.learnerPage();
        if (!pc.ok) {
            std::printf("SKIP  Learner (%s)\n", pc.text.toUtf8().constData());
        } else {
            w.openExample("fan_monitor.slpipe.json");
            pump(80);
            w.showPage(MainWindow::Learner);
            pump(50);
            lp->usePreset(0);
            lp->setFeatureSource("features.out");
            lp->setFramesPerSegment(60);
            lp->selectModels({"fault_classifier.slblock.py", "isolation_forest.slblock.py", "pca_monitor.slblock.py"});
            lp->run();
            const bool learned = waitFor([&] { return !lp->running(); }, 300000);
            r.check(learned && lp->results().size() == 3,
                    QString("Learner compares %1 AI blocks on %2 frames (features %3): %4")
                        .arg(lp->results().size()).arg(lp->data().frames.X.size()).arg(lp->featureSource(), lp->statusText().left(160)));
            for (const auto& res : lp->results()) {
                int total = 0;
                for (const auto& row : res.confusion) for (int v : row) total += v;
                const bool good = res.ok && total == res.testFrames && res.maxDiff <= 1e-9 &&
                                  res.accuracy >= 0.9 && (res.task == "classify" || res.auc >= 0.9);
                r.check(good, "Learner: " + learner::summary(res).left(150));
            }
            r.check(lp->data().ranking.size() == lp->data().frames.names.size() && !lp->data().ranking.empty(),
                    QString("feature ranking, best: %1").arg(lp->data().ranking.empty() ? QString() : QString::fromStdString(lp->data().ranking[0].first)));
            const int row = lp->useSelectedInPipeline();
            pump(80);
            r.check(row >= 0 && project->learned().contains(project->pipeline()["blocks"][row].value("id", "")),
                    "Use in pipeline adds the AI block with the model trained in the Learner");

            // U30 model search: variants of the settings, a time limit some of them break
            std::vector<double> us;
            for (const auto& res : lp->results()) us.push_back(res.usPerFrame);
            std::sort(us.begin(), us.end());
            const double limit = std::max(1.0, std::ceil(us[us.size() / 2]));
            lp->search(limit, 0);
            const bool searched = waitFor([&] { return !lp->running(); }, 900000);
            int outside = 0, variantsTried = 0;
            for (const auto& res : lp->results()) {
                outside += res.ok && !res.fits ? 1 : 0;
                variantsTried += res.params.empty() ? 0 : 1;
            }
            const int b = lp->bestResult();
            const bool bestOk = b >= 0 && lp->results()[static_cast<std::size_t>(b)].fits &&
                                lp->results()[static_cast<std::size_t>(b)].usPerFrame <= limit;
            r.check(searched && lp->results().size() > 3 && variantsTried > 0 && outside > 0 && bestOk,
                    QString("model search: %1 results (%2 variants of the settings), %3 over %4 µs/frame; best within the limit: %5")
                        .arg(lp->results().size()).arg(variantsTried).arg(outside).arg(limit)
                        .arg(b >= 0 ? learner::summary(lp->results()[static_cast<std::size_t>(b)]).left(90) : QString("none")));
            const int row2 = lp->useSelectedInPipeline();
            pump(80);
            const auto& added = project->pipeline()["blocks"][std::max(row2, 0)];
            r.check(row2 >= 0 && b >= 0 &&
                        added["params"]["python"].value("params", nlohmann::json::object()) == lp->results()[static_cast<std::size_t>(b)].params,
                    "model search: Use in pipeline keeps the settings the model was trained with");
        }

        // NASA IMS test 2 (python/tools/get_ims_data.py): the alarm must come well before the failure.
        const QString ims = project->resolveDataFile("ims_test2_bearing1.csv");
        if (!QFileInfo(ims).isAbsolute()) {
            std::printf("SKIP  real data (run python/tools/get_ims_data.py)\n");
        } else {
            w.openExample("ims_bearing.slpipe.json");
            pump(80);
            w.showPage(MainWindow::Pipeline);
            r.check(pipe->validate().isEmpty(), "IMS pipeline is valid: " + statusText(pipe).left(70));
            bool done = false;
            auto c = QObject::connect(pipe, &PipelinePage::runFinished, [&] { done = true; });
            runButton(pipe)->click();
            r.check(waitFor([&] { return done; }, 120000), "IMS: the whole recording runs");
            QObject::disconnect(c);
            const auto& al = pipe->lastRunAlarms();
            const double firstAlarmH = al.empty() ? -1 : al.front().first / 3600;
            const double failureH = static_cast<double>(pipe->lastRunSteps()) * pipe->lastRunPeriod() / 3600;
            r.check(pipe->lastRunSteps() == 984 && firstAlarmH > 85 && failureH - firstAlarmH > 48,
                    QString("IMS: alarm at %1 h, %2 h before the end of the test (%3 snapshots)")
                        .arg(firstAlarmH, 0, 'f', 1).arg(failureH - firstAlarmH, 0, 'f', 1).arg(pipe->lastRunSteps()));
            if (pc.ok) {
                w.showPage(MainWindow::Learner);
                lp->usePreset(1);
                lp->setFeatureSource("features.out");
                lp->selectModels({"isolation_forest.slblock.py", "pca_monitor.slblock.py", "knn_distance.slblock.py"});
                lp->run();
                waitFor([&] { return !lp->running(); }, 300000);
                int good = 0;
                QString best;
                for (const auto& res : lp->results()) {
                    if (res.ok && res.auc >= 0.9) ++good;
                    if (best.isEmpty() || res.auc > 0) best += QString(" %1 AUC %2;").arg(res.title.left(14)).arg(res.auc, 0, 'f', 3);
                }
                r.check(good == 3, "IMS Learner, healthy vs outer race on real data:" + best);
            }
        }
        w.openExample("fan_live.slpipe.json");
        pump(50);
    }

    // ---- 21. ONNX models (docs/adr/008-onnx.md): the shipped PyTorch models imported, run,
    // checked against ONNX Runtime, and compared on QNX.
    {
        const QString models = QDir(MainWindow::examplesDir()).filePath("models");
        w.openExample("fan_monitor.slpipe.json");
        pump(80);
        w.showPage(MainWindow::Pipeline);
        pipe->selectBlock(pipe->rowOf("hp"));
        pump(30);
        const int rowCnn = pipe->addOnnxBlock(models + "/fan_fault_cnn.onnx");
        pump(80);
        pipe->selectBlock(pipe->rowOf("features"));
        pump(30);
        const int rowAe = pipe->addOnnxBlock(models + "/fan_autoencoder.onnx");
        pump(80);
        const auto& bl = project->pipeline()["blocks"];
        r.check(rowCnn >= 0 && rowAe >= 0 && bl[pipe->rowOf("fan_fault_cnn")]["inputs"].value("in", "") == "hp.out" &&
                    bl[pipe->rowOf("fan_autoencoder")]["inputs"].value("in", "") == "features.out",
                "ONNX models imported: the CNN reads hp.out, the autoencoder features.out");
        pipe->selectBlock(pipe->rowOf("fan_fault_cnn"));
        pump(40);
        QGroupBox* box = nullptr;
        for (auto* g : pipe->findChildren<QGroupBox*>()) if (g->title() == "ONNX model" && g->isVisible()) box = g;
        QString info;
        if (box) for (auto* l : box->findChildren<QLabel*>()) info += l->text() + " ";
        r.check(box && info.contains("Conv") && info.contains("1 x 1 x 512"), "the ONNX panel shows the model: " + info.left(120));
        r.check(pipe->validate().isEmpty(), "pipeline with two ONNX models is valid: " + statusText(pipe).left(70));

        // a file that is not a model is refused
        const QString junk = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("selftest_not_a_model.onnx");
        {
            QFile f(junk);
            f.open(QIODevice::WriteOnly);
            f.write("not a model");
        }
        const auto before = project->pipeline()["blocks"].size();
        r.check(pipe->addOnnxBlock(junk) < 0 && project->pipeline()["blocks"].size() == before, "a file that is not an ONNX model is refused");

        bool done = false;
        auto c = QObject::connect(pipe, &PipelinePage::runFinished, [&] { done = true; });
        runButton(pipe)->click();
        r.check(waitFor([&] { return done; }, 60000), "local run with the ONNX models finishes");
        QObject::disconnect(c);
        const auto cls = pipe->lastRunSeries("fan_fault_cnn.value");
        const auto ae = pipe->lastRunSeries("fan_autoencoder.value");
        const double period = pipe->lastRunPeriod();
        int nb = 0, na = 0, healthy = 0, imbalance = 0;
        double aeBefore = 0, aeAfter = 0;
        for (std::size_t i = 0; i < cls.size() && i < ae.size(); ++i) {
            const double t = static_cast<double>(i + 1) * period;
            if (t > 3 && t < 14) ++nb, healthy += cls[i] == 0 ? 1 : 0, aeBefore += ae[i];
            else if (t > 18) ++na, imbalance += cls[i] == 1 ? 1 : 0, aeAfter += ae[i];
        }
        aeBefore /= std::max(nb, 1);
        aeAfter /= std::max(na, 1);
        r.check(nb > 10 && na > 10 && healthy >= nb * 9 / 10 && imbalance >= na * 9 / 10,
                QString("ONNX 1-D CNN on raw frames: healthy %1/%2 before, imbalance %3/%4 after the fault").arg(healthy).arg(nb).arg(imbalance).arg(na));
        r.check(aeAfter > 3 * aeBefore, QString("ONNX autoencoder score rises with the fault: %1 -> %2").arg(aeBefore, 0, 'f', 2).arg(aeAfter, 0, 'f', 2));

        const python::Check pc = python::check();
        if (pc.ok) {
            bool checked = false, ok = false;
            QString message;
            auto t = QObject::connect(pipe, &PipelinePage::onnxChecked, [&](bool good, const QString& m) {
                checked = true;
                ok = good;
                message = m;
            });
            pipe->selectBlock(pipe->rowOf("fan_fault_cnn"));
            pump(30);
            pipe->checkOnnx(pipe->rowOf("fan_fault_cnn"));
            const bool finished = waitFor([&] { return checked; }, 240000);
            QObject::disconnect(t);
            r.check(finished && ok && pipe->onnxStatus().contains("ONNX Runtime = SignalLab C++"), "check against ONNX Runtime: " + message.left(140));
        } else {
            std::printf("SKIP  ONNX Runtime check (%s)\n", pc.text.toUtf8().constData());
        }

        if (qnx) {
            auto* cp = w.comparePage();
            w.showPage(MainWindow::Compare);
            cp->run(true);
            r.check(waitFor([&] { return !cp->running(); }, 300000), "comparison with the ONNX models finishes");
            pump(100);  // the result is stored by the (queued) finished signal
            int outputs = 0, agree = 0;
            for (const auto& d : cp->result().diffs) {
                if (d.ref.rfind("fan_fault_cnn.", 0) != 0 && d.ref.rfind("fan_autoencoder.", 0) != 0) continue;
                ++outputs;
                if (!d.missing && d.values > 0 && d.maxAbs <= 1e-6 * std::max(1.0, d.scale)) ++agree;
            }
            r.check(outputs >= 4 && agree == outputs,
                    QString("QNX runs the ONNX models: %1 of %2 outputs agree with Windows %3").arg(agree).arg(outputs)
                        .arg((cp->result().error + " " + cp->result().qnxError).simplified().left(120)));
        }
        w.openExample("fan_live.slpipe.json");
        pump(50);
    }

    // ---- 22. Projects (docs/PROJECTS.md): the published numbers reproduced by the C++ engine
    // inside Studio, from the data on this PC (python/tools/get_project_data.py); skipped without it.
    {
        const QString docs = QDir(MainWindow::examplesDir()).absoluteFilePath("../docs/projects");
        auto readJson = [](const QString& path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? nlohmann::json::parse(f.readAll().toStdString(), nullptr, false) : nlohmann::json();
        };
        // Runs `pipeline` to its end (after learning `fit` steps if > 0) and returns the value of
        // `refs` (scalar or event state) at every step.
        auto runAll = [](nlohmann::json pipeline, std::uint64_t fit, const std::vector<std::string>& refs) {
            std::vector<std::vector<double>> out(refs.size());
            signallab::engine::Engine e(signallab::blocks::builtin_registry());
            e.load(pipeline);
            if (fit > 0) {
                const auto learned = e.fit(fit);
                for (auto& b : pipeline["blocks"]) {
                    const std::string id = b.value("id", "");
                    if (learned.contains(id)) b["params"]["learned"] = learned[id];
                }
                e.load(pipeline);
            }
            while (e.step()) {
                for (std::size_t k = 0; k < refs.size(); ++k) {
                    const auto* b = e.find_output(refs[k]);
                    out[k].push_back(b->shape.type == signallab::sdk::PortType::Event ? (b->active ? 1.0 : 0.0) : b->data[0]);
                }
            }
            return out;
        };
        auto openValid = [&](const char* file) {  // opens an example; its validation message once shown
            const bool ok = w.openExample(file);
            pump(120);
            return ok && pipe->validate().isEmpty();
        };
        auto onQnx = [&](const char* file, const char* prefix) {  // Windows = QNX for a project's model outputs
            if (!qnx) return;
            w.openExample(file);
            pump(120);
            auto* cp = w.comparePage();
            w.showPage(MainWindow::Compare);
            cp->run(true);
            const bool done = waitFor([&] { return !cp->running(); }, 600000);
            pump(100);  // the result is stored by the (queued) finished signal
            int outputs = 0, agree = 0;
            for (const auto& d : cp->result().diffs) {
                bool mine = false;
                for (const auto& pre : QString(prefix).split(',')) mine = mine || QString::fromStdString(d.ref).startsWith(pre + ".");
                if (!mine) continue;
                ++outputs;
                if (!d.missing && d.values > 0 && d.maxAbs <= 1e-6 * std::max(1.0, d.scale)) ++agree;
            }
            r.check(done && outputs > 0 && agree == outputs,
                    QString("%1 on QNX: %2 of %3 model outputs agree with Windows %4").arg(file).arg(agree).arg(outputs)
                        .arg((cp->result().error + " " + cp->result().qnxError).simplified().left(120)));
        };
        auto column = [](const QString& path, const QString& name) {  // a numeric column of a CSV (',' or ';')
            std::vector<double> v;
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return v;
            const QString head = QString::fromUtf8(f.readLine()).trimmed();
            const QChar sep = head.contains(';') ? ';' : ',';
            const int col = head.split(sep).indexOf(name);
            if (col < 0) return v;
            while (!f.atEnd()) {
                const QStringList c = QString::fromUtf8(f.readLine()).trimmed().split(sep);
                if (c.size() > col) v.push_back(c[col].toDouble());
            }
            return v;
        };

        // P2: turbofan remaining useful life, 100 test engines
        const QString rulFile = project->resolveDataFile("cmapss/RUL_FD001.csv");
        const nlohmann::json cm = readJson(docs + "/cmapss.json");
        if (!QFileInfo(rulFile).isAbsolute() || cm.is_null()) {
            std::printf("SKIP  project C-MAPSS (run python/tools/get_project_data.py cmapss)\n");
        } else {
            {
                const bool valid = openValid("cmapss_rul.slpipe.json");  // before the message is built
                r.check(valid, "C-MAPSS pipeline opens with its models: " + pipe->statusText().left(70));
            }
            const auto truth = column(rulFile, "rul");
            nlohmann::json p = project->pipelineForRun();
            double se = 0, worst = 0;
            const auto expected = cm["lstm"]["predictions"].get<std::vector<double>>();
            for (int u = 1; u <= 100; ++u) {
                p["blocks"][0]["params"]["group"] = std::to_string(u);
                const auto v = runAll(p, 0, {"rul.value"});
                const double pred = v[0].back();
                se += (pred - truth[static_cast<std::size_t>(u - 1)]) * (pred - truth[static_cast<std::size_t>(u - 1)]);
                worst = std::max(worst, std::abs(pred - expected[static_cast<std::size_t>(u - 1)]));
            }
            const double rmse = std::sqrt(se / 100);
            r.check(std::abs(rmse - cm["lstm"].value("rmse", 0.0)) < 1e-3 && rmse < 18 && worst < 1e-3,
                    QString("C-MAPSS FD001: LSTM RMSE %1 over 100 test engines in Studio (published %2, largest difference %3)")
                        .arg(rmse, 0, 'f', 2).arg(cm["lstm"].value("rmse", 0.0), 0, 'f', 2).arg(worst, 0, 'g', 2));
            onQnx("cmapss_rul.slpipe.json", "rul,linear");
        }

        // P3: SKAB, T-squared with its learned limit, 34 experiments
        const nlohmann::json sk = readJson(docs + "/skab.json");
        const QString skab = project->resolveDataFile("skab/valve1/1.csv");
        // all 34 experiments are needed; the installer's demo data has only valve1/1
        bool allSkab = !sk.is_null() && sk.contains("files");
        if (allSkab) {
            for (const auto& f : sk["files"]) {
                const QFileInfo fi(project->resolveDataFile("skab/" + QString::fromStdString(f.value("file", std::string()))));
                if (!fi.isAbsolute() || !fi.exists()) allSkab = false;
            }
        }
        if (!QFileInfo(skab).isAbsolute() || !allSkab) {
            std::printf("SKIP  project SKAB (run python/tools/get_project_data.py skab)\n");
        } else {
            {
                const bool valid = openValid("skab_pump.slpipe.json");  // before the message is built
                r.check(valid, "SKAB pipeline opens: " + pipe->statusText().left(70));
            }
            nlohmann::json p = project->pipelineForRun();
            double tp = 0, tn = 0, fp = 0, fn = 0;
            int files = 0;
            for (const auto& f : sk["files"]) {
                const QString path = project->resolveDataFile("skab/" + QString::fromStdString(f.value("file", std::string())));
                p["blocks"][0]["params"]["path"] = fromQ(path);
                const auto v = runAll(p, 400, {"alarm.alarm"});
                const auto y = column(path, "anomaly");
                for (std::size_t k = 400; k < y.size() && k < v[0].size(); ++k) {
                    const bool a = y[k] == 1, d = v[0][k] == 1;
                    tp += a && d, tn += !a && !d, fp += !a && d, fn += a && !d;
                }
                ++files;
            }
            const auto& t2 = sk["t2"];
            r.check(files == 34 && tp == t2.value("tp", -1.0) && fp == t2.value("fp", -1.0) && tn == t2.value("tn", -1.0) && fn == t2.value("fn", -1.0),
                    QString("SKAB: T-squared with its learned limit on %1 experiments, F1 %2, FAR %3 %, MAR %4 % (as published)")
                        .arg(files).arg(tp / (tp + (fp + fn) / 2), 0, 'f', 2).arg(fp / (fp + tn) * 100, 0, 'f', 1).arg(fn / (fn + tp) * 100, 0, 'f', 1));
        }

        // U24: SKAB with the 1-D convolutional autoencoder (PyTorch -> ONNX), valve1/1
        const nlohmann::json ca = readJson(docs + "/skab_convae.json");
        if (!QFileInfo(skab).isAbsolute() || ca.is_null()) {
            std::printf("SKIP  SKAB Conv-AE (run python/tools/project_skab_convae.py)\n");
        } else {
            {
                const bool valid = openValid("skab_convae.slpipe.json");  // before the message is built
                r.check(valid, "SKAB Conv-AE pipeline opens with its model: " + pipe->statusText().left(70));
            }
            nlohmann::json p = project->pipelineForRun();
            p["blocks"][0]["params"]["path"] = fromQ(skab);
            const auto v = runAll(p, 400, {"ae.value", "alarm.alarm"});
            double ucl = 0, expect = -1;
            for (const auto& f : ca["files"]) {
                if (f.value("file", std::string()) == "valve1/1") expect = f.value("ucl", -1.0);
            }
            if (v[0].size() >= 400) {
                std::vector<double> train(v[0].begin(), v[0].begin() + 400);
                std::sort(train.begin(), train.end());
                const double pos = 0.999 * 399.0;
                const auto lo = static_cast<std::size_t>(pos);
                const double q = train[lo] + (pos - static_cast<double>(lo)) * (train[std::min<std::size_t>(lo + 1, 399)] - train[lo]);
                ucl = q * 4.0 / 3.0;
            }
            const auto y = column(skab, "anomaly");
            double hit = 0, anomalies = 0;
            for (std::size_t k = 400; k < y.size() && k < v[1].size(); ++k) {
                anomalies += y[k] == 1;
                hit += y[k] == 1 && v[1][k] == 1;
            }
            r.check(std::fabs(ucl - expect) < 1e-6 * std::max(1.0, expect) && anomalies > 0 && hit / anomalies > 0.8,
                    QString("SKAB Conv-AE (ONNX) on valve1/1 in Studio: limit %1 as published, %2 % of the anomalous seconds "
                            "flagged; all 34 experiments: F1 %3")
                        .arg(ucl, 0, 'f', 4).arg(100 * hit / std::max(1.0, anomalies), 0, 'f', 0).arg(ca["convae"].value("f1", 0.0), 0, 'f', 2));
            onQnx("skab_convae.slpipe.json", "ae");
        }

        // P1: hydraulic test rig, four components on the held-out cycles
        const nlohmann::json hy = readJson(docs + "/hydraulic.json");
        const QString profile = project->resolveDataFile("hydraulic/profile.txt");
        if (!QFileInfo(profile).isAbsolute() || hy.is_null()) {
            std::printf("SKIP  project hydraulic (run python/tools/get_project_data.py hydraulic)\n");
        } else {
            {
                const bool valid = openValid("hydraulic.slpipe.json");  // before the message is built
                r.check(valid, "hydraulic pipeline opens with its models: " + pipe->statusText().left(70));
            }
            const std::vector<std::string> targets = {"cooler", "valve", "pump", "accumulator"};
            std::vector<std::string> refs;
            for (const auto& t : targets) refs.push_back(t + ".value");
            const auto v = runAll(project->pipelineForRun(), 0, refs);
            std::vector<std::vector<double>> prof;
            QFile f(profile);
            f.open(QIODevice::ReadOnly | QIODevice::Text);
            while (!f.atEnd()) {
                std::vector<double> row;
                for (const QString& c : QString::fromUtf8(f.readLine()).split(QRegularExpression("\\s+"), Qt::SkipEmptyParts)) row.push_back(c.toDouble());
                if (!row.empty()) prof.push_back(row);
            }
            const auto test = hy["test_cycles"].get<std::vector<int>>();
            QStringList acc;
            bool same = v[0].size() == prof.size();
            for (std::size_t t = 0; t < targets.size(); ++t) {
                int ok = 0;
                for (int c : test) ok += v[t][static_cast<std::size_t>(c)] == prof[static_cast<std::size_t>(c)][t] ? 1 : 0;
                const double a = static_cast<double>(ok) / static_cast<double>(test.size());
                same = same && std::abs(a - hy["targets"][targets[t]].value("accuracy", -1.0)) < 1e-12;
                acc << QString("%1 %2 %").arg(QString::fromStdString(targets[t])).arg(a * 100, 0, 'f', 2);
            }
            r.check(same, QString("hydraulic: %1 cycles in held-out blocks, %2 (as published)").arg(test.size()).arg(acc.join(", ")));
            onQnx("hydraulic.slpipe.json", "cooler,valve,pump,accumulator");
        }
        w.openExample("fan_live.slpipe.json");
        pump(50);
    }

    // ---- 20. Tutorials (docs/adr/007-tutorials.md): every step done with "Do it for me" must
    // reach its condition, and its highlight target must exist when the step starts.
    {
        const python::Check pc = python::check();
        TutorialPanel* tp = w.tutorialPanel();
        tp->setAutoAdvance(false);
        const auto tutorials = tutorial::all();
        r.check(tutorials.size() >= 4, QString("%1 tutorials in examples/tutorials").arg(tutorials.size()));
        for (const auto& t : tutorials) {
            if (!t.error.isEmpty()) {
                r.check(false, t.id + ": " + t.error);
                continue;
            }
            if (t.requires.contains("python") && !pc.ok) {
                std::printf("SKIP  tutorial %s (%s)\n", t.id.toUtf8().constData(), pc.text.toUtf8().constData());
                continue;
            }
            if (t.requires.contains("qnx") && !qnx) {
                std::printf("SKIP  tutorial %s (needs --qnx)\n", t.id.toUtf8().constData());
                continue;
            }
            bool haveData = true;
            for (const QString& req : t.requires) {
                if (req.startsWith("data:") && QFileInfo(project->resolveDataFile(req.mid(5))).isRelative()) haveData = false;
            }
            if (!haveData) {
                std::printf("SKIP  tutorial %s (needs its data set: python/tools/get_project_data.py)\n", t.id.toUtf8().constData());
                continue;
            }
            tp->start(t.id);
            pump(60);
            QString failed;
            for (int i = 0; i < static_cast<int>(t.steps.size()) && failed.isEmpty(); ++i) {
                const tutorial::Step& st = t.steps[i];
                if (tp->stepIndex() != i) {
                    failed = QString("panel shows step %1 instead of %2").arg(tp->stepIndex() + 1).arg(i + 1);
                    break;
                }
                pump(600);  // the panel scrolls the target into view once the page is laid out
                const bool target = st.target.isEmpty() || !tp->targetRect(st.target).isNull();
                const bool did = st.action.isEmpty() || tp->doIt();
                const bool met = st.when == "manual" || waitFor([&] { return tp->conditionMet(); }, 300000);
                if (!target) failed = "target '" + st.target + "' not found";
                else if (!did) failed = "do: " + tp->lastError();
                else if (!met) failed = "condition '" + st.when + "' not met";
                if (!failed.isEmpty()) failed = QString("step %1 '%2': %3").arg(i + 1).arg(st.title, failed);
                else tp->next();
                pump(40);
            }
            r.check(failed.isEmpty() && tutorial::finished(t.id) && !tp->active(),
                    QString("tutorial '%1': %2").arg(t.title, failed.isEmpty() ? QString("all %1 steps done by 'Do it for me'").arg(t.steps.size()) : failed));
            if (!failed.isEmpty()) tp->stop();
            if (w.livePage()->running()) {
                w.livePage()->stopRun();
                waitFor([&] { return !w.livePage()->running(); }, 15000);
            }
        }
        tp->setAutoAdvance(true);
        w.tutorialDock()->hide();

        // The same text as codelabs
        const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("selftest_codelabs");
        QDir(dir).removeRecursively();
        const int n = tutorial::exportCodelabs(dir);
        bool clean = n == static_cast<int>(tutorials.size()) && QFileInfo::exists(QDir(dir).filePath("index.md"));
        for (const auto& t : tutorials) {
            QFile f(QDir(dir).filePath(t.id + ".md"));
            const QString text = f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
            if (text.isEmpty() || text.contains("\ndo: ") || text.contains("\nwhen: ") || text.contains("\ntarget: ") ||
                (!t.steps.empty() && !text.contains("## 1. " + t.steps[0].title))) clean = false;
        }
        r.check(clean, QString("%1 codelabs exported without the step settings").arg(n));
        r.check(w.startPage()->findChildren<CardButton*>().size() >= 13 + static_cast<int>(tutorials.size()),
                "Start page lists the tutorials under Learn");
        w.openExample("fan_live.slpipe.json");
        pump(50);
    }

    // ---- 17. Workbench shell: toolstrip, navigation, shortcuts, browser, console
    {
        Toolstrip* strip = w.toolstrip();
        r.check(strip->tabCount() == 4 && strip->tabName(0) == "HOME" && strip->tabName(3) == "LIVE",
                QString("toolstrip has %1 tabs").arg(strip->tabCount()));
        w.showPage(MainWindow::Live);
        pump(30);
        r.check(strip->currentTab() == MainWindow::LiveTab, "toolstrip follows the page (Live -> LIVE)");
        w.showPage(MainWindow::Workspace);
        pump(30);
        r.check(strip->currentTab() == MainWindow::AnalyzeTab, "toolstrip follows the page (Workspace -> ANALYZE)");
        w.navBar()->button(MainWindow::Compare)->click();
        pump(30);
        r.check(w.currentPage() == MainWindow::Compare, "navigation button opens its page");
        bool shortcut = false;
        for (auto* sc : w.findChildren<QShortcut*>()) {
            if (sc->key() == QKeySequence("Ctrl+3")) {
                emit sc->activated();
                shortcut = true;
            }
        }
        pump(30);
        r.check(shortcut && w.currentPage() == MainWindow::Pipeline, "Ctrl+3 opens the Pipeline page");

        // Keyboard access to the menus (verification F-033): Alt+F/E/V/H and F10
        {
            QStringList mnemonics;
            for (auto* b : strip->findChildren<QToolButton*>()) {
                if (b->menu() && b->popupMode() == QToolButton::InstantPopup && b->text().startsWith('&'))
                    mnemonics << QKeySequence::mnemonic(b->text()).toString();
            }
            r.check(mnemonics.contains("Alt+F") && mnemonics.contains("Alt+E") && mnemonics.contains("Alt+V") &&
                        mnemonics.contains("Alt+H"),
                    "menus open with Alt+F, Alt+E, Alt+V, Alt+H (" + mnemonics.join(", ") + ")");
            QString opened;
            QShortcut* f10 = nullptr;
            for (auto* sc : strip->findChildren<QShortcut*>()) {
                if (sc->key() == QKeySequence(Qt::Key_F10)) f10 = sc;
            }
            if (f10) {
                QTimer::singleShot(150, [&opened] {
                    if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                        opened = m->title();
                        m->close();
                    }
                });
                emit f10->activated();  // the menu runs modally until the timer closes it
                pump(30);
            }
            r.check(opened.remove('&') == "File", "F10 opens the File menu (" + (opened.isEmpty() ? QString("nothing") : opened) + ")");
        }

        // Console: the Validate button reports there
        const int before = static_cast<int>(ConsoleHub::instance()->history().size());
        w.openExample("fan_monitor.slpipe.json");
        pump(50);
        if (QToolButton* v = strip->button("Validate")) v->click();
        pump(50);
        const auto& hist = ConsoleHub::instance()->history();
        r.check(static_cast<int>(hist.size()) > before && hist.back().text.contains("valid"),
                "Validate reports in the console: " + (hist.isEmpty() ? QString() : hist.back().text.left(60)));
        w.consoleDock()->show();
        pump(30);
        r.check(w.console()->lines() >= static_cast<int>(hist.size()) - 1, QString("console shows %1 lines").arg(w.console()->lines()));
        w.consoleDock()->hide();

        // Browser: sections, open an example pipeline, add a block, learned models
        ProjectBrowser* br = w.browser();
        int sections = 0;
        for (const char* s : {"PROJECT", "PIPELINES", "RECORDINGS", "BLOCKS", "MODELS", "TARGETS"}) sections += br->section(s) ? 1 : 0;
        r.check(sections == 6, QString("browser has %1 of 6 sections").arg(sections));
        QTreeWidgetItem* basic = nullptr;
        for (int i = 0; br->section("PIPELINES") && i < br->section("PIPELINES")->childCount(); ++i) {
            if (br->section("PIPELINES")->child(i)->text(0) == "fan_basic") basic = br->section("PIPELINES")->child(i);
        }
        if (basic) emit br->itemActivated(basic, 0);
        pump(80);
        r.check(basic && project->pipeline().dump().find("csv") != std::string::npos && w.currentPage() == MainWindow::Pipeline,
                "browser opens an example pipeline");
        const std::size_t blocks = project->pipeline()["blocks"].size();
        QTreeWidgetItem* block = nullptr;
        if (QTreeWidgetItem* cat = br->section("BLOCKS")) {
            for (int i = 0; i < cat->childCount() && !block; ++i) {
                if (cat->child(i)->text(0) == "Features" && cat->child(i)->childCount() > 0) block = cat->child(i)->child(0);
            }
        }
        if (block) emit br->itemActivated(block, 0);
        pump(80);
        r.check(block && project->pipeline()["blocks"].size() == blocks + 1, "browser adds a catalogue block to the pipeline");
        w.openExample("fan_live.slpipe.json");
        pump(50);
    }

    // ---- Log file, error badge, Preferences (Update Pack U05)
    {
        const QString marker = QString("selftest log marker %1").arg(QDateTime::currentMSecsSinceEpoch());
        postConsole(ConsoleLevel::Info, marker);
        pump(20);
        QFile lf(applog::currentFile());
        const bool logged = lf.open(QIODevice::ReadOnly | QIODevice::Text) && QString::fromUtf8(lf.readAll()).contains(marker);
        r.check(logged, "console lines go to the log file: " + QDir::toNativeSeparators(applog::currentFile()));
        w.consoleDock()->hide();
        pump(20);
        auto* badge = w.findChild<QToolButton*>("errorBadge");
        if (badge && !badge->isHidden()) {  // errors of earlier sections: start from zero
            badge->click();
            pump(20);
            w.consoleDock()->hide();
            pump(20);
        }
        postConsole(ConsoleLevel::Error, "selftest: an error while the console is hidden");
        pump(20);
        r.check(badge && badge->isVisible() && badge->text().contains("1 error"), "an error with the console hidden shows the error badge");
        if (badge) badge->click();
        pump(30);
        r.check(badge && !badge->isVisible() && w.consoleDock()->isVisible(), "the badge opens the console and clears");
        w.consoleDock()->hide();
        // Learner: unseen segments hold out the last segment of each label (Update Pack U07)
        w.openExample("fan_monitor.slpipe.json");
        pump(30);
        const auto segs = python::defaultSegments("classify");  // 3 labels x 2 fan speeds
        const auto unseen = learner::prepare(project->pipelineForRun(), "features.out", segs, 12, learner::Split::UnseenSegments);
        bool heldWhole = unseen.error.isEmpty() && unseen.unseen;
        std::set<int> testSegs, trainSegs;
        for (std::size_t i = 0; i < unseen.test.size(); ++i) (unseen.test[i] ? testSegs : trainSegs).insert(unseen.segment[i]);
        for (int t : testSegs) heldWhole = heldWhole && !trainSegs.count(t);
        r.check(heldWhole && testSegs.size() == 3, QString("Learner holds out whole unseen segments (%1 test segments): %2")
                                                       .arg(testSegs.size()).arg(unseen.error.isEmpty() ? unseen.splitNote : unseen.error));
        const auto autoSplit = learner::prepare(project->pipelineForRun(), "features.out", segs, 12, learner::Split::Automatic);
        r.check(autoSplit.error.isEmpty() && !autoSplit.unseen, "Learner on simulator scenarios tests within segments by default");
        // Undo / redo round trip for every kind of edit (Update Pack U10)
        {
            w.openExample("fan_basic.slpipe.json");
            pump(40);
            PipelinePage* pp = w.pipelinePage();
            QStringList failed;
            auto roundTrip = [&](const QString& what, const std::function<void()>& edit) {
                project->breakUndoGroup();
                const nlohmann::json before = project->pipeline();
                edit();
                pump(20);
                const nlohmann::json after = project->pipeline();
                project->undo();
                pump(10);
                const bool undone = project->pipeline() == before;
                project->redo();
                pump(10);
                const bool redone = project->pipeline() == after;
                if (after == before || !undone || !redone) failed << what;
                project->breakUndoGroup();
            };
            pp->selectBlock(pp->rowOf("spec"));
            roundTrip("add a catalogue block", [&] { pp->insertBlock("features.time", nlohmann::json::object()); });
            roundTrip("change a setting", [&] { pp->setBlockParams(pp->rowOf("hp"), nlohmann::json{{"order", 3}}); });
            pp->selectBlock(pp->rowOf("stats"));
            roundTrip("duplicate a block", [&] { pp->duplicateSelected(); });
            roundTrip("paste a copied block", [&] {
                pp->selectBlock(pp->rowOf("bands"));
                pp->copySelected();
                pp->pasteBlock();
            });
            roundTrip("remove a block", [&] {
                pp->selectBlock(pp->rowOf("stats"));
                for (auto* b : pp->findChildren<QPushButton*>()) {
                    if (b->text() == "Remove") {
                        b->click();
                        break;
                    }
                }
            });
            r.check(failed.isEmpty(), "undo and redo restore every kind of edit" +
                                          (failed.isEmpty() ? QString() : ": failed for " + failed.join(", ")));
            // several quick changes of one value are one step
            const nlohmann::json before = project->pipeline();
            project->breakUndoGroup();
            for (int o : {3, 4, 5}) pp->setBlockParams(pp->rowOf("hp"), nlohmann::json{{"order", o}});
            project->undo();
            pump(10);
            r.check(project->pipeline() == before, "quick successive edits of a setting undo in one step");
        }

        // A pipeline without the virtual board shows no fan or board controls (Update Pack U09)
        if (QFileInfo(project->resolveDataFile("cmapss/test_FD001.csv")).isAbsolute()) {
            w.openExample("cmapss_rul.slpipe.json");
            pump(80);
            QPushButton* run = nullptr;
            bool injectShown = false;
            for (auto* b : w.pipelinePage()->findChildren<QPushButton*>()) {
                if (b->text().startsWith("Run on Windows")) run = b;
            }
            for (auto* c : w.pipelinePage()->findChildren<QCheckBox*>()) {
                if (c->text().startsWith("Inject") && !c->isHidden()) injectShown = true;
            }
            r.check(run && run->text() == "Run on Windows" && !injectShown,
                    "C-MAPSS (table data): no simulated-board run options: " + (run ? run->text() : QString("no run button")));
        }

        // Plot tools: cursors, statistics, peaks, export (Update Pack U11)
        {
            w.openExampleRecording();
            w.showPage(MainWindow::Workspace);
            pump(150);
            PlotWidget* spec = nullptr;
            for (auto* pw : w.workspacePage()->findChildren<PlotWidget*>()) {
                if (pw->property("plotRole").toString() == "spectrum" || pw->objectName() == "workspaceSpectrum") spec = pw;
            }
            if (!spec) {
                for (auto* pw : w.workspacePage()->findChildren<PlotWidget*>()) spec = pw;  // the last one is the spectrum
            }
            bool ok = spec != nullptr;
            QString detail;
            if (spec) {
                spec->setCursors(30.0, 50.0);
                const QString ct = spec->cursorText();
                const auto pk = spec->peaks(5);
                spec->setPeakMarkers(true);
                spec->setHarmonics(true);
                pump(20);
                const QString dir = QDir::temp().filePath("signallab_selftest_plot");
                QDir().mkpath(dir);
                const bool png = spec->savePng(dir + "/p.png"), svg = spec->saveSvg(dir + "/p.svg"), csv = spec->saveCsv(dir + "/p.csv");
                QFile cf(dir + "/p.csv");
                const int rows = cf.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(cf.readAll()).count('\n') : 0;
                ok = ct.contains("Δx = 20") && ct.contains("RMS") && !pk.empty() && png && svg && csv && rows > 100;
                detail = QString("Δx line: %1; highest peak at %2; %3 CSV rows")
                             .arg(ct.section('\n', 0, 0).left(60)).arg(pk.empty() ? -1.0 : pk.front().first, 0, 'g', 4).arg(rows);
                spec->setCursors(std::nan(""), std::nan(""));
                spec->setPeakMarkers(false);
                spec->setHarmonics(false);
            }
            r.check(ok, "plot cursors, statistics, peaks and PNG / SVG / CSV export: " + detail);
        }

        // Import: WAV, MAT (plain and compressed), CWRU if present; the result runs in the engine (U12, U13)
        {
            const QString dir = QDir::temp().filePath("signallab_selftest_import");
            QDir(dir).removeRecursively();
            QDir().mkpath(dir);
            auto le16 = [](QByteArray& b, quint16 v) { b.append(reinterpret_cast<const char*>(&v), 2); };
            auto le32 = [](QByteArray& b, quint32 v) { b.append(reinterpret_cast<const char*>(&v), 4); };
            // WAV: 2 channels, 16 bit, 8000 Hz, 1 s: 100 Hz sine and its negative
            {
                QByteArray data;
                for (int i = 0; i < 8000; ++i) {
                    const qint16 a = static_cast<qint16>(16000 * std::sin(2 * 3.14159265358979 * 100 * i / 8000.0));
                    le16(data, static_cast<quint16>(a));
                    le16(data, static_cast<quint16>(-a));
                }
                QByteArray wav("RIFF");
                le32(wav, static_cast<quint32>(36 + data.size()));
                wav += "WAVEfmt ";
                le32(wav, 16);
                le16(wav, 1);
                le16(wav, 2);
                le32(wav, 8000);
                le32(wav, 8000 * 4);
                le16(wav, 4);
                le16(wav, 16);
                wav += "data";
                le32(wav, static_cast<quint32>(data.size()));
                wav += data;
                QFile f(dir + "/two.wav");
                f.open(QIODevice::WriteOnly);
                f.write(wav);
            }
            // MAT v5: matrix X (3000 x 3) and scalar fs = 2000; once plain, once compressed
            auto matElement = [&](const QString& name, int rows, int cols, const std::vector<double>& v) {
                QByteArray body;
                le32(body, 6); le32(body, 8); le32(body, 6); le32(body, 0);  // array flags: double
                le32(body, 5); le32(body, 8); le32(body, static_cast<quint32>(rows)); le32(body, static_cast<quint32>(cols));
                QByteArray nm = name.toLatin1();
                le32(body, 1); le32(body, static_cast<quint32>(nm.size()));
                body += nm;
                while (body.size() % 8) body += '\0';
                le32(body, 9); le32(body, static_cast<quint32>(v.size() * 8));
                body.append(reinterpret_cast<const char*>(v.data()), static_cast<qsizetype>(v.size() * 8));
                QByteArray el;
                le32(el, 14); le32(el, static_cast<quint32>(body.size()));
                return el + body;
            };
            std::vector<double> X(3000 * 3);
            for (int i = 0; i < 3000; ++i)
                for (int c = 0; c < 3; ++c) X[static_cast<std::size_t>(c * 3000 + i)] = (c + 1) * std::sin(2 * 3.14159265358979 * 50 * i / 2000.0);
            QByteArray head(116, ' ');
            head.replace(0, 19, "MATLAB 5.0 MAT-file");
            head += QByteArray(8, '\0');
            le16(head, 0x0100);
            head += "IM";
            const QByteArray elX = matElement("X", 3000, 3, X), elFs = matElement("fs", 1, 1, {2000.0});
            for (bool compressed : {false, true}) {
                QByteArray mat = head;
                for (const QByteArray& el : {elX, elFs}) {
                    if (!compressed) {
                        mat += el;
                        continue;
                    }
                    const QByteArray z = qCompress(el).mid(4);  // Qt prefixes the size; a .mat holds the bare zlib stream
                    QByteArray c;
                    le32(c, 15);
                    le32(c, static_cast<quint32>(z.size()));
                    mat += c + z;
                }
                QFile f(dir + (compressed ? "/zipped.mat" : "/plain.mat"));
                f.open(QIODevice::WriteOnly);
                f.write(mat);
            }
            QStringList results;
            bool all = true;
            auto importAndRun = [&](const QString& file, int channels, double fs, double fsGiven, const QString& column) {
                ImportDialog d(file, &w);
                const QString out = dir + "/" + QFileInfo(file).completeBaseName() + "_imported.csv";
                bool ok = d.ok() && static_cast<int>(d.table().channels.size()) == channels && std::fabs(d.table().fs - fs) < 1e-9;
                if (fsGiven > 0) d.setSampleRate(fsGiven);
                d.setOutput(out);
                d.accept();
                ok = ok && d.result() == QDialog::Accepted && QFileInfo::exists(out);
                // the engine plays the imported file
                try {
                    signallab::engine::Engine e(signallab::blocks::builtin_registry());
                    e.load({{"format", signallab::engine::kPipelineFormat},
                            {"blocks", {{{"id", "s"}, {"type", "source.recording"},
                                         {"params", {{"path", fromQ(out)}, {"column", fromQ(column)}, {"frame_size", 256}}}}}}});
                    ok = ok && e.step() && std::fabs(e.frame_period_s() - 256.0 / (fsGiven > 0 ? fsGiven : fs)) < 1e-9;
                } catch (const std::exception& ex) {
                    ok = false;
                    results << QString("%1: %2").arg(QFileInfo(file).fileName(), ex.what());
                }
                all = all && ok;
                results << QString("%1 %2").arg(QFileInfo(file).fileName(), ok ? "ok" : "FAILED " + d.error());
            };
            importAndRun(dir + "/two.wav", 2, 8000, 0, "channel2");
            importAndRun(dir + "/plain.mat", 3, 2000, 0, "X_3");
            importAndRun(dir + "/zipped.mat", 3, 2000, 0, "X_2");
            if (QFileInfo::exists("D:/datasets/cwru/105.mat")) importAndRun("D:/datasets/cwru/105.mat", 3, 0, 12000, "X105_DE_time");
            r.check(all, "import WAV, MAT (plain, compressed) and CWRU; the engine plays the result: " + results.join(", "));
            // the Workspace shows the channels' unit and all channels at once
            w.workspacePage()->openRecording(dir + "/two_imported.csv");
            pump(60);
            auto* allBox = w.workspacePage()->findChild<QCheckBox*>("allChannels");
            if (allBox) allBox->setChecked(true);  // both channels on the signal plot
            pump(60);
            const QString shown = w.workspacePage()->signalName();
            if (allBox) allBox->setChecked(false);
            r.check(allBox && shown.contains("two_imported.csv"), "imported recording opens in the Workspace: " + shown);
        }

        // Batch run over a folder, baseline per file (U14)
        {
            const QString dir = QDir::temp().filePath("signallab_selftest_batch");
            QDir(dir).removeRecursively();
            QDir().mkpath(dir);
            for (int k = 0; k < 3; ++k) {  // unit_2 gets a fault after 20 s
                QFile f(QString("%1/unit_%2.csv").arg(dir).arg(k));
                f.open(QIODevice::WriteOnly | QIODevice::Text);
                QTextStream o(&f);
                o << "# fs=1024\nx\n";
                quint32 seed = 7 + k;
                for (int i = 0; i < 1024 * 40; ++i) {
                    seed = seed * 1664525u + 1013904223u;
                    const double noise = (static_cast<double>(seed >> 8) / 16777216.0 - 0.5) * 0.2;
                    const double amp = (k == 2 && i > 1024 * 20) ? 5.0 : 1.0;
                    o << amp * (std::sin(2 * 3.14159265358979 * 50 * i / 1024.0) + noise) << "\n";
                }
            }
            nlohmann::json batchPipe = {{"format", "signallab.pipeline/1"}, {"name", "batch"},
                                   {"blocks", {{{"id", "rec"}, {"type", "source.recording"}, {"params", {{"path", "unit_0.csv"}, {"frame_size", 1024}}}},
                                               {{"id", "tf"}, {"type", "features.time"}, {"inputs", {{"in", "rec.out"}}}},
                                               {{"id", "z"}, {"type", "detect.zscore"}, {"params", {{"feature", "rms"}}}, {"inputs", {{"in", "tf.out"}}}},
                                               {{"id", "alarm"}, {"type", "detect.threshold"}, {"params", {{"threshold", 6.0}}}, {"inputs", {{"in", "z.score"}}}}}}};
            project->setPipeline(batchPipe);
            pump(30);
            BatchDialog d(project, &w);
            d.setFolder(dir);
            d.setPattern("*.csv");
            d.setFitFrames(10);
            d.start();
            waitFor([&] { return !d.running(); }, 120000);
            pump(100);
            const auto& res = d.results();
            bool ok = res.size() == 3;
            QStringList summary;
            for (const auto& fr : res) {
                summary << QString("%1: %2 alarm(s)%3").arg(QFileInfo(fr.file).fileName()).arg(fr.alarms)
                               .arg(fr.firstAlarmS >= 0 ? QString(" at %1 s").arg(fr.firstAlarmS) : QString());
                const bool faulty = fr.file.endsWith("unit_2.csv");
                ok = ok && fr.error.isEmpty() && fr.steps == 40 && (faulty ? fr.alarms > 0 && fr.firstAlarmS > 20 : fr.alarms == 0);
            }
            ok = ok && d.exportCsv(dir + "/results.csv") && QFileInfo(dir + "/results.csv").size() > 50;
            r.check(ok, "batch run: three files, baseline per file, only the faulty one alarms: " + summary.join(", "));
            w.openExample("fan_live.slpipe.json");
            pump(30);
        }

        // Run report: HTML with the plot inline, and PDF (U15)
        {
            w.openExample("fan_basic.slpipe.json");
            pump(40);
            bool ran = false;
            auto c = QObject::connect(w.pipelinePage(), &PipelinePage::runFinished, [&] { ran = true; });
            w.pipelinePage()->runLocal();
            waitFor([&] { return ran; }, 60000);
            QObject::disconnect(c);
            pump(50);
            const QString dir = QDir::temp().filePath("signallab_selftest_report");
            QDir().mkpath(dir);
            const QString eh = report::write(w, dir + "/r.html"), ep = report::write(w, dir + "/r.pdf");
            QFile hf(dir + "/r.html");
            const QString text = hf.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(hf.readAll()) : QString();
            const bool ok = eh.isEmpty() && ep.isEmpty() && text.contains("<h2>Pipeline") && text.contains("Last run on Windows") &&
                            text.contains("data:image/png;base64,") && QFileInfo(dir + "/r.pdf").size() > 5000;
            r.check(ok, QString("report: HTML %1 kB with the run plot, PDF %2 kB %3")
                            .arg(text.size() / 1024).arg(QFileInfo(dir + "/r.pdf").size() / 1024).arg(eh + ep));
        }

        // Bearing band suggestion (U23): the simulated fan's defect rings at 1.2 kHz
        {
            w.openExample("fan_monitor.slpipe.json");
            w.openExampleRecording();
            pump(150);
            auto* ws = w.workspacePage();
            const QString text = ws->suggestBand(false);
            const auto b = suggestEnvelopeBand(std::vector<double>(), 1, 1);  // error path
            QRegularExpression re("Band (\\d+) – (\\d+) Hz");
            const auto m = re.match(text);
            const double lo = m.hasMatch() ? m.captured(1).toDouble() : -1, hi = m.hasMatch() ? m.captured(2).toDouble() : -1;
            const nlohmann::json before = project->pipeline();
            project->breakUndoGroup();
            ws->suggestBand(true);
            double setLo = -1, setHi = -1;
            for (const auto& blk : project->pipeline()["blocks"]) {
                if (blk.value("type", "") == "analysis.envelope") {
                    setLo = blk["params"].value("band_low_hz", -1.0);
                    setHi = blk["params"].value("band_high_hz", -1.0);
                }
            }
            project->undo();
            pump(10);
            r.check(!b.ok && lo > 0 && lo <= 1200 && hi >= 1200 && std::fabs(setLo - lo) <= 1 && std::fabs(setHi - hi) <= 1 &&
                        project->pipeline() == before,
                    "bearing band suggestion contains the 1.2 kHz resonance and is set on the envelope block (undoable): " + text);
            // real data when present: CWRU inner race vs a healthy bearing
            if (QFileInfo::exists("D:/datasets/cwru/105.mat") && QFileInfo::exists("D:/datasets/cwru/97.mat")) {
                auto load = [](const QString& f, const char* var) {
                    const auto t = importer::readFile(f);
                    for (const auto& c : t.channels)
                        if (c.name == var) return c.data;
                    return std::vector<double>();
                };
                const auto fault = suggestEnvelopeBand(load("D:/datasets/cwru/105.mat", "X105_DE_time"), 12000, 240);
                const auto ok = suggestEnvelopeBand(load("D:/datasets/cwru/97.mat", "X097_DE_time"), 12000, 240);
                r.check(fault.ok && ok.ok && fault.kurtosis > 2 * std::max(0.1, ok.kurtosis) && fault.lo < 4500 && fault.hi > 4500,
                        QString("CWRU: inner-race band %1 – %2 Hz, spectral kurtosis %3 (healthy bearing: %4)")
                            .arg(fault.lo, 0, 'f', 0).arg(fault.hi, 0, 'f', 0).arg(fault.kurtosis, 0, 'f', 2).arg(ok.kurtosis, 0, 'f', 2));
            }
        }

        // RUL prior from a fleet of run-to-failure files (U19): six machines, rate 1/120 per s
        {
            const QString dir = QDir::temp().filePath("signallab_selftest_fleet");
            QDir(dir).removeRecursively();
            QDir().mkpath(dir);
            quint32 seed = 99;
            auto uni = [&] {
                seed = seed * 1664525u + 1013904223u;
                return (static_cast<double>(seed >> 8) + 0.5) / 16777216.0;
            };
            auto gauss = [&] { return std::sqrt(-2 * std::log(uni())) * std::cos(6.283185307179586 * uni()); };
            for (int u = 0; u < 6; ++u) {
                const int onset = 150 + 20 * u;
                const double theta = 0.05 * std::exp(0.3 * gauss()), beta = (1.0 / 120) * (1 + 0.1 * gauss());
                const int T = onset + static_cast<int>(std::log((3.0 - 0.1) / theta) / beta);
                QFile f(QString("%1/machine_%2.csv").arg(dir).arg(u));
                f.open(QIODevice::WriteOnly | QIODevice::Text);
                QTextStream o(&f);
                o << "hi\n";
                for (int t = 0; t < T; ++t) {
                    double h = 0.1 + 0.02 * gauss();
                    if (t >= onset) h += theta * std::exp(beta * (t - onset)) * std::exp(0.05 * gauss());
                    o << QString::number(h, 'g', 12) << "\n";
                }
            }
            nlohmann::json fleetPipe = {{"format", "signallab.pipeline/1"}, {"name", "fleet"},
                                        {"blocks", {{{"id", "src"}, {"type", "source.table"}, {"params", {{"path", "machine_0.csv"}, {"frame_interval_s", 1.0}}}},
                                                    {{"id", "rul"}, {"type", "prognosis.rul"}, {"params", {{"failure_threshold", 3.0}}}, {"inputs", {{"in", "src.out"}}}}}}};
            project->setPipeline(fleetPipe);
            pump(20);
            BatchDialog d(project, &w);
            d.setFolder(dir);
            d.setPattern("*.csv");
            d.setFitFrames(100);
            d.start();
            waitFor([&] { return !d.running(); }, 180000);
            pump(100);
            const QString msg = d.learnPrior();
            double rate = 0;
            std::string method;
            for (const auto& b : project->pipeline()["blocks"]) {
                if (b.value("type", "") == "prognosis.rul") {
                    method = b["params"].value("method", "");
                    const auto pr = b["params"].value("prior", std::vector<double>{});
                    if (pr.size() == 6) rate = pr[1];
                }
            }
            r.check(method == "bayesian" && std::fabs(rate * 120 - 1) < 0.25, "RUL prior learned from a batch of six run-to-failure files: " + msg);
            w.openExample("fan_live.slpipe.json");
            pump(30);
        }

        // Health-indicator metrics and the three rankings (U20)
        {
            quint32 seed = 5;
            auto noise = [&] {
                seed = seed * 1664525u + 1013904223u;
                return static_cast<double>(seed >> 8) / 16777216.0 - 0.5;
            };
            std::vector<std::vector<double>> degrading, flat;
            for (int u = 0; u < 3; ++u) {
                std::vector<double> a, b;
                for (int i = 0; i < 200; ++i) {
                    a.push_back(std::exp(0.02 * i) * (1 + 0.05 * noise()));  // grows to about e^4 in every run
                    b.push_back(noise());
                }
                degrading.push_back(a);
                flat.push_back(b);
            }
            const auto good = learner::healthMetrics(degrading), bad = learner::healthMetrics(flat);
            r.check(good.monotonicity > 0.8 && good.trendability > 0.95 && good.prognosability > 0.7 && bad.monotonicity < 0.2 && bad.trendability < 0.3 && bad.score < 0.5 * good.score,
                    QString("health metrics: degrading runs mono %1 trend %2 prog %3; noise %4")
                        .arg(good.monotonicity, 0, 'f', 2).arg(good.trendability, 0, 'f', 2).arg(good.prognosability, 0, 'f', 2)
                        .arg(bad.score, 0, 'f', 2));
            auto* lp = w.learnerPage();
            const bool ranked = !lp->rankingText(0).isEmpty() && !lp->rankingText(1).isEmpty() && !lp->rankingText(2).isEmpty();
            r.check(ranked || lp->results().empty(), "Learner ranks by labels, by trend and without labels: " + lp->rankingText(2).left(80));
        }

        PreferencesDialog prefs(&w);
        r.check(prefs.findChildren<QLineEdit*>().size() == 6, "Preferences shows the Python and target settings");
        pump(10);
    }

    std::printf("\nSELFTEST %s: %d passed, %d failed\n", r.fail ? "FAILED" : "OK", r.pass, r.fail);
    std::fflush(stdout);
    return r.fail ? 1 : 0;
}

}  // namespace studio
