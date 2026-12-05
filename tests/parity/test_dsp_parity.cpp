// Stage-by-stage parity against golden vectors produced by the independent Python
// reference (python/tools/make_fixtures.py). Runs unchanged on Windows and QNX.
//
// Fixture directory: $SIGNALLAB_FIXTURE_DIR, else the source tree's tests/fixtures.
#include "signallab/dsp.hpp"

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

std::string fixture_path(const char* file) {
    const char* env = std::getenv("SIGNALLAB_FIXTURE_DIR");
    const std::string dir = (env && *env) ? env : SIGNALLAB_DEFAULT_FIXTURE_DIR;
    return dir + "/" + file;
}

struct StageError {
    double max_abs = 0.0;
    std::size_t first_violation = static_cast<std::size_t>(-1);
};

// |a - r| <= atol + rtol * |r|, with atol scaled by the reference magnitude.
StageError compare(const std::vector<double>& actual, const std::vector<double>& ref, double rtol,
                   double atol_rel) {
    StageError e;
    double scale = 0.0;
    for (double r : ref) scale = std::max(scale, std::fabs(r));
    const double atol = atol_rel * std::max(scale, 1.0);
    for (std::size_t i = 0; i < ref.size(); ++i) {
        const double d = std::fabs(actual[i] - ref[i]);
        e.max_abs = std::max(e.max_abs, d);
        if (!(d <= atol + rtol * std::fabs(ref[i])) && e.first_violation == static_cast<std::size_t>(-1)) {
            e.first_violation = i;
        }
    }
    return e;
}

void check_stage(const std::string& case_name, const std::string& stage, const std::vector<double>& actual,
                 const std::vector<double>& ref, double rtol, double atol_rel) {
    INFO("case=" << case_name << " stage=" << stage);
    REQUIRE(actual.size() == ref.size());
    for (double a : actual) REQUIRE(std::isfinite(a));
    const auto e = compare(actual, ref, rtol, atol_rel);
    MESSAGE(case_name << " / " << stage << ": max_abs_err=" << e.max_abs);
    CHECK_MESSAGE(e.first_violation == static_cast<std::size_t>(-1),
                  "first violation at index " << e.first_violation);
}

}  // namespace

TEST_CASE("DSP stages match the Python reference") {
    std::ifstream in(fixture_path("dsp_cases.json"));
    REQUIRE_MESSAGE(in.good(), "fixture not found: " << fixture_path("dsp_cases.json"));
    const json doc = json::parse(in);
    REQUIRE(doc.at("contract_version").get<int>() == dsp::kContractVersion);

    const auto& cases = doc.at("cases");
    REQUIRE(!cases.empty());
    for (const auto& c : cases) {
        const std::string name = c.at("name").get<std::string>();
        const auto x = c.at("x").get<std::vector<double>>();
        const auto b = c.at("fir").get<std::vector<double>>();
        const double fs = c.at("fs").get<double>();
        const auto& exp = c.at("expected");

        const auto r = dsp::process_frame(x, b, fs);

        std::vector<double> re(r.fft.size()), im(r.fft.size());
        for (std::size_t k = 0; k < r.fft.size(); ++k) {
            re[k] = r.fft[k].real();
            im[k] = r.fft[k].imag();
        }
        const std::vector<double> feats(r.features.begin(), r.features.end());

        check_stage(name, "fir", r.fir, exp.at("fir").get<std::vector<double>>(), 1e-12, 1e-13);
        check_stage(name, "windowed", r.windowed, exp.at("windowed").get<std::vector<double>>(),
                    1e-12, 1e-13);
        check_stage(name, "fft_re", re, exp.at("fft_re").get<std::vector<double>>(), 1e-10, 1e-12);
        check_stage(name, "fft_im", im, exp.at("fft_im").get<std::vector<double>>(), 1e-10, 1e-12);
        check_stage(name, "amplitude", r.amplitude, exp.at("amplitude").get<std::vector<double>>(),
                    1e-10, 1e-12);
        check_stage(name, "features", feats, exp.at("features").get<std::vector<double>>(), 1e-9,
                    1e-12);
    }
}
