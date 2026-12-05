#include "datafeed.h"

#include "project.h"
#include "widgets.h"

#include <QCheckBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QUdpSocket>
#include <QtEndian>

#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>

namespace studio {

using nlohmann::json;

DataFeed::DataFeed(Project* project, QWidget* parent) : QGroupBox("Data feed (recorded data replay over UDP)", parent), project_(project) {
    info_ = new QLabel;
    info_->setProperty("role", "caption");
    info_->setWordWrap(true);
    file_ = new QLabel("No table");
    file_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    chooseBtn_ = new QPushButton("Table…");
    chooseBtn_->setToolTip("The recorded table (CSV with a header) whose rows are sent; columns are matched to the "
                           "channels by name");
    startBtn_ = new QPushButton("Start feed");
    startBtn_->setProperty("accent", true);
    stopBtn_ = new QPushButton("Stop sending");
    stopBtn_->setToolTip("The sender goes silent: the runtime must detect the missing data (sensor timeout)");
    nanBtn_ = new QPushButton("Inject NaN");
    nanBtn_->setToolTip("Injected fault: the next row carries NaN (not a number) in its first channel; the runtime must "
                        "treat it as bad data");
    loop_ = new QCheckBox("Loop");
    loop_->setToolTip("Start over at the end of the table (the sequence numbers keep counting)");
    status_ = new QLabel("Not sending");
    status_->setProperty("role", "hint");

    auto* g = new QGridLayout(this);
    g->setHorizontalSpacing(6);
    g->addWidget(info_, 0, 0, 1, 6);
    g->addWidget(file_, 1, 0, 1, 5);
    g->addWidget(chooseBtn_, 1, 5);
    auto* row = new QHBoxLayout;
    row->addWidget(startBtn_);
    row->addWidget(stopBtn_);
    row->addWidget(nanBtn_);
    row->addWidget(loop_);
    row->addStretch(1);
    g->addLayout(row, 2, 0, 1, 6);
    g->addWidget(status_, 3, 0, 1, 6);
    g->setColumnStretch(0, 1);

    sock_ = new QUdpSocket(this);
    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, &DataFeed::tick);
    connect(startBtn_, &QPushButton::clicked, this, [this] { start(); });
    connect(stopBtn_, &QPushButton::clicked, this, &DataFeed::stop);
    connect(nanBtn_, &QPushButton::clicked, this, &DataFeed::injectNan);
    connect(chooseBtn_, &QPushButton::clicked, this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Table to replay", QFileInfo(table_).absolutePath(),
                                                       "Tables (*.csv *.txt);;All files (*)");
        if (!p.isEmpty()) setTable(p);
    });
    setVisible(false);
    updateStatus();
}

void DataFeed::configure(const json& pipeline) {
    timer_->stop();  // a new pipeline or a new run: start over, without a feed event
    next_ = 0;
    sent_ = 0;
    nanPending_ = false;
    port_ = 0;
    channels_.clear();
    speedup_ = 0;
    if (pipeline.contains("blocks") && pipeline["blocks"].is_array()) {
        for (const auto& b : pipeline["blocks"]) {
            if (b.value("type", "") != "source.udp_rows") continue;
            const json p = b.value("params", json::object());
            port_ = p.value("port", 5181);
            rate_ = p.value("rate", 1.0);
            const double startWait = p.value("start_timeout_s", 0.0);
            firstWait_ = startWait > 0 ? startWait : p.value("timeout_s", 2.0);
            std::stringstream ss(p.value("channels", std::string()));
            for (std::string item; std::getline(ss, item, ',');) {
                const auto a = item.find_first_not_of(" \t"), e = item.find_last_not_of(" \t");
                if (a != std::string::npos) channels_.push_back(item.substr(a, e - a + 1));
            }
            break;
        }
    }
    const json replay = pipeline.value("replay", json::object());
    if (replay.is_object()) {
        speedup_ = replay.value("speedup", 0.0);
        const std::string t = replay.value("table", std::string());
        // the pipeline's table, unless the same pipeline is configured again (a table chosen
        // with Table... is then kept)
        if (toQ(t) != replayName_) {
            replayName_ = toQ(t);
            if (!t.empty()) table_ = project_->resolveDataFile(replayName_);
        }
    }
    if (rate_ <= 0) rate_ = 1;
    QString text = QString("Sends one row per datagram with a sequence number to UDP port %1 at %2 rows/s; %3 channels")
                       .arg(port_).arg(rate_, 0, 'g', 6).arg(channels_.size());
    if (speedup_ > 1) text += QString(" · ACCELERATED REPLAY: %1× the recorded rate").arg(speedup_, 0, 'g', 4);
    info_->setText(text);
    setVisible(available());
    loaded_.clear();
    updateStatus();
}

void DataFeed::setTable(const QString& path) {
    if (sending()) stop();
    table_ = path;
    loaded_.clear();
    updateStatus();
}

bool DataFeed::sending() const { return timer_->isActive(); }

bool DataFeed::loadTable(QString* why) {
    if (loaded_ == table_ && !rows_.empty()) return true;
    rows_.clear();
    QFile f(table_);
    if (table_.isEmpty() || !f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        *why = table_.isEmpty() ? "choose the table to replay" : "cannot open " + table_;
        return false;
    }
    const QString header = QString::fromUtf8(f.readLine()).trimmed();
    const QChar sep = header.contains(';') ? QChar(';') : header.contains('\t') ? QChar('\t') : QChar(',');
    const QStringList names = header.split(sep);
    std::vector<int> col;
    for (const auto& c : channels_) {
        int k = -1;
        for (int i = 0; i < names.size(); ++i) {
            if (names[i].trimmed().remove('"') == toQ(c)) k = i;
        }
        if (k < 0) {
            *why = "the table has no column '" + toQ(c) + "'";
            return false;
        }
        col.push_back(k);
    }
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.isEmpty()) continue;
        const QStringList cells = line.split(sep);
        std::vector<float> r(col.size());
        for (std::size_t i = 0; i < col.size(); ++i) {
            bool ok = false;
            const double v = cells.value(col[i]).trimmed().toDouble(&ok);
            r[i] = ok ? static_cast<float>(v) : std::numeric_limits<float>::quiet_NaN();
        }
        rows_.push_back(std::move(r));
    }
    if (rows_.empty()) {
        *why = "the table has no rows";
        return false;
    }
    loaded_ = table_;
    return true;
}

bool DataFeed::start() {
    if (!available()) return false;
    QString why;
    if (!loadTable(&why)) {
        status_->setText("Cannot start: " + why);
        return false;
    }
    if (!runActive_) {
        status_->setText(QString("Cannot start: no run is waiting for the rows. Deploy and run first; the runtime then "
                                 "waits %1 s for the first row.").arg(firstWait_, 0, 'g', 4));
        return false;
    }
    next_ = 0;  // always from the first row of the table (the sequence numbers keep counting)
    sent_ = 0;
    clock_.start();
    timer_->start(std::max(5, std::min(50, static_cast<int>(500.0 / rate_))));
    emit event(QString("Data feed started (%1 rows/s)").arg(rate_, 0, 'g', 6), static_cast<int>(EventTimeline::Kind::Info));
    tick();
    return true;
}

void DataFeed::stop() {
    if (!sending()) return;
    timer_->stop();
    emit event("Data feed stopped (sender silent)", static_cast<int>(EventTimeline::Kind::Fault));
    updateStatus();
}

void DataFeed::setRunActive(bool active) {
    if (active == runActive_) return;
    runActive_ = active;
    if (!active && sending()) {
        timer_->stop();
        emit event("Data feed stopped: the run ended", static_cast<int>(EventTimeline::Kind::Info));
    }
    updateStatus();
}

void DataFeed::injectNan() {
    if (!sending()) {
        status_->setText("Start the feed first");
        return;
    }
    nanPending_ = true;
}

void DataFeed::tick() {
    // Rows due by now at the row rate; a late timer sends the missed rows at once (at most 100).
    const auto due = static_cast<std::uint64_t>(std::floor(static_cast<double>(clock_.nsecsElapsed()) * 1e-9 * rate_)) + 1;
    int burst = 0;
    while (sent_ < due && burst++ < 100) {
        if (next_ >= rows_.size()) {
            if (!loop_->isChecked()) {
                timer_->stop();
                emit event("Data feed reached the end of the table", static_cast<int>(EventTimeline::Kind::Info));
                updateStatus();
                return;
            }
            next_ = 0;
        }
        std::vector<float> r = rows_[next_++];
        if (nanPending_ && !r.empty()) {
            r[0] = std::numeric_limits<float>::quiet_NaN();
            nanPending_ = false;
            emit event("INJECTED FAULT: NaN in " + toQ(channels_.front()), static_cast<int>(EventTimeline::Kind::Fault));
        }
        sendRow(r);
    }
    updateStatus();
}

void DataFeed::sendRow(const std::vector<float>& row) {
    QByteArray d(16 + 4 * static_cast<int>(row.size()), '\0');
    char* p = d.data();
    std::memcpy(p, "SLR1", 4);
    qToLittleEndian<quint64>(++seq_, p + 4);
    qToLittleEndian<quint16>(static_cast<quint16>(row.size()), p + 12);
    for (std::size_t i = 0; i < row.size(); ++i) {
        quint32 u;
        std::memcpy(&u, &row[i], sizeof u);
        qToLittleEndian<quint32>(u, p + 16 + 4 * i);
    }
    sock_->writeDatagram(d, QHostAddress(host_), static_cast<quint16>(port_));
    ++sent_;
}

void DataFeed::updateStatus() {
    file_->setText(table_.isEmpty() ? QString("No table") : QFileInfo(table_).fileName());
    file_->setToolTip(table_);
    const bool on = sending();
    startBtn_->setEnabled(!on && available());
    stopBtn_->setEnabled(on);
    nanBtn_->setEnabled(on);
    chooseBtn_->setEnabled(!on);
    if (on) {
        status_->setText(QString("Sending to %1:%2 · row %3 of %4 · sequence %5")
                             .arg(host_).arg(port_).arg(next_).arg(rows_.size()).arg(seq_));
    } else if (!runActive_) {
        status_->setText(sent_ > 0 ? QString("Not sending · %1 rows sent · the run has ended: deploy and run again, then "
                                             "Start feed").arg(sent_)
                                   : QString("Not sending · deploy and run first: the runtime then waits %1 s for the first row")
                                         .arg(firstWait_, 0, 'g', 4));
    } else if (sent_ > 0) {
        status_->setText(QString("Not sending · %1 rows sent · Start feed starts again at row 1").arg(sent_));
    } else {
        status_->setText(QString("The run is waiting for the first row (for at most %1 s): Start feed").arg(firstWait_, 0, 'g', 4));
    }
}

}  // namespace studio
