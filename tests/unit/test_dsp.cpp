// Analytic tests: expected values come from mathematics, not from the implementation.
#include "signallab/dsp.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <vector>

namespace dsp = signallab::dsp;

namespace {

constexpr double kPi = 3.14159265358979323846;

std::vector<double> sine(std::size_t n, double cycles, double amplitude, double phase = 0.0) {
    std::vector<double> x(n);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = amplitude * std::sin(2.0 * kPi * cycles * static_cast<double>(i) / n + phase);
    }
    return x;
}

}  // namespace

TEST_CASE("frame validation rejects sizes and non-finite samples") {
    CHECK_THROWS_AS(dsp::validate_frame(std::vector<double>(63, 0.0)), dsp::ContractError);
    CHECK_THROWS_AS(dsp::validate_frame(std::vector<double>(65, 0.0)), dsp::ContractError);
    CHECK_NOTHROW(dsp::validate_frame(std::vector<double>(64, 0.0)));

    std::vector<double> x(64, 0.0);
    x[10] = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(dsp::validate_frame(x), dsp::ContractError);
    x[10] = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(dsp::validate_frame(x), dsp::ContractError);
}

TEST_CASE("FIR impulse response equals the coefficients, zero initial state") {
    std::vector<double> x(64, 0.0);
    x[0] = 1.0;
    const std::vector<double> b = {0.25, 0.5, 0.25};
    const auto y = dsp::fir_filter(x, b);
    REQUIRE(y.size() == x.size());
    CHECK(y[0] == 0.25);
    CHECK(y[1] == 0.5);
    CHECK(y[2] == 0.25);
    for (std::size_t i = 3; i < y.size(); ++i) CHECK(y[i] == 0.0);

    // A constant input reaches sum(b) only after the transient of M-1 samples.
    const auto c = dsp::fir_filter(std::vector<double>(64, 2.0), b);
    CHECK(c[0] == doctest::Approx(0.5));
    CHECK(c[1] == doctest::Approx(1.5));
    CHECK(c[2] == doctest::Approx(2.0));
    CHECK(c[63] == doctest::Approx(2.0));

    CHECK_THROWS_AS(dsp::fir_filter(x, {}), dsp::ContractError);
}

TEST_CASE("periodic Hann window") {
    const auto w = dsp::hann_periodic(8);
    CHECK(w[0] == 0.0);
    CHECK(w[4] == doctest::Approx(1.0));
    CHECK(w[2] == doctest::Approx(0.5));
    CHECK(w[6] == doctest::Approx(0.5));
    // Periodic: w[1] == w[7] and the sum is exactly N/2 in exact arithmetic.
    CHECK(w[1] == doctest::Approx(w[7]));
    double s = 0.0;
    for (double v : w) s += v;
    CHECK(s == doctest::Approx(4.0));
}

TEST_CASE("amplitude spectrum of a bin-centred sine equals its amplitude") {
    const std::size_t n = 1024;
    const double fs = 12000.0;
    const double k = 37.0;  // bin index
    const auto r = dsp::process_frame(sine(n, k, 3.0), {1.0}, fs);
    REQUIRE(r.amplitude.size() == n / 2 + 1);
    CHECK(r.amplitude[37] == doctest::Approx(3.0).epsilon(1e-12));
    CHECK(r.features[6] == doctest::Approx(k * fs / n));  // dominant frequency
    CHECK(r.features[1] == doctest::Approx(3.0 / std::sqrt(2.0)).epsilon(1e-12));  // rms
    CHECK(r.features[4] == doctest::Approx(std::sqrt(2.0)).epsilon(1e-6));  // crest (peak sampled)
    CHECK(r.features[5] == doctest::Approx(-1.5).epsilon(1e-9));  // excess kurtosis of a sine
}

TEST_CASE("DC and Nyquist are not doubled") {
    const std::size_t n = 256;
    // Constant 2.0: windowed DC bin amplitude is 2.0.
    const auto dc = dsp::process_frame(std::vector<double>(n, 2.0), {1.0}, 1000.0);
    CHECK(dc.amplitude[0] == doctest::Approx(2.0));
    CHECK(dc.features[0] == doctest::Approx(2.0));  // mean
    CHECK(dc.features[2] == 0.0);                   // std
    CHECK(dc.features[5] == 0.0);                   // kurtosis defined as 0 for zero variance

    // Alternating +1/-1 is the Nyquist tone with amplitude 1.
    std::vector<double> alt(n);
    for (std::size_t i = 0; i < n; ++i) alt[i] = (i % 2 == 0) ? 1.0 : -1.0;
    const auto ny = dsp::process_frame(alt, {1.0}, 1000.0);
    CHECK(ny.amplitude[n / 2] == doctest::Approx(1.0));
    // Hann leakage makes bin N/2-1 (doubled) exactly as large as Nyquist (not doubled):
    // a genuine tie, resolved to the smaller bin by the contract's tie tolerance.
    CHECK(ny.amplitude[n / 2 - 1] == doctest::Approx(ny.amplitude[n / 2]).epsilon(1e-12));
    CHECK(ny.features[6] == doctest::Approx(127.0 * 1000.0 / 256.0));
}

TEST_CASE("all-zero frame produces defined zeros") {
    const auto r = dsp::process_frame(std::vector<double>(128, 0.0), {0.5, 0.5}, 100.0);
    for (double f : r.features) CHECK(f == 0.0);
}

TEST_CASE("feature names are fixed") {
    const auto& names = dsp::feature_names();
    CHECK(std::string(names[0]) == "mean");
    CHECK(std::string(names[5]) == "kurtosis");
    CHECK(std::string(names[6]) == "dominant_frequency_hz");
}
