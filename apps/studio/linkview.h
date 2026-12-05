#pragma once

// The live connection at a glance: Studio, the runtime (QNX 8.0 or the Windows simulator) and
// the board, with the links moving while frames arrive. Independent of the machine monitored.

#include <QElapsedTimer>
#include <QWidget>

#include <deque>

class QTimer;

namespace studio {

class LinkView : public QWidget {
public:
    explicit LinkView(QWidget* parent = nullptr);

    void setRunning(bool running, const QString& runtime = QString());  // runtime: "QNX 8.0", "Windows simulator"
    void frameReceived();
    double framesPerSecond() const;
    bool stalled() const;  // running, but no frame for over a second

    QSize sizeHint() const override { return {380, 64}; }
    QSize minimumSizeHint() const override { return {260, 64}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    bool running_ = false;
    QString runtime_;
    QElapsedTimer clock_;
    std::deque<qint64> frames_;  // arrival times (ms) of the last frames
    double flow_ = 0;
    QTimer* timer_;
};

}  // namespace studio
