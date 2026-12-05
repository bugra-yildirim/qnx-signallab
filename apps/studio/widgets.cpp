#include "widgets.h"

#include "icons.h"
#include "theme.h"

#include <QEnterEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

#include <cmath>

namespace studio {

// ---- CardButton

CardButton::CardButton(const QString& icon, const QString& title, const QString& detail, const QColor& accent, QWidget* parent)
    : QPushButton(parent), icon_(icon), title_(title), detail_(detail), accent_(accent.isValid() ? accent : Theme::signal()) {
    setText(title + "\n" + detail);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(minimumSizeHint().height());
}

QSize CardButton::sizeHint() const { return {280, 68}; }
QSize CardButton::minimumSizeHint() const { return {180, 66}; }

void CardButton::enterEvent(QEnterEvent* e) {
    hover_ = true;
    update();
    QPushButton::enterEvent(e);
}

void CardButton::leaveEvent(QEvent* e) {
    hover_ = false;
    update();
    QPushButton::leaveEvent(e);
}

void CardButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(hover_ || hasFocus() ? accent_ : Theme::border(), 1));
    p.setBrush(isDown() ? Theme::panel() : hover_ ? Theme::raised() : Theme::panel());
    p.drawRoundedRect(r, Theme::radiusCard, Theme::radiusCard);

    // Icon in a tinted circle
    const QRectF circle(12, (height() - 34) / 2.0, 34, 34);
    QColor tint = accent_;
    tint.setAlpha(38);
    p.setPen(Qt::NoPen);
    p.setBrush(tint);
    p.drawEllipse(circle);
    const QPixmap pm = Icons::pixmap(icon_, 18, accent_, devicePixelRatioF());
    p.drawPixmap(QPointF(circle.center().x() - 9, circle.center().y() - 9), pm);

    const int x = 58;
    const QRect textRect(x, 8, width() - x - 10, height() - 16);
    p.setPen(Theme::text());
    p.setFont(Theme::uiFont(9.5, QFont::DemiBold));
    const QFontMetrics tm(p.font());
    const QRect titleRect(textRect.left(), textRect.top(), textRect.width(), tm.height());
    p.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, tm.elidedText(title_, Qt::ElideRight, titleRect.width()));
    p.setPen(Theme::muted());
    p.setFont(Theme::uiFont(8.5));
    const QRect detailRect(textRect.left(), titleRect.bottom() + 2, textRect.width(), textRect.bottom() - titleRect.bottom() - 2);
    p.drawText(detailRect, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, detail_);
}

// ---- KpiTile

KpiTile::KpiTile(const QString& caption, QWidget* parent) : QWidget(parent), caption_(caption) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(74);
    setProperty("a11yView", true);
    setAccessibleName(caption);
}

void KpiTile::set(const QString& value, const QString& detail, State state) {
    if (value == value_ && detail == detail_ && state == state_) return;
    setAccessibleDescription(value + " · " + detail);  // what a screen reader reads after the caption
    value_ = value;
    detail_ = detail;
    state_ = state;
    setToolTip(detail.isEmpty() ? QString() : caption_ + ": " + value + "\n" + detail);
    update();
}

void KpiTile::reset() { set("–", QString(), State::Idle); }

void KpiTile::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor accent;
    switch (state_) {
    case State::Idle: accent = Theme::borderStrong(); break;
    case State::Normal: accent = Theme::signal(); break;
    case State::Good: accent = Theme::ok(); break;
    case State::Warn: accent = Theme::warn(); break;
    case State::Alarm: accent = Theme::alarm(); break;
    }
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor bg = Theme::panel();
    if (state_ == State::Alarm) bg = Theme::alarmBg();
    else if (state_ == State::Warn) bg = Theme::warnBg();
    p.setPen(QPen(Theme::border(), 1));
    p.setBrush(bg);
    p.drawRoundedRect(r, Theme::radiusCard, Theme::radiusCard);
    // State bar on the left
    QPainterPath clip;
    clip.addRoundedRect(r, Theme::radiusCard, Theme::radiusCard);
    p.setClipPath(clip);
    p.fillRect(QRectF(0, 0, 3, height()), accent);
    p.setClipping(false);

    const int x = 12, w = width() - x - 8;
    p.setPen(Theme::faint());
    p.setFont(Theme::uiFont(7.5, QFont::Bold));
    p.drawText(QRect(x, 6, w, 14), Qt::AlignLeft | Qt::AlignVCenter, caption_.toUpper());
    p.setPen(state_ == State::Idle ? Theme::muted() : state_ == State::Alarm ? Theme::alarm()
                                                       : state_ == State::Warn ? Theme::warn() : Theme::text());
    p.setFont(Theme::uiFont(14, QFont::DemiBold));
    QFontMetrics vm(p.font());
    p.drawText(QRect(x, 20, w, 24), Qt::AlignLeft | Qt::AlignVCenter, vm.elidedText(value_, Qt::ElideRight, w));
    p.setPen(Theme::muted());
    p.setFont(Theme::uiFont(8));
    QFontMetrics dm(p.font());
    // two lines; a longer detail is shortened at the end of the second line
    const QRect box(x, 44, w, 2 * dm.lineSpacing() + 2);
    QString text = detail_;
    if (dm.boundingRect(box.adjusted(0, 0, 0, 1000), Qt::TextWordWrap, text).height() > box.height()) {
        while (!text.isEmpty() &&
               dm.boundingRect(box.adjusted(0, 0, 0, 1000), Qt::TextWordWrap, text + "…").height() > box.height())
            text.chop(1);
        text = text.trimmed() + "…";
    }
    p.drawText(box, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, text);
}

// ---- EventTimeline

EventTimeline::EventTimeline(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(30);
}

void EventTimeline::add(double t, const QString& text, Kind kind) {
    events_.push_back({t, text, kind});
    if (events_.size() > 50) events_.erase(events_.begin());
    update();
}

void EventTimeline::clear() {
    events_.clear();
    update();
}

void EventTimeline::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setFont(Theme::uiFont(8.5));
    const QFontMetrics fm(p.font());
    if (events_.empty()) {
        p.setPen(Theme::faint());
        p.drawText(rect().adjusted(4, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
                   "Events of the run appear here: faults, alarms, safe states, maintenance.");
        return;
    }
    // Newest on the right; older chips move left and drop off the edge.
    double x = width() - 2;
    const double h = 22, y = (height() - h) / 2;
    for (auto it = events_.rbegin(); it != events_.rend(); ++it) {
        QColor c;
        switch (it->kind) {
        case Kind::Info: c = Theme::muted(); break;
        case Kind::Fault: c = Theme::target(); break;
        case Kind::Alarm: c = Theme::alarm(); break;
        case Kind::Safe: c = Theme::warn(); break;
        case Kind::Good: c = Theme::ok(); break;
        }
        const QString time = QString("%1 s").arg(it->t, 0, 'f', 1);
        const double tw = fm.horizontalAdvance(time), xw = fm.horizontalAdvance(it->text);
        const double w = 10 + tw + 8 + xw + 10;
        x -= w;
        if (x < 0) break;
        QColor bg = c;
        bg.setAlpha(30);
        p.setPen(QPen(c, 1));
        p.setBrush(bg);
        p.drawRoundedRect(QRectF(x, y, w, h), h / 2, h / 2);
        p.setPen(Theme::faint());
        p.drawText(QRectF(x + 10, y, tw, h), Qt::AlignVCenter, time);
        p.setPen(c.lighter(115));
        p.drawText(QRectF(x + 10 + tw + 8, y, xw, h), Qt::AlignVCenter, it->text);
        x -= 6;
    }
}

}  // namespace studio
