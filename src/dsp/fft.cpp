#include "signallab/dsp/fft.hpp"

#include "pocketfft_hdronly.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace signallab {
namespace dsp {

struct RealFft::Impl {
    std::unique_ptr<pocketfft::detail::pocketfft_r<double>> plan;
    std::vector<double> work, scratch;  // halfcomplex data (FFTPACK order) and pocketfft's scratch
    std::size_t n = 0;
};

RealFft::RealFft() : d_(std::make_unique<Impl>()) {}
RealFft::~RealFft() = default;
RealFft::RealFft(RealFft&&) noexcept = default;
RealFft& RealFft::operator=(RealFft&&) noexcept = default;

void RealFft::plan(std::size_t n) {
    if (n == 0) throw std::invalid_argument("FFT length must be at least 1");
    d_->plan = std::make_unique<pocketfft::detail::pocketfft_r<double>>(n);
    d_->work.assign(n, 0.0);
    d_->scratch.assign(n, 0.0);
    d_->n = n;
}

std::size_t RealFft::size() const { return d_->n; }

bool RealFft::allocation_free() const { return d_->plan && d_->plan->allocation_free(); }

void RealFft::forward(const double* x, std::complex<double>* X) {
    const std::size_t n = d_->n;
    double* w = d_->work.data();
    std::copy(x, x + n, w);
    d_->plan->exec_with(w, d_->scratch.data(), 1.0, true);
    // halfcomplex: r0, r1, i1, r2, i2, ..., (r_{n/2} for even n)
    X[0] = {w[0], 0.0};
    std::size_t k = 1;
    for (; 2 * k < n; ++k) X[k] = {w[2 * k - 1], w[2 * k]};
    if (2 * k == n) X[k] = {w[n - 1], 0.0};
}

void RealFft::inverse(const std::complex<double>* X, double* x, double fct) {
    const std::size_t n = d_->n;
    double* w = d_->work.data();
    w[0] = X[0].real();
    std::size_t k = 1;
    for (; 2 * k < n; ++k) {
        w[2 * k - 1] = X[k].real();
        w[2 * k] = X[k].imag();
    }
    if (2 * k == n) w[n - 1] = X[k].real();
    d_->plan->exec_with(w, d_->scratch.data(), fct, false);
    std::copy(w, w + n, x);
}

}  // namespace dsp
}  // namespace signallab
