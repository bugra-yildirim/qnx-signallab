#pragma once

// Python blocks in Studio (docs/adr/004-python-worker.md, docs/adr/005-python-blocks.md):
// finding the interpreter, running design-time jobs in a separate process, collecting
// training data from the simulated board, and checking a trained model against Python.
// All functions here are synchronous; pages call them through QtConcurrent.

#include <nlohmann/json.hpp>

#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

namespace studio::python {

// ---- Interpreter and SDK

QString interpreter();             // "" if none found (see ADR-004 for the search order)
QStringList interpreterArgs();     // e.g. {"-3"} for the py launcher
QString sdkDir();                  // folder holding the signallab package
QString userBlocksDir();           // Documents/SignalLab/blocks
QString venvDir();                 // Documents/SignalLab/python
void setInterpreter(const QString& path);
QString configuredInterpreter();  // the one chosen in Preferences ("" = automatic)

struct Check {
    bool ok = false;
    QString text;  // "Python 3.12 · scikit-learn 1.9.1" or what is missing
};
Check check();  // runs the interpreter once; cached until setInterpreter() or setup

// Creates the venv and installs the locked requirements (downloads packages).
Check setupEnvironment(const std::function<void(const QString&)>& progress);

// ---- Jobs

struct Result {
    bool ok = false;
    nlohmann::json data;  // the worker's result document
    QString error;
};
Result run(const QString& command, const nlohmann::json& job, int timeoutMs = 120000);

// describe: the block's identity, task and settings from its code.
Result describe(const QString& name, const QString& code);

// ---- Block files

struct BlockFile {
    QString path, name;  // name: file name, e.g. isolation_forest.slblock.py
    QString code;
    nlohmann::json block;  // describe() result shipped next to the file (<stem>.block.json), may be null
    nlohmann::json model;  // pretrained model shipped next to the file (<stem>.model.json), may be null
    bool example = false;
};
std::vector<BlockFile> blockFiles();  // examples/blocks first, then the user's blocks
BlockFile readBlockFile(const QString& path);

// ---- Training

struct TrainingData {
    std::vector<std::vector<double>> X;
    std::vector<std::string> names;
    std::vector<std::string> y;        // labels (classify), empty otherwise
    std::vector<std::string> classes;
    QString source;
    QString error;
};
// A labelled piece of data: a scenario on the simulated board, or a time range of a recording
// (which then replaces the pipeline's sensor source).
struct Segment {
    QString label;
    bool recording = false;
    QStringList commands;  // simulator: board commands, e.g. "imbalance 0.5"
    double duty = 83.3;    // simulator: fan PWM duty in %
    QString path;          // recording: CSV file
    double t0 = 0, t1 = 0; // recording: seconds of the recording (t1 <= 0: to the end)
    QString describe() const;
};
std::vector<Segment> defaultSegments(const QString& task);  // what Train uses

// Runs `pipeline` (with learned values, output blocks left out) once per segment and records
// output `ref` ("block.port", Features) for up to `framesPerSegment` frames each. `segmentOf`
// receives the segment index of every frame.
TrainingData collectSegments(const nlohmann::json& pipeline, const std::string& ref, const std::vector<Segment>& segments,
                             int framesPerSegment, std::vector<int>* segmentOf = nullptr);

// The input features of block `row`: healthy frames for anomaly/transform blocks, labelled
// frames of the default segments for classifiers.
TrainingData collect(const nlohmann::json& pipeline, int row, const QString& task, int framesPerScenario);

struct Training {
    bool ok = false;
    QString error;
    nlohmann::json model;  // with model["trained"]["check"]
    double maxDiff = 0;    // C++ engine vs Python on the training frames
    int frames = 0;
};
// collect + worker train + check: the model to store as the block's learned value.
Training train(const nlohmann::json& pipeline, int row, int framesPerScenario = 150);

// ---- ONNX models (docs/adr/008-onnx.md)

struct OnnxCheck {
    bool ok = false;
    QString error;
    double maxRel = 0;      // max |C++ - ONNX Runtime| / max(1, max |ONNX Runtime|) over the frames
    int frames = 0;
    double usPerFrame = 0;  // the C++ interpreter on this PC
    QString runtime;        // "onnxruntime 1.32.0"
    nlohmann::json toJson() const;
};
// Collects the input of ml.onnx block `row` on the simulated board (healthy and faulty
// scenarios), runs the model in the C++ interpreter and in ONNX Runtime, compares, and times
// the interpreter.
OnnxCheck checkOnnx(const nlohmann::json& pipeline, int row, int framesPerSegment = 20);
// Description of an ml.onnx block's model from its parameter ("name · producer · summary").
QString onnxSummary(const nlohmann::json& onnxParam, QString* error = nullptr);

// One-line description of a trained model ("IsolationForest · scikit-learn 1.9.1 · 300 frames ·
// Python = C++ (max 2e-16)").
QString modelSummary(const nlohmann::json& model);

}  // namespace studio::python
