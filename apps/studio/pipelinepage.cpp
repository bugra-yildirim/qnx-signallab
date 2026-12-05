#include "pipelinepage.h"
#include <QMenu>
#include <QCursor>

#include "signallab/ml/onnx.hpp"

#include "batch.h"
#include "console.h"
#include "flowview.h"
#include "paramform.h"
#include "plotwidget.h"
#include "spectrogram.h"
#include "project.h"
#include "theme.h"
#include "ui.h"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"

#include <QApplication>
#include <QClipboard>
#include <cctype>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QCryptographicHash>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <set>

namespace studio {

using nlohmann::json;

namespace {

QColor categoryColor(const std::string& c) { return Theme::category(QString::fromStdString(c)); }

// The I/O backend is process-wide: validation (UI thread), local runs and training (worker
// threads) must not swap it between setting it and loading the pipeline.
std::mutex& g_backendMutex = backendMutex();

bool accepts(const json& inputSpec, const std::string& type) {
    for (const auto& a : inputSpec.value("accepts", json::array({inputSpec.value("type", "")}))) {
        if (a.get<std::string>() == type) return true;
    }
    return false;
}

// Rows of the blocks a block takes its inputs from (only references to existing blocks).
std::vector<std::set<int>> inputRows(const json& blocks) {
    const int n = static_cast<int>(blocks.size());
    std::map<std::string, int> row;
    for (int i = 0; i < n; ++i) row[blocks[i].value("id", "")] = i;
    std::vector<std::set<int>> deps(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const json ins = blocks[i].value("inputs", json::object());
        if (!ins.is_object()) continue;
        for (auto it = ins.begin(); it != ins.end(); ++it) {
            if (!it.value().is_string()) continue;
            const std::string ref = it.value().get<std::string>();
            const auto r = row.find(ref.substr(0, ref.find('.')));
            if (r != row.end() && r->second != i) deps[static_cast<std::size_t>(i)].insert(r->second);
        }
    }
    return deps;
}

// The rows that take data from `row`, directly or through other blocks: connecting `row` to one
// of them would make a loop.
std::set<int> dependantRows(const json& blocks, int row) {
    const auto deps = inputRows(blocks);
    std::set<int> out;
    bool grew = true;
    while (grew) {
        grew = false;
        for (int i = 0; i < static_cast<int>(deps.size()); ++i) {
            if (i == row || out.count(i)) continue;
            for (int d : deps[static_cast<std::size_t>(i)]) {
                if (d == row || out.count(d)) {
                    out.insert(i);
                    grew = true;
                    break;
                }
            }
        }
    }
    return out;
}

// Puts every block after the blocks it takes inputs from, keeping the order otherwise (stable
// topological sort). Returns false, leaving `blocks` unchanged, when the inputs form a loop.
bool orderByInputs(json& blocks) {
    const auto deps = inputRows(blocks);
    const int n = static_cast<int>(blocks.size());
    std::vector<bool> placed(static_cast<std::size_t>(n), false);
    json out = json::array();
    for (int k = 0; k < n; ++k) {
        int pick = -1;
        for (int i = 0; i < n && pick < 0; ++i) {
            if (placed[static_cast<std::size_t>(i)]) continue;
            bool ready = true;
            for (int d : deps[static_cast<std::size_t>(i)]) ready = ready && placed[static_cast<std::size_t>(d)];
            if (ready) pick = i;
        }
        if (pick < 0) return false;
        placed[static_cast<std::size_t>(pick)] = true;
        out.push_back(blocks[pick]);
    }
    blocks = std::move(out);
    return true;
}

int rowOfId(const json& blocks, const std::string& id) {
    for (int i = 0; i < static_cast<int>(blocks.size()); ++i) {
        if (blocks[i].value("id", "") == id) return i;
    }
    return -1;
}

}  // namespace

std::mutex& backendMutex() {
    static std::mutex m;
    return m;
}

PipelinePage::PipelinePage(Project* project, QWidget* parent) : QWidget(parent), project_(project) {
    catalog_ = signallab::blocks::builtin_registry().catalog_json();
    for (const auto& b : catalog_["blocks"]) byType_[b["id"].get<std::string>()] = b;

    auto* heading = new QLabel("Pipeline");
    heading->setProperty("role", "heading");
    auto* hint = new QLabel("Double-click a block in the catalogue to add it after the selected one. "
                            "Blocks run top to bottom; a block runs after the blocks it takes its inputs from "
                            "(connecting it to a block further down moves it there).");
    hint->setProperty("role", "hint");
    hint->setWordWrap(true);

    // Catalogue
    tree_ = new QTreeWidget;
    tree_->setObjectName("blockCatalog");
    tree_->setHeaderHidden(true);
    std::map<std::string, QTreeWidgetItem*> cats;
    const std::vector<std::string> order = {"Source", "Filter", "Analysis", "Features", "Detect", "AI", "Prognosis", "Output"};
    for (const auto& c : order) {
        auto* it = new QTreeWidgetItem(tree_, QStringList(toQ(c)));
        it->setForeground(0, categoryColor(c));
        it->setFlags(Qt::ItemIsEnabled);
        cats[c] = it;
    }
    for (const auto& b : catalog_["blocks"]) {
        const std::string c = b.value("category", "Other");
        if (!cats.count(c)) cats[c] = new QTreeWidgetItem(tree_, QStringList(toQ(c)));
        auto* it = new QTreeWidgetItem(cats[c], QStringList(toQ(b.value("title", ""))));
        it->setData(0, Qt::UserRole, toQ(b["id"].get<std::string>()));
        QString tip = toQ(b["id"].get<std::string>()) + "\n" + toQ(b.value("description", ""));
        if (b.value("hardware", false)) tip += "\nUses the board (sensor / pins).";
        it->setToolTip(0, tip);
    }
    aiCategory_ = cats["AI"];
    reloadPythonCatalogue();
    for (auto& kv : cats) if (kv.second->childCount() == 0) delete kv.second;
    tree_->expandAll();
    auto* addBtn = new QPushButton("Add ▸");
    auto* catBox = new QGroupBox("Block catalogue");
    auto* catLay = new QVBoxLayout(catBox);
    catLay->addWidget(tree_);
    catLay->addWidget(addBtn);

    // Block list
    list_ = new QListWidget;
    list_->setObjectName("blockList");
    auto* rmBtn = new QPushButton("Remove");
    auto* upBtn = new QPushButton("▲");
    auto* downBtn = new QPushButton("▼");
    auto* listBtns = new QHBoxLayout;
    listBtns->addWidget(upBtn);
    listBtns->addWidget(downBtn);
    listBtns->addStretch();
    listBtns->addWidget(rmBtn);
    auto* listBox = new QGroupBox("Blocks (run order)");
    auto* listLay = new QVBoxLayout(listBox);
    listLay->addWidget(list_);
    listLay->addLayout(listBtns);

    // Selected block
    blockTitle_ = new QLabel;
    blockTitle_->setProperty("role", "heading");
    blockDesc_ = new QLabel;
    blockDesc_->setWordWrap(true);
    blockDesc_->setProperty("role", "hint");
    blockId_ = new QLineEdit;
    auto* inputsBox = new QGroupBox("Inputs");
    inputs_ = new QFormLayout(inputsBox);
    paramsBox_ = new QGroupBox("Settings");
    params_ = new ParamForm;
    auto* pl = new QVBoxLayout(paramsBox_);
    pl->addWidget(params_);
    // Python block: its settings, training and the Python = C++ check
    pyBox_ = new QGroupBox("Python block");
    pyTitle_ = new QLabel;
    pyTitle_->setWordWrap(true);
    pyTitle_->setTextFormat(Qt::RichText);
    pyForm_ = new ParamForm;
    pyStatus_ = new QLabel("Not trained");
    pyStatus_->setWordWrap(true);
    trainBtn_ = new QPushButton("Train");
    trainBtn_->setProperty("accent", true);
    trainBtn_->setToolTip("Collect frames of the block's input on the simulated board, train the block's Python code, "
                          "and check the model in the C++ engine against Python");
    editBtn_ = new QPushButton("Edit code");
    copyBtn_ = new QPushButton("Copy to my blocks");
    copyBtn_->setToolTip("Save this block's code as your own block (Documents\\SignalLab\\blocks) to change it");
    auto* pyl = new QVBoxLayout(pyBox_);
    pyl->addWidget(pyTitle_);
    pyl->addWidget(pyForm_);
    pyl->addWidget(pyStatus_);
    auto* pyButtons = new QHBoxLayout;
    pyButtons->addWidget(trainBtn_);
    pyButtons->addWidget(editBtn_);
    pyButtons->addWidget(copyBtn_);
    pyButtons->addStretch(1);
    pyl->addLayout(pyButtons);
    pyBox_->hide();
    // ONNX model: what it is, the check against ONNX Runtime, the time per frame
    onnxBox_ = new QGroupBox("ONNX model");
    onnxInfo_ = new QLabel;
    onnxInfo_->setWordWrap(true);
    onnxInfo_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    onnxStatus_ = new QLabel("Not checked");
    onnxStatus_->setWordWrap(true);
    onnxCheckBtn_ = new QPushButton("Check against ONNX Runtime");
    onnxCheckBtn_->setProperty("accent", true);
    onnxCheckBtn_->setToolTip("Run the model on frames of its input from the simulated board, in SignalLab's C++ interpreter "
                              "and in ONNX Runtime (Python), compare, and time the interpreter");
    onnxReplaceBtn_ = new QPushButton("Replace model…");
    auto* onl = new QVBoxLayout(onnxBox_);
    onl->addWidget(onnxInfo_);
    onl->addWidget(onnxStatus_);
    auto* onButtons = new QHBoxLayout;
    onButtons->addWidget(onnxCheckBtn_);
    onButtons->addWidget(onnxReplaceBtn_);
    onButtons->addStretch(1);
    onl->addLayout(onButtons);
    onnxBox_->hide();
    auto* detail = new QWidget;
    auto* dl = new QVBoxLayout(detail);
    auto* idRow = new QFormLayout;
    idRow->addRow("Block id", blockId_);
    dl->addWidget(blockTitle_);
    dl->addWidget(blockDesc_);
    dl->addLayout(idRow);
    dl->addWidget(inputsBox);
    suggestValue_ = std::numeric_limits<double>::quiet_NaN();
    suggestBox_ = new QGroupBox("Threshold from healthy data");
    suggestText_ = new QLabel;
    suggestText_->setWordWrap(true);
    auto* suggestApply = new QPushButton("Apply suggestion");
    auto* sl = new QVBoxLayout(suggestBox_);
    sl->addWidget(suggestText_);
    sl->addWidget(suggestApply, 0, Qt::AlignLeft);
    suggestBox_->hide();
    connect(suggestApply, &QPushButton::clicked, this, &PipelinePage::applySuggestedThreshold);
    dl->addWidget(suggestBox_);  // above the settings it changes, so it is seen without scrolling
    dl->addWidget(paramsBox_);
    dl->addWidget(pyBox_);
    // Save: settings are applied here, not at every change
    saveBtn_ = new QPushButton("Save");
    saveBtn_->setProperty("accent", true);
    saveBtn_->setToolTip("Apply the changed settings to the pipeline (also done when you select another block, run, "
                         "or leave this page)");
    saveHint_ = new QLabel;
    saveHint_->setProperty("role", "hint");
    saveHint_->setWordWrap(true);
    auto* saveRow = new QHBoxLayout;
    saveRow->addWidget(saveBtn_);
    saveRow->addWidget(saveHint_, 1);
    dl->addLayout(saveRow);
    connect(saveBtn_, &QPushButton::clicked, this, [this] { applyEdits(); });
    clearEdits();
    dl->addWidget(onnxBox_);
    dl->addStretch();
    auto* scroll = new QScrollArea;
    detailScroll_ = scroll;
    scroll->setWidgetResizable(true);
    scroll->setWidget(detail);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMinimumWidth(300);  // the block inspector is never squeezed until its text is cut

    auto* top = new QSplitter(Qt::Horizontal);
    top->addWidget(catBox);
    top->addWidget(listBox);
    top->addWidget(scroll);
    top->setStretchFactor(0, 2);
    top->setStretchFactor(1, 2);
    top->setStretchFactor(2, 3);

    // Validation and runs
    status_ = new QLabel;
    status_->setWordWrap(true);
    learnedLabel_ = new QLabel;
    learnedLabel_->setProperty("role", "hint");
    learnedLabel_->setWordWrap(true);
    runSeconds_ = new QDoubleSpinBox;
    runSeconds_->setRange(1, 3600);
    runSeconds_->setValue(30);
    runSeconds_->setSuffix(" s");
    injectOn_ = new QCheckBox("Inject imbalance");
    injectOn_->setChecked(true);
    injectAmount_ = new QDoubleSpinBox;
    injectAmount_->setRange(0, 5);
    injectAmount_->setDecimals(2);
    injectAmount_->setValue(0.5);
    injectAmount_->setSuffix(" g");
    injectAt_ = new QDoubleSpinBox;
    injectAt_->setRange(0, 3600);
    injectAt_->setValue(15);
    injectAt_->setPrefix("at ");
    injectAt_->setSuffix(" s");
    fitFrames_ = new QSpinBox;
    fitFrames_->setRange(2, 100000);
    fitFrames_->setValue(20);
    fitFrames_->setSuffix(" frames");
    runBtn_ = new QPushButton("Run on Windows (simulated board)");
    runBtn_->setProperty("accent", true);
    fitBtn_ = new QPushButton("Learn baseline");
    fitBtn_->setToolTip("Learn the fittable blocks (e.g. z-score) from healthy data on the simulated board");

    batchBtn_ = new QPushButton("Batch run…");
    batchBtn_->setToolTip("Run the pipeline over every recording in a folder (its file source reads each file)");
    connect(batchBtn_, &QPushButton::clicked, this, [this] {
        auto* d = new BatchDialog(project_, this);
        d->setAttribute(Qt::WA_DeleteOnClose);
        d->show();
    });
    auto* runRow = new QHBoxLayout;
    runRow->addWidget(fitBtn_);
    runRow->addWidget(fitFrames_);
    runRow->addSpacing(16);
    runRow->addWidget(runBtn_);
    runRow->addWidget(runSeconds_);
    runRow->addWidget(injectOn_);
    runRow->addWidget(injectAmount_);
    runRow->addWidget(injectAt_);
    runRow->addStretch();
    runRow->addWidget(batchBtn_);

    resultSignal_ = new QComboBox;
    resultSignal_->setMinimumWidth(240);
    resultPlot_ = new PlotWidget;
    resultPlot_->setTitle("Result of the last local run");
    resultPlot_->setXLabel("s");
    resultPlot_->addSeries("value", Theme::signal());
    auto* resRow = new QHBoxLayout;
    resRow->addWidget(new QLabel("Show"));
    resRow->addWidget(resultSignal_);
    resRow->addStretch();

    resultMap_ = new Spectrogram;
    resultMap_->setVisible(false);
    auto* runTab = new QWidget;
    auto* rl = new QVBoxLayout(runTab);
    rl->setContentsMargins(0, 4, 0, 0);
    rl->addLayout(resRow);
    rl->addWidget(resultPlot_, 1);
    rl->addWidget(resultMap_, 1);
    flow_ = new FlowView;
    tabs_ = new QTabWidget;
    tabs_->addTab(flow_, "Data flow");
    tabs_->addTab(runTab, "Last run");

    auto* bottom = new QWidget;
    auto* bl = new QVBoxLayout(bottom);
    bl->setContentsMargins(0, 0, 0, 0);
    bl->addWidget(status_);
    bl->addWidget(learnedLabel_);
    bl->addLayout(runRow);
    bl->addWidget(tabs_, 1);

    auto* vsplit = new QSplitter(Qt::Vertical);
    vsplit->addWidget(top);
    vsplit->addWidget(bottom);
    vsplit->setStretchFactor(0, 3);
    vsplit->setStretchFactor(1, 2);

    auto* lay = new QVBoxLayout(this);
    lay->addWidget(heading);
    lay->addWidget(hint);
    lay->addWidget(vsplit, 1);

    auto addItem = [this](QTreeWidgetItem* it) {
        if (!it) return;
        const QString t = it->data(0, Qt::UserRole).toString();
        if (t.startsWith("py:")) addPythonBlock(t.mid(3));
        else if (!t.isEmpty()) addBlock(fromQ(t));
    };
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, addItem);
    connect(addBtn, &QPushButton::clicked, this, [this, addItem] { addItem(tree_->currentItem()); });
    connect(pyForm_, &ParamForm::changed, this, [this](const json& p) {
        const int r = selected();
        if (r < 0) return;
        editPyParams_ = p;
        editPy_ = true;
        setEdited(r);
    });
    connect(trainBtn_, &QPushButton::clicked, this, [this] { trainPython(selected()); });
    connect(editBtn_, &QPushButton::clicked, this, [this] { emit editPython(selected()); });
    connect(copyBtn_, &QPushButton::clicked, this, [this] {
        const int r = selected();
        if (r < 0) return;
        const json py = project_->pipeline()["blocks"][r].value("params", json::object()).value("python", json::object());
        QDir().mkpath(python::userBlocksDir());
        QString name = toQ(py.value("name", "block.slblock.py"));
        QString stem = name;
        stem.chop(QString(".slblock.py").size());
        QString path = QDir(python::userBlocksDir()).filePath(name);
        for (int n = 2; QFileInfo::exists(path); ++n) path = QDir(python::userBlocksDir()).filePath(QString("%1_%2.slblock.py").arg(stem).arg(n));
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write(QByteArray::fromStdString(py.value("code", "")));
        f.close();
        json pipe = project_->pipeline();
        pipe["blocks"][r]["params"]["python"]["name"] = fromQ(QFileInfo(path).fileName());
        commit(pipe, r);
        reloadPythonCatalogue();
        postConsole(ConsoleLevel::Good, "Copied to " + QFileInfo(path).fileName() + " in your blocks folder; edit it with Edit code");
        emit editPython(r);
    });
    connect(&trainWatcher_, &QFutureWatcher<python::Training>::finished, this, [this] {
        const python::Training t = trainWatcher_.result();
        trainBtn_->setEnabled(true);
        QString msg;
        if (t.ok) {
            json l = project_->learned();
            l[trainId_] = t.model;
            project_->setLearned(l);
            msg = QString("Trained %1: %2").arg(toQ(trainId_), python::modelSummary(t.model));
            postConsole(t.maxDiff <= 1e-9 ? ConsoleLevel::Good : ConsoleLevel::Warn, msg);
        } else {
            msg = QString("Training %1 failed: %2").arg(toQ(trainId_), t.error);
            postConsole(ConsoleLevel::Error, msg);
        }
        if (selected() == trainRow_) showPythonBlock(trainRow_);
        if (!t.ok) pyStatus_->setText("<span style='color:" + Theme::alarm().name() + "'>" + t.error.toHtmlEscaped() + "</span>");
        validate();
        emit trainingFinished(t.ok, msg);
    });
    connect(onnxCheckBtn_, &QPushButton::clicked, this, [this] { checkOnnx(selected()); });
    connect(onnxReplaceBtn_, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, "Replace the ONNX model", QString(), "ONNX models (*.onnx)");
        if (!path.isEmpty()) replaceOnnx(selected(), path);
    });
    connect(&onnxWatcher_, &QFutureWatcher<python::OnnxCheck>::finished, this, [this] {
        const python::OnnxCheck c = onnxWatcher_.result();
        onnxCheckBtn_->setEnabled(true);
        json pipe = project_->pipeline();
        const int row = rowOf(toQ(onnxId_));
        QString msg;
        if (row >= 0) {
            pipe["blocks"][row]["params"]["onnx"]["check"] = c.toJson();
            commit(pipe, selected());
        }
        if (c.ok) {
            msg = QString("%1: ONNX Runtime = SignalLab C++ on %2 frames (max relative difference %3), %4 µs per frame")
                      .arg(toQ(onnxId_)).arg(c.frames).arg(c.maxRel, 0, 'g', 2).arg(c.usPerFrame, 0, 'f', 1);
            postConsole(ConsoleLevel::Good, msg);
        } else {
            msg = QString("%1: check failed: %2").arg(toQ(onnxId_), c.error);
            postConsole(ConsoleLevel::Error, msg);
        }
        if (row >= 0 && selected() == row) showOnnxBlock(row);
        emit onnxChecked(c.ok, msg);
    });
    connect(list_, &QListWidget::currentRowChanged, this, [this](int r) {
        flow_->setSelected(r);
        if (building_) return;
        applyEdits();  // the edits of the block that was selected
        showBlock(r);
    });
    connect(flow_, &FlowView::blockClicked, this, [this](int r) { select(r); });
    connect(flow_, &FlowView::connectRequested, this, [this](int from, int to) {
        const QString err = connectBlocks(from, to);
        if (!err.isEmpty()) postConsole(ConsoleLevel::Warn, "Data flow: " + err);
    });
    connect(flow_, &FlowView::removeRequested, this, [this](int r) {
        select(r);
        removeBlock();
    });
    connect(flow_, &FlowView::duplicateRequested, this, [this](int r) {
        select(r);
        duplicateSelected();
    });
    connect(flow_, &FlowView::disconnectRequested, this, &PipelinePage::disconnectInput);
    connect(project_, &Project::pipelineChanged, this, [this] {
        flow_->setPipeline(project_->pipeline(), byType_);
        flow_->setSelected(selected());
    });
    // Another pipeline opened: the last run belonged to the previous one.
    connect(project_, &Project::loaded, this, [this] {
        if (watcher_.isRunning()) return;
        result_ = RunResult{};
        resultSignal_->clear();
        resultPlot_->clearData();
        resultPlot_->setRegions({});
        resultPlot_->setHLines({});
        resultPlot_->setTitle("");
        tabs_->setCurrentIndex(0);
    });
    flow_->setPipeline(project_->pipeline(), byType_);
    connect(rmBtn, &QPushButton::clicked, this, &PipelinePage::removeBlock);
    connect(upBtn, &QPushButton::clicked, this, [this] { moveBlock(-1); });
    connect(downBtn, &QPushButton::clicked, this, [this] { moveBlock(+1); });
    connect(blockId_, &QLineEdit::editingFinished, this, [this] { renameBlock(blockId_->text().trimmed()); });
    connect(params_, &ParamForm::changed, this, [this](const json& p) {
        const int r = selected();
        if (r < 0) return;
        editParams_ = p;
        editMain_ = true;
        setEdited(r);
    });
    connect(runBtn_, &QPushButton::clicked, this, [this] { startRun(false); });
    connect(fitBtn_, &QPushButton::clicked, this, [this] { startRun(true); });
    connect(&watcher_, &QFutureWatcher<RunResult>::finished, this, [this] {
        result_ = watcher_.result();
        runBtn_->setEnabled(true);
        fitBtn_->setEnabled(true);
        showResult();
        tabs_->setCurrentIndex(1);  // show what the run produced
        emit runFinished();
    });
    connect(resultSignal_, &QComboBox::currentIndexChanged, this, [this] { showResult(); });
    // Queued: a change usually comes from a widget of this page that is still inside its
    // signal; rebuilding synchronously would delete that widget under Qt's feet.
    connect(project_, &Project::pipelineChanged, this, &PipelinePage::refresh, Qt::QueuedConnection);
    connect(project_, &Project::learnedChanged, this, [this] { validate(); });
    refresh();
}

nlohmann::json& PipelinePage::blocks() { return const_cast<json&>(project_->pipeline())["blocks"]; }

int PipelinePage::selected() const { return list_->currentRow(); }

void PipelinePage::select(int row) {
    if (row >= 0 && row < list_->count()) list_->setCurrentRow(row);
}

void PipelinePage::setEdited(int row) {
    editRow_ = row;
    editId_ = project_->pipeline()["blocks"][row].value("id", "");
    saveBtn_->setEnabled(true);
    saveHint_->setText("Changed settings of " + toQ(editId_) + " are not applied yet");
    saveHint_->setStyleSheet(QString("color: %1;").arg(Theme::warn().name()));
}

void PipelinePage::clearEdits() {
    editRow_ = -1;
    editId_.clear();
    editMain_ = editPy_ = false;
    editParams_ = editPyParams_ = json();
    if (saveBtn_) saveBtn_->setEnabled(false);
    if (saveHint_) {
        saveHint_->setText("Change settings, then Save");
        saveHint_->setStyleSheet(QString());
    }
}

int PipelinePage::mergeEdits(json& pipe) {
    if (editRow_ < 0) return -1;
    const int row = rowOfId(pipe["blocks"], editId_);
    const bool main = editMain_, py = editPy_;
    const json params = editParams_, pyParams = editPyParams_;
    clearEdits();
    if (row < 0) return -1;  // the block is gone
    auto& b = pipe["blocks"][row];
    if (main) {
        if (params.empty()) b.erase("params");
        else b["params"] = params;
    }
    if (py) b["params"]["python"]["params"] = pyParams;
    return row;
}

bool PipelinePage::applyEdits() {
    json pipe = project_->pipeline();
    const int row = mergeEdits(pipe);
    if (row < 0 || pipe == project_->pipeline()) return false;  // nothing, or changed and changed back
    const int sel = selected();
    keepForm_ = sel == row;  // the form already shows the new values: do not rebuild it under the user
    commit(pipe, sel >= 0 ? sel : row);
    return true;
}

void PipelinePage::hideEvent(QHideEvent* e) {
    applyEdits();
    QWidget::hideEvent(e);
}

void PipelinePage::refresh() {
    const bool keepForm = keepForm_;
    keepForm_ = false;
    if (!keepForm) clearEdits();  // the form is rebuilt from the pipeline
    const int keep = pendingRow_ >= 0 ? pendingRow_ : std::max(0, selected());
    pendingRow_ = -1;
    building_ = true;
    list_->clear();
    const auto& bl = project_->pipeline()["blocks"];
    for (const auto& b : bl) {
        const std::string type = b.value("type", "");
        const auto it = byType_.find(type);
        std::string title = it != byType_.end() ? it->second.value("title", type) : type;
        const json pyb = b.value("params", json::object()).value("python", json::object()).value("block", json::object());
        if (pyb.contains("title")) title = pyb.value("title", title);
        auto* item = new QListWidgetItem(QString("%1   %2").arg(toQ(b.value("id", "")), toQ(title)));
        item->setForeground(it != byType_.end() ? categoryColor(it->second.value("category", "")) : Theme::alarm());
        item->setToolTip(toQ(type));
        list_->addItem(item);
    }
    if (list_->count() > 0) {
        list_->setCurrentRow(std::min(keep, list_->count() - 1));
        building_ = false;
        if (!keepForm) showBlock(list_->currentRow());
    } else {
        building_ = false;
        showBlock(-1);
    }
    validate();
}

void PipelinePage::showBlock(int row) {
    if (detailScroll_) detailScroll_->verticalScrollBar()->setValue(0);  // the block's title first
    clearForm(inputs_);
    const auto& bl = project_->pipeline()["blocks"];
    if (row < 0 || row >= static_cast<int>(bl.size())) {
        blockTitle_->setText("No block selected");
        blockDesc_->clear();
        blockId_->clear();
        params_->build(json::array(), json::object());
        return;
    }
    const json& b = bl[row];
    const std::string type = b.value("type", "");
    const auto it = byType_.find(type);
    if (it == byType_.end()) {
        blockTitle_->setText("Unknown block " + toQ(type));
        return;
    }
    const json& info = it->second;
    blockTitle_->setText(toQ(info.value("title", type)));
    QString desc = toQ(info.value("description", "")) + "\nType: " + toQ(type);
    if (info.value("fittable", false)) desc += project_->learned().contains(b.value("id", "")) ? "  ·  learned" : "  ·  needs learning";
    blockDesc_->setText(desc);
    blockId_->setText(toQ(b.value("id", "")));

    // Input combos: compatible outputs of the other blocks, except those that take data from this
    // one (a loop). Choosing a later block moves this block below it.
    const std::set<int> loops = dependantRows(bl, row);
    for (const auto& in : info.value("inputs", json::array())) {
        auto* combo = new QComboBox;
        const std::string current = b.value("inputs", json::object()).value(in.value("name", ""), "");
        combo->addItem("— not connected —", "");
        for (int k = 0; k < static_cast<int>(bl.size()); ++k) {
            if (k == row || loops.count(k)) continue;
            const json& src = bl[k];
            const auto sit = byType_.find(src.value("type", ""));
            if (sit == byType_.end()) continue;
            for (const auto& out : sit->second.value("outputs", json::array())) {
                if (!accepts(in, out.value("type", ""))) continue;
                const std::string ref = src.value("id", "") + "." + out.value("name", "");
                QString text = QString("%1  (%2)").arg(toQ(ref), toQ(out.value("type", "")));
                if (k > row) text += "  · moves this block below it";
                combo->addItem(text, toQ(ref));
            }
        }
        const int idx = combo->findData(toQ(current));
        combo->setCurrentIndex(idx >= 0 ? idx : 0);
        const std::string port = in.value("name", "");
        connect(combo, &QComboBox::currentIndexChanged, this, [this, combo, port, row] {
            const QString err = wireInput(row, port, fromQ(combo->currentData().toString()));
            if (!err.isEmpty()) postConsole(ConsoleLevel::Warn, err);
        });
        auto* label = new QLabel(QString("%1 (%2)").arg(toQ(port), toQ(in.value("type", ""))));
        label->setToolTip(toQ(in.value("description", "")));
        inputs_->addRow(label, combo);
    }
    if (info.value("inputs", json::array()).empty()) {
        auto* none = new QLabel(info.value("self_paced", false) ? "Source: reads the board's sensor and paces live runs."
                                                                : "Source: no inputs.");
        none->setProperty("role", "hint");
        inputs_->addRow(none);
    }
    params_->build(info.value("params", json::array()), b.value("params", json::object()));
    const bool isPython = type == "ml.model";
    paramsBox_->setVisible(!isPython);
    pyBox_->setVisible(isPython);
    if (isPython) showPythonBlock(row);
    onnxBox_->setVisible(type == "ml.onnx");
    if (type == "ml.onnx") showOnnxBlock(row);
    updateSuggestion();
}

void PipelinePage::updateSuggestion() {
    suggestValue_ = std::numeric_limits<double>::quiet_NaN();
    suggestRow_ = -1;
    suggestBox_->hide();
    const int row = selected();
    const auto& bl = project_->pipeline()["blocks"];
    if (row < 0 || row >= static_cast<int>(bl.size()) || bl[row].value("type", "") != "detect.threshold") return;
    if (!result_.error.isEmpty() || result_.steps == 0 || !(result_.period > 0)) {
        suggestText_->setText("Run the pipeline on Windows (with a fault injected later in the run) and this block "
                              "suggests a threshold from the healthy part.");
        suggestBox_->show();
        return;
    }
    // The monitored value of this block in the last run
    const std::string id = bl[row].value("id", "");
    const auto it = std::find(result_.names.begin(), result_.names.end(), id + ".value");
    if (it == result_.names.end()) return;
    const auto& v = result_.values[static_cast<std::size_t>(it - result_.names.begin())];
    // Healthy: before the injected fault and before the first alarm of the run.
    double until = result_.healthyUntil;
    if (!result_.alarms.empty()) until = std::min(until, result_.alarms.front().first);
    const bool above = bl[row].value("params", json::object()).value("direction", "above") != "below";
    double extreme = above ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
    int n = 0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const double t = static_cast<double>(i + 1) * result_.period;
        if (t >= until) break;
        if (!std::isfinite(v[i])) continue;  // warm-up
        extreme = above ? std::max(extreme, v[i]) : std::min(extreme, v[i]);
        ++n;
    }
    if (n < 5) {
        suggestText_->setText(QString("The last run has only %1 healthy frames for this block: inject the fault later "
                                      "or run longer.").arg(n));
        suggestBox_->show();
        return;
    }
    // 1.5 x the healthy extreme (away from the alarm side), rounded to two significant digits.
    double s = above ? extreme + 0.5 * std::abs(extreme) : extreme - 0.5 * std::abs(extreme);
    if (s != 0) {
        const double mag = std::pow(10.0, std::floor(std::log10(std::abs(s))) - 1);
        s = (above ? std::ceil(s / mag) : std::floor(s / mag)) * mag;
    }
    suggestValue_ = s;
    suggestRow_ = row;
    const double now = bl[row].value("params", json::object()).value("threshold", 1.0);
    const QString span = until >= 7200 ? QString("%1 h").arg(until / 3600, 0, 'f', 1) : QString("%1 s").arg(until, 0, 'f', 1);
    suggestText_->setText(QString("Last local run, healthy part (0 – %1, %2 frames): %3 value %4.\n"
                                  "Suggested threshold: %5   (now %6)")
                              .arg(span).arg(n).arg(above ? "highest" : "lowest")
                              .arg(extreme, 0, 'g', 4).arg(s, 0, 'g', 4).arg(now, 0, 'g', 4));
    suggestBox_->show();
}

void PipelinePage::applySuggestedThreshold() {
    if (suggestRow_ < 0 || !std::isfinite(suggestValue_)) return;
    applyEdits();
    setBlockParams(suggestRow_, json{{"threshold", suggestValue_}});
}

void PipelinePage::commit(const json& pipeline, int keepRow, bool structural) {
    pendingRow_ = keepRow;  // selected by the (queued) refresh
    json pipe = pipeline;
    mergeEdits(pipe);  // settings edited but not saved yet are kept, not lost by the form's rebuild
    if (structural) project_->breakUndoGroup();
    project_->setPipeline(pipe);
    if (structural) project_->breakUndoGroup();
}

QString PipelinePage::copySelected() const {
    const int r = selected();
    const auto& bl = project_->pipeline()["blocks"];
    if (r < 0 || r >= static_cast<int>(bl.size())) return {};
    const json clip = {{"format", "signallab.block/1"}, {"block", bl[r]}};
    const QString text = toQ(clip.dump(2));
    QApplication::clipboard()->setText(text);
    return text;
}

int PipelinePage::pasteBlock() {
    json clip;
    try {
        clip = json::parse(fromQ(QApplication::clipboard()->text()));
    } catch (const std::exception&) {
        return -1;
    }
    if (!clip.is_object() || clip.value("format", "") != "signallab.block/1" || !clip.contains("block")) return -1;
    json b = clip["block"];
    const std::string type = b.value("type", "");
    if (!byType_.count(type)) return -1;
    json pipe = project_->pipeline();
    auto& bl = pipe["blocks"];
    const int at = selected() >= 0 ? selected() + 1 : static_cast<int>(bl.size());
    std::set<std::string> ids;
    for (const auto& x : bl) ids.insert(x.value("id", ""));
    std::string base = b.value("id", "block");
    while (!base.empty() && std::isdigit(static_cast<unsigned char>(base.back()))) base.pop_back();
    if (base.empty()) base = "block";
    std::string id = base;
    for (int n = 2; ids.count(id); ++n) id = base + std::to_string(n);
    b["id"] = id;
    // inputs that refer to blocks not before the new position are left open
    std::set<std::string> before;
    for (int k = 0; k < at; ++k) before.insert(bl[k].value("id", ""));
    if (b.contains("inputs")) {
        for (auto it = b["inputs"].begin(); it != b["inputs"].end(); ++it) {
            const std::string ref = it.value().is_string() ? it.value().get<std::string>() : std::string();
            if (!before.count(ref.substr(0, ref.find('.')))) it.value() = "";
        }
    }
    bl.insert(bl.begin() + at, b);
    commit(pipe, at, true);
    return at;
}

int PipelinePage::duplicateSelected() {
    if (copySelected().isEmpty()) return -1;
    return pasteBlock();
}

void PipelinePage::showDataFlow() { tabs_->setCurrentIndex(0); }

void PipelinePage::showLastRun() { tabs_->setCurrentIndex(1); }

bool PipelinePage::showSignal(const QString& name) {
    const int i = resultSignal_->findText(name);
    if (i < 0) return false;
    resultSignal_->setCurrentIndex(i);
    showLastRun();
    return true;
}

QString PipelinePage::statusText() const { return status_->text(); }

std::vector<double> PipelinePage::lastRunSeries(const QString& name) const {
    for (std::size_t i = 0; i < result_.names.size(); ++i) {
        if (toQ(result_.names[i]) == name) return result_.values[i];
    }
    return {};
}

int PipelinePage::rowOf(const QString& id) const {
    const auto& bl = project_->pipeline()["blocks"];
    for (int i = 0; i < static_cast<int>(bl.size()); ++i) {
        if (toQ(bl[i].value("id", "")) == id) return i;
    }
    return -1;
}

int PipelinePage::insertBlock(const std::string& type, const json& params) { return addBlock(type, params); }

void PipelinePage::setBlockParams(int row, const json& params) {
    json pipe = project_->pipeline();
    if (row < 0 || row >= static_cast<int>(pipe["blocks"].size())) return;
    auto& b = pipe["blocks"][row];
    json& p = b["params"];
    if (!p.is_object()) p = json::object();
    const auto it = byType_.find(b.value("type", ""));
    for (auto kv = params.begin(); kv != params.end(); ++kv) {
        bool isDefault = false;
        if (it != byType_.end()) {
            for (const auto& spec : it->second.value("params", json::array())) {
                if (spec.value("key", "") == kv.key() && spec.contains("default") && spec["default"] == kv.value()) isDefault = true;
            }
        }
        if (isDefault) p.erase(kv.key());
        else p[kv.key()] = kv.value();
    }
    if (p.empty()) b.erase("params");
    pendingRow_ = row;
    commit(pipe, row);
}

int PipelinePage::addBlock(const std::string& type, const json& params, const std::string& idBase) {
    json pipe = project_->pipeline();
    auto& bl = pipe["blocks"];
    const int at = selected() >= 0 ? selected() + 1 : static_cast<int>(bl.size());

    // Unique id from the type name
    std::set<std::string> ids;
    for (const auto& b : bl) ids.insert(b.value("id", ""));
    std::string base = idBase.empty() ? type.substr(type.find('.') + 1) : idBase;
    std::string id = base;
    for (int n = 2; ids.count(id); ++n) id = base + std::to_string(n);

    json nb = {{"id", id}, {"type", type}, {"params", params.is_object() ? params : json::object()}};
    // Auto-wire each input to the latest compatible earlier output
    const auto& info = byType_.at(type);
    for (const auto& in : info.value("inputs", json::array())) {
        for (int k = at - 1; k >= 0; --k) {
            const auto sit = byType_.find(bl[k].value("type", ""));
            if (sit == byType_.end()) continue;
            // An AI block takes features, not another model's outputs.
            if (type == "ml.model" && sit->first == "ml.model") continue;
            bool done = false;
            for (const auto& out : sit->second.value("outputs", json::array())) {
                if (accepts(in, out.value("type", ""))) {
                    nb["inputs"][in.value("name", "")] = bl[k].value("id", "") + "." + out.value("name", "");
                    done = true;
                    break;
                }
            }
            if (done) break;
        }
    }
    bl.insert(bl.begin() + at, nb);
    commit(pipe, at, true);
    return at;
}

QString PipelinePage::connectBlocks(int fromRow, int toRow, int choice) {
    json pipe = project_->pipeline();
    auto& bl = pipe["blocks"];
    const int n = static_cast<int>(bl.size());
    if (fromRow < 0 || toRow < 0 || fromRow >= n || toRow >= n || fromRow == toRow) return "no such blocks";
    const std::string fromId = bl[fromRow].value("id", ""), toId = bl[toRow].value("id", "");
    if (dependantRows(bl, toRow).count(fromRow)) {
        return QString("%1 already takes data from %2: connecting them would make a loop").arg(toQ(fromId), toQ(toId));
    }
    const auto src = byType_.find(bl[fromRow].value("type", "")), dst = byType_.find(bl[toRow].value("type", ""));
    if (src == byType_.end() || dst == byType_.end()) return "unknown block type";
    struct Pair {
        std::string out, in;
        bool open;
    };
    std::vector<Pair> pairs;
    const json ins = bl[toRow].value("inputs", json::object());
    for (const auto& o : src->second.value("outputs", json::array())) {
        for (const auto& i : dst->second.value("inputs", json::array())) {
            const json acc = i.value("accepts", json::array({i.value("type", "")}));
            if (std::find(acc.begin(), acc.end(), o.value("type", "")) == acc.end()) continue;
            const json cur = ins.value(i.value("name", ""), json());
            pairs.push_back({o.value("name", ""), i.value("name", ""), !cur.is_string() || cur.get<std::string>().empty()});
        }
    }
    if (pairs.empty()) return QString("%1 has no output that %2 can take").arg(toQ(fromId), toQ(toId));
    // open inputs first: connecting usually fills an empty input
    std::stable_sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.open && !b.open; });
    int pick = choice;
    if (pick < 0) {
        if (pairs.size() == 1 || quietMode()) {
            pick = 0;
        } else {
            QMenu menu(this);
            menu.addSection(QString("Connect %1 to %2").arg(toQ(fromId), toQ(toId)));
            for (std::size_t k = 0; k < pairs.size(); ++k) {
                QAction* a = menu.addAction(toQ(fromId + "." + pairs[k].out + "  →  " + toId + "." + pairs[k].in) +
                                            (pairs[k].open ? QString() : QString("  (replaces)")));
                a->setData(static_cast<int>(k));
            }
            QAction* chosen = menu.exec(QCursor::pos());
            if (!chosen) return {};  // cancelled
            pick = chosen->data().toInt();
        }
    }
    if (pick < 0 || pick >= static_cast<int>(pairs.size())) return "no such connection";
    const Pair& sel = pairs[static_cast<std::size_t>(pick)];
    const QString err = wireInput(toRow, sel.in, fromId + "." + sel.out);
    if (!err.isEmpty()) return err;
    postConsole(ConsoleLevel::Info, QString("Data flow: %1.%2 → %3.%4").arg(toQ(fromId), toQ(sel.out), toQ(toId), toQ(sel.in)));
    return {};
}

QString PipelinePage::wireInput(int row, const std::string& port, const std::string& ref) {
    json pipe = project_->pipeline();
    auto& bl = pipe["blocks"];
    if (row < 0 || row >= static_cast<int>(bl.size())) return "no such block";
    const std::string id = bl[row].value("id", "");
    bl[row]["inputs"][port] = ref;
    std::vector<std::string> before;
    for (const auto& b : bl) before.push_back(b.value("id", ""));
    if (!orderByInputs(bl)) return QString("%1.%2 cannot take %3: that would make a loop").arg(toQ(id), toQ(port), toQ(ref));
    std::vector<std::string> after;
    for (const auto& b : bl) after.push_back(b.value("id", ""));
    const bool moved = before != after;
    commit(pipe, rowOfId(bl, id), moved);
    if (moved) {
        postConsole(ConsoleLevel::Info, QString("Run order: %1 moved below %2, the block it now takes data from")
                                            .arg(toQ(id), toQ(ref.substr(0, ref.find('.')))));
    }
    return {};
}

void PipelinePage::disconnectInput(int row, const QString& port) {
    json pipe = project_->pipeline();
    auto& bl = pipe["blocks"];
    if (row < 0 || row >= static_cast<int>(bl.size())) return;
    if (!bl[row].contains("inputs") || !bl[row]["inputs"].contains(fromQ(port))) return;
    bl[row]["inputs"][fromQ(port)] = "";
    commit(pipe, row, true);
}

void PipelinePage::removeBlock() {
    const int r = selected();
    if (r < 0) return;
    json pipe = project_->pipeline();
    const std::string id = pipe["blocks"][r].value("id", "");
    pipe["blocks"].erase(pipe["blocks"].begin() + r);
    // Disconnect inputs that referred to it
    for (auto& b : pipe["blocks"]) {
        if (!b.contains("inputs")) continue;
        for (auto it = b["inputs"].begin(); it != b["inputs"].end(); ++it) {
            const std::string ref = it.value().get<std::string>();
            if (ref.rfind(id + ".", 0) == 0) it.value() = "";
        }
    }
    commit(pipe, std::max(0, r - 1), true);
}

void PipelinePage::moveBlock(int delta) {
    const int r = selected();
    json pipe = project_->pipeline();
    auto& bl = pipe["blocks"];
    const int to = r + delta;
    if (r < 0 || to < 0 || to >= static_cast<int>(bl.size())) return;
    // the two blocks swap places: refused when one takes data from the other
    const auto deps = inputRows(bl);
    const int first = std::min(r, to), second = std::max(r, to);
    if (deps[static_cast<std::size_t>(second)].count(first)) {
        postConsole(ConsoleLevel::Warn, QString("%1 takes data from %2, so it runs after it: disconnect it first to move it")
                                            .arg(toQ(bl[second].value("id", "")), toQ(bl[first].value("id", ""))));
        return;
    }
    std::swap(bl[r], bl[to]);
    commit(pipe, to, true);
}

void PipelinePage::renameBlock(const QString& qid) {
    const int r = selected();
    if (r < 0) return;
    applyEdits();  // under the old id
    const std::string id = fromQ(qid);
    json pipe = project_->pipeline();
    const std::string old = pipe["blocks"][r].value("id", "");
    if (id == old || id.empty()) return;
    if (id.find('.') != std::string::npos || id.find(' ') != std::string::npos) {
        warn(this, "Rename block", "A block id cannot contain '.' or spaces.");
        blockId_->setText(toQ(old));
        return;
    }
    for (const auto& b : pipe["blocks"]) {
        if (b.value("id", "") == id) {
            warn(this, "Rename block", "Another block already uses this id.");
            blockId_->setText(toQ(old));
            return;
        }
    }
    pipe["blocks"][r]["id"] = id;
    for (auto& b : pipe["blocks"]) {
        if (!b.contains("inputs")) continue;
        for (auto it = b["inputs"].begin(); it != b["inputs"].end(); ++it) {
            std::string ref = it.value().get<std::string>();
            if (ref.rfind(old + ".", 0) == 0) it.value() = id + ref.substr(old.size());
        }
    }
    json learned = project_->learned();
    if (learned.contains(old)) {
        learned[id] = learned[old];
        learned.erase(old);
    }
    commit(pipe, r);
    project_->setLearned(learned);
}

QString PipelinePage::validate() {
    QString msg;
    try {
        signallab::engine::Engine e(signallab::blocks::builtin_registry());
        {
            std::lock_guard<std::mutex> lock(g_backendMutex);
            signallab::io::set_backend(signallab::io::make_sim_backend(false));
            e.load(project_->pipelineForRun());
        }
        const auto unready = e.unready_blocks();
        QString note;
        if (!unready.empty()) note = "  Needs learning: " + toQ(unready.front()) + ".";
        const auto nrt = e.non_realtime_blocks();
        if (!nrt.empty()) note += "  Not real-time safe: " + toQ(nrt.front()) + (nrt.size() > 1 ? " …" : "") + ".";
        const double period = e.frame_period_s();
        // A pipeline fed by files plays them to the end: run length and fault injection exist
        // only for the simulated board, so they are not shown for anything else.
        const bool board = e.self_paced();
        for (QWidget* wdg : {static_cast<QWidget*>(runSeconds_), static_cast<QWidget*>(injectOn_), static_cast<QWidget*>(injectAt_),
                             static_cast<QWidget*>(injectAmount_)}) {
            wdg->setEnabled(board);
            wdg->setVisible(board);
        }
        runBtn_->setText(board ? "Run on Windows (simulated board)" : "Run on Windows");
        runBtn_->setToolTip(board ? QString("Runs the pipeline on the simulated board in simulated time")
                                  : QString("Plays the pipeline's files to the end in the C++ engine"));
        fitBtn_->setToolTip(board ? QString("Learn the fittable blocks (e.g. z-score) from healthy data on the simulated board")
                                  : QString("Learn the fittable blocks from the first frames of the pipeline's data"));
        // Rows of a table or of a text file are steps (cycles, load cycles), not seconds.
        tableSteps_ = false;
        for (const auto& b : project_->pipeline()["blocks"]) {
            const std::string t = b.value("type", "");
            if (t == "source.table" || t == "source.rows") tableSteps_ = true;
        }
        status_->setStyleSheet(QString("color: %1;").arg(unready.empty() ? Theme::ok().name() : Theme::warn().name()));
        status_->setText(QString("✓ Pipeline is valid: %1 blocks%2.%3")
                             .arg(e.size())
                             .arg(period > 0 ? QString(", one step = %1 ms").arg(period * 1000, 0, 'f', 1) : QString())
                             .arg(note));
    } catch (const std::exception& ex) {
        msg = QString::fromUtf8(ex.what());
        if (msg.contains("cannot open recording")) {
            msg += msg.contains("ims_test2_bearing1.csv")
                       ? " — run python/tools/get_ims_data.py to download and prepare the NASA IMS data"
                       : " — recordings named without a folder are looked up in Documents/SignalLab/data";
        }
        status_->setStyleSheet(QString("color: %1;").arg(Theme::alarm().name()));
        status_->setText("✗ " + msg);
    }
    QStringList learned;
    for (auto it = project_->learned().begin(); it != project_->learned().end(); ++it) learned << toQ(it.key());
    learnedLabel_->setText(learned.isEmpty() ? QString() : "Learned baseline for: " + learned.join(", "));
    return msg;
}

void PipelinePage::startRun(bool fitOnly) {
    applyEdits();
    if (!validate().isEmpty()) {
        warn(this, "Run", "Fix the pipeline first:\n" + status_->text());
        return;
    }
    runBtn_->setEnabled(false);
    fitBtn_->setEnabled(false);
    status_->setText(fitOnly ? "Learning baseline on the simulated board…" : "Running on the simulated board…");

    const json pipeline = project_->pipelineForRun();
    const bool needFit = fitOnly || project_->needsFit();
    const int fitFrames = fitFrames_->value();
    const double seconds = runSeconds_->value();
    const bool inject = injectOn_->isChecked() && !fitOnly;
    const double injectAt = injectAt_->value(), amount = injectAmount_->value();
    const json learnedBefore = project_->learned();

    watcher_.setFuture(QtConcurrent::run([=]() -> RunResult {
        RunResult r;
        QElapsedTimer timer;
        timer.start();
        try {
            auto board = signallab::io::make_sim_backend(false);
            std::unique_lock<std::mutex> lock(g_backendMutex);
            signallab::io::set_backend(board);
            signallab::engine::Engine e(signallab::blocks::builtin_registry());
            json pipe = pipeline;
            e.load(pipe);
            r.learned = learnedBefore;
            if (needFit) {
                const json l = e.fit(static_cast<std::uint64_t>(fitFrames));
                for (auto it = l.begin(); it != l.end(); ++it) r.learned[it.key()] = it.value();
                for (auto& b : pipe["blocks"]) {
                    const std::string id = b.value("id", "");
                    if (r.learned.contains(id)) b["params"]["learned"] = r.learned[id];
                }
                e.load(pipe);
            }
            lock.unlock();  // blocks keep their own reference to `board`
            if (fitOnly) {
                r.ms = static_cast<double>(timer.elapsed());
                return r;
            }
            r.period = e.frame_period_s();
            // A pipeline fed by a recording (not by the board's sensor) plays the whole file;
            // the injected fault only applies to the simulated board.
            const bool offline = !e.self_paced();
            r.offline = offline;
            r.healthyUntil = inject && !offline ? injectAt : 1e300;
            if (inject && !offline) board->command("after " + std::to_string(injectAt) + " imbalance " + std::to_string(amount));

            // Which outputs to record
            struct Tap { const signallab::sdk::Buffer* buf; std::size_t index; bool event; };
            std::vector<Tap> taps;
            std::vector<const signallab::sdk::Buffer*> events;
            std::vector<const signallab::sdk::Buffer*> mapBufs;
            for (std::size_t i = 0; i < e.size(); ++i) {
                const auto& info = e.block_info(i);
                for (std::size_t p = 0; p < e.output_count(i); ++p) {
                    const auto& buf = e.output(i, p);
                    const std::string ref = e.block_id(i) + "." + info.outputs[p].name;
                    using signallab::sdk::PortType;
                    if (buf.shape.type == PortType::Scalar) {
                        r.names.push_back(ref);
                        taps.push_back({&buf, 0, false});
                    } else if (buf.shape.type == PortType::Event) {
                        r.names.push_back(ref + " (value)");
                        taps.push_back({&buf, 0, true});
                        events.push_back(&buf);
                    } else if (buf.shape.type == PortType::Features) {
                        for (std::size_t k = 0; k < buf.shape.names.size(); ++k) {
                            r.names.push_back(ref + ": " + buf.shape.names[k]);
                            taps.push_back({&buf, k, false});
                        }
                    } else if (buf.shape.type == PortType::Spectrum && buf.shape.size >= 4) {
                        RunResult::Map m;
                        m.name = ref;
                        m.binWidth = buf.shape.rate;
                        // an order spectrum: the spectrum of an order-tracked (angle-domain) signal
                        const auto& blk = e.resolved_pipeline()["blocks"][i];
                        if (blk.contains("inputs") && blk["inputs"].contains("in")) {
                            const std::string src = blk["inputs"]["in"].get<std::string>();
                            const std::string srcId = src.substr(0, src.find('.'));
                            for (std::size_t j = 0; j < e.size(); ++j) {
                                if (e.block_id(j) == srcId) m.orders = e.block_type(j) == "analysis.order_track";
                            }
                        }
                        r.maps.push_back(std::move(m));
                        mapBufs.push_back(&buf);
                    }
                }
            }
            r.values.resize(taps.size());
            const auto maxSteps = offline ? std::uint64_t{200000}
                                          : static_cast<std::uint64_t>(r.period > 0 ? seconds / r.period : seconds * 10);
            bool alarm = false;
            double alarmStart = 0;
            while (e.steps() < maxSteps && e.step()) {
                const double t = static_cast<double>(e.steps()) * r.period;
                for (std::size_t k = 0; k < taps.size(); ++k) {
                    r.values[k].push_back(taps[k].buf->valid ? taps[k].buf->data[taps[k].index] : std::nan(""));
                }
                // spectra: at most 1500 columns (every stride-th step) of at most 512 rows
                for (std::size_t k = 0; k < mapBufs.size(); ++k) {
                    auto& m = r.maps[k];
                    if ((e.steps() - 1) % m.stride != 0) continue;
                    const auto& d = mapBufs[k]->data;
                    const std::size_t pool = (d.size() + 511) / 512;
                    m.pool = pool;
                    std::vector<float> col((d.size() + pool - 1) / pool, 0.f);
                    for (std::size_t b = 0; b < d.size(); ++b) col[b / pool] = std::max(col[b / pool], static_cast<float>(d[b]));
                    m.columns.push_back(std::move(col));
                    if (m.columns.size() >= 1500) {  // halve: keep every other column
                        std::vector<std::vector<float>> half;
                        for (std::size_t c = 0; c < m.columns.size(); c += 2) half.push_back(std::move(m.columns[c]));
                        m.columns.swap(half);
                        m.stride *= 2;
                    }
                }
                bool any = false;
                for (auto* ev : events) any = any || (ev->valid && ev->active);
                if (any && !alarm) { alarm = true; alarmStart = t; }
                if (!any && alarm) { alarm = false; r.alarms.push_back({alarmStart, t}); }
            }
            if (alarm) r.alarms.push_back({alarmStart, static_cast<double>(e.steps()) * r.period});
            r.steps = e.steps();
        } catch (const std::exception& ex) {
            r.error = QString::fromUtf8(ex.what());
        }
        r.ms = static_cast<double>(timer.elapsed());
        return r;
    }));
}

void PipelinePage::showResult() {
    if (!result_.error.isEmpty()) {
        status_->setStyleSheet(QString("color: %1;").arg(Theme::alarm().name()));
        status_->setText("✗ Run failed: " + result_.error);
        return;
    }
    if (sender() == &watcher_ || resultSignal_->count() == 0 ||
        resultSignal_->count() != static_cast<int>(result_.names.size() + result_.maps.size())) {
        if (!result_.learned.is_null() && result_.learned != project_->learned()) project_->setLearned(result_.learned);
        const QString keep = resultSignal_->currentText();
        resultSignal_->blockSignals(true);
        resultSignal_->clear();
        for (const auto& n : result_.names) resultSignal_->addItem(toQ(n));
        for (const auto& m : result_.maps) resultSignal_->addItem(toQ(m.name) + (m.orders ? " (order map)" : " (waterfall)"));
        int idx = resultSignal_->findText(keep);
        if (idx < 0) {
            for (int i = 0; i < resultSignal_->count(); ++i) {
                if (resultSignal_->itemText(i).contains("score")) { idx = i; break; }
            }
        }
        resultSignal_->setCurrentIndex(std::max(0, idx));
        resultSignal_->blockSignals(false);
        validate();
        updateSuggestion();
        if (result_.steps > 0) {
            const double span = static_cast<double>(result_.steps) * result_.period;
            const QString spanText = result_.period >= 60 ? QString("%1 h of recording").arg(span / 3600, 0, 'f', 1)
                                                          : QString("%1 s of signal").arg(span, 0, 'f', 1);
            status_->setText(status_->text() + QString("   Last run: %1 steps (%2) in %3 ms, %4 alarm interval(s).")
                                                   .arg(result_.steps).arg(spanText)
                                                   .arg(result_.ms, 0, 'f', 0).arg(result_.alarms.size()));
        } else {
            status_->setText(status_->text() + QString("   Baseline learned in %1 ms.").arg(result_.ms, 0, 'f', 0));
        }
    }
    const int k = resultSignal_->currentIndex();
    resultPlot_->clearData();
    const int mapIndex = k - static_cast<int>(result_.values.size());
    const bool showMap = mapIndex >= 0 && mapIndex < static_cast<int>(result_.maps.size());
    resultMap_->setVisible(showMap);
    resultPlot_->setVisible(!showMap);
    if (showMap) {
        const auto& m = result_.maps[static_cast<std::size_t>(mapIndex)];
        resultMap_->setMap(m.columns, m.binWidth * static_cast<double>(m.pool), static_cast<double>(m.stride) * result_.period, m.orders ? "orders" : "Hz",
                           m.orders ? QString("Order map of %1 (amplitude in dB over time)").arg(toQ(m.name))
                                    : QString("Waterfall of %1 (amplitude in dB over time)").arg(toQ(m.name)));
        return;
    }
    if (k < 0 || k >= static_cast<int>(result_.values.size())) return;
    // Snapshot recordings span days: plot them in hours. Tables and text rows count steps.
    const double unit = tableSteps_ ? result_.period : result_.period >= 60 ? 3600.0 : 1.0;
    resultPlot_->setXLabel(tableSteps_ ? "step" : unit > 1 ? "h" : "s");
    std::vector<double> x(result_.values[static_cast<std::size_t>(k)].size());
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = static_cast<double>(i + 1) * result_.period / unit;
    resultPlot_->setXY(0, x, result_.values[static_cast<std::size_t>(k)]);
    auto regions = result_.alarms;
    for (auto& rg : regions) {
        rg.first /= unit;
        rg.second /= unit;
    }
    resultPlot_->setRegions(regions);
    resultPlot_->setTitle("Local run: " + resultSignal_->currentText() + (result_.alarms.empty() ? "" : "   (shaded: alarm)"));
}

// ---- Python blocks

void PipelinePage::reloadPythonCatalogue() {
    if (!aiCategory_) return;
    for (int i = aiCategory_->childCount() - 1; i >= 0; --i) {
        if (aiCategory_->child(i)->data(0, Qt::UserRole).toString().startsWith("py:")) delete aiCategory_->takeChild(i);
    }
    for (const auto& f : python::blockFiles()) {
        const QString title = f.block.is_object() ? toQ(f.block.value("title", "")) : f.name;
        auto* it = new QTreeWidgetItem(aiCategory_, QStringList(title + (f.example ? "" : "  (mine)")));
        it->setData(0, Qt::UserRole, "py:" + f.path);
        QString tip = f.name + "\n" + (f.block.is_object() ? toQ(f.block.value("description", "")) : QString());
        tip += f.model.is_object() ? "\nShips with a trained model; Train retrains it." : "\nTrain it after adding.";
        it->setToolTip(0, tip);
    }
}

int PipelinePage::addPythonBlock(const QString& path, const json& model, const json& pythonParams) {
    const python::BlockFile f = python::readBlockFile(path);
    if (f.code.isEmpty()) {
        warn(this, "Python block", "Cannot read " + path);
        return -1;
    }
    json spec = f.block;
    if (!spec.is_object()) {
        const python::Result d = python::describe(f.name, f.code);
        if (!d.ok) {
            warn(this, "Python block", f.name + ": " + d.error);
            return -1;
        }
        spec = d.data;
    }
    const json params = {{"python", {{"name", fromQ(f.name)}, {"code", fromQ(f.code)}, {"block", spec},
                                      {"params", pythonParams.is_object() ? pythonParams : json::object()}}}};
    std::string base = spec.value("id", "model");
    base = base.substr(base.find('.') + 1);
    const int row = addBlock("ml.model", params, base);
    const json& useModel = model.is_object() ? model : f.model;
    if (useModel.is_object()) {
        json l = project_->learned();
        l[project_->pipeline()["blocks"][row].value("id", "")] = useModel;
        project_->setLearned(l);
    }
    postConsole(ConsoleLevel::Info, QString("Added Python block %1%2").arg(f.name, useModel.is_object() ? " with its trained model" : ""));
    return row;
}

bool PipelinePage::training() const { return trainWatcher_.isRunning(); }

QString PipelinePage::pythonStatus() const { return pyStatus_->text(); }

void PipelinePage::showPythonBlock(int row) {
    const json& b = project_->pipeline()["blocks"][row];
    const json py = b.value("params", json::object()).value("python", json::object());
    const json spec = py.value("block", json::object());
    const bool hasCode = py.contains("code");
    pyTitle_->setText(hasCode ? QString("<b>%1</b> &nbsp;<span style='color:%2'>%3 · %4</span><br><span style='color:%5'>%6</span>")
                                    .arg(toQ(spec.value("title", py.value("name", ""))).toHtmlEscaped(), Theme::category("AI").name(),
                                         toQ(spec.value("task", "")), toQ(py.value("name", "")).toHtmlEscaped(), Theme::muted().name(),
                                         toQ(spec.value("description", "")).toHtmlEscaped())
                              : QString("A model without Python code: it runs as it is, it cannot be retrained here."));
    pyForm_->build(spec.value("params", json::array()), py.value("params", json::object()));
    const std::string id = b.value("id", "");
    const json model = project_->learned().contains(id) ? project_->learned()[id] : json();
    pyStatus_->setText(training() && trainRow_ == row ? "Training…" : "Model: " + python::modelSummary(model));
    trainBtn_->setEnabled(hasCode && !training());
    editBtn_->setEnabled(hasCode);
    copyBtn_->setEnabled(hasCode);
}

void PipelinePage::trainPython(int row) {
    if (row < 0 || training()) return;
    trainRow_ = row;
    trainId_ = project_->pipeline()["blocks"][row].value("id", "");
    trainBtn_->setEnabled(false);
    pyStatus_->setText("Training: frames from the simulated board → Python → check in the C++ engine…");
    postConsole(ConsoleLevel::Info, "Training " + toQ(trainId_) + " in Python…");
    const json pipe = project_->pipelineForRun();
    trainWatcher_.setFuture(QtConcurrent::run([pipe, row]() -> python::Training {
        const python::Check c = python::check();
        if (!c.ok) {
            python::Training t;
            t.error = c.text;
            return t;
        }
        return python::train(pipe, row, 150);
    }));
}

void PipelinePage::setPythonCode(int row, const QString& code, const json& spec) {
    json pipe = project_->pipeline();
    if (row < 0 || row >= static_cast<int>(pipe["blocks"].size())) return;
    json& py = pipe["blocks"][row]["params"]["python"];
    const bool changed = py.value("code", "") != fromQ(code);
    py["code"] = fromQ(code);
    if (spec.is_object()) py["block"] = spec;
    commit(pipe, row);
    if (changed) {
        const std::string id = pipe["blocks"][row].value("id", "");
        json l = project_->learned();
        if (l.contains(id)) {
            l.erase(id);
            project_->setLearned(l);
            postConsole(ConsoleLevel::Warn, toQ(id) + ": code changed, the old model was removed; train it again");
        }
    }
}

namespace {

// The "onnx" parameter of an ml.onnx block from a file; empty with `error` set if unusable.
json onnxParamFromFile(const QString& path, QString* error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = "cannot read " + path;
        return json();
    }
    const QByteArray bytes = f.readAll();
    if (bytes.size() > 16 * 1024 * 1024) {
        *error = "the model is larger than 16 MB";
        return json();
    }
    try {
        (void)signallab::ml::OnnxModel::from_bytes(bytes.toStdString());
    } catch (const std::exception& e) {
        *error = QString::fromUtf8(e.what());
        return json();
    }
    return {{"name", fromQ(QFileInfo(path).fileName())},
            {"size", bytes.size()},
            {"sha256", fromQ(QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()))},
            {"data", signallab::ml::base64_encode(bytes.toStdString())}};
}

}  // namespace

int PipelinePage::addOnnxBlock(const QString& path) {
    QString error;
    const json onnx = onnxParamFromFile(path, &error);
    if (onnx.is_null()) {
        warn(this, "ONNX model", QFileInfo(path).fileName() + ": " + error);
        return -1;
    }
    std::string base = fromQ(QFileInfo(path).completeBaseName());
    for (char& c : base) if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') c = '_';
    const int row = addBlock("ml.onnx", {{"onnx", onnx}}, base.empty() ? "onnx" : base);
    postConsole(ConsoleLevel::Info, "Added ONNX model " + QFileInfo(path).fileName() + ": " + python::onnxSummary(onnx).section('\n', 2, 2));
    return row;
}

bool PipelinePage::replaceOnnx(int row, const QString& path) {
    json pipe = project_->pipeline();
    if (row < 0 || row >= static_cast<int>(pipe["blocks"].size()) || pipe["blocks"][row].value("type", "") != "ml.onnx") return false;
    QString error;
    const json onnx = onnxParamFromFile(path, &error);
    if (onnx.is_null()) {
        warn(this, "ONNX model", QFileInfo(path).fileName() + ": " + error);
        return false;
    }
    pipe["blocks"][row]["params"]["onnx"] = onnx;
    commit(pipe, row);
    return true;
}

bool PipelinePage::checkingOnnx() const { return onnxWatcher_.isRunning(); }
QString PipelinePage::onnxStatus() const { return onnxStatus_->text(); }

void PipelinePage::showOnnxBlock(int row) {
    const json onnx = project_->pipeline()["blocks"][row].value("params", json::object()).value("onnx", json::object());
    QString error;
    const QString info = python::onnxSummary(onnx, &error);
    onnxInfo_->setText(info.isEmpty() ? "<span style='color:" + Theme::alarm().name() + "'>" + error.toHtmlEscaped() + "</span>"
                                      : info.toHtmlEscaped().replace("\n", "<br>"));
    const json check = onnx.value("check", json());
    if (checkingOnnx() && onnxRow_ == row) {
        onnxStatus_->setText("Checking: frames from the simulated board → C++ interpreter and ONNX Runtime…");
    } else if (check.is_object() && check.value("ok", false)) {
        const double us = check.value("us_per_frame", 0.0);
        const double period = result_.period > 0 ? result_.period : 0;
        QString budget;
        if (period > 0) budget = QString(" (%1 % of the %2 ms step)").arg(us / (period * 1e6) * 100, 0, 'g', 2).arg(period * 1000, 0, 'f', 0);
        onnxStatus_->setText(QString("<span style='color:%1'>✓ ONNX Runtime = SignalLab C++</span> on %2 frames, max relative difference "
                                     "%3 · %4 µs per frame on this PC%5")
                                 .arg(Theme::ok().name())
                                 .arg(check.value("frames", 0))
                                 .arg(check.value("max_rel", 0.0), 0, 'g', 2)
                                 .arg(us, 0, 'f', 1)
                                 .arg(budget));
    } else if (check.is_object()) {
        onnxStatus_->setText("<span style='color:" + Theme::alarm().name() + "'>✗ " + toQ(check.value("error", std::string("check failed"))).toHtmlEscaped() +
                             "</span>");
    } else {
        onnxStatus_->setText("Not checked against ONNX Runtime yet.");
    }
    onnxCheckBtn_->setEnabled(!checkingOnnx() && info.size() > 0);
}

void PipelinePage::checkOnnx(int row) {
    if (row < 0 || checkingOnnx()) return;
    const json& bl = project_->pipeline()["blocks"];
    if (row >= static_cast<int>(bl.size()) || bl[row].value("type", "") != "ml.onnx") return;
    onnxRow_ = row;
    onnxId_ = bl[row].value("id", "");
    onnxCheckBtn_->setEnabled(false);
    onnxStatus_->setText("Checking: frames from the simulated board → C++ interpreter and ONNX Runtime…");
    postConsole(ConsoleLevel::Info, "Checking " + toQ(onnxId_) + " against ONNX Runtime…");
    const json pipe = project_->pipelineForRun();
    onnxWatcher_.setFuture(QtConcurrent::run([pipe, row]() -> python::OnnxCheck {
        const python::Check c = python::check();
        if (!c.ok) {
            python::OnnxCheck r;
            r.error = c.text;
            return r;
        }
        return python::checkOnnx(pipe, row);
    }));
}

void PipelinePage::setFitFrames(int frames) { fitFrames_->setValue(frames); }

std::vector<std::vector<float>> PipelinePage::lastRunMap(const QString& ref, bool* orders, double* rowWidth, double* columnStep) const {
    for (const auto& m : result_.maps) {
        if (toQ(m.name) != ref) continue;
        if (orders) *orders = m.orders;
        if (rowWidth) *rowWidth = m.binWidth * static_cast<double>(m.pool);
        if (columnStep) *columnStep = static_cast<double>(m.stride) * result_.period;
        return m.columns;
    }
    return {};
}

}  // namespace studio
