#pragma once

// Filter design and streaming filters.
//   - Butterworth IIR: analog prototype, frequency pre-warping, bilinear transform,
//     second-order sections. Compared against scipy.signal.butter(..., output="sos").
//   - Window-method FIR: equivalent to scipy.signal.firwin(window="hamming", scale=True).
// Streaming filters keep their state between calls; reset() returns to zero state.

#include "signallab/dsp/fft.hpp"

#include <complex>
#include <cstddef>
#include <string>
#include <vector>

namespace signallab {
namespace dsp {

enum class BandKind { Lowpass, Highpass, Bandpass };

BandKind band_kind_from_string(const std::string& s);  // "lowpass" | "highpass" | "bandpass"

// One biquad: H(z) = (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2)
struct Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0;
    double a1 = 0.0, a2 = 0.0;
};

// Butterworth design. `f_high_hz` is used only for Bandpass.
// Throws std::invalid_argument on invalid order (1..8) or cut-offs (0 < f < fs/2, f_low < f_high).
std::vector<Biquad> butterworth(BandKind kind, int order, double f_low_hz, double f_high_hz, double fs);

// Complex frequency response of a section cascade at frequency f (Hz).
std::complex<double> sos_response(const std::vector<Biquad>& sos, double f_hz, double fs);

// Streaming cascade, transposed direct form II (same structure as scipy.signal.sosfilt).
class SosFilter {
public:
    void design(std::vector<Biquad> sections);
    void reset();
    void process(const double* x, double* y, std::size_t n);
    const std::vector<Biquad>& sections() const { return sos_; }

private:
    std::vector<Biquad> sos_;
    std::vector<double> z1_, z2_;
};

// Window-method FIR (Hamming), unity gain at DC / Nyquist / band centre.
// Highpass requires an odd number of taps.
std::vector<double> fir_window_design(BandKind kind, int taps, double f_low_hz, double f_high_hz, double fs);

// Streaming FIR; keeps the last taps-1 inputs between calls. From kFftFirTaps taps on, blocks
// are filtered by overlap-save FFT convolution (same result to rounding, far fewer operations:
// 129 taps on 1024 samples about 5x faster). Everything is allocated in design().
class FirFilter {
public:
    static constexpr std::size_t kFftFirTaps = 64;
    void design(std::vector<double> taps, std::size_t max_block);
    void reset();
    void process(const double* x, double* y, std::size_t n);  // n <= max_block
    const std::vector<double>& taps() const { return h_; }
    bool uses_fft() const { return ols_; }

private:
    std::vector<double> h_;
    std::vector<double> work_;  // history (taps-1) followed by the current block
    bool ols_ = false;
    std::size_t nfft_ = 0;
    RealFft fft_;
    std::vector<std::complex<double>> H_, X_;  // spectrum of the taps, of the current segment
    std::vector<double> seg_;                  // zero-padded segment / circular convolution
};

}  // namespace dsp
}  // namespace signallab
