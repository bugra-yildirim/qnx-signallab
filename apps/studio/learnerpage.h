#pragma once

// Learner page: labelled data (simulator scenarios or recording ranges) → train several AI
// blocks → compare them (accuracy, F1, AUC, time per frame, size, Python = C++) with a
// confusion matrix, feature ranking and feature space → use the best one in the pipeline.

#include "learner.h"

#include <QFutureWatcher>
#include <QWidget>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTabWidget;

namespace studio {

class Project;
class PipelinePage;

class LearnerPage : public QWidget {
    Q_OBJECT
public:
    LearnerPage(Project* project, PipelinePage* pipeline, QWidget* parent = nullptr);

    // Programmatic control (UI test, demo)
    void setSegments(const std::vector<python::Segment>& segments);
    std::vector<python::Segment> segments() const { return segments_; }
    void usePreset(int index);  // 0: simulated fan faults, 1: IMS bearing healthy vs outer race
    void setFramesPerSegment(int n);
    void setFeatureSource(const QString& ref);
    QString featureSource() const;
    void selectModels(const QStringList& fileNames);  // empty: all
    void run();
    // Model search: every ticked block in variants of its settings, within the limits
    void search(double maxUsPerFrame, int maxKB);
    int bestResult() const;  // the row the page selects: the best result that fits
    bool running() const { return busy_; }  // from run() until the results are shown
    const std::vector<learner::Result>& results() const { return results_; }
    const learner::Data& data() const { return data_; }
    QString rankingText(int mode) const;  // 0 labels, 1 trend, 2 without labels: "name value, ..."
    int useSelectedInPipeline();  // row of the new block, -1 if none
    QString statusText() const;

public slots:
    void refreshSources();

signals:
    void finished();
    void usedInPipeline(int row);

private:
    struct Outcome {
        learner::Data data;
        std::vector<learner::Result> results;
    };
    void showSegments();
    void showResults();
    void showSelected();
    void addSimulated();
    void addRecording();

    Project* project_;
    PipelinePage* pipeline_;
    QComboBox *source_, *preset_, *split_, *rankBy_ = nullptr;
    void showRanking();
    QSpinBox* frames_;
    QPushButton *runBtn_, *useBtn_, *searchBtn_ = nullptr;
    QSpinBox *maxUs_ = nullptr, *maxKB_ = nullptr;
    void start(bool search);
    QLabel* status_;
    QTableWidget* segTable_;
    QListWidget* models_;
    QTableWidget* resultTable_;
    QTabWidget* tabs_;
    QWidget *confusion_, *ranking_, *scatter_;
    std::vector<python::Segment> segments_;
    std::vector<learner::Result> results_;
    learner::Data data_;
    QFutureWatcher<Outcome> watcher_;
    bool busy_ = false;
};

}  // namespace studio
