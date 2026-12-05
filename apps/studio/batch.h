#pragma once

// Batch run: the project's pipeline over every recording in a folder. The pipeline's file
// source (source.recording, source.table or source.rows) reads each file in turn; the C++
// engine plays it to the end. Per file: steps, alarms (rising edges of every event output),
// the time of the first alarm, the largest value of every scalar output and the last
// remaining useful life. Optionally the baseline is learned from the first frames of each
// file (one machine per file). The table exports as CSV; the runs are kept for the Learner
// and for the prognosis prior.

#include <QDialog>
#include <QFutureWatcher>
#include <QString>
#include <QStringList>

#include <nlohmann/json.hpp>

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;

namespace studio {

class Project;

namespace batch {

struct FileResult {
    QString file;
    QString error;
    std::uint64_t steps = 0;
    double period = 0;                       // s per step
    int alarms = 0;                          // rising edges of event outputs
    double firstAlarmS = -1;                 // s; -1 = none
    std::map<std::string, double> maxOf;     // scalar outputs: largest value
    double lastRulS = -1;                    // prognosis: RUL at the last step; -1 = none
    std::vector<double> health;              // prognosis: health indicator per step (for priors)
};

// The pipeline's file source: block index and parameter key, or -1 if it has none.
int fileSource(const nlohmann::json& pipeline, std::string* key = nullptr);

// Runs one file. `fitFrames` > 0: learns the fittable blocks from the file's first frames.
FileResult runFile(const nlohmann::json& pipeline, const QString& file, int fitFrames, const std::atomic<bool>* cancel = nullptr);

QString toCsv(const std::vector<FileResult>& results);

// Prior of prognosis.rul's Bayesian model from run-to-failure runs: per run the baseline from
// its first `baselineSteps` values, the onset (three consecutive points `onsetSigma` baseline
// deviations above it), and a least-squares line of y = ln(HI - baseline) (or HI - baseline)
// against time since the onset. Returns {a, b, var(a), cov(a,b), var(b), noise variance} over
// the runs, or an empty vector and the reason.
std::vector<double> learnRulPrior(const std::vector<FileResult>& runs, bool exponential, double onsetSigma,
                                  int baselineSteps, int minPoints, QString* why);

}  // namespace batch

class BatchDialog : public QDialog {
    Q_OBJECT
public:
    BatchDialog(Project* project, QWidget* parent = nullptr);
    ~BatchDialog() override;

    // for the self-test
    void setFolder(const QString& dir);
    void setPattern(const QString& pattern);
    void setFitFrames(int frames);  // 0 = use the project's learned values
    void start();
    bool running() const;
    const std::vector<batch::FileResult>& results() const { return results_; }
    bool exportCsv(const QString& path) const;

signals:
    void finished();

private:
    void showResults();

    Project* project_;
    QLineEdit *folder_, *pattern_;
    QCheckBox* fitEach_;
    QSpinBox* fitFrames_;
    QPushButton *runBtn_, *cancelBtn_, *exportBtn_, *priorBtn_;

public:
    // Learns prognosis.rul's prior from the runs and sets it (method: bayesian); a message.
    QString learnPrior();

private:
    QProgressBar* progress_;
    QLabel* status_;
    QTableWidget* table_;
    std::vector<batch::FileResult> results_;
    QFutureWatcher<std::vector<batch::FileResult>> watcher_;
    std::shared_ptr<std::atomic<bool>> cancel_;
    std::shared_ptr<std::atomic<int>> done_;
    int total_ = 0;
};

}  // namespace studio
