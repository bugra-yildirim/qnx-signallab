#include "plotwidget.h"

#include "theme.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFile>
#include <QFileDialog>
#include <QMenu>
#include <QMouseEvent>
#include <QSvgGenerator>
#include <QTextStream>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace studio {

namespace {

// "Nice" tick step for a span with about `target` ticks.
double niceStep(double span, int target) {
    if (!(span > 0)) return 1;
    const double raw = span / target;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double f = raw / mag;
    const double nice = f < 1.5 ? 1 : f < 3 ? 2 : f < 7 ? 5 : 10;
    return nice * mag;
}

QString fmt(double v, double step) {
    if (std::fabs(v) < std::fabs(step) * 1e-6) v = 0.0;  // floating-point residue of a zero tick
    const double a = std::fabs(v);
    if (a != 0 && (a >= 1e5 || a < 1e-3)) return QString::number(v, 'g', 3);
    int decimals = step >= 1 ? 0 : std::min(6, static_cast<int>(std::ceil(-std::log10(step))));
    return QString::number(v, 'f', decimals);
}

}  // namespace

std::size_t PlotWidget::Series::lowerIndex(double xv) const {
    if (y.empty()) return 0;
    if (uniform) {
        const double k = std::ceil((xv - x0) / dx);
        if (k <= 0) return 0;
        return std::min(y.size(), static_cast<std::size_t>(k));
    }
    return static_cast<std::size_t>(std::lower_bound(x.begin(), x.end(), xv) - x.begin());
}

PlotWidget::PlotWidget(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setMinimumHeight(110);
    setProperty("a11yView", true);  // a drawn view: named by its title (accessibility.h)
    setAccessibleName("Plot");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void PlotWidget::setTitle(const QString& t) {
    title_ = t;
    setAccessibleName(t.isEmpty() ? QString("Plot") : t);
    update();
}
void PlotWidget::setXLabel(const QString& u) { xLabel_ = u; update(); }
void PlotWidget::setYLabel(const QString& u) { yLabel_ = u; update(); }
void PlotWidget::setLogY(bool on) { logY_ = on; update(); }
void PlotWidget::setYRange(double lo, double hi) { fixedY_ = true; yLo_ = lo; yHi_ = hi; update(); }
void PlotWidget::setAutoY() { fixedY_ = false; update(); }
void PlotWidget::setXWindow(double s) { window_ = s; update(); }

int PlotWidget::addSeries(const QString& name, const QColor& color) {
    Series s;
    s.name = name;
    s.color = color;
    series_.push_back(s);
    return static_cast<int>(series_.size()) - 1;
}

void PlotWidget::clearSeries() { series_.clear(); hlines_.clear(); regions_.clear(); update(); }

void PlotWidget::setUniform(int s, std::vector<double> y, double x0, double dx) {
    auto& se = series_.at(static_cast<std::size_t>(s));
    se.uniform = true;
    se.y = std::move(y);
    se.x.clear();
    se.x0 = x0;
    se.dx = dx > 0 ? dx : 1;
    update();
}

void PlotWidget::setXY(int s, std::vector<double> x, std::vector<double> y) {
    auto& se = series_.at(static_cast<std::size_t>(s));
    se.uniform = false;
    se.x = std::move(x);
    se.y = std::move(y);
    update();
}

void PlotWidget::append(int s, double x, double y, std::size_t maxPoints) {
    auto& se = series_.at(static_cast<std::size_t>(s));
    se.uniform = false;
    se.x.push_back(x);
    se.y.push_back(y);
    if (se.x.size() > maxPoints) {
        const std::size_t cut = se.x.size() - maxPoints;
        se.x.erase(se.x.begin(), se.x.begin() + static_cast<std::ptrdiff_t>(cut));
        se.y.erase(se.y.begin(), se.y.begin() + static_cast<std::ptrdiff_t>(cut));
    }
    update();
}

void PlotWidget::clearData() {
    for (auto& s : series_) { s.x.clear(); s.y.clear(); }
    regions_.clear();
    autoX_ = true;
    update();
}

void PlotWidget::setHLines(std::vector<std::pair<double, QString>> l) { hlines_ = std::move(l); update(); }
void PlotWidget::setRegions(std::vector<std::pair<double, double>> r) { regions_ = std::move(r); update(); }

bool PlotWidget::dataXRange(double& lo, double& hi) const {
    lo = std::numeric_limits<double>::infinity();
    hi = -lo;
    for (const auto& s : series_) {
        if (s.y.empty()) continue;
        lo = std::min(lo, s.xAt(0));
        hi = std::max(hi, s.xAt(s.size() - 1));
    }
    if (!(hi > lo)) {
        if (std::isfinite(lo)) { hi = lo + 1; return true; }
        lo = 0; hi = 1;
        return false;
    }
    return true;
}

void PlotWidget::currentX(double& lo, double& hi) const {
    if (!autoX_) { lo = xLo_; hi = xHi_; return; }
    dataXRange(lo, hi);
    if (window_ > 0) lo = std::max(lo, hi - window_);
}

double PlotWidget::viewX0() const { double a, b; currentX(a, b); return a; }
double PlotWidget::viewX1() const { double a, b; currentX(a, b); return b; }

double PlotWidget::mapY(double v) const {
    if (!logY_) return v;
    return std::log10(std::max(v, 1e-12));
}

void PlotWidget::currentY(double x0, double x1, double& lo, double& hi) const {
    if (fixedY_) { lo = mapY(yLo_); hi = mapY(yHi_); return; }
    lo = std::numeric_limits<double>::infinity();
    hi = -lo;
    for (const auto& s : series_) {
        if (s.y.empty()) continue;
        std::size_t i0 = s.lowerIndex(x0), i1 = std::min(s.size(), s.lowerIndex(x1) + 1);
        if (i0 > 0) --i0;
        for (std::size_t i = i0; i < i1; ++i) {
            const double v = mapY(s.y[i]);
            if (!std::isfinite(v)) continue;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    for (const auto& h : hlines_) {
        lo = std::min(lo, mapY(h.first));
        hi = std::max(hi, mapY(h.first));
    }
    if (!std::isfinite(lo)) { lo = 0; hi = 1; return; }
    if (hi - lo < 1e-12) { lo -= 0.5; hi += 0.5; }
    const double pad = (hi - lo) * 0.06;
    lo -= pad;
    hi += pad;
}

QRect PlotWidget::plotRect() const { return QRect(58, title_.isEmpty() ? 10 : 26, width() - 58 - 12, height() - (title_.isEmpty() ? 10 : 26) - 30); }

void PlotWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(rect(), Theme::plotBackground());
    const QRect r = plotRect();
    if (r.width() < 20 || r.height() < 20) return;

    double x0, x1, y0, y1;
    currentX(x0, x1);
    currentY(x0, x1, y0, y1);
    auto px = [&](double x) { return r.left() + (x - x0) / (x1 - x0) * r.width(); };
    auto py = [&](double v) { return r.bottom() - (mapY(v) - y0) / (y1 - y0) * r.height(); };

    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.9);
    p.setFont(small);

    // Regions
    for (const auto& reg : regions_) {
        const double a = std::max(x0, reg.first), b = std::min(x1, reg.second);
        if (b <= a) continue;
        QColor c = Theme::alarm();
        c.setAlpha(40);
        p.fillRect(QRectF(px(a), r.top(), px(b) - px(a), r.height()), c);
    }

    // Grid and tick labels
    p.setPen(Theme::grid());
    const double xs = niceStep(x1 - x0, std::max(2, r.width() / 90));
    for (double t = std::ceil(x0 / xs) * xs; t <= x1 + 1e-9 * xs; t += xs) {
        const double X = px(t);
        p.setPen(Theme::grid());
        p.drawLine(QPointF(X, r.top()), QPointF(X, r.bottom()));
        if (!xLabel_.isEmpty() && X > r.right() - 36) continue;  // leave room for the unit
        p.setPen(Theme::muted());
        p.drawText(QRectF(X - 40, r.bottom() + 4, 80, 14), Qt::AlignHCenter | Qt::AlignTop, fmt(t, xs));
    }
    if (logY_) {
        for (double d = std::floor(y0); d <= std::ceil(y1); d += 1) {
            if (d < y0 || d > y1) continue;
            const double Y = r.bottom() - (d - y0) / (y1 - y0) * r.height();
            p.setPen(Theme::grid());
            p.drawLine(QPointF(r.left(), Y), QPointF(r.right(), Y));
            p.setPen(Theme::muted());
            p.drawText(QRectF(0, Y - 7, r.left() - 6, 14), Qt::AlignRight | Qt::AlignVCenter, QString("1e%1").arg(static_cast<int>(d)));
        }
    } else {
        const double ys = niceStep(y1 - y0, std::max(2, r.height() / 40));
        for (double t = std::ceil(y0 / ys) * ys; t <= y1 + 1e-9 * ys; t += ys) {
            const double Y = r.bottom() - (t - y0) / (y1 - y0) * r.height();
            p.setPen(Theme::grid());
            p.drawLine(QPointF(r.left(), Y), QPointF(r.right(), Y));
            p.setPen(Theme::muted());
            p.drawText(QRectF(0, Y - 7, r.left() - 6, 14), Qt::AlignRight | Qt::AlignVCenter, fmt(t, ys));
        }
    }
    p.setPen(Theme::axis());
    p.drawRect(r);

    // Horizontal lines (thresholds)
    for (const auto& h : hlines_) {
        const double Y = py(h.first);
        if (Y < r.top() || Y > r.bottom()) continue;
        QPen pen(Theme::alarm(), 1, Qt::DashLine);
        p.setPen(pen);
        p.drawLine(QPointF(r.left(), Y), QPointF(r.right(), Y));
        p.drawText(QPointF(r.left() + 6, Y - 4), h.second);
    }

    // Series: per pixel column min/max
    p.setClipRect(r);
    p.setRenderHint(QPainter::Antialiasing, true);
    for (const auto& s : series_) {
        if (s.y.empty()) continue;
        std::size_t i0 = s.lowerIndex(x0), i1 = std::min(s.size(), s.lowerIndex(x1) + 1);
        if (i0 > 0) --i0;
        if (i1 <= i0) continue;
        p.setPen(QPen(s.color, 1.3));
        const std::size_t n = i1 - i0;
        if (n <= static_cast<std::size_t>(r.width()) * 2) {
            QPainterPath path;
            bool started = false;
            for (std::size_t i = i0; i < i1; ++i) {
                const double v = s.y[i];
                if (!std::isfinite(mapY(v))) { started = false; continue; }
                const QPointF pt(px(s.xAt(i)), py(v));
                if (!started) { path.moveTo(pt); started = true; } else path.lineTo(pt);
            }
            p.drawPath(path);
        } else {
            p.setRenderHint(QPainter::Antialiasing, false);
            int col = -1;
            double mn = 0, mx = 0, prevMx = 0, prevMn = 0;
            bool havePrev = false;
            auto flush = [&](int c) {
                if (c < 0) return;
                const double X = r.left() + c + 0.5;
                p.drawLine(QPointF(X, py(mn)), QPointF(X, py(mx)));
                if (havePrev) p.drawLine(QPointF(X - 1, py(prevMx)), QPointF(X, py(mn)));
                prevMn = mn; prevMx = mx; havePrev = true;
            };
            for (std::size_t i = i0; i < i1; ++i) {
                const int c = static_cast<int>((s.xAt(i) - x0) / (x1 - x0) * r.width());
                const double v = s.y[i];
                if (c != col) {
                    flush(col);
                    col = c;
                    mn = mx = v;
                } else {
                    mn = std::min(mn, v);
                    mx = std::max(mx, v);
                }
            }
            flush(col);
            (void)prevMn;
            p.setRenderHint(QPainter::Antialiasing, true);
        }
    }
    // Measurement: harmonics of A, cursors, peaks
    auto vline = [&](double xv, const QColor& c, Qt::PenStyle st, const QString& label) {
        if (!std::isfinite(xv) || xv < x0 || xv > x1) return;
        const double X = px(xv);
        p.setPen(QPen(c, 1, st));
        p.drawLine(QPointF(X, r.top()), QPointF(X, r.bottom()));
        if (!label.isEmpty()) {
            p.setPen(c);
            p.drawText(QPointF(X + 3, r.top() + 11), label);
        }
    };
    if (harmonics_ && std::isfinite(curA_) && curA_ > 0) {
        for (int k = 2; k <= 10; ++k) vline(k * curA_, Theme::warn(), Qt::DotLine, QString("%1×").arg(k));
    }
    vline(curA_, Theme::target(), Qt::SolidLine, "A");
    vline(curB_, Theme::target(), Qt::DashLine, "B");
    if (peakMarkers_) {
        p.setPen(Theme::warn());
        p.setBrush(Theme::warn());
        for (const auto& [xv, yv] : peaks(5)) {
            const QPointF pt(px(xv), py(yv));
            QPolygonF tri;
            tri << pt + QPointF(0, -3) << pt + QPointF(-4, -10) << pt + QPointF(4, -10);
            p.drawPolygon(tri);
            p.drawText(pt + QPointF(6, -10), QString("%1: %2").arg(QString::number(xv, 'g', 5), QString::number(yv, 'g', 4)));
        }
        p.setBrush(Qt::NoBrush);
    }
    p.setClipping(false);

    // Title, units, legend
    p.setPen(Theme::text());
    QFont bold = font();
    bold.setBold(true);
    p.setFont(bold);
    const int titleEnd = r.left() + p.fontMetrics().horizontalAdvance(title_) + 16;
    p.drawText(QRectF(r.left(), 4, r.width(), 18), Qt::AlignLeft | Qt::AlignVCenter, title_);
    p.setFont(small);
    if (series_.size() >= 2) {
        int total = 0;
        for (const auto& s : series_) total += p.fontMetrics().horizontalAdvance(s.name) + 22;
        // Next to the title when there is room, otherwise inside the plot's top-right corner.
        const bool inside = r.right() - total < titleEnd;
        const int y = inside ? r.top() + 12 : 13;
        if (inside) {
            QColor bg = Theme::plotBackground();
            bg.setAlpha(220);
            p.fillRect(QRect(r.right() - total - 6, y - 9, total + 6, 18), bg);
        }
        int lx = r.right();
        for (auto it = series_.rbegin(); it != series_.rend(); ++it) {
            lx -= p.fontMetrics().horizontalAdvance(it->name) + 22;
            p.setPen(QPen(it->color, 2));
            p.drawLine(lx, y, lx + 12, y);
            p.setPen(Theme::muted());
            p.drawText(QPointF(lx + 16, y + 4), it->name);
        }
    }
    p.setPen(Theme::muted());
    if (!yLabel_.isEmpty()) p.drawText(QRectF(2, 4, 54, 18), Qt::AlignLeft | Qt::AlignVCenter, yLabel_);
    if (!xLabel_.isEmpty()) p.drawText(QRectF(r.right() - 60, r.bottom() + 4, 60, 14), Qt::AlignRight | Qt::AlignTop, xLabel_);

    // Statistics between the cursors
    const QString ct = cursorText();
    if (!ct.isEmpty()) {
        const QRect br = p.fontMetrics().boundingRect(QRect(0, 0, 600, 400), Qt::AlignLeft, ct);
        QRect box(r.left() + 8, r.bottom() - br.height() - 14, br.width() + 12, br.height() + 8);
        p.fillRect(box, QColor(15, 20, 24, 230));
        p.setPen(Theme::target());
        p.drawRect(box);
        p.setPen(Theme::text());
        p.drawText(box.adjusted(6, 4, -6, -4), Qt::AlignLeft, ct);
    }

    // Hover readout
    if (hoverX_ >= r.left() && hoverX_ <= r.right()) {
        const double xv = x0 + (hoverX_ - r.left()) / static_cast<double>(r.width()) * (x1 - x0);
        p.setPen(QPen(Theme::muted(), 1, Qt::DotLine));
        p.drawLine(QPointF(hoverX_, r.top()), QPointF(hoverX_, r.bottom()));
        QStringList lines;
        lines << QString("x = %1 %2").arg(QString::number(xv, 'g', 6), xLabel_);
        for (const auto& s : series_) {
            if (s.y.empty()) continue;
            std::size_t i = std::min(s.size() - 1, s.lowerIndex(xv));
            if (i > 0 && std::fabs(s.xAt(i - 1) - xv) < std::fabs(s.xAt(i) - xv)) --i;
            lines << QString("%1: %2").arg(s.name, QString::number(s.y[i], 'g', 5));
        }
        const QString text = lines.join("\n");
        const QRect br = p.fontMetrics().boundingRect(QRect(0, 0, 400, 400), Qt::AlignLeft, text);
        QRect box(hoverX_ + 10, r.top() + 6, br.width() + 12, br.height() + 8);
        if (box.right() > r.right()) box.moveRight(hoverX_ - 10);
        p.fillRect(box, QColor(15, 20, 24, 230));
        p.setPen(Theme::axis());
        p.drawRect(box);
        p.setPen(Theme::text());
        p.drawText(box.adjusted(6, 4, -6, -4), Qt::AlignLeft, text);
    }
}

void PlotWidget::wheelEvent(QWheelEvent* e) {
    double x0, x1;
    currentX(x0, x1);
    const QRect r = plotRect();
    const double f = e->angleDelta().y() > 0 ? 0.8 : 1.25;
    const double xm = x0 + (e->position().x() - r.left()) / r.width() * (x1 - x0);
    xLo_ = xm - (xm - x0) * f;
    xHi_ = xm + (x1 - xm) * f;
    autoX_ = false;
    emit viewChanged(xLo_, xHi_);
    update();
}

double PlotWidget::xAtPixel(int pxl) const {
    double x0, x1;
    currentX(x0, x1);
    const QRect r = plotRect();
    return x0 + (pxl - r.left()) / static_cast<double>(r.width()) * (x1 - x0);
}

double PlotWidget::pixelOfX(double x) const {
    double x0, x1;
    currentX(x0, x1);
    const QRect r = plotRect();
    return r.left() + (x - x0) / (x1 - x0) * r.width();
}

void PlotWidget::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    // Ctrl+click: cursor A; Shift+click: cursor B; pressing on a cursor line moves it
    if (e->modifiers() & Qt::ControlModifier) {
        curA_ = xAtPixel(e->pos().x());
        movingCursor_ = 1;
        update();
        return;
    }
    if (e->modifiers() & Qt::ShiftModifier) {
        curB_ = xAtPixel(e->pos().x());
        movingCursor_ = 2;
        update();
        return;
    }
    if (std::isfinite(curA_) && std::fabs(pixelOfX(curA_) - e->pos().x()) <= 4) {
        movingCursor_ = 1;
        return;
    }
    if (std::isfinite(curB_) && std::fabs(pixelOfX(curB_) - e->pos().x()) <= 4) {
        movingCursor_ = 2;
        return;
    }
    dragging_ = true;
    dragStart_ = e->pos();
    currentX(dragX0_, dragX1_);
}

void PlotWidget::mouseMoveEvent(QMouseEvent* e) {
    hoverX_ = e->pos().x();
    if (movingCursor_ == 1) curA_ = xAtPixel(e->pos().x());
    else if (movingCursor_ == 2) curB_ = xAtPixel(e->pos().x());
    else if (std::isfinite(curA_) && std::fabs(pixelOfX(curA_) - e->pos().x()) <= 4) setCursor(Qt::SizeHorCursor);
    else if (std::isfinite(curB_) && std::fabs(pixelOfX(curB_) - e->pos().x()) <= 4) setCursor(Qt::SizeHorCursor);
    else unsetCursor();
    if (dragging_) {
        const double dx = (e->pos().x() - dragStart_.x()) / static_cast<double>(plotRect().width()) * (dragX1_ - dragX0_);
        xLo_ = dragX0_ - dx;
        xHi_ = dragX1_ - dx;
        autoX_ = false;
        emit viewChanged(xLo_, xHi_);
    }
    update();
}

void PlotWidget::mouseReleaseEvent(QMouseEvent*) {
    dragging_ = false;
    movingCursor_ = 0;
}

void PlotWidget::setCursors(double a, double b) {
    curA_ = a;
    curB_ = b;
    update();
}

void PlotWidget::setPeakMarkers(bool on) {
    peakMarkers_ = on;
    update();
}

void PlotWidget::setHarmonics(bool on) {
    harmonics_ = on;
    update();
}

QString PlotWidget::cursorText() const {
    if (!std::isfinite(curA_) || !std::isfinite(curB_)) return {};
    const double a = std::min(curA_, curB_), b = std::max(curA_, curB_);
    const double d = b - a;
    QStringList lines;
    QString inv;
    if (d > 0) {
        inv = xLabel_ == "s" ? QString("   1/Δx = %1 Hz").arg(1.0 / d, 0, 'g', 5)
              : xLabel_ == "Hz" ? QString("   1/Δx = %1 s").arg(1.0 / d, 0, 'g', 5)
                                : QString();
    }
    lines << QString("A = %1   B = %2   Δx = %3 %4%5")
                 .arg(QString::number(curA_, 'g', 6), QString::number(curB_, 'g', 6), QString::number(d, 'g', 6), xLabel_, inv);
    for (const auto& s : series_) {
        if (s.y.empty()) continue;
        std::size_t i0 = s.lowerIndex(a), i1 = std::min(s.size(), s.lowerIndex(b) + 1);
        double sum = 0, sq = 0, mn = std::numeric_limits<double>::infinity(), mx = -mn;
        std::size_t n = 0;
        for (std::size_t i = i0; i < i1; ++i) {
            if (s.xAt(i) > b) break;
            const double v = s.y[i];
            if (!std::isfinite(v)) continue;
            sum += v;
            sq += v * v;
            mn = std::min(mn, v);
            mx = std::max(mx, v);
            ++n;
        }
        if (n == 0) continue;
        lines << QString("%1: mean %2  RMS %3  min %4  max %5  (%6 points)")
                     .arg(s.name, QString::number(sum / n, 'g', 5), QString::number(std::sqrt(sq / n), 'g', 5),
                          QString::number(mn, 'g', 5), QString::number(mx, 'g', 5))
                     .arg(n);
    }
    return lines.join("\n");
}

std::vector<std::pair<double, double>> PlotWidget::peaks(int count) const {
    std::vector<std::pair<double, double>> out;
    if (series_.empty() || series_[0].y.size() < 3) return out;
    const auto& s = series_[0];
    double x0, x1;
    currentX(x0, x1);
    std::size_t i0 = std::max<std::size_t>(1, s.lowerIndex(x0)), i1 = std::min(s.size() - 1, s.lowerIndex(x1) + 1);
    std::vector<std::pair<double, std::size_t>> cand;
    for (std::size_t i = i0; i < i1; ++i) {
        if (s.y[i] > s.y[i - 1] && s.y[i] >= s.y[i + 1] && std::isfinite(s.y[i])) cand.push_back({s.y[i], i});
    }
    std::sort(cand.begin(), cand.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& c : cand) {
        if (static_cast<int>(out.size()) >= count) break;
        out.push_back({s.xAt(c.second), c.first});
    }
    return out;
}

QImage PlotWidget::image() const {
    QImage img(size() * devicePixelRatioF(), QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(devicePixelRatioF());
    img.fill(Theme::plotBackground());
    const_cast<PlotWidget*>(this)->render(&img);
    return img;
}

bool PlotWidget::savePng(const QString& path) const { return image().save(path, "PNG"); }

bool PlotWidget::saveSvg(const QString& path) {
    QSvgGenerator g;
    g.setFileName(path);
    g.setSize(size());
    g.setViewBox(rect());
    g.setTitle(title_);
    QPainter p(&g);
    render(&p);
    return p.end() && QFile::exists(path);
}

bool PlotWidget::saveCsv(const QString& path) const {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QTextStream o(&f);
    o << "# " << title_ << "\n";
    for (std::size_t k = 0; k < series_.size(); ++k) {
        const auto& s = series_[k];
        o << (k ? "," : "") << "x" << (series_.size() > 1 ? "_" + QString::number(k + 1) : QString()) << ","
          << QString(s.name).replace(',', ';');
    }
    o << "\n";
    std::size_t rows = 0;
    for (const auto& s : series_) rows = std::max(rows, s.size());
    for (std::size_t i = 0; i < rows; ++i) {
        for (std::size_t k = 0; k < series_.size(); ++k) {
            const auto& s = series_[k];
            if (k) o << ",";
            if (i < s.size()) o << QString::number(s.xAt(i), 'g', 12) << "," << QString::number(s.y[i], 'g', 12);
            else o << ",";
        }
        o << "\n";
    }
    return true;
}

void PlotWidget::contextMenuEvent(QContextMenuEvent* e) {
    const double xv = xAtPixel(e->pos().x());
    QMenu m(this);
    m.addAction("Set cursor A here (Ctrl+click)", this, [this, xv] { curA_ = xv; update(); });
    m.addAction("Set cursor B here (Shift+click)", this, [this, xv] { curB_ = xv; update(); });
    QAction* clear = m.addAction("Clear cursors", this, [this] { setCursors(std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()); });
    clear->setEnabled(std::isfinite(curA_) || std::isfinite(curB_));
    m.addSeparator();
    QAction* pk = m.addAction("Mark peaks", this, [this](bool on) { setPeakMarkers(on); });
    pk->setCheckable(true);
    pk->setChecked(peakMarkers_);
    QAction* hm = m.addAction("Harmonics of cursor A", this, [this](bool on) { setHarmonics(on); });
    hm->setCheckable(true);
    hm->setChecked(harmonics_);
    hm->setEnabled(std::isfinite(curA_) && curA_ > 0);
    m.addSeparator();
    m.addAction("Copy image", this, [this] { QApplication::clipboard()->setImage(image()); });
    const QString base = title_.isEmpty() ? QString("plot") : QString(title_).replace(QRegularExpression("[^A-Za-z0-9_.-]+"), "_");
    m.addAction("Save image…", this, [this, base] {
        const QString p = QFileDialog::getSaveFileName(this, "Save plot", base + ".png", "PNG image (*.png);;SVG drawing (*.svg)");
        if (p.isEmpty()) return;
        if (p.endsWith(".svg", Qt::CaseInsensitive)) saveSvg(p);
        else savePng(p);
    });
    m.addAction("Save data as CSV…", this, [this, base] {
        const QString p = QFileDialog::getSaveFileName(this, "Save plot data", base + ".csv", "CSV (*.csv)");
        if (!p.isEmpty()) saveCsv(p);
    });
    m.exec(e->globalPos());
}

void PlotWidget::mouseDoubleClickEvent(QMouseEvent*) {
    autoX_ = true;
    double a, b;
    currentX(a, b);
    emit viewChanged(a, b);
    update();
}

void PlotWidget::leaveEvent(QEvent*) {
    hoverX_ = -1;
    update();
}

}  // namespace studio
