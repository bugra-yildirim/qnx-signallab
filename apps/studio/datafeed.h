#pragma once

// Data feed: replays the rows of a recorded table over UDP to a pipeline's source.udp_rows
// block, the way a field device would send them ("SLR1" datagrams with a sequence number,
// docs/PROTOCOL.md). It is the sender side of a demo or a test: start, stop sending (the
// runtime sees a silent sensor) and inject a NaN (bad data) from the Live page.

#include <nlohmann/json.hpp>

#include <QElapsedTimer>
#include <QGroupBox>
#include <QString>

#include <cstdint>
#include <vector>

class QCheckBox;
class QLabel;
class QPushButton;
class QTimer;
class QUdpSocket;

namespace studio {

class Project;

class DataFeed : public QGroupBox {
    Q_OBJECT
public:
    explicit DataFeed(Project* project, QWidget* parent = nullptr);

    // Reads the pipeline's source.udp_rows block (port, channels, rate) and its "replay"
    // section (the table to replay, how much faster than recorded). Hidden without the block.
    void configure(const nlohmann::json& pipeline);
    bool available() const { return port_ > 0; }
    void setHost(const QString& host) { host_ = host; }

    // Starts at the first row of the table. False (and the status says why) when the table
    // cannot be used or no run is waiting for the rows.
    bool start();
    void stop();
    void injectNan();  // the next row carries a NaN in its first channel
    bool sending() const;
    std::uint64_t rowsSent() const { return sent_; }
    QString table() const { return table_; }
    void setTable(const QString& path);
    std::size_t nextRow() const { return next_; }  // 0-based row the next datagram carries
    // The Live page: a run is connected and its source waits for the rows (or no longer).
    void setRunActive(bool active);

signals:
    // A feed event for the Live page's timeline: kind is an EventTimeline::Kind.
    void event(const QString& text, int kind);

private:
    bool loadTable(QString* why);
    void tick();
    void sendRow(const std::vector<float>& row);
    void updateStatus();

    Project* project_;
    QLabel *info_, *file_, *status_;
    QPushButton *chooseBtn_, *startBtn_, *stopBtn_, *nanBtn_;
    QCheckBox* loop_;
    QUdpSocket* sock_;
    QTimer* timer_;
    QElapsedTimer clock_;

    QString host_ = "127.0.0.1", table_, loaded_, replayName_;
    int port_ = 0;
    double rate_ = 1, speedup_ = 0;
    std::vector<std::string> channels_;
    std::vector<std::vector<float>> rows_;
    std::size_t next_ = 0;       // next row of the table
    std::uint64_t seq_ = 0;      // last sequence number sent (kept across starts)
    std::uint64_t sent_ = 0;     // rows sent since the last start
    bool nanPending_ = false;
    bool runActive_ = false;
    double firstWait_ = 2;      // how long the runtime waits for the first row, s
};

}  // namespace studio
