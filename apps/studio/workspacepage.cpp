#include "workspacepage.h"
#include "console.h"

#include "analysis.h"

#include "plotwidget.h"
#include "spectrogram.h"
#include "project.h"
#include "theme.h"
#include "ui.h"

#include "signallab/dsp.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <complex>

namespace studio {

WorkspacePage::WorkspacePage(Project* project, QWidget* parent) : QWidget(parent), project_(project) {
    auto* heading = new QLabel("Workspace");
    heading->setProperty("role", "heading");
    auto* hint = new QLabel("Open a recording, zoom with the mouse wheel, drag to pan, double-click to reset. "
                            "Spectrum and statistics follow the visible range.");
    hint->setProperty("role", "hint");
    hint->setWordWrap(true);

    auto* open = new QPushButton("Open recording…");
    open->setProperty("accent", true);
    fileLabel_ = new QLabel("No recording");
    fileLabel_->setProperty("role", "hint");
    column_ = new QComboBox;
    column_->setMinimumWidth(120);
    fs_ = new QDoubleSpinBox;
    fs_->setRange(1, 1e7);
    fs_->setDecimals(1);
    fs_->setSuffix(" Hz");
    fs_->setValue(3200);
    logY_ = new QCheckBox("Log amplitude");
    logY_->setChecked(true);
    auto* useBtn = new QPushButton("Use in project");
    useBtn->setToolTip("Remember this recording in the project (used by recording sources)");

    // Two rows (verification F-021: one row was wider than a 1600 px window): the recording and
    // what to do with it, then how to show it.
    fileLabel_->setWordWrap(true);
    auto* bar = new QHBoxLayout;
    bar->addWidget(open);
    bar->addWidget(fileLabel_, 1);
    bar->addWidget(useBtn);
    auto* bandBtn = new QPushButton("Suggest bearing band");
    bandBtn->setToolTip("The band where impacts stand out most (spectral kurtosis over the whole recording), for the "
                        "envelope block's band-pass");
    bar->addWidget(bandBtn);
    auto* view = new QHBoxLayout;
    view->addWidget(new QLabel("Column"));
    view->addWidget(column_);
    allChannels_ = new QCheckBox("All channels");
    allChannels_->setObjectName("allChannels");
    allChannels_->setToolTip("Show every channel of the recording on the signal plot (the spectrum is of the chosen one)");
    view->addWidget(allChannels_);
    connect(allChannels_, &QCheckBox::toggled, this, [this] { loadColumn(); });
    view->addSpacing(12);
    view->addWidget(new QLabel("Sample rate"));
    view->addWidget(fs_);
    view->addSpacing(12);
    view->addWidget(logY_);
    view->addStretch(1);
    connect(bandBtn, &QPushButton::clicked, this, [this] {
        const QString text = suggestBand(false);
        bool hasEnvelope = false;
        for (const auto& b : project_->pipeline()["blocks"]) hasEnvelope = hasEnvelope || b.value("type", "") == "analysis.envelope";
        if (!hasEnvelope || text.startsWith("No ")) {
            inform(this, "Bearing band", text + (hasEnvelope ? QString() : QString("\n\nAdd an Envelope spectrum block to use it.")));
            return;
        }
        if (quietMode()) return;
        if (QMessageBox::question(this, "Bearing band", text + "\n\nSet this band on the pipeline's envelope block?") == QMessageBox::Yes)
            suggestBand(true);
    });

    time_ = new PlotWidget;
    time_->setTitle("Signal");
    time_->setXLabel("s");
    time_->addSeries("signal", Theme::signal());
    spectrum_ = new PlotWidget;
    spectrum_->setTitle("Amplitude spectrum of the visible range (Welch, Hann)");
    spectrum_->setObjectName("workspaceSpectrum");
    spectrum_->setXLabel("Hz");
    spectrum_->setLogY(true);
    spectrum_->addSeries("amplitude", Theme::warn());
    stats_ = new QLabel;
    stats_->setProperty("role", "hint");
    stats_->setWordWrap(true);

    spectrogram_ = new Spectrogram;

    auto* split = new QSplitter(Qt::Vertical);
    split->addWidget(time_);
    split->addWidget(spectrogram_);
    split->addWidget(spectrum_);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    split->setStretchFactor(2, 1);

    auto* lay = new QVBoxLayout(this);
    lay->addWidget(heading);
    lay->addWidget(hint);
    lay->addLayout(bar);
    lay->addLayout(view);
    lay->addWidget(split, 1);
    lay->addWidget(stats_);

    debounce_ = new QTimer(this);
    debounce_->setSingleShot(true);
    debounce_->setInterval(120);
    connect(debounce_, &QTimer::timeout, this, &WorkspacePage::analyseVisible);
    connect(time_, &PlotWidget::viewChanged, this, [this](double x0, double x1) {
        spectrogram_->setView(x0, x1);
        debounce_->start();
    });
    connect(open, &QPushButton::clicked, this, &WorkspacePage::openDialog);
    connect(column_, &QComboBox::currentIndexChanged, this, [this] { loadColumn(); });
    connect(fs_, &QDoubleSpinBox::valueChanged, this, [this] { loadColumn(); });
    connect(logY_, &QCheckBox::toggled, spectrum_, &PlotWidget::setLogY);
    connect(useBtn, &QPushButton::clicked, this, [this] {
        if (!path_.isEmpty()) project_->setRecording(path_);
    });
}

void WorkspacePage::openDialog() {
    const QString p = QFileDialog::getOpenFileName(this, "Open recording", QString(), "CSV recordings (*.csv);;All files (*)");
    if (!p.isEmpty()) openRecording(p);
}

void WorkspacePage::openRecording(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        warn(this, "Open recording", "Cannot open " + path);
        return;
    }
    QTextStream in(&f);
    header_.clear();
    units_.clear();
    columns_.clear();
    double fileFs = 0;
    int lineNo = 0;
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        ++lineNo;
        if (line.isEmpty()) continue;
        if (line.startsWith('#')) {
            const int k = line.indexOf("fs=");
            if (k >= 0) fileFs = line.mid(k + 3).split(QRegularExpression("[^0-9.eE+-]")).value(0).toDouble();
            const int u = line.indexOf("units=");
            if (u >= 0) units_ = line.mid(u + 6).split(',');
            continue;
        }
        const QStringList cells = line.split(',');
        bool numeric = true;
        std::vector<double> vals;
        for (const auto& c : cells) {
            bool ok = false;
            vals.push_back(c.trimmed().toDouble(&ok));
            numeric = numeric && ok;
        }
        if (!numeric) {
            if (columns_.empty() && header_.isEmpty()) { header_ = cells; continue; }
            warn(this, "Open recording", QString("%1, line %2: not a number").arg(QFileInfo(path).fileName()).arg(lineNo));
            return;
        }
        if (columns_.empty()) columns_.resize(vals.size());
        for (std::size_t i = 0; i < columns_.size() && i < vals.size(); ++i) columns_[i].push_back(vals[i]);
    }
    if (columns_.empty()) {
        warn(this, "Open recording", "No samples in " + path);
        return;
    }
    path_ = path;
    fileLabel_->setText(QFileInfo(path).fileName());
    column_->blockSignals(true);
    column_->clear();
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        column_->addItem(i < static_cast<std::size_t>(header_.size()) ? header_[static_cast<int>(i)].trimmed() : QString("column %1").arg(i));
    }
    // Prefer the last column (time is usually first).
    column_->setCurrentIndex(static_cast<int>(columns_.size()) - 1);
    column_->blockSignals(false);
    if (fileFs > 0) {
        fs_->blockSignals(true);
        fs_->setValue(fileFs);
        fs_->blockSignals(false);
    }
    loadColumn();
}

void WorkspacePage::loadColumn() {
    const int c = column_->currentIndex();
    if (c < 0 || c >= static_cast<int>(columns_.size())) return;
    signal_ = columns_[static_cast<std::size_t>(c)];
    const QString unit = c < units_.size() ? units_[c].trimmed() : QString();
    time_->setYLabel(unit);
    spectrum_->setYLabel(unit);
    // all channels on one plot, or the chosen one
    time_->clearSeries();
    if (allChannels_ && allChannels_->isChecked() && columns_.size() > 1) {
        for (std::size_t k = 0; k < columns_.size() && k < 8; ++k) {
            const int s = time_->addSeries(column_->itemText(static_cast<int>(k)), Theme::series(static_cast<int>(k)));
            time_->setUniform(s, columns_[k], 0.0, 1.0 / fs_->value());
        }
    } else {
        time_->addSeries(column_->currentText(), Theme::signal());
        time_->setUniform(0, signal_, 0.0, 1.0 / fs_->value());
    }
    spectrogram_->setSignal(signal_, fs_->value());
    analyseVisible();
    emit signalChanged();
}

double WorkspacePage::sampleRate() const { return fs_->value(); }

QString WorkspacePage::suggestBand(bool apply) {
    if (signal_.empty()) return "No recording open.";
    const double fs = fs_->value();
    const BandSuggestion b = suggestEnvelopeBand(signal_, fs, std::max(200.0, 0.02 * fs));
    if (!b.ok) return "No band found: " + QString::fromStdString(b.error);
    const QString text = QString("Band %1 – %2 Hz (spectral kurtosis %3 above its median, window %4 samples)")
                             .arg(b.lo, 0, 'f', 0).arg(b.hi, 0, 'f', 0).arg(b.kurtosis, 0, 'f', 2).arg(b.window);
    postConsole(ConsoleLevel::Info, "Bearing band: " + text);
    if (apply) {
        nlohmann::json p = project_->pipeline();
        for (auto& blk : p["blocks"]) {
            if (blk.value("type", "") != "analysis.envelope") continue;
            blk["params"]["band_low_hz"] = std::round(b.lo);
            blk["params"]["band_high_hz"] = std::round(b.hi);
            project_->setPipeline(p);
            postConsole(ConsoleLevel::Good, QString("Envelope block '%1' band set to %2 – %3 Hz")
                                                .arg(QString::fromStdString(blk.value("id", ""))).arg(std::round(b.lo)).arg(std::round(b.hi)));
            break;
        }
    }
    return text;
}

QString WorkspacePage::signalName() const {
    if (signal_.empty()) return QString();
    return QFileInfo(path_).fileName() + " : " + column_->currentText();
}

void WorkspacePage::analyseVisible() {
    if (signal_.empty()) return;
    const double fs = fs_->value();
    const auto n = signal_.size();
    std::size_t i0 = static_cast<std::size_t>(std::max(0.0, std::floor(time_->viewX0() * fs)));
    std::size_t i1 = static_cast<std::size_t>(std::min<double>(static_cast<double>(n), std::ceil(time_->viewX1() * fs) + 1));
    if (i1 <= i0 + 16) { i0 = 0; i1 = n; }
    const std::size_t len = i1 - i0;

    // Welch: Hann segments, 50 % overlap, RMS-averaged amplitude spectrum.
    std::size_t seg = 0;
    int segments = 0;
    const auto amp = welchAmplitude(signal_, i0, i1, 8192, &seg, &segments);
    spectrum_->setUniform(0, amp, 0.0, fs / static_cast<double>(seg));

    // Statistics of the visible range
    double sum = 0, sq = 0, peak = 0;
    for (std::size_t i = i0; i < i1; ++i) {
        sum += signal_[i];
        sq += signal_[i] * signal_[i];
        peak = std::max(peak, std::fabs(signal_[i]));
    }
    const double mean = sum / len, rms = std::sqrt(sq / len);
    double m2 = 0, m4 = 0;
    for (std::size_t i = i0; i < i1; ++i) {
        const double d = signal_[i] - mean;
        m2 += d * d;
        m4 += d * d * d * d;
    }
    m2 /= len;
    m4 /= len;
    std::size_t kmax = 1;
    for (std::size_t k = 1; k < amp.size(); ++k) if (amp[k] > amp[kmax]) kmax = k;
    stats_->setText(QString("Visible: %1 s (%2 samples)   RMS %3   peak %4   crest %5   kurtosis %6   dominant %7 Hz   "
                            "spectrum: %8 segments of %9")
                        .arg(len / fs, 0, 'f', 3).arg(len)
                        .arg(rms, 0, 'g', 4).arg(peak, 0, 'g', 4)
                        .arg(rms > 0 ? peak / rms : 0, 0, 'f', 2)
                        .arg(m2 > 0 ? m4 / (m2 * m2) - 3 : 0, 0, 'f', 2)
                        .arg(kmax * fs / seg, 0, 'f', 1)
                        .arg(segments).arg(seg));
}

void WorkspacePage::setSpectrogramVisible(bool visible) { spectrogram_->setVisible(visible); }

bool WorkspacePage::spectrogramVisible() const { return !spectrogram_->isHidden(); }

}  // namespace studio
