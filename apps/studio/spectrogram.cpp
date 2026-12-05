#include "spectrogram.h"

#include "theme.h"

#include "signallab/dsp.hpp"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace studio {

namespace {

// Dark -> teal -> amber -> white, matching the theme's signal and warning colours.
QRgb colormap(double v) {
    v = std::clamp(v, 0.0, 1.0);
    struct Stop {
        double t;
        int r, g, b;
    };
    static const Stop stops[] = {{0.0, 13, 17, 20}, {0.35, 20, 70, 80}, {0.6, 60, 195, 189}, {0.85, 232, 180, 80}, {1.0, 255, 250, 235}};
    for (int i = 1; i < 5; ++i) {
        if (v <= stops[i].t) {
            const double k = (v - stops[i - 1].t) / (stops[i].t - stops[i - 1].t);
            auto mix = [k](int a, int b) { return static_cast<int>(a + k * (b - a)); };
            return qRgb(mix(stops[i - 1].r, stops[i].r), mix(stops[i - 1].g, stops[i].g), mix(stops[i - 1].b, stops[i].b));
        }
    }
    return qRgb(255, 250, 235);
}

}  // namespace

Spectrogram::Spectrogram(QWidget* parent) : QWidget(parent) {
    setProperty("a11yView", true);
    setAccessibleName(title_);
}

void Spectrogram::clear() {
    image_ = QImage();
    update();
}

void Spectrogram::setSignal(const std::vector<double>& x, double fs, std::size_t segment) {
    image_ = QImage();
    fs_ = fs;
    if (x.size() < segment * 2 || !(fs > 0)) {
        update();
        return;
    }
    const std::size_t hop = segment / 2;
    const std::size_t cols = (x.size() - segment) / hop + 1;
    const std::size_t nb = segment / 2 + 1;
    const auto w = signallab::dsp::hann_periodic(segment);
    double wsum = 0;
    for (double v : w) wsum += v;
    std::vector<float> db(cols * nb);
    std::vector<double> frame(segment);
    for (std::size_t c = 0; c < cols; ++c) {
        const std::size_t s = c * hop;
        double mean = 0;
        for (std::size_t k = 0; k < segment; ++k) mean += x[s + k];
        mean /= static_cast<double>(segment);
        for (std::size_t k = 0; k < segment; ++k) frame[k] = (x[s + k] - mean) * w[k];
        const auto X = signallab::dsp::rfft(frame);
        for (std::size_t k = 0; k < nb; ++k) {
            const double a = 2.0 * std::abs(X[k]) / wsum;
            db[c * nb + k] = static_cast<float>(20.0 * std::log10(std::max(a, 1e-9)));
        }
    }
    yUnit_ = "Hz";
    title_ = "Spectrogram (amplitude in dB over time)";
    buildImage(db, cols, nb);
    hop_s_ = static_cast<double>(hop) / fs;
    duration_ = static_cast<double>(x.size()) / fs;
    view0_ = 0;
    view1_ = duration_;
    update();
}

void Spectrogram::buildImage(const std::vector<float>& db, std::size_t cols, std::size_t nb) {
    // Colour range: from the median (noise floor) to the strongest components.
    std::vector<float> sorted = db;
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    dbLo_ = sorted[sorted.size() / 2] + 2;  // just above the noise floor: components stand out
    // Top: the 99.5th percentile, so the strong running-speed line saturates and the weaker
    // bearing harmonics still get bright colours.
    const std::size_t top = static_cast<std::size_t>(static_cast<double>(sorted.size()) * 0.995);
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<long>(top), sorted.end());
    dbHi_ = std::max(dbLo_ + 10, static_cast<double>(sorted[top]));
    image_ = QImage(static_cast<int>(cols), static_cast<int>(nb), QImage::Format_RGB32);
    for (std::size_t c = 0; c < cols; ++c) {
        for (std::size_t k = 0; k < nb; ++k) {
            image_.setPixel(static_cast<int>(c), static_cast<int>(nb - 1 - k), colormap((db[c * nb + k] - dbLo_) / (dbHi_ - dbLo_)));
        }
    }
}

void Spectrogram::setMap(const std::vector<std::vector<float>>& columns, double binWidth, double columnStep_s, const QString& yUnit,
                         const QString& title) {
    image_ = QImage();
    yUnit_ = yUnit;
    title_ = title;
    setAccessibleName(title);
    if (columns.size() < 2 || columns[0].size() < 2 || !(binWidth > 0) || !(columnStep_s > 0)) {
        update();
        return;
    }
    const std::size_t cols = columns.size(), nb = columns[0].size();
    std::vector<float> db(cols * nb);
    for (std::size_t c = 0; c < cols; ++c) {
        for (std::size_t k = 0; k < nb; ++k) {
            const double a = k < columns[c].size() ? columns[c][k] : 0.0;
            db[c * nb + k] = static_cast<float>(20.0 * std::log10(std::max(a, 1e-9)));
        }
    }
    buildImage(db, cols, nb);
    fs_ = 2.0 * static_cast<double>(nb - 1) * binWidth;  // the axis top is the last bin
    hop_s_ = columnStep_s;
    duration_ = static_cast<double>(cols) * columnStep_s;
    view0_ = 0;
    view1_ = duration_;
    update();
}

void Spectrogram::setView(double t0, double t1) {
    view0_ = t0;
    view1_ = t1;
    update();
}

void Spectrogram::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Theme::plotBackground());
    const QRect r(58, 26, width() - 58 - 12, height() - 26 - 30);  // same frame as the plots
    QFont bold = font();
    bold.setBold(true);
    p.setFont(bold);
    p.setPen(Theme::text());
    p.drawText(QRect(r.left(), 4, r.width(), 18), Qt::AlignLeft | Qt::AlignVCenter, title_);
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.85);
    p.setFont(small);
    if (image_.isNull() || r.width() < 10 || r.height() < 10) {
        p.setPen(Theme::muted());
        p.drawText(r, Qt::AlignCenter, "Open a recording to see how its spectrum changes over time.");
        return;
    }
    // Columns of the visible time range; column c covers [c*hop, c*hop + segment).
    const double c0 = std::clamp(view0_ / hop_s_, 0.0, static_cast<double>(image_.width()));
    const double c1 = std::clamp(view1_ / hop_s_, c0 + 1, static_cast<double>(image_.width()));
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(QRectF(r), image_, QRectF(c0, 0, c1 - c0, image_.height()));
    p.setPen(Theme::grid());
    p.setBrush(Qt::NoBrush);
    p.drawRect(r);
    // Frequency axis
    p.setPen(Theme::muted());
    const double fmax = fs_ / 2;
    double step = 1;
    for (double s : {0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 250.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0}) {
        step = s;
        if (fmax / s <= 8) break;
    }
    for (double f = 0; f <= fmax + 1e-9; f += step) {
        const double y = r.bottom() - f / fmax * r.height();
        p.drawText(QRectF(2, y - 8, 52, 16), Qt::AlignRight | Qt::AlignVCenter, QString::number(f, 'g', 5));
    }
    p.drawText(QRectF(2, 4, 54, 18), Qt::AlignLeft | Qt::AlignVCenter, yUnit_);
    // Time axis
    const double span = view1_ - view0_;
    double tstep = 0.001;
    for (double s : {0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 60.0}) {
        tstep = s;
        if (span / s <= 10) break;
    }
    for (double t = std::ceil(view0_ / tstep) * tstep; t <= view1_ + 1e-9; t += tstep) {
        const double x = r.left() + (t - view0_) / span * r.width();
        p.drawText(QRectF(x - 30, r.bottom() + 4, 60, 14), Qt::AlignHCenter | Qt::AlignTop, QString::number(t, 'g', 6));
    }
    p.drawText(QRectF(r.right() - 60, r.bottom() + 4, 60, 14), Qt::AlignRight | Qt::AlignTop, "s");
}

}  // namespace studio
