#pragma once

// Live page: deploy the pipeline to the QNX target (or the local simulator), watch it run,
// drive fault scenarios on the virtual board and record sensor data.

#include <nlohmann/json.hpp>

#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QWidget>

#include <map>
#include <string>
#include <vector>

class QComboBox;
class QGroupBox;
class QDoubleSpinBox;
class QLabel;
class QProcess;
class QPushButton;
class QTcpSocket;
class QTimer;

namespace studio {

class DataFeed;
class EventTimeline;
class LinkView;
class KpiTile;
class PinHeader;
class PlotWidget;
class Project;
class TargetPage;

class LivePage : public QWidget {
    Q_OBJECT
public:
    LivePage(Project* project, TargetPage* target, QWidget* parent = nullptr);
    ~LivePage() override;

    // Programmatic control (screenshots, demos).
    void deployTo(bool local);
    void deployCurrent() { deploy(); }  // to the target chosen on the page
    bool localMode() const { return mode_ == Mode::Local; }
    bool usesBoard() const { return board_; }  // the running pipeline reads the (virtual) board
    bool isRecording() const { return recFile_.isOpen(); }
    // Fault scenarios with the amounts set on the page: imbalance, bearing, wear, sensor_stall, duty, reset.
    void applyScenario(const QString& name);
    EventTimeline* timeline() const { return timeline_; }
    DataFeed* dataFeed() const { return feed_; }
    // Every event of the run (the timeline shows the last ones) as CSV: t_s, time, kind, event.
    bool exportEvents(const QString& path) const;
    int eventCount() const { return static_cast<int>(eventLog_.size()); }
    LinkView* link() const { return link_; }
    QList<KpiTile*> tiles() const;
    void sendBoardCommand(const QString& line) { boardCommand(line); }
    // Live tuning: a tunable parameter of the running pipeline, without redeploying; on success
    // the project keeps the new value. lastTuneReply(): "" while waiting, then "ok" or the error.
    void tune(const QString& block, const QString& param, double value);
    QString lastTuneReply() const { return tuneReply_; }
    void stopRun() { stop(); }
    void record(bool on) {
        if (on != recFile_.isOpen()) toggleRecording();
    }
    std::uint64_t framesReceived() const { return frames_; }
    bool alarmActive() const { return alarmOn_; }
    bool running() const { return running_; }
    QString phaseText() const;
    QString safeState() const { return safe_; }          // empty while the outputs are normal
    double rulSeconds() const { return rul_; }            // < 0 if the pipeline has no RUL block
    bool maintenanceDue() const { return due_; }
    bool watchdogTripped() const { return watchdogTripped_; }
    void acknowledge() { sendJson({{"cmd", "ack"}}); }
    void killRuntime();                                   // QNX only: watchdog demonstration

signals:
    void recordingSaved(const QString& path);
    void status(const QString& text, bool ok);
    void message(const QString& text, int level);  // ConsoleLevel

private:
    enum class Mode { Qnx, Local };

    void deploy();
    void stop();
    void connectToRuntime();
    void onReadyRead();
    void handle(const nlohmann::json& msg);
    void onHello(const nlohmann::json& msg);
    void onFrame(const nlohmann::json& msg);
    void onBoard(const nlohmann::json& msg);
    void onSummary(const nlohmann::json& msg);
    void sendJson(const nlohmann::json& msg);
    void boardCommand(const QString& line);
    void setRunning(bool running);
    void setPhase(const QString& text, const QColor& color);
    void toggleRecording();
    void updatePinRoles();
    void updateBanner();
    void pollBoardAfterKill(int attempts);
    void addEvent(const QString& text, int kind, int consoleLevel);

    Project* project_;
    TargetPage* target_;
    Mode mode_ = Mode::Qnx;

    QComboBox* targetCombo_;
    QPushButton *deployBtn_, *stopBtn_, *ackBtn_, *recordBtn_, *killBtn_, *exportBtn_;
    DataFeed* feed_;
    QWidget *plotTop_, *plotBottom_;
    QLabel* phase_;
    QLabel* projectName_;
    QLabel* alarm_;
    KpiTile *tHealth_, *tRul_, *tReaction_, *tLoop_, *tJitter_, *tSafety_;
    QLabel* platform_;
    LinkView* link_;
    EventTimeline* timeline_;
    PlotWidget *vib_, *spec_, *trend_, *speed_, *rulPlot_;
    PinHeader* pins_;
    QDoubleSpinBox *imbalance_, *bearing_, *wear_, *growth_, *stall_, *duty_;

    QTcpSocket* sock_;
    QTimer* retry_;
    QElapsedTimer connectClock_;
    QProcess* local_ = nullptr;
    QByteArray buffer_;
    QString host_;

    // From hello
    double period_ = 0;
    std::string frameRef_, specRef_, scoreRef_, rpmRef_;
    double frameRate_ = 0, specRate_ = 0;
    std::size_t frameStride_ = 1;
    std::vector<std::string> eventRefs_;  // alarms of detect.threshold and detect.limit blocks
    std::vector<unsigned char> eventWas_;  // each alarm's state at the last frame
    std::string rulRef_, dueRef_;
    double rulHorizon_ = 86400;
    double threshold_ = 0;
    bool haveThreshold_ = false;
    QString safetyConfig_;

    // Live state
    double t0_ = -1;
    bool alarmOn_ = false;
    double alarmStart_ = 0;
    std::vector<std::pair<double, double>> alarmRegions_;
    double maxProc_ = 0, maxJitter_ = 0;
    std::uint64_t frames_ = 0;
    bool running_ = false;
    QFile recFile_;
    std::uint64_t recSamples_ = 0;
    QString safe_;
    double rul_ = -1;
    bool due_ = false;
    bool watchdogTripped_ = false;
    bool killed_ = false;
    double lastT_ = 0;
    bool dueAnnounced_ = false;
    bool board_ = true;
    QGroupBox* scenarioBox_ = nullptr;
    QList<QWidget*> fanControls_;  // fault scenarios of the simulated fan
    double healthLimit_ = 0;      // lowest learned limit on the plotted value (0: none)
    QString healthLimitName_;
    QComboBox* tuneParam_ = nullptr;
    QDoubleSpinBox* tuneValue_ = nullptr;
    QPushButton* tuneBtn_ = nullptr;
    QString tuneReply_;
    struct LoggedEvent {
        double t;
        QDateTime when;
        int kind;
        QString text;
    };
    std::vector<LoggedEvent> eventLog_;
    QString tuneBlock_, tuneKey_;
    double tuneSent_ = 0;
    void fillTunables();
};

}  // namespace studio
