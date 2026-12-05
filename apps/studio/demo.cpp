#include "demo.h"

#include "comparepage.h"
#include "filterpage.h"
#include "livepage.h"
#include "mainwindow.h"
#include "pipelinepage.h"
#include "qnxpage.h"
#include "project.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QTimer>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace studio {

namespace {

// A step: wait `delayMs`, run `action`, then (optionally) wait until `until` holds.
struct Step {
    int delayMs = 0;
    std::function<void()> action;
    std::function<bool()> until;
    int timeoutMs = 0;
};

class Script : public QObject {
public:
    explicit Script(QObject* parent) : QObject(parent) {}
    void add(int delayMs, std::function<void()> action, std::function<bool()> until = {}, int timeoutMs = 0) {
        steps_.push_back({delayMs, std::move(action), std::move(until), timeoutMs});
    }
    void start() { next(); }

private:
    void next() {
        if (index_ >= steps_.size()) return;
        const Step& s = steps_[index_];
        QTimer::singleShot(s.delayMs, this, [this] {
            const Step& st = steps_[index_];
            if (st.action) st.action();
            clock_.restart();
            waitUntil();
        });
    }
    void waitUntil() {
        const Step& st = steps_[index_];
        if (!st.until || st.until() || clock_.elapsed() > st.timeoutMs) {
            ++index_;
            next();
            return;
        }
        QTimer::singleShot(200, this, [this] { waitUntil(); });
    }

    std::vector<Step> steps_;
    std::size_t index_ = 0;
    QElapsedTimer clock_;
};

int rowOf(MainWindow& w, const std::string& id) {
    const auto& bl = w.project()->pipeline()["blocks"];
    for (int i = 0; i < static_cast<int>(bl.size()); ++i) if (bl[i].value("id", "") == id) return i;
    return 0;
}

}  // namespace

void runDemo(MainWindow& w, bool qnx, std::function<void()> finished) {
    auto* s = new Script(&w);
    LivePage* live = w.livePage();
    const QString where = qnx ? "QNX 8.0" : "the Windows simulator";

    s->add(500, [&w] {
        w.openExample("fan_monitor.slpipe.json");
        w.openExampleRecording();
        w.showPage(MainWindow::Workspace);
        w.setCaption("QNX SignalLab: design predictive maintenance on Windows, run it in real time on QNX 8.0. "
                     "Target: a simulated Raspberry Pi with a fan, inside a QNX virtual machine.");
    });
    s->add(6000, [&w] {
        w.setCaption("A vibration recording of the simulated fan: as a bearing wears, its impulses excite a "
                     "structural resonance around 1.2 kHz.");
    });
    s->add(6000, [&w] {
        w.showPage(MainWindow::Filters);
        FilterSpec f;
        f.kind = "bandpass";
        f.order = 4;
        f.f1 = 800;
        f.f2 = 1500;
        w.filterPage()->setSpec(f);
        w.setCaption("Filter design: a Butterworth band-pass around the resonance, applied to the recording. "
                     "The designer uses the same filter code that runs on QNX.");
    });
    s->add(7000, [&w] {
        w.showPage(MainWindow::Pipeline);
        w.setCaption("The pipeline is built from blocks: envelope analysis for bearing defects, order tracking for imbalance, "
                     "a Mahalanobis anomaly detector, remaining-useful-life prognosis and pin outputs.");
        w.pipelinePage()->selectBlock(rowOf(w, "env"));
    });
    for (const char* id : {"orders", "anomaly", "rul", "led"}) {
        s->add(2800, [&w, id] { w.pipelinePage()->selectBlock(rowOf(w, id)); });
    }
    s->add(3000, [&w] {
        w.showPage(MainWindow::Pins);
        w.setCaption("Every Raspberry Pi pin the pipeline uses, checked for conflicts, each output with its safe state.");
    });
    s->add(6000, [&w, live, qnx, where] {
        w.showPage(MainWindow::Live);
        w.setCaption("Deploy to " + where + ": the pipeline runs as a SCHED_FIFO real-time loop; a healthy baseline is "
                     "learned on the target first.");
        live->deployTo(!qnx);
    }, [live] { return live->framesReceived() > 5; }, 90000);
    s->add(6000, [&w, live] {
        w.setCaption("Fault: rotor imbalance.");
        live->sendBoardCommand("imbalance 0.5");
    }, [live] { return live->alarmActive(); }, 15000);
    s->add(500, [&w] {
        w.setCaption("The alarm follows within a few hundred milliseconds, measured on the board's clock: alarm LED "
                     "and buzzer on, the fan is slowed down through PWM.");
    });
    s->add(8000, [&w, live] {
        w.setCaption("Repair the fan, then acknowledge the latched alarm.");
        live->sendBoardCommand("reset");
    });
    // Acknowledge once the frames after the repair have reached the detector.
    s->add(2500, [live] { live->acknowledge(); }, [live] { return !live->alarmActive(); }, 4000);
    s->add(5000, [&w, live] {
        w.setCaption("Bearing wear: envelope analysis follows the defect and the remaining useful life counts down.");
        live->sendBoardCommand("wear_rate 0.004");
        live->sendBoardCommand("wear_growth 0.04");
    }, [live] { return live->maintenanceDue(); }, 90000);
    s->add(500, [&w] { w.setCaption("Maintenance is due before the bearing fails: maintenance LED on GPIO22."); });
    if (qnx) {
        s->add(6000, [&w] {
            w.showPage(MainWindow::Qnx);
            w.qnxPage()->refresh();
            w.setCaption("On the target: the pipeline's rt-loop thread at SCHED_FIFO 20, telemetry below it, the virtual "
                         "board's resource manager at 30; every event is in the QNX system log (slog2).");
        });
        s->add(8000, [&w] { w.showPage(MainWindow::Live); });
    }
    s->add(7000, [&w, live] {
        w.setCaption("The sensor stops delivering data: a kernel timeout on the blocking read puts every output into "
                     "its safe state within 480 ms.");
        live->sendBoardCommand("sensor_stall 4");
    }, [live] { return !live->safeState().isEmpty(); }, 6000);
    s->add(5000, [&w, live] {
        w.setCaption("Data is back. The bearing is replaced and the operator acknowledges.");
        live->sendBoardCommand("reset");
    });
    s->add(2500, [live] { live->acknowledge(); },
           [live] { return live->safeState().isEmpty() && !live->alarmActive(); }, 8000);
    if (qnx) {
        s->add(4000, [&w, live] {
            w.setCaption("The runtime is killed (SIGKILL). The board's watchdog applies the safe outputs on its own.");
            live->killRuntime();
        }, [live] { return live->watchdogTripped(); }, 10000);
    } else {
        s->add(4000, [live] { live->stopRun(); });
    }
    s->add(6000, [&w, qnx] {
        w.showPage(MainWindow::Compare);
        w.setCaption(qnx ? "The same pipeline and fault scenario on Windows and on QNX, compared output by output."
                         : "The pipeline on the simulated board, step by step (with QNX: compared output by output).");
        w.comparePage()->run(qnx);
    }, [&w] { return !w.comparePage()->running(); }, 240000);
    s->add(500, [&w, qnx] {
        if (qnx) w.setCaption("Windows and QNX agree on every output: what you designed is what runs.");
    });
    s->add(8000, [&w] { w.setCaption("QNX SignalLab · open source (MIT)"); });
    s->add(5000, [s, finished] {
        if (!finished) {
            QApplication::exit(0);
            return;
        }
        finished();
        s->deleteLater();
    });
    s->start();
}

}  // namespace studio
