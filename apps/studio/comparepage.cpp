#include "comparepage.h"

#include "plotwidget.h"
#include "project.h"
#include "targetlink.h"
#include "targetpage.h"
#include "theme.h"

#include "signallab/build_info.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>

namespace studio {

using nlohmann::json;

namespace {

ComparePage::Trace readTrace(const QString& path, QString* error) {
    ComparePage::Trace t;
    std::ifstream in(path.toStdString());
    if (!in) {
        *error = "cannot read " + path;
        return t;
    }
    std::string line;
    if (!std::getline(in, line)) {
        *error = "empty trace " + path;
        return t;
    }
    std::map<std::string, std::size_t> index;
    try {
        const json head = json::parse(line);
        for (const auto& p : head.at("ports")) {
            ComparePage::Port port;
            port.ref = p.value("ref", "");
            port.type = p.value("type", "");
            if (p.contains("names")) port.names = p["names"].get<std::vector<std::string>>();
            if (port.type == "spectrum" && t.stepSeconds == 0 && p.value("rate", 0.0) > 0) t.stepSeconds = 1.0 / p["rate"].get<double>();
            index[port.ref] = t.ports.size();
            t.ports.push_back(port);
        }
        while (std::getline(in, line)) {
            if (line.empty()) continue;
            const json row = json::parse(line);
            for (auto& port : t.ports) port.steps.emplace_back();
            for (auto it = row["v"].begin(); it != row["v"].end(); ++it) {
                const auto f = index.find(it.key());
                if (f != index.end()) t.ports[f->second].steps.back() = it.value().get<std::vector<double>>();
            }
            ++t.steps;
        }
    } catch (const std::exception& e) {
        *error = QString("bad trace %1: %2").arg(path, e.what());
    }
    return t;
}

std::vector<ComparePage::Diff> compareTraces(const ComparePage::Trace& a, const ComparePage::Trace& b) {
    std::vector<ComparePage::Diff> out;
    for (const auto& pa : a.ports) {
        ComparePage::Diff d;
        d.ref = pa.ref;
        const auto pb = std::find_if(b.ports.begin(), b.ports.end(), [&](const ComparePage::Port& p) { return p.ref == pa.ref; });
        if (pb == b.ports.end() || a.steps != b.steps) {
            d.missing = true;
            out.push_back(d);
            continue;
        }
        for (std::size_t s = 0; s < a.steps; ++s) {
            const auto& va = pa.steps[s];
            const auto& vb = pb->steps[s];
            if (va.size() != vb.size()) {
                d.missing = true;
                continue;
            }
            for (std::size_t i = 0; i < va.size(); ++i) {
                d.maxAbs = std::max(d.maxAbs, std::fabs(va[i] - vb[i]));
                d.scale = std::max({d.scale, std::fabs(va[i]), std::fabs(vb[i])});
                ++d.values;
            }
        }
        out.push_back(d);
    }
    return out;
}

QString fmt(double v) { return v == 0 ? QString("0") : QString::number(v, 'e', 2); }

}  // namespace

ComparePage::ComparePage(Project* project, TargetPage* target, QWidget* parent)
    : QWidget(parent), project_(project), target_(target) {
    auto* heading = new QLabel("Compare Windows and QNX");
    heading->setProperty("role", "heading");
    auto* hint = new QLabel("Runs the project's pipeline on Windows and on QNX with the same simulated board and fault "
                            "scenario (in simulated time, so both process exactly the same samples) and compares every "
                            "output step by step.");
    hint->setProperty("role", "hint");
    hint->setWordWrap(true);

    scenario_ = new QComboBox;
    scenario_->addItem("Healthy fan");
    scenario_->addItem("Imbalance 0.3 g at 10 s");
    scenario_->addItem("Bearing defect 0.3 g at 10 s");
    scenario_->addItem("Bearing wear from 10 s");
    seconds_ = new QDoubleSpinBox;
    seconds_->setRange(1, 3600);
    seconds_->setValue(30);
    seconds_->setSuffix(" s");
    useQnx_ = new QCheckBox("on QNX");
    useQnx_->setChecked(true);
    runBtn_ = new QPushButton("Run on Windows and QNX");
    runBtn_->setProperty("accent", true);
    status_ = new QLabel;
    status_->setWordWrap(true);
    banner_ = new QLabel;
    banner_->setAlignment(Qt::AlignCenter);
    banner_->setWordWrap(true);
    banner_->hide();

    auto* bar = new QHBoxLayout;
    bar->addWidget(new QLabel("Scenario"));
    bar->addWidget(scenario_);
    bar->addWidget(new QLabel("Duration"));
    bar->addWidget(seconds_);
    bar->addWidget(useQnx_);
    bar->addWidget(runBtn_);
    bar->addStretch(1);

    table_ = new QTableWidget(0, 5);
    table_->setAccessibleName("Outputs compared, Windows and QNX");
    table_->setHorizontalHeaderLabels({"Output", "Values", "Max |Windows - QNX|", "Relative to range", "Result"});
    table_->verticalHeader()->setVisible(false);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setStretchLastSection(true);

    timing_ = new QTableWidget(0, 3);
    timing_->setAccessibleName("Processing time per block");
    timing_->setHorizontalHeaderLabels({"Block", "Windows µs / step", "QNX µs / step"});
    timing_->verticalHeader()->setVisible(false);
    timing_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    timing_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    timing_->horizontalHeader()->setStretchLastSection(true);

    signal_ = new QComboBox;
    signal_->setMinimumWidth(260);
    overlay_ = new PlotWidget;
    overlay_->setTitle("Windows and QNX");
    overlay_->addSeries("Windows", Theme::signal());
    overlay_->addSeries("QNX", Theme::target());
    diff_ = new PlotWidget;
    diff_->setTitle("Difference (Windows - QNX)");
    diff_->addSeries("difference", Theme::warn());

    auto* tables = new QSplitter(Qt::Vertical);
    tables->addWidget(table_);
    tables->addWidget(timing_);
    tables->setStretchFactor(0, 3);
    tables->setStretchFactor(1, 2);
    auto* plots = new QWidget;
    auto* pl = new QVBoxLayout(plots);
    pl->setContentsMargins(0, 0, 0, 0);
    auto* sel = new QHBoxLayout;
    sel->addWidget(new QLabel("Show"));
    sel->addWidget(signal_, 1);
    pl->addLayout(sel);
    pl->addWidget(overlay_, 3);
    pl->addWidget(diff_, 2);
    auto* split = new QSplitter(Qt::Horizontal);
    split->addWidget(tables);
    split->addWidget(plots);
    split->setSizes({620, 620});

    auto* lay = new QVBoxLayout(this);
    lay->addWidget(heading);
    lay->addWidget(hint);
    lay->addLayout(bar);
    lay->addWidget(banner_);
    lay->addWidget(status_);
    lay->addWidget(split, 1);

    connect(runBtn_, &QPushButton::clicked, this, [this] { run(useQnx_->isChecked()); });
    connect(useQnx_, &QCheckBox::toggled, this, [this](bool on) { runBtn_->setText(on ? "Run on Windows and QNX" : "Run on Windows"); });
    connect(&watcher_, &QFutureWatcher<Result>::finished, this, [this] {
        result_ = watcher_.result();
        showResult();
        runBtn_->setEnabled(true);
        emit finished();
    });
    connect(signal_, &QComboBox::currentIndexChanged, this, &ComparePage::plotSelected);
    connect(table_, &QTableWidget::cellClicked, this, [this](int row, int) {
        const QString ref = table_->item(row, 0)->text();
        const int i = signal_->findText(ref, Qt::MatchStartsWith);
        if (i >= 0) signal_->setCurrentIndex(i);
    });
    status_->setText("Choose a scenario and run. The simulated board is deterministic, so any difference comes from "
                     "the platforms (compiler, maths library), not from the input.");
}

bool ComparePage::running() const { return watcher_.isRunning(); }
QString ComparePage::statusText() const { return status_->text(); }
QString ComparePage::bannerText() const { return banner_->isVisible() || !banner_->text().isEmpty() ? banner_->text() : QString(); }

QStringList ComparePage::scenarioCommands() const {
    switch (scenario_->currentIndex()) {
        case 1: return {"after 10 imbalance 0.3"};
        case 2: return {"after 10 bearing 0.3"};
        case 3: return {"after 10 wear_rate 0.002", "after 10 wear_growth 0.03"};
        default: return {};
    }
}

void ComparePage::run(bool withQnx) {
    if (running()) return;
    runBtn_->setEnabled(false);
    status_->setText(withQnx ? "Running on Windows, then on QNX…" : "Running on Windows…");
    status_->setStyleSheet("color: " + Theme::warn().name() + ";");

    const json pipeline = project_->pipelineForRun();
    const bool fit = project_->needsFit();
    const TargetSettings ts = target_->settings();
    const QStringList cmds = scenarioCommands();
    const double seconds = seconds_->value();
    // File sources (recordings, tables, rows): their files go along to QNX, into RAM
    // (/dev/shmem, flat), because the target's /data partition is small; removed after the run.
    QStringList files;
    json qnxPipeline = pipeline;
    for (auto& b : qnxPipeline["blocks"]) {
        const std::string type = b.value("type", "");
        if (type != "source.recording" && type != "source.table" && type != "source.rows") continue;
        QString path = toQ(b.value("params", json::object()).value("path", ""));
        if (path.isEmpty()) continue;
        if (QFileInfo(path).isRelative() && !project_->path().isEmpty()) path = QFileInfo(project_->path()).dir().absoluteFilePath(path);
        if (!files.contains(path)) files << path;
        b["params"]["path"] = "/dev/shmem/" + fromQ(QFileInfo(path).fileName());
    }

    watcher_.setFuture(QtConcurrent::run([=]() -> Result {
        Result r;
        const QString base = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("signallab_compare");
        QDir(base).removeRecursively();
        QDir().mkpath(base + "/win");
        QDir().mkpath(base + "/qnx");
        const QString pipePath = base + "/compare.slpipe.json";
        {
            std::ofstream out(pipePath.toStdString());
            out << pipeline.dump(2) << "\n";
        }
        QDir().mkpath(base + "/to_qnx");
        const QString qnxPipePath = base + "/to_qnx/compare.slpipe.json";
        {
            std::ofstream out(qnxPipePath.toStdString());
            out << qnxPipeline.dump(2) << "\n";
        }
        QStringList common = {"--board", "sim", "--seconds", QString::number(seconds)};
        for (const auto& c : cmds) common << "--board-cmd" << c;
        if (fit) common << "--fit" << QString::number(ts.fitFrames);

        // Windows
        QStringList wargs = {"run", pipePath, "--out", base + "/win", "--trace", base + "/win/trace.jsonl"};
        wargs << common;
        const CmdResult w = runProcess(TargetLink::localRuntime(), wargs, 300000);
        if (!w.ok()) {
            r.error = "Windows run failed: " + w.text().left(600);
            return r;
        }
        QString err;
        r.win = readTrace(base + "/win/trace.jsonl", &err);
        try {
            std::ifstream s((base + "/win/summary.json").toStdString());
            r.winSummary = json::parse(s);
        } catch (const std::exception&) {
        }
        if (!err.isEmpty()) {
            r.error = err;
            return r;
        }
        if (!withQnx) return r;

        // QNX: same program version as this Studio, same pipeline, same scenario.
        const TargetLink link(ts);
        const QString root = TargetLink::remoteRoot();
        const CmdResult v = link.ssh(root + "/bin/signallab-runtime --version");
        if (v.code == 255 || v.code < 0) {
            r.qnxError = "QNX target not reachable: " + v.text().left(300);
            return r;
        }
        if (!link.installedBuildIsCurrent()) {
            const CmdResult inst = link.install();
            if (!inst.ok()) {
                r.qnxError = "cannot install the QNX programs: " + inst.text().left(300);
                return r;
            }
        }
        r.qnxVersion = QString::fromStdString(signallab::build_info().version);
        const QString dir = root + "/compare";
        link.ssh("rm -rf " + dir + " && mkdir -p " + dir);
        QString shmemFiles;
        for (const auto& f : files) shmemFiles += " /dev/shmem/" + QFileInfo(f).fileName();
        CmdResult u = link.scp({qnxPipePath}, dir);
        if (u.ok() && !files.isEmpty()) u = link.scp(files, "/dev/shmem");
        if (!u.ok()) {
            if (!files.isEmpty()) link.ssh("rm -f" + shmemFiles);
            r.qnxError = "upload failed: " + u.text().simplified().left(300);
            return r;
        }
        QString cmd = root + "/bin/signallab-runtime run " + dir + "/compare.slpipe.json --out " + dir + " --trace " + dir +
                      "/trace.jsonl --board sim --seconds " + QString::number(seconds);
        for (const auto& c : cmds) cmd += " --board-cmd '" + c + "'";
        if (fit) cmd += " --fit " + QString::number(ts.fitFrames);
        const CmdResult q = link.ssh(cmd + " > " + dir + "/stdout.json", 300000);
        if (!files.isEmpty()) link.ssh("rm -f" + shmemFiles);
        if (!q.ok()) {
            r.qnxError = "QNX run failed: " + q.text().left(600);
            return r;
        }
        const CmdResult f = link.fetch({dir + "/trace.jsonl", dir + "/summary.json"}, base + "/qnx", 120000);
        if (!f.ok()) {
            r.qnxError = "download failed: " + f.text().left(300);
            return r;
        }
        r.qnx = readTrace(base + "/qnx/trace.jsonl", &err);
        try {
            std::ifstream s((base + "/qnx/summary.json").toStdString());
            r.qnxSummary = json::parse(s);
        } catch (const std::exception&) {
        }
        if (!err.isEmpty()) {
            r.qnxError = err;
            return r;
        }
        r.diffs = compareTraces(r.win, r.qnx);
        return r;
    }));
}

void ComparePage::showResult() {
    table_->setRowCount(0);
    timing_->setRowCount(0);
    signal_->blockSignals(true);
    signal_->clear();
    signal_->blockSignals(false);
    overlay_->clearData();
    diff_->clearData();
    banner_->clear();
    banner_->hide();
    if (!result_.error.isEmpty()) {
        status_->setText(result_.error);
        status_->setStyleSheet("color: " + Theme::alarm().name() + ";");
        return;
    }
    const bool haveQnx = result_.qnxError.isEmpty() && !result_.qnx.ports.empty();
    int different = 0, identical = 0;
    double worstRel = 0;
    const auto& ports = result_.win.ports;
    table_->setRowCount(static_cast<int>(ports.size()));
    for (int i = 0; i < static_cast<int>(ports.size()); ++i) {
        const auto& p = ports[static_cast<std::size_t>(i)];
        table_->setItem(i, 0, new QTableWidgetItem(toQ(p.ref)));
        if (!haveQnx) {
            table_->setItem(i, 1, new QTableWidgetItem(QString::number(p.steps.size()) + " steps"));
            continue;
        }
        const auto& d = result_.diffs[static_cast<std::size_t>(i)];
        const double rel = d.scale > 0 ? d.maxAbs / d.scale : 0;
        worstRel = std::max(worstRel, rel);
        table_->setItem(i, 1, new QTableWidgetItem(QString::number(d.values)));
        table_->setItem(i, 2, new QTableWidgetItem(fmt(d.maxAbs)));
        table_->setItem(i, 3, new QTableWidgetItem(fmt(rel)));
        QString verdict;
        QColor c = Theme::ok();
        if (d.missing) {
            verdict = "missing on one side";
            c = Theme::alarm();
            ++different;
        } else if (d.maxAbs == 0) {
            verdict = "bit-identical";
            ++identical;
        } else if (rel <= 1e-9) {
            verdict = "agree (rounding only)";
        } else {
            verdict = "DIFFERENT";
            c = Theme::alarm();
            ++different;
        }
        auto* it = new QTableWidgetItem(verdict);
        it->setForeground(c);
        table_->setItem(i, 4, it);
    }

    // Signals to plot
    signal_->blockSignals(true);
    for (const auto& p : ports) {
        if (p.type == "scalar") signal_->addItem(toQ(p.ref), QStringList{toQ(p.ref), "0"});
        else if (p.type == "event") signal_->addItem(toQ(p.ref) + " (active)", QStringList{toQ(p.ref), "0"});
        else if (p.type == "features") {
            for (std::size_t k = 0; k < p.names.size(); ++k) {
                signal_->addItem(toQ(p.ref) + " : " + toQ(p.names[k]), QStringList{toQ(p.ref), QString::number(k)});
            }
        }
    }
    signal_->blockSignals(false);
    if (signal_->count() > 0) {
        int pick = 0;
        for (int i = 0; i < signal_->count(); ++i) {
            if (signal_->itemText(i).contains("score") || signal_->itemText(i).contains("rul_s")) {
                pick = i;
                break;
            }
        }
        signal_->setCurrentIndex(pick);
        plotSelected();
    }

    // Timing per block
    auto stepUs = [](const json& summary) {
        std::map<std::string, double> m;
        if (summary.is_object() && summary.contains("blocks")) {
            for (const auto& b : summary["blocks"]) m[b.value("id", "")] = b.value("mean_us", 0.0);
        }
        return m;
    };
    const auto tw = stepUs(result_.winSummary), tq = stepUs(result_.qnxSummary);
    if (result_.winSummary.is_object() && result_.winSummary.contains("blocks")) {
        const auto& bl = result_.winSummary["blocks"];
        timing_->setRowCount(static_cast<int>(bl.size()));
        for (int i = 0; i < static_cast<int>(bl.size()); ++i) {
            const std::string id = bl[i].value("id", "");
            timing_->setItem(i, 0, new QTableWidgetItem(toQ(id)));
            timing_->setItem(i, 1, new QTableWidgetItem(QString::number(tw.at(id), 'f', 1)));
            const auto q = tq.find(id);
            timing_->setItem(i, 2, new QTableWidgetItem(q == tq.end() ? "-" : QString::number(q->second, 'f', 1)));
        }
    }

    const std::size_t steps = result_.win.steps;
    const double secs = steps * result_.win.stepSeconds;
    if (!haveQnx) {
        status_->setText(QString("Windows: %1 steps (%2 s of signal). ").arg(steps).arg(secs, 0, 'f', 1) +
                         (result_.qnxError.isEmpty() ? QString("QNX not run.") : "QNX: " + result_.qnxError));
        status_->setStyleSheet("color: " + (result_.qnxError.isEmpty() ? Theme::muted() : Theme::warn()).name() + ";");
        return;
    }
    if (different == 0) {
        banner_->setText(QString("WINDOWS = QNX  ·  %1 of %1 outputs agree  ·  %2 bit-identical  ·  largest difference %3 of the range")
                             .arg(ports.size()).arg(identical).arg(fmt(worstRel)));
        banner_->setStyleSheet(QString("background:%1; color:%2; border-radius:6px; font-size:15pt; font-weight:800; padding:10px;").arg(Theme::okBg().name(), Theme::ok().name()));
        banner_->show();
        status_->setText(QString("Windows and QNX agree on every output: %1 outputs over %2 steps (%3 s of signal), "
                                 "%4 bit-identical, largest difference %5 of the output's range. QNX runs SignalLab %6.")
                             .arg(ports.size()).arg(steps).arg(secs, 0, 'f', 1).arg(identical).arg(fmt(worstRel))
                             .arg(result_.qnxVersion));
        status_->setStyleSheet("color: " + Theme::ok().name() + ";");
    } else {
        status_->setText(QString("%1 of %2 outputs differ between Windows and QNX.").arg(different).arg(ports.size()));
        banner_->setText(QString("WINDOWS ≠ QNX  ·  %1 of %2 outputs differ").arg(different).arg(ports.size()));
        banner_->setStyleSheet(QString("background:%1; color:%2; border-radius:6px; font-size:15pt; font-weight:800; padding:10px;").arg(Theme::alarm().name(), Theme::onAlarm().name()));
        banner_->show();
        status_->setStyleSheet("color: " + Theme::alarm().name() + ";");
    }
}

void ComparePage::plotSelected() {
    overlay_->clearData();
    diff_->clearData();
    const QStringList key = signal_->currentData().toStringList();
    if (key.size() != 2) return;
    const std::string ref = key[0].toStdString();
    const std::size_t k = static_cast<std::size_t>(key[1].toInt());
    auto series = [&](const Trace& t, std::vector<double>& x, std::vector<double>& y) {
        for (const auto& p : t.ports) {
            if (p.ref != ref) continue;
            for (std::size_t s = 0; s < p.steps.size(); ++s) {
                if (p.steps[s].size() <= k) continue;
                x.push_back(t.stepSeconds > 0 ? (s + 1) * t.stepSeconds : static_cast<double>(s + 1));
                y.push_back(p.steps[s][k]);
            }
        }
    };
    std::vector<double> xw, yw, xq, yq;
    series(result_.win, xw, yw);
    series(result_.qnx, xq, yq);
    const QString xl = result_.win.stepSeconds > 0 ? "s" : "step";
    overlay_->setXLabel(xl);
    diff_->setXLabel(xl);
    overlay_->setTitle(signal_->currentText());
    overlay_->setXY(0, xw, yw);
    if (!yq.empty()) overlay_->setXY(1, xq, yq);
    if (yq.size() == yw.size() && !yq.empty()) {
        std::vector<double> d(yw.size());
        for (std::size_t i = 0; i < d.size(); ++i) d[i] = yw[i] - yq[i];
        diff_->setXY(0, xw, d);
    }
}

}  // namespace studio
