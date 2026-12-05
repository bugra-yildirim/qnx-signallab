// Filter design parity against SciPy (python/tools/make_filter_fixtures.py).
// Fixture directory: $SIGNALLAB_FIXTURE_DIR, else the source tree's tests/fixtures.
#include "signallab/dsp/filters.hpp"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace dsp = signallab::dsp;
using nlohmann::json;

namespace {

json load_fixture() {
    const char* env = std::getenv("SIGNALLAB_FIXTURE_DIR");
    const std::string dir = (env && *env) ? env : SIGNALLAB_DEFAULT_FIXTURE_DIR;
    std::ifstream in(dir + "/filter_cases.json");
    REQUIRE_MESSAGE(in.good(), "fixture not found in " << dir);
    return json::parse(in);
}

double max_abs_diff(const std::vector<double>& a, const std::vector<double>& b) {
    double m = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) m = std::max(m, std::fabs(a[i] - b[i]));
    return m;
}

double max_abs(const std::vector<double>& a) {
    double m = 0.0;
    for (double v : a) m = std::max(m, std::fabs(v));
    return m;
}

}  // namespace

TEST_CASE("Butterworth matches scipy.signal.butter + sosfilt") {
    const json doc = load_fixture();
    for (const auto& c : doc.at("butterworth")) {
        const std::string name = c.at("name");
        INFO("case " << name);
        const auto kind = dsp::band_kind_from_string(c.at("kind"));
        const double fs = c.at("fs");
        const auto sos = dsp::butterworth(kind, c.at("order"), c.at("f_low"), c.at("f_high"), fs);

        // Frequency response
        const auto freqs = c.at("freqs").get<std::vector<double>>();
        const auto mag = c.at("mag").get<std::vector<double>>();
        double worst_mag = 0.0;
        for (std::size_t i = 0; i < freqs.size(); ++i) {
            const double m = std::abs(dsp::sos_response(sos, freqs[i], fs));
            worst_mag = std::max(worst_mag, std::fabs(m - mag[i]));
        }
        CHECK(worst_mag < 1e-9);

        // Time-domain output, processed in uneven blocks to exercise state handling
        const auto x = c.at("x").get<std::vector<double>>();
        const auto y_ref = c.at("y").get<std::vector<double>>();
        dsp::SosFilter f;
        f.design(sos);
        std::vector<double> y(x.size());
        std::size_t pos = 0, block = 97;
        while (pos < x.size()) {
            const std::size_t n = std::min(block, x.size() - pos);
            f.process(x.data() + pos, y.data() + pos, n);
            pos += n;
            block = block == 97 ? 256 : 97;
        }
        const double err = max_abs_diff(y, y_ref);
        MESSAGE(name << ": max |H| err=" << worst_mag << ", max output err=" << err);
        CHECK(err <= 1e-9 * std::max(1.0, max_abs(y_ref)));
    }
}

TEST_CASE("Window FIR matches scipy.signal.firwin + lfilter") {
    const json doc = load_fixture();
    for (const auto& c : doc.at("fir")) {
        const std::string name = c.at("name");
        INFO("case " << name);
        const auto kind = dsp::band_kind_from_string(c.at("kind"));
        const double fs = c.at("fs");
        const auto h = dsp::fir_window_design(kind, c.at("taps"), c.at("f_low"), c.at("f_high"), fs);
        const auto h_ref = c.at("h").get<std::vector<double>>();
        REQUIRE(h.size() == h_ref.size());
        CHECK(max_abs_diff(h, h_ref) < 1e-12);

        const auto x = c.at("x").get<std::vector<double>>();
        const auto y_ref = c.at("y").get<std::vector<double>>();
        dsp::FirFilter f;
        f.design(h, 512);
        std::vector<double> y(x.size());
        for (std::size_t pos = 0; pos < x.size(); pos += 512) {
            const std::size_t n = std::min<std::size_t>(512, x.size() - pos);
            f.process(x.data() + pos, y.data() + pos, n);
        }
        const double err = max_abs_diff(y, y_ref);
        MESSAGE(name << ": max taps err=" << max_abs_diff(h, h_ref) << ", max output err=" << err);
        CHECK(err <= 1e-12 * std::max(1.0, max_abs(y_ref)));
    }
}
