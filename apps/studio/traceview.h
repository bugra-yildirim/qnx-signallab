#pragma once

// Timing view of a QNX system-profiler trace (docs/UPDATE_PACK.md, U28): one lane per CPU with
// the thread running on it, around one step of the real-time loop: when the loop thread became
// ready, when it ran, when the step ended, and who else had the CPUs.

#include "kevtrace.h"

#include <QWidget>

namespace studio {

class TraceView : public QWidget {
    Q_OBJECT
public:
    explicit TraceView(QWidget* parent = nullptr);

    void setTrace(const kev::Trace* trace, const kev::Loop* loop);  // pointers stay owned by the caller
    void showStep(int index);                                       // -1: nothing
    int step() const { return step_; }
    double windowStart() const { return w0_; }
    double windowEnd() const { return w1_; }
    QSize minimumSizeHint() const override { return {300, 160}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    const kev::Trace* trace_ = nullptr;
    const kev::Loop* loop_ = nullptr;
    int step_ = -1;
    double w0_ = 0, w1_ = 0;
};

}  // namespace studio
