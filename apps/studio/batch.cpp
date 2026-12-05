#include "batch.h"

#include "console.h"
#include "project.h"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTextStream>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <array>
#include <cmath>
#include <set>

using nlohmann::json;

namespace studio {
namespace batch {

int fileSource(const json& pipeline, std::string* key) {
    const auto& bl = pipeline["blocks"];
    for (std::size_t i = 0; i < bl.size(); ++i) {
        const std::string t = bl[i].value("type", "");
        if (t == "source.recording" || t == "source.table" || t == "source.rows") {
            if (key) *key = "path";
            return static_cast<int>(i);
        }
    }
    return -1;
}

FileResult runFile(const json& pipeline, const QString& file, int fitFrames, const std::atomic<bool>* cancel) {
    FileResult r;
    r.file = file;
    try {
        json pipe = pipeline;
        std::string key;
        const int src = fileSource(pipe, &key);
        if (src < 0) throw std::runtime_error("the pipeline has no file source (source.recording, .table or .rows)");
        pipe["blocks"][static_cast<std::size_t>(src)]["params"][key] = fromQ(QDir::toNativeSeparators(file));
        signallab::engine::Engine e(signallab::blocks::builtin_registry());
        e.load(pipe);
        if (fitFrames > 0) {
            const json learned = e.fit(static_cast<std::uint64_t>(fitFrames));
            for (auto& b : pipe["blocks"]) {
                const std::string id = b.value("id", "");
                if (learned.contains(id)) b["params"]["learned"] = learned[id];
            }
            e.load(pipe);
        }
        const auto unready = e.unready_blocks();
        if (!unready.empty()) throw std::runtime_error("needs learning: " + unready.front() + " (learn from the first frames of each file)");
        r.period = e.frame_period_s();
        struct Ev { const signallab::sdk::Buffer* buf; bool was = false; };
        std::vector<Ev> events;
        std::vector<std::pair<std::string, const signallab::sdk::Buffer*>> scalars;
        const signallab::sdk::Buffer* rul = nullptr;
        std::size_t rulHealth = 3;
        for (std::size_t i = 0; i < e.size(); ++i) {
            for (std::size_t p = 0; p < e.output_count(i); ++p) {
                const auto& buf = e.output(i, p);
                const std::string ref = e.block_id(i) + "." + e.block_info(i).outputs[p].name;
                using signallab::sdk::PortType;
                if (buf.shape.type == PortType::Event) events.push_back({&buf});
                else if (buf.shape.type == PortType::Scalar) scalars.push_back({ref, &buf});
                if (e.block_type(i) == "prognosis.rul" && p == 0) rul = &buf;
            }
        }
        while (e.step()) {
            if (cancel && cancel->load()) throw std::runtime_error("cancelled");
            ++r.steps;
            const double t = static_cast<double>(r.steps) * r.period;
            for (auto& ev : events) {
                if (!ev.buf->valid || ev.buf->step != e.steps()) continue;
                if (ev.buf->active && !ev.was) {
                    ++r.alarms;
                    if (r.firstAlarmS < 0) r.firstAlarmS = t;
                }
                ev.was = ev.buf->active;
            }
            for (const auto& [ref, buf] : scalars) {
                if (!buf->valid || buf->step != e.steps()) continue;
                auto it = r.maxOf.find(ref);
                if (it == r.maxOf.end()) r.maxOf[ref] = buf->data[0];
                else it->second = std::max(it->second, buf->data[0]);
            }
            if (rul && rul->valid && rul->step == e.steps()) {
                r.lastRulS = rul->data[0];
                r.health.push_back(rul->data[rulHealth]);
            }
        }
    } catch (const std::exception& ex) {
        r.error = QString::fromStdString(ex.what());
    }
    return r;
}

std::vector<double> learnRulPrior(const std::vector<FileResult>& runs, bool exponential, double onsetSigma,
                                  int baselineSteps, int minPoints, QString* why) {
    std::vector<std::array<double, 2>> ab;
    double noise = 0;
    int skipped = 0;
    for (const auto& r : runs) {
        const auto& h = r.health;
        if (static_cast<int>(h.size()) <= baselineSteps + minPoints || !(r.period > 0)) {
            ++skipped;
            continue;
        }
        double m = 0, s = 0;
        for (int i = 0; i < baselineSteps; ++i) m += h[static_cast<std::size_t>(i)];
        m /= baselineSteps;
        for (int i = 0; i < baselineSteps; ++i) s += (h[static_cast<std::size_t>(i)] - m) * (h[static_cast<std::size_t>(i)] - m);
        s = std::sqrt(s / std::max(1, baselineSteps - 1));
        const double level = m + onsetSigma * s;
        std::size_t onset = h.size();
        for (std::size_t i = static_cast<std::size_t>(baselineSteps); i + 2 < h.size(); ++i) {
            if (h[i] > level && h[i + 1] > level && h[i + 2] > level && h[i] > m) {
                onset = i;
                break;
            }
        }
        std::vector<double> x, y;
        for (std::size_t i = onset; i < h.size(); ++i) {
            if (!(h[i] > level && h[i] > m)) continue;
            x.push_back(static_cast<double>(i - onset) * r.period);
            y.push_back(exponential ? std::log(h[i] - m) : h[i] - m);
        }
        if (static_cast<int>(x.size()) < minPoints) {
            ++skipped;
            continue;
        }
        const double n = static_cast<double>(x.size());
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            sx += x[i];
            sy += y[i];
            sxx += x[i] * x[i];
            sxy += x[i] * y[i];
        }
        const double d = n * sxx - sx * sx;
        if (!(d > 0)) {
            ++skipped;
            continue;
        }
        const double b = (n * sxy - sx * sy) / d, a = (sy - b * sx) / n;
        double sse = 0;
        for (std::size_t i = 0; i < x.size(); ++i) sse += (y[i] - a - b * x[i]) * (y[i] - a - b * x[i]);
        noise += sse / std::max(1.0, n - 2);
        ab.push_back({a, b});
    }
    if (ab.size() < 3) {
        if (why) *why = QString("needs at least three runs that degrade (%1 usable, %2 without a trend)").arg(ab.size()).arg(skipped);
        return {};
    }
    const double k = static_cast<double>(ab.size());
    double ma = 0, mb = 0;
    for (const auto& v : ab) {
        ma += v[0];
        mb += v[1];
    }
    ma /= k;
    mb /= k;
    double vaa = 0, vab = 0, vbb = 0;
    for (const auto& v : ab) {
        vaa += (v[0] - ma) * (v[0] - ma);
        vab += (v[0] - ma) * (v[1] - mb);
        vbb += (v[1] - mb) * (v[1] - mb);
    }
    vaa /= k - 1;
    vab /= k - 1;
    vbb /= k - 1;
    // keep it positive definite when the runs are nearly identical
    vaa = std::max(vaa, 1e-9 + 1e-6 * ma * ma);
    vbb = std::max(vbb, 1e-12 + 1e-6 * mb * mb);
    if (vab * vab >= 0.99 * vaa * vbb) vab = (vab > 0 ? 1 : -1) * 0.99 * std::sqrt(vaa * vbb);
    if (why) *why = QString("from %1 runs%2").arg(ab.size()).arg(skipped ? QString(" (%1 without a trend left out)").arg(skipped) : QString());
    return {ma, mb, vaa, vab, vbb, std::max(noise / k, 1e-12)};
}

QString toCsv(const std::vector<FileResult>& results) {
    std::set<std::string> refs;
    for (const auto& r : results) for (const auto& [k, v] : r.maxOf) refs.insert(k);
    QString out;
    QTextStream o(&out);
    o << "file,steps,duration_s,alarms,first_alarm_s,last_rul_s";
    for (const auto& k : refs) o << ",max " << QString::fromStdString(k);
    o << ",error\n";
    for (const auto& r : results) {
        o << QFileInfo(r.file).fileName() << "," << r.steps << "," << QString::number(r.steps * r.period, 'g', 8) << ","
          << r.alarms << "," << (r.firstAlarmS >= 0 ? QString::number(r.firstAlarmS, 'g', 8) : QString()) << ","
          << (r.lastRulS >= 0 ? QString::number(r.lastRulS, 'g', 8) : QString());
        for (const auto& k : refs) {
            const auto it = r.maxOf.find(k);
            o << "," << (it != r.maxOf.end() ? QString::number(it->second, 'g', 8) : QString());
        }
        o << "," << QString(r.error).replace(',', ';') << "\n";
    }
    return out;
}

}  // namespace batch

BatchDialog::BatchDialog(Project* project, QWidget* parent)
    : QDialog(parent), project_(project), cancel_(std::make_shared<std::atomic<bool>>(false)),
      done_(std::make_shared<std::atomic<int>>(0)) {
    setWindowTitle("Batch run");
    setObjectName("batchDialog");
    resize(900, 560);
    auto* v = new QVBoxLayout(this);
    auto* hint = new QLabel("Runs the project's pipeline over every recording in a folder: its file source reads each "
                            "file in turn, the C++ engine plays it to the end. One row per file.");
    hint->setWordWrap(true);
    hint->setProperty("role", "hint");
    v->addWidget(hint);

    auto* form = new QFormLayout;
    folder_ = new QLineEdit(QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("SignalLab/data"));
    auto* browse = new QPushButton("Browse…");
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, "Folder of recordings", folder_->text());
        if (!d.isEmpty()) folder_->setText(QDir::toNativeSeparators(d));
    });
    auto* fr = new QWidget;
    auto* fh = new QHBoxLayout(fr);
    fh->setContentsMargins(0, 0, 0, 0);
    fh->addWidget(folder_, 1);
    fh->addWidget(browse);
    pattern_ = new QLineEdit("*.csv");
    fitEach_ = new QCheckBox("Learn the baseline from the first frames of each file");
    fitEach_->setChecked(project_->needsFit());
    fitFrames_ = new QSpinBox;
    fitFrames_->setRange(2, 100000);
    fitFrames_->setValue(20);
    fitFrames_->setSuffix(" frames");
    auto* fit = new QWidget;
    auto* fth = new QHBoxLayout(fit);
    fth->setContentsMargins(0, 0, 0, 0);
    fth->addWidget(fitEach_);
    fth->addWidget(fitFrames_);
    fth->addStretch(1);
    form->addRow("Folder", fr);
    form->addRow("Files", pattern_);
    form->addRow("Baseline", fit);
    v->addLayout(form);

    auto* bar = new QHBoxLayout;
    runBtn_ = new QPushButton("Run all");
    runBtn_->setProperty("accent", true);
    cancelBtn_ = new QPushButton("Cancel");
    cancelBtn_->setEnabled(false);
    exportBtn_ = new QPushButton("Export CSV…");
    exportBtn_->setEnabled(false);
    priorBtn_ = new QPushButton("Learn RUL prior");
    priorBtn_->setToolTip("From these run-to-failure runs: the prior of the Remaining useful life block's Bayesian "
                          "model, so its first estimates lean on how earlier machines degraded");
    priorBtn_->setEnabled(false);
    connect(priorBtn_, &QPushButton::clicked, this, [this] { status_->setText(learnPrior()); });
    progress_ = new QProgressBar;
    progress_->setTextVisible(true);
    bar->addWidget(runBtn_);
    bar->addWidget(cancelBtn_);
    bar->addWidget(progress_, 1);
    bar->addWidget(priorBtn_);
    bar->addWidget(exportBtn_);
    v->addLayout(bar);
    status_ = new QLabel;
    status_->setWordWrap(true);
    v->addWidget(status_);
    table_ = new QTableWidget;
    table_->verticalHeader()->hide();
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    v->addWidget(table_, 1);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(bb);

    connect(runBtn_, &QPushButton::clicked, this, &BatchDialog::start);
    connect(cancelBtn_, &QPushButton::clicked, this, [this] { cancel_->store(true); });
    connect(exportBtn_, &QPushButton::clicked, this, [this] {
        const QString p = QFileDialog::getSaveFileName(this, "Export batch results", "batch_results.csv", "CSV (*.csv)");
        if (!p.isEmpty()) exportCsv(p);
    });
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] {
        if (watcher_.isRunning()) progress_->setValue(done_->load());
    });
    timer->start(200);
    connect(&watcher_, &QFutureWatcher<std::vector<batch::FileResult>>::finished, this, [this] {
        results_ = watcher_.result();
        runBtn_->setEnabled(true);
        cancelBtn_->setEnabled(false);
        exportBtn_->setEnabled(!results_.empty());
        bool health = false;
        for (const auto& r : results_) health = health || !r.health.empty();
        priorBtn_->setEnabled(health);
        progress_->setValue(progress_->maximum());
        showResults();
        emit finished();
    });
}

BatchDialog::~BatchDialog() {
    cancel_->store(true);
    watcher_.waitForFinished();
}

void BatchDialog::setFolder(const QString& dir) { folder_->setText(dir); }
void BatchDialog::setPattern(const QString& p) { pattern_->setText(p); }
void BatchDialog::setFitFrames(int frames) {
    fitEach_->setChecked(frames > 0);
    if (frames > 0) fitFrames_->setValue(frames);
}
bool BatchDialog::running() const { return watcher_.isRunning(); }

void BatchDialog::start() {
    if (watcher_.isRunning()) return;
    const json pipe = project_->pipelineForRun();
    if (batch::fileSource(pipe) < 0) {
        status_->setText("The pipeline has no file source (source.recording, source.table or source.rows) to point at each file.");
        return;
    }
    const QDir dir(folder_->text());
    const QStringList names = dir.entryList(pattern_->text().split(QRegularExpression("[;\\s]+"), Qt::SkipEmptyParts), QDir::Files, QDir::Name);
    if (names.isEmpty()) {
        status_->setText("No files match " + pattern_->text() + " in " + QDir::toNativeSeparators(dir.absolutePath()));
        return;
    }
    QStringList files;
    for (const auto& n : names) files << dir.absoluteFilePath(n);
    total_ = files.size();
    progress_->setRange(0, total_);
    progress_->setValue(0);
    cancel_->store(false);
    done_->store(0);
    runBtn_->setEnabled(false);
    cancelBtn_->setEnabled(true);
    exportBtn_->setEnabled(false);
    status_->setText(QString("Running %1 files…").arg(total_));
    const int fit = fitEach_->isChecked() ? fitFrames_->value() : 0;
    auto cancel = cancel_;
    auto done = done_;
    watcher_.setFuture(QtConcurrent::run([pipe, files, fit, cancel, done]() {
        std::vector<batch::FileResult> out;
        for (const QString& f : files) {
            if (cancel->load()) break;
            out.push_back(batch::runFile(pipe, f, fit, cancel.get()));
            done->fetch_add(1);
        }
        return out;
    }));
}

void BatchDialog::showResults() {
    std::set<std::string> refs;
    for (const auto& r : results_) for (const auto& [k, v] : r.maxOf) refs.insert(k);
    QStringList head = {"File", "Steps", "Alarms", "First alarm", "Last RUL"};
    for (const auto& k : refs) head << "max " + QString::fromStdString(k);
    head << "Error";
    table_->clear();
    table_->setColumnCount(head.size());
    table_->setHorizontalHeaderLabels(head);
    table_->setRowCount(static_cast<int>(results_.size()));
    int failed = 0, alarmed = 0;
    for (int i = 0; i < table_->rowCount(); ++i) {
        const auto& r = results_[static_cast<std::size_t>(i)];
        failed += r.error.isEmpty() ? 0 : 1;
        alarmed += r.alarms > 0 ? 1 : 0;
        int c = 0;
        auto put = [&](const QString& s) { table_->setItem(i, c++, new QTableWidgetItem(s)); };
        put(QFileInfo(r.file).fileName());
        put(QString::number(r.steps));
        put(QString::number(r.alarms));
        put(r.firstAlarmS >= 0 ? QString("%1 s").arg(r.firstAlarmS, 0, 'g', 6) : QString("–"));
        put(r.lastRulS >= 0 ? QString("%1 s").arg(r.lastRulS, 0, 'g', 6) : QString("–"));
        for (const auto& k : refs) {
            const auto it = r.maxOf.find(k);
            put(it != r.maxOf.end() ? QString::number(it->second, 'g', 5) : QString());
        }
        put(r.error);
    }
    table_->resizeColumnsToContents();
    status_->setText(QString("%1 files: %2 with an alarm%3.").arg(results_.size()).arg(alarmed)
                         .arg(failed ? QString(", %1 failed (see the Error column)").arg(failed) : QString()));
    postConsole(failed ? ConsoleLevel::Warn : ConsoleLevel::Good,
                QString("Batch run: %1 files, %2 with an alarm, %3 failed").arg(results_.size()).arg(alarmed).arg(failed));
}

QString BatchDialog::learnPrior() {
    json pipe = project_->pipeline();
    for (auto& b : pipe["blocks"]) {
        if (b.value("type", "") != "prognosis.rul") continue;
        const json p = b.value("params", json::object());
        QString why;
        const auto prior = batch::learnRulPrior(results_, p.value("model", std::string("exponential")) == "exponential",
                                                p.value("onset_sigma", 3.0), fitEach_->isChecked() ? fitFrames_->value() : 20,
                                                static_cast<int>(p.value("min_points", 8LL)), &why);
        if (prior.empty()) return "RUL prior not learned: " + why;
        b["params"]["method"] = "bayesian";
        b["params"]["prior"] = prior;
        project_->breakUndoGroup();
        project_->setPipeline(pipe);
        const QString text = QString("RUL prior for '%1' %2: rate %3 /s (sd %4); set, estimator: bayesian")
                                 .arg(QString::fromStdString(b.value("id", ""))).arg(why).arg(prior[1], 0, 'g', 4)
                                 .arg(std::sqrt(prior[4]), 0, 'g', 3);
        postConsole(ConsoleLevel::Good, text);
        return text;
    }
    return "The pipeline has no Remaining useful life block.";
}

bool BatchDialog::exportCsv(const QString& path) const {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    f.write(batch::toCsv(results_).toUtf8());
    return true;
}

}  // namespace studio
