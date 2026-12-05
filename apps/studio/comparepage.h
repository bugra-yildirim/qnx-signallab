#pragma once

// Windows / QNX comparison: the project's pipeline runs on the Windows build and on QNX with
// the same simulated board and fault scenario (in simulated time, so both see exactly the
// same samples), and every output is compared step by step. "What you designed is what
// runs": the table shows how far apart the two platforms are, the plot overlays them.

#include <nlohmann/json.hpp>

#include <QFutureWatcher>
#include <QWidget>

#include <map>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace studio {

class PlotWidget;
class Project;
class TargetPage;

class ComparePage : public QWidget {
    Q_OBJECT
public:
    ComparePage(Project* project, TargetPage* target, QWidget* parent = nullptr);

    struct Port {
        std::string ref, type;
        std::vector<std::string> names;
        std::vector<std::vector<double>> steps;  // per step; empty when not valid that step
    };
    struct Trace {
        std::vector<Port> ports;
        std::size_t steps = 0;
        double stepSeconds = 0;  // from a spectrum's bin spacing, 0 if unknown
    };
    struct Diff {
        std::string ref;
        std::size_t values = 0;
        double maxAbs = 0, scale = 0;
        bool missing = false;
    };
    struct Result {
        QString error;     // nothing ran
        QString qnxError;  // Windows ran, QNX did not
        Trace win, qnx;
        nlohmann::json winSummary, qnxSummary;
        std::vector<Diff> diffs;
        QString qnxVersion;
    };

    // Programmatic control (UI test): run with QNX or Windows only.
    void run(bool withQnx);
    bool running() const;
    const Result& result() const { return result_; }
    QTableWidget* table() const { return table_; }
    QString statusText() const;
    QString bannerText() const;

signals:
    void finished();

private:
    void showResult();
    void plotSelected();
    QStringList scenarioCommands() const;

    Project* project_;
    TargetPage* target_;
    QComboBox* scenario_;
    QDoubleSpinBox* seconds_;
    QCheckBox* useQnx_;
    QPushButton* runBtn_;
    QLabel* status_;
    QLabel* banner_;  // big verdict once both platforms ran
    QTableWidget* table_;
    QTableWidget* timing_;
    QComboBox* signal_;
    PlotWidget* overlay_;
    PlotWidget* diff_;
    QFutureWatcher<Result> watcher_;
    Result result_;
};

}  // namespace studio
