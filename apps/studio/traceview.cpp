#include "traceview.h"

#include "theme.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace studio {

TraceView::TraceView(QWidget* parent) : QWidget(parent) {
    setProperty("a11yView", true);
    setAccessibleName("Timing trace: the loop on the CPUs");
}

void TraceView::setTrace(const kev::Trace* trace, const kev::Loop* loop) {
    trace_ = trace;
    loop_ = loop;
    step_ = -1;
    update();
}

void TraceView::showStep(int index) {
    step_ = -1;
    if (loop_ && index >= 0 && index < static_cast<int>(loop_->steps.size())) {
        step_ = index;
        const auto& s = loop_->steps[static_cast<std::size_t>(index)];
        const double from = s.wake >= 0 ? s.wake : s.end - 200e-6;
        const double span = std::max(s.end - from, 20e-6);
        w0_ = from - 0.6 * span;  // some context before the wake-up and after the step
        w1_ = s.end + 0.4 * span;
    }
    update();
}

void TraceView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Theme::plotBackground());
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.85);
    p.setFont(small);
    if (!trace_ || !loop_ || step_ < 0 || !(w1_ > w0_)) {
        p.setPen(Theme::muted());
        p.drawText(rect(), Qt::AlignCenter, "Capture a trace while a run is live on QNX to see the loop on the CPUs.");
        return;
    }
    const int cpus = std::max(trace_->cpus, 1);
    const QRect r(70, 24, width() - 70 - 12, height() - 24 - 34);
    const double laneH = static_cast<double>(r.height()) / cpus;
    auto X = [&](double t) { return r.left() + (t - w0_) / (w1_ - w0_) * r.width(); };
    const std::string loopProc = trace_->processName(loop_->pid);
    for (int c = 0; c < cpus; ++c) {
        const double y = r.top() + c * laneH;
        p.setPen(Theme::muted());
        p.drawText(QRectF(2, y, 64, laneH), Qt::AlignRight | Qt::AlignVCenter, QString("CPU %1").arg(c));
        p.setPen(Theme::grid());
        p.drawLine(QPointF(r.left(), y + laneH), QPointF(r.right(), y + laneH));
    }
    for (const auto& seg : trace_->running) {
        if (seg.t1 < w0_ || seg.t0 > w1_ || seg.cpu >= cpus) continue;
        const std::string proc = trace_->processName(seg.pid);
        const std::string th = trace_->threadName(seg.pid, seg.tid);
        QColor col;
        if (seg.pid == loop_->pid && seg.tid == loop_->tid) col = Theme::alarm();
        else if (seg.pid == loop_->pid) col = Theme::signal();
        else if (proc.find("signallab") != std::string::npos) col = Theme::target();
        else if (th.rfind("idle", 0) == 0) continue;  // idle: the lane stays empty
        else col = Theme::faint();
        const double x0 = std::max(X(seg.t0), static_cast<double>(r.left())), x1 = std::min(X(seg.t1), static_cast<double>(r.right()));
        const double y = r.top() + seg.cpu * laneH + 3;
        const QRectF box(x0, y, std::max(x1 - x0, 1.0), laneH - 6);
        p.fillRect(box, col);
        if (box.width() > 70) {
            p.setPen(Theme::plotBackground());
            p.drawText(box.adjusted(4, 0, -2, 0), Qt::AlignLeft | Qt::AlignVCenter,
                       QString::fromStdString(proc + " · " + th));
        }
    }
    // the step: wake-up (ready), running, end of the step
    const auto& s = loop_->steps[static_cast<std::size_t>(step_)];
    auto marker = [&](double t, const QColor& col, const QString& label, int row) {
        if (t < w0_ || t > w1_) return;
        QPen pen(col, 1.5, Qt::DashLine);
        p.setPen(pen);
        p.drawLine(QPointF(X(t), r.top() - 2), QPointF(X(t), r.bottom()));
        p.setPen(col);
        p.drawText(QRectF(X(t) + 3, 4 + row * 0, 160, 16), Qt::AlignLeft | Qt::AlignVCenter, label);
    };
    marker(s.wake, Theme::warn(), "ready", 0);
    if (s.run >= 0 && s.run - s.wake > (w1_ - w0_) * 0.08) marker(s.run, Theme::alarm(), "running", 0);
    marker(s.end, Theme::ok(), "step done", 0);
    // time axis in µs from the wake-up
    p.setPen(Theme::muted());
    const double origin = s.wake >= 0 ? s.wake : s.end;
    const double spanUs = (w1_ - w0_) * 1e6;
    double tick = 1;
    for (double c : {1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0}) {
        tick = c;
        if (spanUs / c <= 10) break;
    }
    for (double u = std::ceil((w0_ - origin) * 1e6 / tick) * tick; u <= (w1_ - origin) * 1e6; u += tick) {
        const double x = X(origin + u * 1e-6);
        p.drawText(QRectF(x - 30, r.bottom() + 4, 60, 14), Qt::AlignHCenter | Qt::AlignTop, QString::number(u, 'g', 5));
    }
    p.drawText(QRectF(r.right() - 160, r.bottom() + 18, 160, 14), Qt::AlignRight | Qt::AlignTop, "µs from the wake-up");
    // legend
    int lx = r.left();
    for (const auto& [col, text] : std::vector<std::pair<QColor, QString>>{
             {Theme::alarm(), "rt-loop"}, {Theme::signal(), QString::fromStdString(loopProc) + " (other threads)"},
             {Theme::target(), "virtual board"}, {Theme::faint(), "other programs"}}) {
        p.fillRect(QRectF(lx, r.bottom() + 22, 10, 10), col);
        p.setPen(Theme::muted());
        p.drawText(QRectF(lx + 14, r.bottom() + 18, 220, 16), Qt::AlignLeft | Qt::AlignVCenter, text);
        lx += 24 + QFontMetrics(small).horizontalAdvance(text);
    }
}

}  // namespace studio
