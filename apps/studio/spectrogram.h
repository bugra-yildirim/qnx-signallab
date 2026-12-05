#pragma once

// Spectrogram: amplitude over time and frequency (short-time Fourier transform, Hann window,
// half-overlapping segments) as a heat map in dB. Follows the visible time range of the
// signal plot.

#include <QImage>
#include <QWidget>

#include <vector>

namespace studio {

class Spectrogram : public QWidget {
    Q_OBJECT
public:
    explicit Spectrogram(QWidget* parent = nullptr);

    void setSignal(const std::vector<double>& x, double fs, std::size_t segment = 512);
    // Precomputed amplitude spectra, one per column (e.g. one per pipeline step): a waterfall
    // or, for the spectrum of an order-tracked signal, an order map. binWidth in yUnit.
    void setMap(const std::vector<std::vector<float>>& columns, double binWidth, double columnStep_s, const QString& yUnit,
                const QString& title);
    void setView(double t0, double t1);  // seconds
    void clear();

    int columns() const { return image_.width(); }
    int bins() const { return image_.height(); }
    QSize minimumSizeHint() const override { return {200, 110}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QImage image_;            // one column per segment, row 0 = highest frequency
    double fs_ = 0, hop_s_ = 0, duration_ = 0;
    double view0_ = 0, view1_ = 0;
    double dbLo_ = 0, dbHi_ = 0;
    QString yUnit_ = "Hz", title_ = "Spectrogram (amplitude in dB over time)";
    void buildImage(const std::vector<float>& db, std::size_t cols, std::size_t nb);
};

}  // namespace studio
