#include "linkview.h"

#include "theme.h"

#include <QPainter>
#include <QPainterPath>
#include <QTimer>

#include <cmath>

namespace studio {

LinkView::LinkView(QWidget* parent) : QWidget(parent) {
    setObjectName("linkView");
    setProperty("a11yView", true);
    setAccessibleName("Connection: Studio, runtime and board");
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    clock_.start();
    timer_ = new QTimer(this);
    timer_->setInterval(40);
    connect(timer_, &QTimer::timeout, this, [this] {
        if (!stalled()) flow_ = std::fmod(flow_ + 1.0, 1000.0);
        update();
    });
}

void LinkView::setRunning(bool running, const QString& runtime) {
    running_ = running;
    if (!runtime.isEmpty()) runtime_ = runtime;
    frames_.clear();
    if (running) timer_->start();
    else timer_->stop();
    update();
}

void LinkView::frameReceived() {
    frames_.push_back(clock_.elapsed());
    while (frames_.size() > 20) frames_.pop_front();
}

double LinkView::framesPerSecond() const {
    if (frames_.size() < 2) return 0;
    const double span = static_cast<double>(frames_.back() - frames_.front()) / 1000.0;
    return span > 0 ? static_cast<double>(frames_.size() - 1) / span : 0;
}

bool LinkView::stalled() const { return running_ && (frames_.empty() || clock_.elapsed() - frames_.back() > 1000); }

void LinkView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const bool flowing = running_ && !stalled();
    const QColor active = !running_ ? Theme::faint() : flowing ? Theme::signal() : Theme::warn();

    // Three nodes in a row, joined by links
    struct Node {
        QString title, detail;
    };
    const Node nodes[3] = {{"Studio", "this PC"},
                           {"Runtime", runtime_.isEmpty() ? QString("–") : runtime_},
                           {"Board", "virtual Pi"}};
    const double w = width(), top = 4, h = 34;
    const double nodeW = std::min(150.0, (w - 2 * 24) / 3);
    const double gap = (w - 3 * nodeW) / 2;
    QRectF rects[3];
    for (int i = 0; i < 3; ++i) rects[i] = QRectF(i * (nodeW + gap) + 0.5, top, nodeW - 1, h);

    for (int i = 0; i < 2; ++i) {
        const double y = top + h / 2, x0 = rects[i].right(), x1 = rects[i + 1].left();
        p.setPen(QPen(Theme::borderStrong(), 2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x0, y), QPointF(x1, y));
        if (running_) {
            QPen dash(active, 2.4, Qt::CustomDashLine, Qt::RoundCap);
            dash.setDashPattern({1.5, 3.5});
            dash.setDashOffset(flowing ? -flow_ / 2.4 : 0);
            p.setPen(dash);
            p.drawLine(QPointF(x0, y), QPointF(x1, y));
        }
    }
    for (int i = 0; i < 3; ++i) {
        p.setPen(QPen(running_ ? active : Theme::border(), 1.2));
        p.setBrush(Theme::raised());
        p.drawRoundedRect(rects[i], Theme::radius, Theme::radius);
        // state dot
        p.setPen(Qt::NoPen);
        p.setBrush(running_ ? active : Theme::faint());
        p.drawEllipse(QPointF(rects[i].left() + 10, rects[i].top() + 11), 3, 3);
        p.setPen(Theme::text());
        p.setFont(Theme::uiFont(8.5, QFont::DemiBold));
        p.drawText(rects[i].adjusted(18, 3, -4, -h / 2), Qt::AlignLeft | Qt::AlignVCenter, nodes[i].title);
        p.setPen(Theme::muted());
        p.setFont(Theme::uiFont(7.5));
        p.drawText(rects[i].adjusted(8, h / 2, -4, -2),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   p.fontMetrics().elidedText(nodes[i].detail, Qt::ElideRight, static_cast<int>(rects[i].width() - 12)));
    }

    // Status line
    QString status;
    if (!running_) status = "Not running";
    else if (frames_.empty()) status = "Connecting…";
    else if (stalled()) status = "Connected · no data for over a second";
    else status = QString("Connected · %1 frames/s").arg(framesPerSecond(), 0, 'f', 1);
    p.setPen(running_ ? active : Theme::muted());
    p.setFont(Theme::uiFont(8));
    p.drawText(QRectF(0, top + h + 4, w, 18), Qt::AlignLeft | Qt::AlignVCenter, status);
}

}  // namespace studio
