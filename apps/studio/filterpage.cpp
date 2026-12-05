#include "filterpage.h"

#include "pipelinepage.h"
#include "plotwidget.h"
#include "project.h"
#include "theme.h"
#include "ui.h"
#include "workspacepage.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace studio {

using nlohmann::json;

FilterPage::FilterPage(Project* project, PipelinePage* pipeline, WorkspacePage* workspace, QWidget* parent)
    : QWidget(parent), project_(project), pipeline_(pipeline), workspace_(workspace) {
    auto* title = new QLabel("Filter design");
    title->setProperty("role", "heading");
    auto* hint = new QLabel("Design a Butterworth or FIR filter, see its response and its effect on the Workspace "
                            "recording, then add it to the pipeline. The same filter code runs on QNX.");
    hint->setProperty("role", "hint");
    hint->setWordWrap(true);

    impl_ = new QComboBox;
    impl_->addItem("Butterworth (IIR)", "filter.butterworth");
    impl_->addItem("FIR, window method", "filter.fir");
    kind_ = new QComboBox;
    kind_->addItem("Low-pass", "lowpass");
    kind_->addItem("High-pass", "highpass");
    kind_->addItem("Band-pass", "bandpass");
    order_ = new QSpinBox;
    order_->setRange(1, 8);
    order_->setValue(4);
    taps_ = new QSpinBox;
    taps_->setRange(3, 4095);
    taps_->setSingleStep(2);
    taps_->setValue(63);
    auto hz = [](double v) {
        auto* s = new QDoubleSpinBox;
        s->setRange(0.01, 1e6);
        s->setDecimals(2);
        s->setSuffix(" Hz");
        s->setValue(v);
        s->setKeyboardTracking(false);
        return s;
    };
    f1_ = hz(200);
    f2_ = hz(400);
    fs_ = hz(3200);
    fs_->setRange(10, 1e6);

    auto* box = new QGroupBox("Filter");
    auto* form = new QFormLayout(box);
    form->addRow("Implementation", impl_);
    form->addRow("Response", kind_);
    orderLabel_ = new QLabel("Order");
    form->addRow(orderLabel_, order_);
    tapsLabel_ = new QLabel("Taps");
    form->addRow(tapsLabel_, taps_);
    form->addRow("Cut-off", f1_);
    f2Label_ = new QLabel("Upper cut-off");
    form->addRow(f2Label_, f2_);
    form->addRow("Sample rate", fs_);

    info_ = new QLabel;
    info_->setWordWrap(true);
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* add = new QPushButton("Add to pipeline");
    add->setProperty("accent", true);
    add->setToolTip("Insert this filter after the block selected on the Pipeline page");
    loadBtn_ = new QPushButton("Edit selected filter");
    loadBtn_->setToolTip("Load the filter block selected on the Pipeline page");
    updateBtn_ = new QPushButton("Update selected filter");
    updateBtn_->setToolTip("Write these settings into the filter block selected on the Pipeline page");
    selectedInfo_ = new QLabel;
    selectedInfo_->setProperty("role", "hint");
    selectedInfo_->setWordWrap(true);

    auto* pbox = new QGroupBox("Pipeline");
    auto* pl = new QVBoxLayout(pbox);
    pl->addWidget(add);
    pl->addWidget(loadBtn_);
    pl->addWidget(updateBtn_);
    pl->addWidget(selectedInfo_);

    auto* left = new QWidget;
    auto* ll = new QVBoxLayout(left);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->addWidget(box);
    ll->addWidget(info_);
    ll->addWidget(pbox);
    ll->addStretch(1);
    left->setFixedWidth(320);

    mag_ = new PlotWidget;
    mag_->setTitle("Magnitude response");
    mag_->setXLabel("Hz");
    mag_->setYLabel("dB");
    mag_->addSeries("magnitude", Theme::signal());
    phase_ = new PlotWidget;
    phase_->setTitle("Phase response");
    phase_->setXLabel("Hz");
    phase_->setYLabel("deg");
    phase_->addSeries("phase", Theme::target());

    signalLabel_ = new QLabel;
    signalLabel_->setProperty("role", "hint");
    signalLabel_->setWordWrap(true);
    time_ = new PlotWidget;
    time_->setTitle("On the recording: before / after");
    time_->setXLabel("s");
    time_->setYLabel("g");
    time_->addSeries("before", Theme::muted());
    time_->addSeries("after", Theme::signal());
    spec_ = new PlotWidget;
    spec_->setTitle("Spectrum before / after (Welch)");
    spec_->setXLabel("Hz");
    spec_->setLogY(true);
    spec_->addSeries("before", Theme::muted());
    spec_->addSeries("after", Theme::warn());

    auto* respRow = new QSplitter(Qt::Horizontal);
    respRow->addWidget(mag_);
    respRow->addWidget(phase_);
    auto* sigRow = new QSplitter(Qt::Horizontal);
    sigRow->addWidget(time_);
    sigRow->addWidget(spec_);
    auto* right = new QSplitter(Qt::Vertical);
    right->addWidget(respRow);
    auto* sigBox = new QWidget;
    auto* sl = new QVBoxLayout(sigBox);
    sl->setContentsMargins(0, 0, 0, 0);
    sl->addWidget(signalLabel_);
    sl->addWidget(sigRow, 1);
    right->addWidget(sigBox);

    auto* body = new QHBoxLayout;
    body->addWidget(left);
    body->addWidget(right, 1);
    auto* lay = new QVBoxLayout(this);
    lay->addWidget(title);
    lay->addWidget(hint);
    lay->addLayout(body, 1);

    debounce_ = new QTimer(this);
    debounce_->setSingleShot(true);
    debounce_->setInterval(120);
    connect(debounce_, &QTimer::timeout, this, &FilterPage::recompute);
    auto later = [this] {
        updateVisibility();
        debounce_->start();
    };
    connect(impl_, &QComboBox::currentIndexChanged, this, later);
    connect(kind_, &QComboBox::currentIndexChanged, this, later);
    for (auto* s : {order_, taps_}) connect(s, &QSpinBox::valueChanged, this, later);
    for (auto* s : {f1_, f2_, fs_}) connect(s, &QDoubleSpinBox::valueChanged, this, later);
    connect(add, &QPushButton::clicked, this, [this] { addToPipeline(); });
    connect(loadBtn_, &QPushButton::clicked, this, [this] { loadSelected(); });
    connect(updateBtn_, &QPushButton::clicked, this, [this] { updateSelected(); });
    connect(workspace_, &WorkspacePage::signalChanged, this, [this] {
        if (!workspace_->signal().empty()) {
            fs_->blockSignals(true);
            fs_->setValue(workspace_->sampleRate());
            fs_->blockSignals(false);
        }
        debounce_->start();
    });

    updateVisibility();
    recompute();
}

FilterSpec FilterPage::spec() const {
    FilterSpec s;
    s.type = impl_->currentData().toString().toStdString();
    s.kind = kind_->currentData().toString().toStdString();
    s.order = order_->value();
    s.taps = taps_->value();
    s.f1 = f1_->value();
    s.f2 = f2_->value();
    return s;
}

void FilterPage::setSpec(const FilterSpec& s) {
    for (QWidget* w : std::initializer_list<QWidget*>{impl_, kind_, order_, taps_, f1_, f2_}) w->blockSignals(true);
    impl_->setCurrentIndex(std::max(0, impl_->findData(QString::fromStdString(s.type))));
    kind_->setCurrentIndex(std::max(0, kind_->findData(QString::fromStdString(s.kind))));
    order_->setValue(s.order);
    taps_->setValue(s.taps);
    f1_->setValue(s.f1);
    f2_->setValue(s.f2);
    for (QWidget* w : std::initializer_list<QWidget*>{impl_, kind_, order_, taps_, f1_, f2_}) w->blockSignals(false);
    updateVisibility();
    recompute();
}

double FilterPage::sampleRate() const { return fs_->value(); }

void FilterPage::updateVisibility() {
    const bool fir = impl_->currentData().toString() == "filter.fir";
    const bool band = kind_->currentData().toString() == "bandpass";
    orderLabel_->setVisible(!fir);
    order_->setVisible(!fir);
    tapsLabel_->setVisible(fir);
    taps_->setVisible(fir);
    f2Label_->setVisible(band);
    f2_->setVisible(band);
    f1_->setToolTip(band ? "lower edge of the pass band" : "cut-off frequency");
}

QString FilterPage::infoText() const { return info_->text(); }

void FilterPage::recompute() {
    const FilterSpec s = spec();
    const double fs = fs_->value();
    design_ = designFilter(s, fs);
    if (!design_.error.empty()) {
        info_->setText("<span style='color:" + Theme::alarm().name() + "'>" + QString::fromStdString(design_.error) + "</span>");
        mag_->clearData();
        phase_->clearData();
    } else {
        mag_->setXY(0, design_.freq, design_.magDb);
        double lo = 0;
        for (double m : design_.magDb) lo = std::min(lo, m);
        mag_->setYRange(std::max(-100.0, lo - 5), 5);
        mag_->setHLines({{-3.0103, "-3 dB"}});
        phase_->setXY(0, design_.freq, design_.phaseDeg);
        QStringList edges;
        for (double e : design_.edges3dB) edges << QString::number(e, 'f', 1);
        const QString what = s.type == "filter.fir" ? QString("FIR, %1 taps").arg(s.taps)
                                                    : QString("Butterworth, order %1 (%2 biquads)").arg(s.order).arg((s.order + 1) / 2 * (s.kind == "bandpass" ? 2 : 1));
        info_->setText(QString("<b>%1</b><br>-3 dB at %2 Hz<br>Delay in the pass band: %3 ms%4")
                           .arg(what, edges.isEmpty() ? QString("-") : edges.join(", "))
                           .arg(design_.latencyMs, 0, 'f', 2)
                           .arg(s.type == "filter.fir" ? QString(" (linear phase)") : QString()));
    }
    applyToSignal();

    const int row = selectedFilterRow();
    loadBtn_->setEnabled(row >= 0);
    updateBtn_->setEnabled(row >= 0);
    const int sel = pipeline_->selectedBlock();
    if (row >= 0) {
        selectedInfo_->setText("Selected on the Pipeline page: filter block '" +
                               toQ(project_->pipeline()["blocks"][row].value("id", "")) + "'.");
    } else if (sel >= 0) {
        selectedInfo_->setText("New filters go after '" + toQ(project_->pipeline()["blocks"][sel].value("id", "")) +
                               "' (selected on the Pipeline page).");
    } else {
        selectedInfo_->setText("Select a block on the Pipeline page to choose where the filter goes.");
    }
}

void FilterPage::applyToSignal() {
    const auto& x = workspace_->signal();
    time_->clearData();
    spec_->clearData();
    if (x.empty()) {
        signalLabel_->setText("Open a recording in the Workspace to see the filter applied to it.");
        return;
    }
    const double fs = workspace_->sampleRate();
    signalLabel_->setText("Recording: " + workspace_->signalName() +
                          (std::fabs(fs - fs_->value()) > 1e-6 ? QString("  (recorded at %1 Hz: the design uses %2 Hz)")
                                                                     .arg(fs).arg(fs_->value())
                                                               : QString()));
    if (!design_.error.empty()) return;
    std::vector<double> y;
    try {
        y = applyFilter(spec(), fs, x);
    } catch (const std::exception& e) {
        signalLabel_->setText(signalLabel_->text() + "  —  " + e.what());
        return;
    }
    time_->setUniform(0, x, 0.0, 1.0 / fs);
    time_->setUniform(1, y, 0.0, 1.0 / fs);
    std::size_t seg = 0;
    int n = 0;
    auto before = welchAmplitude(x, 0, x.size(), 8192, &seg, &n);  // sets seg: call before using it
    auto after = welchAmplitude(y, 0, y.size(), 8192, &seg, &n);
    const double df = fs / static_cast<double>(std::max<std::size_t>(seg, 1));
    spec_->setUniform(0, std::move(before), 0.0, df);
    spec_->setUniform(1, std::move(after), 0.0, df);
}

int FilterPage::selectedFilterRow() const {
    const int r = pipeline_->selectedBlock();
    const auto& bl = project_->pipeline()["blocks"];
    if (r < 0 || r >= static_cast<int>(bl.size())) return -1;
    const std::string t = bl[r].value("type", "");
    if (t != "filter.butterworth" && t != "filter.fir") return -1;
    if (t == "filter.fir" && bl[r].value("params", json::object()).value("design", "window") != "window") return -1;
    return r;
}

int FilterPage::addToPipeline() {
    if (!design_.error.empty()) {
        warn(this, "Add filter", QString::fromStdString(design_.error));
        return -1;
    }
    const FilterSpec s = spec();
    json p = s.params();
    const int row = pipeline_->insertBlock(s.type, p);
    recompute();
    return row;
}

bool FilterPage::loadSelected() {
    const int r = selectedFilterRow();
    if (r < 0) return false;
    const auto& b = project_->pipeline()["blocks"][r];
    setSpec(FilterSpec::fromBlock(b.value("type", ""), b.value("params", json::object())));
    return true;
}

bool FilterPage::updateSelected() {
    const int r = selectedFilterRow();
    if (r < 0 || !design_.error.empty()) return false;
    const FilterSpec s = spec();
    if (project_->pipeline()["blocks"][r].value("type", "") != s.type) {
        warn(this, "Update filter", "The selected block is a different filter type. Use \"Add to pipeline\" instead.");
        return false;
    }
    pipeline_->setBlockParams(r, s.params());
    return true;
}

}  // namespace studio
