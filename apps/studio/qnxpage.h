#pragma once

// QNX page: what runs on the target and why QNX matters.
//   - the SignalLab threads with their scheduling policy and priority (pidin)
//   - the system log of the SignalLab programs (slog2info)
//   - a one-click priority experiment: the project's pipeline under CPU load, once with the
//     loop above the load and once below it; alarm reaction, frame gaps, watchdog, safe state

#include "kevtrace.h"

#include <QFutureWatcher>
#include <QString>
#include <QWidget>

#include <vector>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTabWidget;

namespace studio {

class Project;
class TargetPage;
class TraceView;

class QnxPage : public QWidget {
    Q_OBJECT
public:
    QnxPage(Project* project, TargetPage* target, QWidget* parent = nullptr);

    struct Run {
        int priority = 0;
        QString error;
        double reactionMs = -1;   // fault -> alarm pin, board clock; < 0 = no reaction
        double maxGapMs = 0;      // longest time between two frames
        long long misses = 0;
        long long steps = 0;
        int watchdogTrips = 0;
        QString safe;             // first safe-state cause, if any
        bool injected = true;     // a fault was injected (the simulated fan); false for recorded data
    };
    struct Experiment {
        QString error;
        std::vector<Run> runs;
    };

    // Programmatic control (UI test).
    void runExperiment();
    bool experimentRunning() const;
    const Experiment& experiment() const { return result_; }
    void refresh();  // threads and log
    QTableWidget* threads() const { return threads_; }
    QString logText() const;
    QString serviceText() const;  // /dev/signallab and the runtime's privileges, as shown
    void acknowledgeViaDevctl();

    // Timing trace (QNX system profiler): tracelogger for two seconds on the target while a run
    // is live, then the loop's steps on the CPUs. loadTrace() reads a .kev file instead.
    struct TraceResult {
        QString error;
        std::string bytes;  // the .kev file
        kev::Trace trace;
        kev::Loop loop;
    };
    void captureTrace();
    bool traceRunning() const;
    bool loadTrace(const QString& path);
    const TraceResult& traceResult() const { return trace_; }
    QString traceSummary() const;
    int slowestStep() const;  // by processing time after the wake-up; -1 if none

signals:
    void experimentFinished();
    void refreshed();
    void traceFinished();

private:
    void showExperiment();

    Project* project_;
    TargetPage* target_;
    QTableWidget* threads_;
    QPlainTextEdit* log_;
    QPlainTextEdit* service_;
    QPushButton* devAckBtn_;
    QPushButton* refreshBtn_;
    QSpinBox *loadThreads_, *loadPrio_, *loadSeconds_, *highPrio_, *lowPrio_;
    QPushButton* runBtn_;
    QLabel* status_;
    QLabel* verdict_;
    QTableWidget* results_;
    QFutureWatcher<Experiment> watcher_;
    QTabWidget* bottomTabs_ = nullptr;
    QPushButton *captureBtn_ = nullptr, *loadTraceBtn_ = nullptr, *slowestBtn_ = nullptr;
    QSpinBox* stepSpin_ = nullptr;
    QLabel* traceStatus_ = nullptr;
    TraceView* traceView_ = nullptr;
    QFutureWatcher<TraceResult> traceWatcher_;
    TraceResult trace_;
    void showTrace();
    Experiment result_;
    bool injected_ = true;  // the last experiment injected a fault (the simulated fan)
    bool refreshing_ = false;
};

}  // namespace studio
