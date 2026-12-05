#include "learnerpage.h"

#include "console.h"
#include "pipelinepage.h"
#include "project.h"
#include "theme.h"
#include "ui.h"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

namespace studio {

using nlohmann::json;

namespace {

QColor labelColor(int i) {
    static const QColor c[] = {Theme::ok(), Theme::alarm(), Theme::warn(), Theme::target(), Theme::purple(), Theme::signal()};
    return c[i % 6];
}

// Rows: actual label, columns: predicted label; cells shaded by the share of the row.
class ConfusionView : public QWidget {
public:
    void set(const std::vector<std::string>& labels, const std::vector<std::vector<int>>& m, const QString& title) {
        labels_ = labels;
        m_ = m;
        title_ = title;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), Theme::plotBackground());
        if (m_.empty()) {
            p.setPen(Theme::faint());
            p.drawText(rect(), Qt::AlignCenter, "Train and compare, then select a model to see its confusion matrix.");
            return;
        }
        const int n = static_cast<int>(m_.size());
        p.setFont(Theme::uiFont(9, QFont::DemiBold));
        p.setPen(Theme::text());
        p.drawText(QRect(10, 6, width() - 20, 18), Qt::AlignLeft | Qt::AlignVCenter, title_);
        const int left = 110, top = 66;
        const int cell = std::max(30, std::min((width() - left - 20) / n, (height() - top - 40) / n));
        p.setFont(Theme::uiFont(8));
        p.setPen(Theme::muted());
        p.drawText(QRect(left, 28, cell * n, 14), Qt::AlignCenter, "predicted");  // above the column labels (top - 16)
        p.save();
        p.translate(14, top + cell * n / 2.0);
        p.rotate(-90);
        p.drawText(QRect(-60, -8, 120, 16), Qt::AlignCenter, "actual");
        p.restore();
        for (int i = 0; i < n; ++i) {
            const QString l = QString::fromStdString(labels_[static_cast<std::size_t>(i)]);
            p.setPen(labelColor(i));
            p.drawText(QRect(left + i * cell, top - 16, cell, 14), Qt::AlignCenter, p.fontMetrics().elidedText(l, Qt::ElideRight, cell));
            p.drawText(QRect(24, top + i * cell, left - 30, cell), Qt::AlignRight | Qt::AlignVCenter, l);
        }
        for (int a = 0; a < n; ++a) {
            int rowSum = 0;
            for (int v : m_[static_cast<std::size_t>(a)]) rowSum += v;
            for (int q = 0; q < n; ++q) {
                const int v = m_[static_cast<std::size_t>(a)][static_cast<std::size_t>(q)];
                const double share = rowSum ? static_cast<double>(v) / rowSum : 0;
                QColor c = a == q ? Theme::ok() : Theme::alarm();
                c.setAlphaF(0.12 + 0.75 * share);
                const QRectF r(left + q * cell + 1, top + a * cell + 1, cell - 2, cell - 2);
                p.setPen(Qt::NoPen);
                p.setBrush(share > 0 ? c : Theme::panel());
                p.drawRoundedRect(r, 4, 4);
                p.setPen(Theme::text());
                p.setFont(Theme::uiFont(9.5, QFont::DemiBold));
                p.drawText(r, Qt::AlignCenter, QString::number(v));
            }
        }
    }

private:
    std::vector<std::string> labels_;
    std::vector<std::vector<int>> m_;
    QString title_;
};

class RankingView : public QWidget {
public:
    void set(const std::vector<std::pair<std::string, double>>& r, const QString& title = QString()) {
        r_ = r;
        if (!title.isEmpty()) title_ = title;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), Theme::plotBackground());
        if (r_.empty()) {
            p.setPen(Theme::faint());
            p.drawText(rect(), Qt::AlignCenter, "Feature ranking appears after Train and compare.");
            return;
        }
        p.setFont(Theme::uiFont(9, QFont::DemiBold));
        p.setPen(Theme::text());
        p.drawText(QRect(10, 6, width() - 20, 18), Qt::AlignLeft | Qt::AlignVCenter, title_);
        const double top = std::max(1e-12, r_.front().second);
        const int rows = static_cast<int>(r_.size());
        const int h = std::max(16, std::min(26, (height() - 40) / std::max(1, rows)));
        p.setFont(Theme::uiFont(8.5));
        for (int i = 0; i < rows; ++i) {
            const int y = 32 + i * h;
            p.setPen(Theme::muted());
            p.drawText(QRect(10, y, 120, h - 4), Qt::AlignRight | Qt::AlignVCenter, QString::fromStdString(r_[static_cast<std::size_t>(i)].first));
            const double w = (width() - 220) * std::sqrt(std::max(0.0, r_[static_cast<std::size_t>(i)].second / top));
            p.fillRect(QRectF(140, y + 3, std::max(2.0, w), h - 10), i < 2 ? Theme::signal() : Theme::borderStrong());
            p.setPen(Theme::text());
            p.drawText(QRect(static_cast<int>(146 + w), y, 70, h - 4), Qt::AlignLeft | Qt::AlignVCenter,
                       QString::number(r_[static_cast<std::size_t>(i)].second, 'g', 3));
        }
    }

private:
    std::vector<std::pair<std::string, double>> r_;
    QString title_ = "How well each feature separates the labels (Fisher score: spread of the means / spread within)";
};

// The two best-ranked features against each other, one colour per label; test frames hollow.
class ScatterView : public QWidget {
public:
    void set(const learner::Data& d) {
        pts_.clear();
        labels_ = d.frames.classes;
        if (d.ranking.size() < 2) {
            update();
            return;
        }
        fx_ = d.ranking[0].first;
        fy_ = d.ranking[1].first;
        const auto& names = d.frames.names;
        const auto ix = static_cast<std::size_t>(std::find(names.begin(), names.end(), fx_) - names.begin());
        const auto iy = static_cast<std::size_t>(std::find(names.begin(), names.end(), fy_) - names.begin());
        for (std::size_t i = 0; i < d.frames.X.size(); ++i) {
            const int li = static_cast<int>(std::find(labels_.begin(), labels_.end(), d.frames.y[i]) - labels_.begin());
            pts_.push_back({d.frames.X[i][ix], d.frames.X[i][iy], li, d.test[i]});
        }
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), Theme::plotBackground());
        if (pts_.empty()) {
            p.setPen(Theme::faint());
            p.drawText(rect(), Qt::AlignCenter, "The two best features, one colour per label, appear after Train and compare.");
            return;
        }
        const QRectF r(60, 30, width() - 80, height() - 70);
        double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300;
        for (const auto& q : pts_) {
            x0 = std::min(x0, q.x), x1 = std::max(x1, q.x), y0 = std::min(y0, q.y), y1 = std::max(y1, q.y);
        }
        if (x1 <= x0) x1 = x0 + 1;
        if (y1 <= y0) y1 = y0 + 1;
        p.setPen(Theme::grid());
        p.drawRect(r);
        p.setFont(Theme::uiFont(8.5));
        p.setPen(Theme::muted());
        p.drawText(QRectF(r.left(), r.bottom() + 6, r.width(), 16), Qt::AlignCenter, QString::fromStdString(fx_));
        p.save();
        p.translate(16, r.center().y());
        p.rotate(-90);
        p.drawText(QRectF(-100, -8, 200, 16), Qt::AlignCenter, QString::fromStdString(fy_));
        p.restore();
        for (const auto& q : pts_) {
            const QPointF c(r.left() + (q.x - x0) / (x1 - x0) * r.width(), r.bottom() - (q.y - y0) / (y1 - y0) * r.height());
            const QColor col = labelColor(q.label);
            p.setPen(QPen(col, 1.2));
            p.setBrush(q.test ? Qt::NoBrush : QBrush(col));
            p.drawEllipse(c, 2.6, 2.6);
        }
        int x = static_cast<int>(r.left());
        for (int i = 0; i < static_cast<int>(labels_.size()); ++i) {
            p.setPen(Qt::NoPen);
            p.setBrush(labelColor(i));
            p.drawEllipse(QPointF(x + 5, 16), 4, 4);
            p.setPen(Theme::text());
            const QString t = QString::fromStdString(labels_[static_cast<std::size_t>(i)]);
            p.drawText(QRect(x + 13, 8, 140, 16), Qt::AlignLeft | Qt::AlignVCenter, t);
            x += 24 + p.fontMetrics().horizontalAdvance(t);
        }
        p.setPen(Theme::faint());
        p.drawText(QRect(x + 10, 8, 260, 16), Qt::AlignLeft | Qt::AlignVCenter, "filled: training · hollow: test");
    }

private:
    struct Pt {
        double x, y;
        int label;
        bool test;
    };
    std::vector<Pt> pts_;
    std::vector<std::string> labels_;
    std::string fx_, fy_;
};

QTableWidgetItem* cell(const QString& text, const QColor& color = QColor()) {
    auto* it = new QTableWidgetItem(text);
    it->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
    if (color.isValid()) it->setForeground(color);
    return it;
}

}  // namespace

LearnerPage::LearnerPage(Project* project, PipelinePage* pipeline, QWidget* parent)
    : QWidget(parent), project_(project), pipeline_(pipeline) {
    auto* heading = new QLabel("Learner");
    heading->setProperty("role", "heading");
    auto* hint = new QLabel("Compare AI blocks on labelled data. Test data are whole segments the models never saw "
                            "(another recording, bearing or unit) or the last 30 % of each segment. Models are trained "
                            "in Python and tested in the C++ engine that runs on QNX.");
    hint->setProperty("role", "hint");
    hint->setWordWrap(true);

    source_ = new QComboBox;
    source_->setToolTip("The pipeline output whose features the models learn from");
    preset_ = new QComboBox;
    preset_->addItems({"Simulated fan faults", "IMS bearing: healthy vs outer race"});
    frames_ = new QSpinBox;
    frames_->setRange(10, 5000);
    frames_->setValue(120);
    frames_->setSuffix(" frames / segment");
    split_ = new QComboBox;
    split_->setObjectName("learnerSplit");
    split_->addItems({"Test: automatic", "Test: last 30 % of each segment", "Test: unseen segments"});
    split_->setToolTip("Unseen segments: the last segment of each label tests (nothing of it was used for training). "
                       "Last 30 %: optimistic for recordings, because neighbouring frames are similar. Automatic: unseen "
                       "segments for recordings with two or more segments per label.");
    runBtn_ = new QPushButton("Train and compare");
    runBtn_->setProperty("accent", true);
    status_ = new QLabel;
    status_->setWordWrap(true);
    auto* bar = new QHBoxLayout;
    bar->addWidget(new QLabel("Features from"));
    bar->addWidget(source_, 1);
    bar->addWidget(new QLabel("Data"));
    bar->addWidget(preset_);
    bar->addWidget(frames_);
    bar->addWidget(split_);
    // The actions on a second row (verification F-021: one row was wider than a 1600 px window).
    auto* actions = new QHBoxLayout;
    actions->addWidget(runBtn_);
    searchBtn_ = new QPushButton("Search models");
    searchBtn_->setToolTip("Every ticked AI block with its default settings and with each numeric setting halved and doubled; "
                           "the best result within the time and size limits is selected");
    maxUs_ = new QSpinBox;
    maxUs_->setRange(0, 1000000);
    maxUs_->setValue(200);
    maxUs_->setSuffix(" µs/frame");
    maxUs_->setSpecialValueText("any time");
    maxUs_->setAccessibleName("Largest C++ time per frame");
    maxUs_->setToolTip("Largest C++ time per frame a model may take (0 = no limit); the loop's whole step must fit its period");
    maxKB_ = new QSpinBox;
    maxKB_->setRange(0, 1000000);
    maxKB_->setValue(512);
    maxKB_->setSuffix(" kB");
    maxKB_->setSpecialValueText("any size");
    maxKB_->setAccessibleName("Largest model size");
    maxKB_->setToolTip("Largest model a search result may have (0 = no limit)");
    actions->addSpacing(12);
    actions->addWidget(searchBtn_);
    actions->addWidget(new QLabel("within"));
    actions->addWidget(maxUs_);
    actions->addWidget(maxKB_);
    actions->addStretch(1);

    // Data
    segTable_ = new QTableWidget(0, 3);
    segTable_->setHorizontalHeaderLabels({"Label", "Source", "Frames from"});
    segTable_->horizontalHeader()->setStretchLastSection(true);
    segTable_->verticalHeader()->hide();
    segTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    auto* addSim = new QPushButton("Add scenario…");
    auto* addRec = new QPushButton("Add recording range…");
    auto* remove = new QPushButton("Remove");
    auto* dataBox = new QGroupBox("Labelled data");
    auto* dl = new QVBoxLayout(dataBox);
    dl->addWidget(segTable_, 1);
    auto* db = new QHBoxLayout;
    db->addWidget(addSim);
    db->addWidget(addRec);
    db->addStretch(1);
    db->addWidget(remove);
    dl->addLayout(db);

    models_ = new QListWidget;
    auto* modelBox = new QGroupBox("AI blocks to compare");
    auto* ml = new QVBoxLayout(modelBox);
    ml->addWidget(models_);
    for (const auto& f : python::blockFiles()) {
        const std::string task = f.block.is_object() ? f.block.value("task", "") : "";
        if (task != "classify" && task != "anomaly") continue;
        auto* it = new QListWidgetItem(QString("%1   (%2)").arg(QString::fromStdString(f.block.value("title", "")), QString::fromStdString(task)));
        it->setData(Qt::UserRole, f.path);
        it->setData(Qt::UserRole + 1, f.name);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(Qt::Checked);
        models_->addItem(it);
    }

    auto* left = new QSplitter(Qt::Vertical);
    left->addWidget(dataBox);
    left->addWidget(modelBox);
    left->setStretchFactor(0, 3);
    left->setStretchFactor(1, 2);

    // Results
    resultTable_ = new QTableWidget(0, 8);
    resultTable_->setHorizontalHeaderLabels({"AI block", "Task", "Accuracy", "F1", "AUC", "µs / frame", "Size", "Python = C++"});
    resultTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    resultTable_->verticalHeader()->hide();
    resultTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    resultTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    auto* resBox = new QGroupBox("Results on the test frames");
    auto* rl = new QVBoxLayout(resBox);
    rl->addWidget(resultTable_);
    useBtn_ = new QPushButton("Use in pipeline");
    useBtn_->setToolTip("Adds the selected AI block with its trained model after the block whose features it learned from");
    useBtn_->setEnabled(false);
    rl->addWidget(useBtn_, 0, Qt::AlignLeft);

    confusion_ = new ConfusionView;
    ranking_ = new RankingView;
    scatter_ = new ScatterView;
    tabs_ = new QTabWidget;
    tabs_->addTab(confusion_, "Confusion matrix");
    tabs_->addTab(scatter_, "Feature space");
    rankBy_ = new QComboBox;
    rankBy_->setObjectName("rankBy");
    rankBy_->addItems({"Separates the labels (Fisher score)", "Trend over each segment (health indicator for RUL)",
                       "Structure without labels (Laplacian score)"});
    rankBy_->setToolTip("Labels: for classifiers. Trend: monotonicity, trendability and prognosability of each "
                        "feature over the segments in time order, for choosing a remaining-useful-life indicator. "
                        "Without labels: features that keep the neighbourhood structure of the data.");
    connect(rankBy_, &QComboBox::currentIndexChanged, this, [this] { showRanking(); });
    auto* rankTab = new QWidget;
    auto* rkl = new QVBoxLayout(rankTab);
    rkl->setContentsMargins(0, 4, 0, 0);
    auto* rkBar = new QHBoxLayout;
    rkBar->addWidget(new QLabel("Rank by"));
    rkBar->addWidget(rankBy_, 1);
    rkl->addLayout(rkBar);
    rkl->addWidget(ranking_, 1);
    tabs_->addTab(rankTab, "Feature ranking");

    auto* right = new QSplitter(Qt::Vertical);
    right->addWidget(resBox);
    right->addWidget(tabs_);
    right->setStretchFactor(0, 2);
    right->setStretchFactor(1, 3);
    right->setSizes({300, 380});  // the results of the 4 shipped AI blocks without scrolling

    auto* split = new QSplitter(Qt::Horizontal);
    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);

    auto* lay = new QVBoxLayout(this);
    lay->addWidget(heading);
    lay->addWidget(hint);
    lay->addLayout(bar);
    lay->addLayout(actions);
    lay->addWidget(status_);
    lay->addWidget(split, 1);

    connect(preset_, &QComboBox::activated, this, &LearnerPage::usePreset);
    connect(addSim, &QPushButton::clicked, this, &LearnerPage::addSimulated);
    connect(addRec, &QPushButton::clicked, this, &LearnerPage::addRecording);
    connect(remove, &QPushButton::clicked, this, [this] {
        const int r = segTable_->currentRow();
        if (r >= 0 && r < static_cast<int>(segments_.size())) segments_.erase(segments_.begin() + r);
        showSegments();
    });
    connect(runBtn_, &QPushButton::clicked, this, &LearnerPage::run);
    connect(searchBtn_, &QPushButton::clicked, this, [this] { search(maxUs_->value(), maxKB_->value()); });
    connect(useBtn_, &QPushButton::clicked, this, [this] { useSelectedInPipeline(); });
    connect(resultTable_, &QTableWidget::itemSelectionChanged, this, &LearnerPage::showSelected);
    connect(project_, &Project::pipelineChanged, this, &LearnerPage::refreshSources);
    connect(&watcher_, &QFutureWatcher<Outcome>::finished, this, [this] {
        const Outcome o = watcher_.result();
        data_ = o.data;
        results_ = o.results;
        runBtn_->setEnabled(true);
        searchBtn_->setEnabled(true);
        if (!data_.error.isEmpty()) {
            status_->setText("<span style='color:" + Theme::alarm().name() + "'>" + data_.error.toHtmlEscaped() + "</span>");
            postConsole(ConsoleLevel::Error, "Learner: " + data_.error);
        } else {
            int train = 0, test = 0;
            for (bool t : data_.test) (t ? test : train)++;
            status_->setText(QString("%1 frames of %2 features from %3 labelled segments: %4 for training, %5 for testing. %6")
                                 .arg(data_.frames.X.size()).arg(data_.frames.names.size()).arg(segments_.size()).arg(train).arg(test)
                                 .arg(data_.splitNote));
            status_->setStyleSheet(QString("color:%1").arg(Theme::muted().name()));
        }
        showRanking();
        static_cast<ScatterView*>(scatter_)->set(data_);
        showResults();
        busy_ = false;
        emit finished();
    });
    usePreset(0);
    refreshSources();
}

void LearnerPage::refreshSources() {
    const QString keep = source_->currentData().toString();
    source_->clear();
    try {
        signallab::engine::Engine e(signallab::blocks::builtin_registry());
        {
            std::lock_guard<std::mutex> lock(backendMutex());
            signallab::io::set_backend(signallab::io::make_sim_backend(false));
            e.load(project_->pipelineForRun());
        }
        for (std::size_t i = 0; i < e.size(); ++i) {
            const auto& info = e.block_info(i);
            for (std::size_t p = 0; p < e.output_count(i); ++p) {
                const auto& buf = e.output(i, p);
                if (buf.shape.type != signallab::sdk::PortType::Features || info.id == "ml.model") continue;
                const QString ref = QString::fromStdString(e.block_id(i) + "." + info.outputs[p].name);
                source_->addItem(QString("%1   (%2 features)").arg(ref).arg(buf.shape.names.size()), ref);
            }
        }
    } catch (const std::exception&) {
        // an invalid pipeline offers no sources
    }
    int idx = source_->findData(keep);
    if (idx < 0) {
        // The widest feature vector is usually the merged one the detectors use.
        int best = 0;
        for (int i = 0; i < source_->count(); ++i) {
            if (source_->itemText(i).section('(', -1).toInt() > source_->itemText(best).section('(', -1).toInt()) best = i;
        }
        idx = source_->count() ? best : -1;
    }
    source_->setCurrentIndex(idx);
}

void LearnerPage::setFeatureSource(const QString& ref) {
    refreshSources();
    const int i = source_->findData(ref);
    if (i >= 0) source_->setCurrentIndex(i);
}

QString LearnerPage::statusText() const { return status_->text(); }

QString LearnerPage::featureSource() const { return source_->currentData().toString(); }

void LearnerPage::setFramesPerSegment(int n) { frames_->setValue(n); }

void LearnerPage::setSegments(const std::vector<python::Segment>& segments) {
    segments_ = segments;
    showSegments();
}

void LearnerPage::usePreset(int index) {
    preset_->setCurrentIndex(index);
    if (index == 1) {
        // NASA IMS test 2, bearing 1: healthy for the first 80 hours, outer race defect after 100 hours.
        python::Segment healthy{"healthy", true};
        healthy.path = "ims_test2_bearing1.csv";
        healthy.t0 = 0;
        healthy.t1 = 80 * 3600;
        python::Segment defect = healthy;
        defect.label = "outer race";
        defect.t0 = 100 * 3600;
        defect.t1 = 160 * 3600;
        setSegments({healthy, defect});
        frames_->setValue(480);
    } else {
        setSegments(python::defaultSegments("classify"));
        frames_->setValue(120);
    }
}

void LearnerPage::showSegments() {
    segTable_->setRowCount(static_cast<int>(segments_.size()));
    for (int i = 0; i < static_cast<int>(segments_.size()); ++i) {
        const auto& s = segments_[static_cast<std::size_t>(i)];
        segTable_->setItem(i, 0, cell(s.label));
        segTable_->setItem(i, 1, cell(s.recording ? "recording" : "simulator"));
        segTable_->setItem(i, 2, cell(s.describe()));
    }
    segTable_->resizeColumnToContents(0);
    segTable_->resizeColumnToContents(1);
}

void LearnerPage::addSimulated() {
    QDialog d(this);
    d.setWindowTitle("Add a simulator scenario");
    auto* label = new QLineEdit("imbalance");
    auto* cmds = new QLineEdit("imbalance 0.5");
    cmds->setToolTip("Board commands separated by ';', e.g. bearing 0.3; wear_rate 0.002");
    auto* duty = new QDoubleSpinBox;
    duty->setRange(0, 100);
    duty->setValue(83.3);
    duty->setSuffix(" %");
    auto* f = new QFormLayout(&d);
    f->addRow("Label", label);
    f->addRow("Board commands", cmds);
    f->addRow("Fan PWM duty", duty);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    f->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted || label->text().trimmed().isEmpty()) return;
    python::Segment s{label->text().trimmed()};
    for (const QString& c : cmds->text().split(';', Qt::SkipEmptyParts)) s.commands << c.trimmed();
    s.duty = duty->value();
    segments_.push_back(s);
    showSegments();
}

void LearnerPage::addRecording() {
    const QString path = QFileDialog::getOpenFileName(this, "Recording", QString(), "CSV recordings (*.csv)");
    if (path.isEmpty()) return;
    QDialog d(this);
    d.setWindowTitle("Add a recording range");
    auto* label = new QLineEdit("healthy");
    auto* t0 = new QDoubleSpinBox;
    auto* t1 = new QDoubleSpinBox;
    for (auto* s : {t0, t1}) {
        s->setRange(0, 1e9);
        s->setDecimals(1);
        s->setSuffix(" s");
    }
    t1->setSpecialValueText("end");
    auto* f = new QFormLayout(&d);
    f->addRow("File", new QLabel(QFileInfo(path).fileName()));
    f->addRow("Label", label);
    f->addRow("From", t0);
    f->addRow("To", t1);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    f->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted || label->text().trimmed().isEmpty()) return;
    python::Segment s{label->text().trimmed(), true};
    s.path = path;
    s.t0 = t0->value();
    s.t1 = t1->value();
    segments_.push_back(s);
    showSegments();
}

void LearnerPage::selectModels(const QStringList& fileNames) {
    for (int i = 0; i < models_->count(); ++i) {
        auto* it = models_->item(i);
        it->setCheckState(fileNames.isEmpty() || fileNames.contains(it->data(Qt::UserRole + 1).toString()) ? Qt::Checked : Qt::Unchecked);
    }
}

void LearnerPage::run() { start(false); }

void LearnerPage::search(double maxUsPerFrame, int maxKB) {
    maxUs_->setValue(static_cast<int>(maxUsPerFrame));
    maxKB_->setValue(maxKB);
    start(true);
}

int LearnerPage::bestResult() const { return learner::best(results_); }

void LearnerPage::start(bool search) {
    if (running()) return;
    const std::string ref = source_->currentData().toString().toStdString();
    if (ref.empty() || segments_.empty()) {
        warn(this, "Learner", "Choose the features and at least one labelled segment.");
        return;
    }
    std::vector<python::BlockFile> blocks;
    for (int i = 0; i < models_->count(); ++i) {
        if (models_->item(i)->checkState() == Qt::Checked) blocks.push_back(python::readBlockFile(models_->item(i)->data(Qt::UserRole).toString()));
    }
    if (blocks.empty()) {
        warn(this, "Learner", "Tick at least one AI block to compare.");
        return;
    }
    // Recordings named without a folder are found like the pipeline's own (Documents\SignalLab\data …).
    auto segs = segments_;
    for (auto& s : segs) {
        if (s.recording) s.path = project_->resolveDataFile(s.path);
    }
    busy_ = true;
    runBtn_->setEnabled(false);
    searchBtn_->setEnabled(false);
    useBtn_->setEnabled(false);
    status_->setText(search ? "Searching: every ticked block in variants of its settings, trained in Python, tested in C++…"
                            : "Collecting frames, training in Python, testing in the C++ engine…");
    postConsole(ConsoleLevel::Info, QString("Learner: %1 AI blocks on %2 segments").arg(blocks.size()).arg(segs.size()));
    const json pipe = project_->pipelineForRun();
    const int frames = frames_->value();
    const auto split = static_cast<learner::Split>(split_->currentIndex());
    const learner::Limits limits{search ? static_cast<double>(maxUs_->value()) : 0.0, search ? maxKB_->value() : 0};
    watcher_.setFuture(QtConcurrent::run([pipe, ref, segs, frames, blocks, split, search, limits]() -> Outcome {
        Outcome o;
        const python::Check c = python::check();
        if (!c.ok) {
            o.data.error = c.text;
            return o;
        }
        o.data = learner::prepare(pipe, ref, segs, frames, split);
        if (!o.data.error.isEmpty()) return o;
        for (const auto& b : blocks) {
            const json specs = b.block.is_object() ? b.block.value("params", json::array()) : json::array();
            for (const json& params : search ? learner::variants(specs, 5) : std::vector<json>{json::object()}) {
                o.results.push_back(learner::evaluate(o.data, b, params));
                auto& r = o.results.back();
                if (!params.empty()) {  // the variant in the title: "Isolation Forest (trees 100)"
                    QStringList kv;
                    for (auto it = params.begin(); it != params.end(); ++it) kv << QString::fromStdString(it.key() + " " + it.value().dump());
                    r.title += " (" + kv.join(", ") + ")";
                }
                r.fits = learner::fits(r, limits);
                postConsole(r.ok ? ConsoleLevel::Good : ConsoleLevel::Error,
                            "Learner: " + learner::summary(r) + (r.ok && !r.fits ? "  (outside the limits)" : ""));
            }
        }
        return o;
    }));
}

void LearnerPage::showResults() {
    resultTable_->setRowCount(static_cast<int>(results_.size()));
    int best = -1;
    for (int i = 0; i < static_cast<int>(results_.size()); ++i) {
        const auto& r = results_[static_cast<std::size_t>(i)];
        const QColor muted = Theme::muted();
        resultTable_->setItem(i, 0, cell(r.title + (r.ok && !r.fits ? "  · outside the limits" : ""),
                                         r.ok ? (r.fits ? QColor() : Theme::faint()) : Theme::alarm()));
        resultTable_->setItem(i, 1, cell(r.task, muted));
        if (!r.ok) {
            resultTable_->setItem(i, 2, cell(r.error.left(120), Theme::alarm()));
            for (int c = 3; c < 8; ++c) resultTable_->setItem(i, c, cell(""));
            continue;
        }
        resultTable_->setItem(i, 2, cell(QString("%1 %").arg(100 * r.accuracy, 0, 'f', 1)));
        resultTable_->setItem(i, 3, cell(QString::number(r.f1, 'f', 3)));
        resultTable_->setItem(i, 4, cell(r.auc >= 0 ? QString::number(r.auc, 'f', 3) : QString("–"), muted));
        resultTable_->setItem(i, 5, cell(QString::number(r.usPerFrame, 'f', 1)));
        resultTable_->setItem(i, 6, cell(QString("%1 kB").arg(std::max(1, r.bytes / 1024))));
        resultTable_->setItem(i, 7, cell(r.maxDiff <= 1e-9 ? QString("✓ %1").arg(r.maxDiff, 0, 'g', 2) : QString("✗ %1").arg(r.maxDiff, 0, 'g', 3),
                                         r.maxDiff <= 1e-9 ? Theme::ok() : Theme::alarm()));
    }
    best = learner::best(results_);
    resultTable_->resizeColumnsToContents();
    resultTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    resultTable_->horizontalHeader()->setMinimumSectionSize(60);
    for (int i = 0; i < resultTable_->rowCount(); ++i) {
        if (QTableWidgetItem* it = resultTable_->item(i, 0)) it->setToolTip(it->text());
    }
    if (best >= 0) resultTable_->selectRow(best);
    showSelected();
}

void LearnerPage::showSelected() {
    const int r = resultTable_->currentRow();
    auto* cv = static_cast<ConfusionView*>(confusion_);
    if (r < 0 || r >= static_cast<int>(results_.size()) || !results_[static_cast<std::size_t>(r)].ok) {
        cv->set({}, {}, QString());
        useBtn_->setEnabled(false);
        return;
    }
    const auto& res = results_[static_cast<std::size_t>(r)];
    QString title = QString("%1 — %2 test frames, accuracy %3 %").arg(res.title).arg(res.testFrames).arg(100 * res.accuracy, 0, 'f', 1);
    if (res.task == "anomaly") {
        title += QString(", threshold %1 (%2)")
                     .arg(res.threshold, 0, 'g', 3)
                     .arg(res.model.contains("threshold") ? QString("the model's own")
                                                         : QString("largest normal training score + half its spread above the median"));
    }
    cv->set(res.labels, res.confusion, title);
    useBtn_->setEnabled(true);
}

int LearnerPage::useSelectedInPipeline() {
    const int r = resultTable_->currentRow();
    if (r < 0 || r >= static_cast<int>(results_.size()) || !results_[static_cast<std::size_t>(r)].ok) return -1;
    const auto& res = results_[static_cast<std::size_t>(r)];
    const QString ref = source_->currentData().toString();
    const int sourceRow = pipeline_->rowOf(ref.section('.', 0, 0));
    if (sourceRow >= 0) pipeline_->selectBlock(sourceRow);
    const int row = pipeline_->addPythonBlock(res.path, res.model, res.params);
    if (row >= 0) {
        postConsole(ConsoleLevel::Good, QString("Learner: %1 added to the pipeline with the model trained here").arg(res.title));
        emit usedInPipeline(row);
    }
    return row;
}

void LearnerPage::showRanking() {
    const int k = rankBy_->currentIndex();
    const auto& r = k == 1 ? data_.rankingPrognostic : k == 2 ? data_.rankingUnsupervised : data_.ranking;
    const QString title = k == 1 ? "Health-indicator quality over the segments in time order: mean of monotonicity, trendability, prognosability (0 ... 1)"
                          : k == 2 ? "Without labels: 1 - Laplacian score (features that keep neighbouring frames together)"
                                   : "How well each feature separates the labels (Fisher score: spread of the means / spread within)";
    static_cast<RankingView*>(ranking_)->set(r, title);
}

QString LearnerPage::rankingText(int mode) const {
    const auto& r = mode == 1 ? data_.rankingPrognostic : mode == 2 ? data_.rankingUnsupervised : data_.ranking;
    QStringList out;
    for (const auto& [n, v] : r) out << QString("%1 %2").arg(QString::fromStdString(n)).arg(v, 0, 'g', 3);
    return out.join(", ");
}

}  // namespace studio
