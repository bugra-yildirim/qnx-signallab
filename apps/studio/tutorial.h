#pragma once

// Tutorials in Studio (docs/adr/007-tutorials.md): Markdown files whose steps highlight a part of
// the window, complete when a condition holds, and can be done by Studio ("Do it for me").

#include <QRect>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <vector>

class QLabel;
class QPushButton;
class QStackedWidget;
class QTextBrowser;
class QTimer;
class QVBoxLayout;

namespace studio {

class MainWindow;

namespace tutorial {

struct Step {
    QString title, body;  // body: Markdown
    QString target, when, action;
};

struct Tutorial {
    QString id, title, summary, intro, path;
    int minutes = 5;
    QStringList requires;  // python, qnx
    std::vector<Step> steps;
    QString error;  // why the file could not be read; empty if fine
};

Tutorial parse(const QString& path);
std::vector<Tutorial> all();               // examples/tutorials/*.md, by file name
QString codelab(const Tutorial& t);        // the tutorial as a plain Markdown codelab
int exportCodelabs(const QString& dir);    // writes <id>.md and index.md; number written, -1 on error

// Progress (per user; in memory only in quiet mode): steps completed, and whether finished.
int progress(const QString& id);
bool finished(const QString& id);
void setProgress(const QString& id, int steps, bool done);

QString describeCondition(const QString& when);  // "the run to finish", for the panel

}  // namespace tutorial

// Dims the window except the step's target and the tutorial panel.
class TutorialOverlay : public QWidget {
public:
    explicit TutorialOverlay(QWidget* window);
    void setAreas(const QRect& target, const QRect& panel);  // window coordinates

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QRect target_, panel_;
};

// The tutorial dock's content: the list of tutorials, or the running tutorial's step.
class TutorialPanel : public QWidget {
    Q_OBJECT
public:
    explicit TutorialPanel(MainWindow* w);
    void start(const QString& id);
    void stop();
    void showList();
    bool active() const { return index_ >= 0; }
    int stepIndex() const { return index_; }
    const tutorial::Tutorial& current() const { return t_; }
    const tutorial::Step* step() const;
    bool conditionMet();     // of the current step; false for manual steps
    bool doIt();             // the current step's action; false if it has none or one failed
    void next();
    void back();
    QRect targetRect(const QString& spec) const;  // window coordinates; null if nothing matches
    QString lastError() const { return error_; }
    void setAutoAdvance(bool on) { autoAdvance_ = on; }  // off in the selftest

signals:
    void finishedTutorial(const QString& id);
    void progressChanged();

private:
    void show(int index);
    void tick();
    bool evaluate(const QString& condition);
    bool perform(const QString& action);
    void snapshot();
    QWidget* targetWidget(const QString& spec, QRect* rect) const;

    MainWindow* w_;
    tutorial::Tutorial t_;
    int index_ = -1;
    QStackedWidget* stack_;
    QVBoxLayout* list_;
    QLabel *title_, *counter_, *stepTitle_, *state_;
    QTextBrowser* body_;
    QPushButton *back_, *doIt_, *next_;
    QTimer* timer_;
    TutorialOverlay* overlay_;
    bool advancing_ = false, autoAdvance_ = true;
    int scrollTries_ = 0;  // scrolls of the target into view in this step
    QString error_;
    // Event counters (since Studio started) and their values when the step started
    int runs_ = 0, trainings_ = 0, learnerRuns_ = 0, used_ = 0, onnxChecks_ = 0;
    int runs0_ = 0, trainings0_ = 0, learnerRuns0_ = 0, used0_ = 0, examples0_ = 0, onnxChecks0_ = 0;
    std::vector<std::pair<std::string, int>> types0_;  // block type counts when the step started
};

}  // namespace studio
