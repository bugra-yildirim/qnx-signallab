#pragma once

// A Studio project (*.slproj): the pipeline, what its blocks learned, and the recording
// used in the workspace. Target settings are per machine and live in QSettings.

#include <nlohmann/json.hpp>

#include <QElapsedTimer>
#include <QObject>
#include <QString>

#include <vector>

namespace studio {

class Project : public QObject {
    Q_OBJECT
public:
    explicit Project(QObject* parent = nullptr);

    // A new project from a pipeline file (e.g. an example).
    void fromPipelineFile(const QString& path);
    void load(const QString& path);  // *.slproj
    void save(const QString& path);

    const QString& path() const { return path_; }
    QString name() const;
    bool modified() const { return modified_; }

    // Pipeline as edited (without learned values).
    const nlohmann::json& pipeline() const { return pipeline_; }
    void setPipeline(const nlohmann::json& p);

    // Learned parameters per block id.
    const nlohmann::json& learned() const { return learned_; }
    void setLearned(const nlohmann::json& l);
    bool needsFit() const;  // has fittable blocks without learned values

    // Pipeline ready to run: learned values merged into the block parameters.
    nlohmann::json pipelineForRun() const;
    // A recording named without a folder, looked up in: the project's folder, examples and
    // examples/recordings, models and data (the installed demo data), Documents/SignalLab/data, and the folders in SIGNALLAB_DATA.
    QString resolveDataFile(const QString& name) const;

    const QString& recording() const { return recording_; }
    void setRecording(const QString& path);

    // Undo / redo of pipeline edits (every edit goes through setPipeline). Edits that follow
    // each other within a second (typing a value, a spin box) are one step. Opening a
    // pipeline or a project starts a new history.
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    void undo();
    void redo();
    // Ends the current coalescing window: the next edit is its own step.
    void breakUndoGroup() { groupOpen_ = false; }

signals:
    void historyChanged();
    void pipelineChanged();
    void learnedChanged();
    void loaded();
    void modifiedChanged(bool);

private:
    void setModified(bool m);
    // ml.onnx blocks that name a model file get the model itself (models/ next to the file,
    // or the data folders), so it travels with the pipeline.
    void embedModels(const QString& baseDir);

    QString path_;
    nlohmann::json pipeline_;
    nlohmann::json learned_ = nlohmann::json::object();
    QString recording_;
    bool modified_ = false;

    struct State {
        nlohmann::json pipeline, learned;
    };
    std::vector<State> undo_, redo_;
    QElapsedTimer lastEdit_;
    bool groupOpen_ = false;
    void clearHistory();
    void restore(const State& s);
};

QString toQ(const std::string& s);
std::string fromQ(const QString& s);

}  // namespace studio
