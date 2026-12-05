#pragma once

// Pipeline editor: block catalogue, ordered block list with input wiring, generated settings,
// continuous validation, local runs on the simulated board and baseline learning.

#include "pythonblocks.h"

#include <nlohmann/json.hpp>

#include <QFutureWatcher>
#include <QWidget>

#include <map>
#include <mutex>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QScrollArea;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace studio {

class FlowView;
class ParamForm;
class PlotWidget;
class Project;

// The I/O backend is process-wide: code that sets it and loads a pipeline holds this lock.
std::mutex& backendMutex();

class PipelinePage : public QWidget {
    Q_OBJECT
public:
    PipelinePage(Project* project, QWidget* parent = nullptr);

    // Validates the current pipeline; returns the error message or "" if it loads.
    QString validate();

    // Edit menu: the selected block to the clipboard (JSON, "signallab.block/1"); a block from
    // the clipboard after the selected one (new id, inputs to later blocks left open); both.
    QString copySelected() const;
    int pasteBlock();      // row of the new block, -1 if the clipboard holds none
    int duplicateSelected();
    // Editing on the data-flow diagram: connects an output of `fromRow` to an input of `toRow`
    // (types must match). `choice` picks among several possible pairs (-1: ask). When `toRow`
    // runs before `fromRow`, it moves below it (with the blocks that depend on it). A connection
    // that would make a loop is refused. Returns "" or why not.
    QString connectBlocks(int fromRow, int toRow, int choice = -1);
    void disconnectInput(int row, const QString& port);
    FlowView* flowView() const { return flow_; }

    // Programmatic control (screenshots, demos).
    void runLocal() { startRun(false); }
    void learnBaseline() { startRun(true); }
    void setFitFrames(int frames);  // frames the baseline is learned from
    QString statusText() const;
    // The last local run: the values of one output ("block.port" or "block.port: feature"), one per step.
    std::vector<double> lastRunSeries(const QString& name) const;
    double lastRunPeriod() const { return result_.period; }
    PlotWidget* resultPlotWidget() const { return resultPlot_; }
    // The last run's spectrum maps: "spec.out" -> columns (steps) x bins
    int resultMapCount() const { return static_cast<int>(result_.maps.size()); }
    // One column per recorded step (every `stride`-th), one row per bin; empty if not recorded
    std::vector<std::vector<float>> lastRunMap(const QString& ref, bool* orders = nullptr, double* rowWidth = nullptr,
                                               double* columnStep = nullptr) const;
    const class Spectrogram* resultMapWidget() const { return resultMap_; }
    const std::vector<std::pair<double, double>>& lastRunAlarms() const { return result_.alarms; }  // s
    std::uint64_t lastRunSteps() const { return result_.steps; }
    // Row of the block with this id, -1 if none.
    int rowOf(const QString& id) const;

    // For the other pages (filter designer, pin panel).
    int selectedBlock() const { return selected(); }
    void selectBlock(int row) { select(row); }
    // Inserts a block after the selected one, inputs wired automatically; returns its row.
    int insertBlock(const std::string& type, const nlohmann::json& params);
    // Sets parameters of block `row`; values equal to the default are removed from the file.
    void setBlockParams(int row, const nlohmann::json& params);
    // Python blocks (docs/adr/005-python-blocks.md)
    // After the selected block; `model` (if given) or the shipped model becomes its learned value.
    int addPythonBlock(const QString& path, const nlohmann::json& model = nlohmann::json(),
                       const nlohmann::json& pythonParams = nlohmann::json::object());
    void trainPython(int row);                // collect frames, train in Python, check against C++
    bool training() const;
    QString pythonStatus() const;
    void setPythonCode(int row, const QString& code, const nlohmann::json& spec);
    void reloadPythonCatalogue();
    // ONNX models (docs/adr/008-onnx.md): a block after the selected one with the model inside
    int addOnnxBlock(const QString& path);
    bool replaceOnnx(int row, const QString& path);
    void checkOnnx(int row);  // C++ interpreter vs ONNX Runtime on simulated frames, and timing
    bool checkingOnnx() const;
    QString onnxStatus() const;
    void showDataFlow();
    void showLastRun();
    bool showSignal(const QString& name);  // in the Last run plot; false if the run has no such signal
    // Threshold suggestion for the selected threshold block from the healthy part of the last
    // local run (before the injected fault): 1.5 x the largest healthy value. NaN if none.
    double suggestedThreshold() const { return suggestValue_; }
    void applySuggestedThreshold();
    // Settings edited in the form are applied by Save, by selecting another block, by a run and
    // when the page is left or the project saved (not at every change: each change re-checks the
    // whole pipeline, which reads its recordings). True if there were edits to apply.
    bool applyEdits();
    bool hasUnsavedEdits() const { return editRow_ >= 0; }

signals:
    void runFinished();
    void trainingFinished(bool ok, const QString& message);
    void onnxChecked(bool ok, const QString& message);
    void editPython(int row);

public slots:
    void refresh();

protected:
    void hideEvent(QHideEvent* e) override;

private:
    void setEdited(int row);
    void clearEdits();
    int mergeEdits(nlohmann::json& pipeline);  // puts the unsaved edits into `pipeline`; their row or -1
    QScrollArea* detailScroll_ = nullptr;
    QPushButton* batchBtn_ = nullptr;
    bool tableSteps_ = false;  // the pipeline plays table / text rows: the x axis counts steps  // the block inspector; back to the top on a new block
    struct RunResult {
        QString error;
        double period = 0;
        nlohmann::json learned;
        std::vector<std::string> names;           // plottable signals ("block.port" or "block.port:feature")
        std::vector<std::vector<double>> values;  // one vector per name
        std::vector<std::pair<double, double>> alarms;
        std::uint64_t steps = 0;
        double ms = 0;
        double healthyUntil = 0;  // s; the fault injection time, or the end of the run
        bool offline = false;     // fed by a recording: played to its end
        // Spectrum outputs over the run (waterfall; an order map behind order tracking)
        struct Map {
            std::string name;
            bool orders = false;
            double binWidth = 0;  // Hz or orders per row
            std::uint64_t stride = 1;  // steps per column
            std::size_t pool = 1;      // spectrum bins per row (spectra longer than 512 bins)
            std::vector<std::vector<float>> columns;
        };
        std::vector<Map> maps;
    };

    nlohmann::json& blocks();
    int selected() const;
    void select(int row);
    void showBlock(int row);
    void commit(const nlohmann::json& pipeline, int keepRow, bool structural = false);
    int addBlock(const std::string& type, const nlohmann::json& params = nlohmann::json::object(), const std::string& idBase = "");
    void showPythonBlock(int row);
    void removeBlock();
    void moveBlock(int delta);
    // Sets input `port` of block `row` to `ref` ("id.port" or ""), moving blocks so that every
    // block runs after its sources; "" or why not (a loop).
    QString wireInput(int row, const std::string& port, const std::string& ref);
    void renameBlock(const QString& id);
    void startRun(bool fitOnly);
    void showResult();
    void updateSuggestion();

    Project* project_;
    nlohmann::json catalog_;
    std::map<std::string, nlohmann::json> byType_;

    QTreeWidget* tree_;
    QListWidget* list_;
    QLabel* blockTitle_;
    QLabel* blockDesc_;
    QLineEdit* blockId_;
    QFormLayout* inputs_;
    ParamForm* params_;
    QLabel* status_;
    QLabel* learnedLabel_;
    QDoubleSpinBox* runSeconds_;
    QCheckBox* injectOn_;
    QDoubleSpinBox* injectAt_;
    QDoubleSpinBox* injectAmount_;
    QSpinBox* fitFrames_;
    QPushButton* runBtn_;
    QPushButton* fitBtn_;
    QComboBox* resultSignal_;
    PlotWidget* resultPlot_;
    class Spectrogram* resultMap_ = nullptr;
    FlowView* flow_;
    QTabWidget* tabs_;
    QGroupBox *paramsBox_, *pyBox_;
    ParamForm* pyForm_;
    QLabel *pyTitle_, *pyStatus_;
    QPushButton *trainBtn_, *editBtn_, *copyBtn_;
    QGroupBox* onnxBox_;
    QLabel *onnxInfo_, *onnxStatus_;
    QPushButton *onnxCheckBtn_, *onnxReplaceBtn_;
    QFutureWatcher<python::OnnxCheck> onnxWatcher_;
    int onnxRow_ = -1;
    std::string onnxId_;
    void showOnnxBlock(int row);
    QTreeWidgetItem* aiCategory_ = nullptr;
    QFutureWatcher<python::Training> trainWatcher_;
    int trainRow_ = -1;
    std::string trainId_;
    QGroupBox* suggestBox_;
    QLabel* suggestText_;
    double suggestValue_;
    int suggestRow_ = -1;

    QFutureWatcher<RunResult> watcher_;
    RunResult result_;
    bool building_ = false;
    bool keepForm_ = false;  // next refresh keeps the settings form (the user is editing it)
    int pendingRow_ = -1;    // row to select after the next refresh
    // Edits of the settings form not applied yet (Save)
    int editRow_ = -1;
    std::string editId_;
    bool editMain_ = false, editPy_ = false;
    nlohmann::json editParams_, editPyParams_;
    QPushButton* saveBtn_ = nullptr;
    QLabel* saveHint_ = nullptr;
};

}  // namespace studio
