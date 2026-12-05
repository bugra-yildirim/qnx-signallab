#pragma once

// Real FFT for the real-time loop: the plan and every buffer are made in plan() (a block's
// prepare()), forward() and inverse() never allocate (docs/ALGORITHM_ANALYSIS.md, H1).
// pocketfft underneath with the same arithmetic as pocketfft::r2c, so results are unchanged.

#include <complex>
#include <cstddef>
#include <memory>

namespace signallab {
namespace dsp {

class RealFft {
public:
    RealFft();
    ~RealFft();
    RealFft(RealFft&&) noexcept;
    RealFft& operator=(RealFft&&) noexcept;
    RealFft(const RealFft&) = delete;
    RealFft& operator=(const RealFft&) = delete;

    // Plans a transform of n real samples (n >= 1). Allocates.
    void plan(std::size_t n);
    std::size_t size() const;
    // False for lengths with a large prime factor (Bluestein): those still allocate per call.
    bool allocation_free() const;

    // X[k], k = 0..n/2: unnormalised DFT of x (n values). x and X may not overlap.
    void forward(const double* x, std::complex<double>* X);
    // x = fct * inverse DFT of the half spectrum X (n/2 + 1 values; imaginary parts of X[0]
    // and, for even n, X[n/2] are ignored).
    void inverse(const std::complex<double>* X, double* x, double fct);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}  // namespace dsp
}  // namespace signallab
