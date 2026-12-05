#include "pinheader.h"

#include "theme.h"

#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>

namespace studio {

namespace {

// Physical pin (1..40) -> BCM GPIO number, or -1 for power, -2 for ground.
int gpioOf(int pin) {
    static const int map[41] = {
        0,
        -1, -1,  2, -1,  3, -2,  4, 14, -2, 15,   // 1..10
        17, 18, 27, -2, 22, 23, -1, 24, 10, -2,   // 11..20
         9, 25, 11,  8, -2,  7,  0,  1,  5, -2,   // 21..30
         6, 12, 13, -2, 19, 16, 26, 20, -2, 21};  // 31..40
    return map[pin];
}

QString powerLabel(int pin) {
    switch (pin) {
        case 1: case 17: return "3V3";
        case 2: case 4: return "5V";
        default: return "GND";
    }
}

}  // namespace

PinHeader::PinHeader(QWidget* parent) : QWidget(parent) {
    setMinimumSize(330, 240);
    setProperty("a11yView", true);
    setAccessibleName("Raspberry Pi pin header");
}

int PinHeader::physicalPin(int gpio) {
    for (int pin = 1; pin <= 40; ++pin) if (gpioOf(pin) == gpio) return pin;
    return -1;
}

void PinHeader::setRoles(const QMap<int, Role>& r) { roles_ = r; update(); }
void PinHeader::setStates(const QString& pins) { states_ = pins; update(); }

void PinHeader::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), Theme::panel());

    const int rows = 20;
    const double step = std::min(16.0, (height() - 20) / static_cast<double>(rows));
    QFont f = font();
    f.setPointSizeF(font().pointSizeF() * 0.85);
    p.setFont(f);

    // The header sits where both label columns fit: long labels on one side (e.g. an output
    // role on the left) move it over instead of being cut at the edge.
    const QFontMetricsF fm(f);
    double maxL = 0, maxR = 0;
    for (int pin = 1; pin <= 40; ++pin) {
        const int g = gpioOf(pin);
        QString label = g >= 0 ? QString("GPIO%1").arg(g) + (roles_.contains(g) ? "  " + roles_[g].label : QString()) : powerLabel(pin);
        const double w = fm.horizontalAdvance(QString("%1  %2").arg(label).arg(pin));
        if (pin % 2) maxL = std::max(maxL, w);
        else maxR = std::max(maxR, w);
    }
    const double side = step + 10;  // from the pin column to its labels
    const double spare = width() - (maxL + maxR + 2 * side + 20);
    const double cx = spare >= 0 ? maxL + side + 10 + spare / 2 : width() / 2.0;
    const double colL = cx - 10, colR = cx + 10;
    const double top = (height() - step * (rows - 1)) / 2.0;
    const double r = std::max(3.0, step * 0.36);

    // Header body
    p.setPen(QPen(Theme::axis(), 1));
    p.setBrush(QColor(0x10, 0x16, 0x1a));
    p.drawRoundedRect(QRectF(colL - step * 0.7, top - step * 0.7, colR - colL + step * 1.4, step * (rows - 1) + step * 1.4), 4, 4);

    for (int pin = 1; pin <= 40; ++pin) {
        const int row = (pin - 1) / 2;
        const bool left = (pin % 2) == 1;
        const double x = left ? colL : colR;
        const double y = top + row * step;
        const int g = gpioOf(pin);

        QColor fill(0x2a, 0x34, 0x3a);
        QColor ring = Theme::axis();
        QString label;
        bool high = false;
        if (g >= 0) {
            label = QString("GPIO%1").arg(g);
            if (roles_.contains(g)) {
                ring = roles_[g].color;
                label += "  " + roles_[g].label;
            }
            high = states_.size() > g && states_[g] == '1';
            if (high) fill = roles_.contains(g) ? roles_[g].color : Theme::text();
        } else {
            label = powerLabel(pin);
            fill = g == -1 ? QColor(0x5a, 0x3a, 0x2a) : QColor(0x22, 0x22, 0x22);
        }

        if (high) {
            QColor glow = fill;
            glow.setAlpha(70);
            p.setPen(Qt::NoPen);
            p.setBrush(glow);
            p.drawEllipse(QPointF(x, y), r * 2.0, r * 2.0);
        }
        p.setPen(QPen(ring, roles_.contains(g) ? 2.0 : 1.0));
        p.setBrush(fill);
        p.drawEllipse(QPointF(x, y), r, r);

        p.setPen(roles_.contains(g) ? Theme::text() : Theme::muted());
        const QRectF tr = left ? QRectF(0, y - 8, colL - step, 16) : QRectF(colR + step, y - 8, width() - colR - step, 16);
        p.drawText(tr, (left ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter,
                   left ? QString("%1  %2").arg(label).arg(pin) : QString("%1  %2").arg(pin).arg(label));
    }
}

}  // namespace studio
