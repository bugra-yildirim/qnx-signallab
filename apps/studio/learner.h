#pragma once

// Learner: compare AI blocks on labelled data. Frames come from labelled segments (simulator
// scenarios or recording ranges). Two ways to hold out test data:
//   - unseen segments: the last segment of every label tests, the others train. Nothing of a
//     test segment was seen in training (another bearing, another run, another unit).
//   - within segments: the first 70 % of every segment trains, the last 30 % tests, in time
//     order. Neighbouring frames of one recording are similar, so this is optimistic for real
//     data (docs/ALGORITHM_ANALYSIS.md §6.4-6.5).
// Automatic: unseen segments when the data are recordings and every label has two or more
// segments; otherwise within segments. Models are trained in Python and evaluated in the C++
// engine that runs on QNX.

#include "pythonblocks.h"

#include <nlohmann/json.hpp>

#include <QString>

#include <string>
#include <utility>
#include <vector>

namespace studio::learner {

enum class Split { Automatic, WithinSegments, UnseenSegments };

struct Data {
    python::TrainingData frames;  // X, names, y (label per frame), classes (labels in segment order)
    std::vector<int> segment;     // segment index per frame
    std::vector<bool> test;       // held out for testing
    bool unseen = false;          // test frames come from segments not used for training
    QString splitNote;            // how the test data were held out, for the user
    std::vector<std::pair<std::string, double>> ranking;  // features by Fisher score, best first
    // Health-indicator quality, each segment taken as one run in time order (Coble & Hines):
    // the mean of monotonicity, trendability and (with two or more segments) prognosability
    std::vector<std::pair<std::string, double>> rankingPrognostic;
    // Without labels: 1 - Laplacian score (features that keep the neighbourhood structure)
    std::vector<std::pair<std::string, double>> rankingUnsupervised;
    QString error;
};

struct HealthMetrics {
    double monotonicity = 0, trendability = 0, prognosability = 0;  // 0 ... 1
    double score = 0;                                                // their mean
};
// Runs: one series per run (unit, recording), oldest first. Monotonicity: |#up - #down| / (n - 1)
// after a 5-point moving average; trendability: |Spearman correlation with time|; both averaged
// over the runs. Prognosability: exp(-spread of the end values / mean |end - start|), with
// start / end the mean of the first / last tenth; 0 with fewer than two runs.
HealthMetrics healthMetrics(const std::vector<std::vector<double>>& runs);

// Collects and splits the data; ranks the features by how well they separate the labels.
Data prepare(const nlohmann::json& pipeline, const std::string& ref, const std::vector<python::Segment>& segments,
             int framesPerSegment, Split split = Split::Automatic);

struct Result {
    QString name, title, task, path;
    nlohmann::json params = nlohmann::json::object();  // the block's settings it was trained with
    bool fits = true;                                    // within the search limits (model search)
    bool ok = false;
    QString error;
    nlohmann::json model;
    std::vector<std::string> labels;          // rows/columns of the confusion matrix
    std::vector<std::vector<int>> confusion;  // [actual][predicted], test frames
    double accuracy = 0, f1 = 0;              // classify; anomaly: of normal vs fault
    double auc = -1;                          // anomaly: area under the ROC curve
    double threshold = 0;                     // anomaly: largest normal training score + half its distance from the median
    double usPerFrame = 0;                    // C++ evaluation time per frame on this PC
    int bytes = 0;                            // model size (JSON)
    double maxDiff = 0;                       // C++ vs Python on the training frames
    int trainFrames = 0, testFrames = 0;
};

// Trains `block` on the training frames (anomaly: only frames with the first label) and
// evaluates it on the test frames.
Result evaluate(const Data& data, const python::BlockFile& block, const nlohmann::json& params = nlohmann::json::object());

// Model search (docs/UPDATE_PACK.md, U30): each AI block with its default settings and with
// each numeric setting halved and doubled (within its range), at most `perBlock` variants;
// a result fits when its C++ time per frame and model size are within the limits (0 = none).
struct Limits {
    double maxUsPerFrame = 0;
    int maxKB = 0;
};
std::vector<nlohmann::json> variants(const nlohmann::json& paramSpecs, int perBlock);
bool fits(const Result& r, const Limits& limits);
// The best result that fits: classifiers by F1, detectors by AUC, then F1; ties: the faster.
int best(const std::vector<Result>& results);

QString summary(const Result& r);  // one line for the console

}  // namespace studio::learner
