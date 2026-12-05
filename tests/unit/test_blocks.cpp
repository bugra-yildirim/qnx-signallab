// Built-in blocks: analytic and streaming-continuity tests.
#include "signallab/blocks/builtin.hpp"
#include "signallab/dsp/filters.hpp"
#include "signallab/engine/engine.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace signallab;
using nlohmann::json;

namespace {

// Note: nlohmann turns a one-element brace list {x} into x itself, not [x]; wrap it.
json pipeline(json blocks) {
    if (blocks.is_object()) blocks = json::array({blocks});
    return {{"format", engine::kPipelineFormat}, {"blocks", blocks}};
}

json gen(double fs, long long frame, std::vector<double> freqs, std::vector<double> amps, double noise,
         double duration = 0, json extra = json::object()) {
    json p = {{"fs", fs}, {"frame_size", frame}, {"tone_freqs_hz", freqs}, {"tone_amps", amps},
              {"noise_std", noise}, {"duration_s", duration}, {"seed", 3}};
    for (auto it = extra.begin(); it != extra.end(); ++it) p[it.key()] = it.value();
    return {{"id", "src"}, {"type", "source.generator"}, {"params", p}};
}

json block(const std::string& id, const std::string& type, json params, const std::string& in) {
    return {{"id", id}, {"type", type}, {"params", params}, {"inputs", {{"in", in}}}};
}

// Runs `steps` steps and concatenates the frames of `ref`.
std::vector<double> collect(engine::Engine& e, const std::string& ref, int steps) {
    std::vector<double> out;
    for (int i = 0; i < steps; ++i) {
        REQUIRE(e.step());
        const auto* b = e.find_output(ref);
        out.insert(out.end(), b->data.begin(), b->data.end());
    }
    return out;
}

// Scratch files: $SIGNALLAB_TMP_DIR (set on QNX), else the build tree.
std::string temp_path(const char* name) {
    const char* env = std::getenv("SIGNALLAB_TMP_DIR");
    return std::string((env && *env) ? env : SIGNALLAB_TEST_TMP_DIR) + "/" + name;
}

}  // namespace

TEST_CASE("generator is deterministic and independent of frame size") {
    const auto& r = blocks::builtin_registry();
    const json extra = {{"impulse_rate_hz", 37.0}, {"impulse_amp", 0.5}};
    engine::Engine a(r), b(r);
    a.load(pipeline({gen(2000, 256, {50, 120}, {1, 0.3}, 0.2, 0, extra)}));
    b.load(pipeline({gen(2000, 1024, {50, 120}, {1, 0.3}, 0.2, 0, extra)}));
    const auto xa = collect(a, "src.out", 8);
    const auto xb = collect(b, "src.out", 2);
    REQUIRE(xa.size() == xb.size());
    for (std::size_t i = 0; i < xa.size(); ++i) REQUIRE(xa[i] == xb[i]);  // bit-identical
}

TEST_CASE("streaming Butterworth equals filtering the whole signal at once") {
    const auto& r = blocks::builtin_registry();
    engine::Engine e(r);
    const json bp = {{"kind", "bandpass"}, {"order", 4}, {"cutoff_hz", 20}, {"cutoff_high_hz", 400}};
    e.load(pipeline({gen(3200, 512, {41.7, 1200}, {1, 0.5}, 0.1),
                     block("bp", "filter.butterworth", bp, "src.out")}));
    const auto y = collect(e, "bp.out", 6);
    e.reset();
    const auto x = collect(e, "src.out", 6);

    dsp::SosFilter whole;
    whole.design(dsp::butterworth(dsp::BandKind::Bandpass, 4, 20, 400, 3200));
    std::vector<double> y_ref(x.size());
    whole.process(x.data(), y_ref.data(), x.size());
    for (std::size_t i = 0; i < y.size(); ++i) REQUIRE(y[i] == doctest::Approx(y_ref[i]).epsilon(1e-12));
}

TEST_CASE("low-pass Butterworth passes a low tone and removes a high one") {
    const auto& r = blocks::builtin_registry();
    engine::Engine e(r);
    e.load(pipeline({gen(3200, 3200, {40, 1200}, {1, 1}, 0),
                     block("lp", "filter.butterworth", {{"kind", "lowpass"}, {"order", 6}, {"cutoff_hz", 200}}, "src.out"),
                     block("spec", "analysis.spectrum", {{"window", "hann"}}, "lp.out")}));
    for (int i = 0; i < 3; ++i) REQUIRE(e.step());  // let the transient settle
    const auto& a = e.find_output("spec.out")->data;  // 1 Hz bins
    CHECK(a[40] == doctest::Approx(1.0).epsilon(0.01));
    CHECK(a[1200] < 1e-5);
}

TEST_CASE("streaming FIR equals filtering the whole signal at once") {
    const auto& r = blocks::builtin_registry();
    engine::Engine e(r);
    const json fir = {{"design", "window"}, {"kind", "lowpass"}, {"taps", 101}, {"cutoff_hz", 300}};
    e.load(pipeline({gen(3200, 64, {41.7, 900}, {1, 0.5}, 0.1), block("f", "filter.fir", fir, "src.out")}));
    const auto y = collect(e, "f.out", 10);  // 64-sample blocks, shorter than the 101 taps
    e.reset();
    const auto x = collect(e, "src.out", 10);
    const auto h = dsp::fir_window_design(dsp::BandKind::Lowpass, 101, 300, 0, 3200);
    for (std::size_t n = 0; n < x.size(); ++n) {
        double acc = 0;
        for (std::size_t k = 0; k < h.size() && k <= n; ++k) acc += h[k] * x[n - k];
        REQUIRE(y[n] == doctest::Approx(acc).epsilon(1e-12));
    }
}

TEST_CASE("spectrum, band power and time features of a bin-centred sine") {
    const auto& r = blocks::builtin_registry();
    engine::Engine e(r);
    e.load(pipeline({gen(1024, 1024, {100}, {2.0}, 0),
                     block("spec", "analysis.spectrum", {{"window", "hann"}}, "src.out"),
                     block("bands", "features.band", {{"bands_hz", {90, 110, 300, 400}}}, "spec.out"),
                     block("stats", "features.time", json::object(), "src.out")}));
    REQUIRE(e.step());
    const auto* spec = e.find_output("spec.out");
    CHECK(spec->shape.rate == doctest::Approx(1.0));
    CHECK(spec->data[100] == doctest::Approx(2.0).epsilon(1e-12));

    const auto* bands = e.find_output("bands.out");
    CHECK(bands->shape.names[0] == "band_90_110");
    CHECK(bands->data[0] == doctest::Approx(2.0).epsilon(1e-12));  // mean square of 2*sin = 2
    CHECK(bands->data[1] < 1e-20);

    const auto* st = e.find_output("stats.out");
    CHECK(st->shape.names == std::vector<std::string>{"rms", "peak", "crest", "kurtosis", "std"});
    CHECK(st->data[0] == doctest::Approx(std::sqrt(2.0)).epsilon(1e-12));
    CHECK(st->data[3] == doctest::Approx(-1.5).epsilon(1e-9));
}

TEST_CASE("threshold alarm: debounce and hysteresis") {
    // Ramp the amplitude through the threshold using a recording.
    const std::string path = temp_path("ramp.csv");
    {
        std::ofstream f(path);
        f << "# fs=64\nvalue\n";
        const double levels[] = {0.5, 0.5, 1.5, 1.5, 1.5, 0.95, 0.95, 0.5, 0.5, 0.5};
        for (double lv : levels) for (int i = 0; i < 64; ++i) f << lv << "\n";
    }
    const auto& r = blocks::builtin_registry();
    engine::Engine e(r);
    e.load(pipeline({{{"id", "src"}, {"type", "source.recording"},
                      {"params", {{"path", path}, {"column", "value"}, {"frame_size", 64}}}},
                     block("stats", "features.time", json::object(), "src.out"),
                     block("al", "detect.threshold",
                           {{"feature", "peak"}, {"threshold", 1.0}, {"hysteresis", 0.1}, {"on_frames", 2}, {"off_frames", 2}},
                           "stats.out")}));
    std::vector<int> states;
    while (e.step()) states.push_back(e.find_output("al.alarm")->active ? 1 : 0);
    // Raised after 2 frames above 1.0; 0.95 is inside the hysteresis band, so it stays raised;
    // cleared after 2 frames below 0.9.
    CHECK(states == std::vector<int>{0, 0, 0, 1, 1, 1, 1, 1, 0, 0});
}

TEST_CASE("recording source: header, fs comment and clear errors") {
    const std::string ok = temp_path("rec_ok.csv");
    std::ofstream(ok) << "# recorded on a test bench, fs=1000\ntime,accel\n0,1.5\n0.001,-2\n0.002,3\n0.003,4\n";
    const auto& r = blocks::builtin_registry();
    engine::Engine e(r);
    e.load(pipeline({{{"id", "src"}, {"type", "source.recording"},
                      {"params", {{"path", ok}, {"column", "accel"}, {"frame_size", 16}, {"loop", true}}}}}));
    REQUIRE(e.step());
    const auto* b = e.find_output("src.out");
    CHECK(b->shape.rate == 1000.0);
    CHECK(b->data[0] == 1.5);
    CHECK(b->data[1] == -2.0);
    CHECK(b->data[4] == 1.5);  // looped

    const std::string bad = temp_path("rec_bad.csv");
    std::ofstream(bad) << "# fs=100\nx\n1\n2\nabc\n";
    engine::Engine e2(r);
    CHECK_THROWS_WITH_AS(e2.load(pipeline({{{"id", "src"}, {"type", "source.recording"},
                                            {"params", {{"path", bad}, {"column", "x"}, {"frame_size", 16}}}}})),
                         doctest::Contains("line 5: 'abc' is not a finite number"), sdk::ConfigError);

    const std::string nofs = temp_path("rec_nofs.csv");
    std::ofstream(nofs) << "1\n2\n3\n";
    CHECK_THROWS_WITH_AS(e2.load(pipeline({{{"id", "src"}, {"type", "source.recording"},
                                            {"params", {{"path", nofs}, {"frame_size", 16}}}}})),
                         doctest::Contains("sample rate unknown"), sdk::ConfigError);

    // a decimal comma with ',' as the column separator is refused with a hint, never misread
    const std::string comma = temp_path("rec_decimal_comma.csv");
    std::ofstream(comma) << "# fs=100\naccel\n0,5\n1,25\n";
    CHECK_THROWS_WITH_AS(e2.load(pipeline({{{"id", "src"}, {"type", "source.recording"},
                                            {"params", {{"path", comma}, {"column", "accel"}, {"frame_size", 16}}}}})),
                         doctest::Contains("decimal separator"), sdk::ConfigError);
    // ';' or tab between columns: a decimal comma is read as one
    for (const char* sep : {";", "\t"}) {
        const std::string semi = temp_path(sep[0] == ';' ? "rec_sep_semicolon.csv" : "rec_sep_tab.csv");
        std::ofstream f(semi);
        f << "# fs=100\ntime" << sep << "accel\n";
        for (int i = 0; i < 16; ++i) f << i << sep << i << ",5\n";
        f.close();
        engine::Engine e3(r);
        e3.load(pipeline({{{"id", "src"}, {"type", "source.recording"},
                           {"params", {{"path", semi}, {"column", "accel"}, {"frame_size", 16}}}}}));
        REQUIRE(e3.step());
        CHECK(e3.find_output("src.out")->data[3] == 3.5);
    }
}

TEST_CASE("recorder writes a header and one row per step") {
    const std::string out = temp_path("features.csv");
    {
        const auto& r = blocks::builtin_registry();
        engine::Engine e(r);
        e.load(pipeline({gen(1024, 256, {32}, {1}, 0, 0.5),
                         block("stats", "features.time", json::object(), "src.out"),
                         block("rec", "output.recorder", {{"path", out}}, "stats.out")}));
        while (e.step()) {
        }
    }
    std::ifstream f(out);
    std::string header, line;
    std::getline(f, header);
    CHECK(header == "step,rms,peak,crest,kurtosis,std");
    int rows = 0;
    while (std::getline(f, line)) ++rows;
    CHECK(rows == 2);
}

TEST_CASE("extended time features, spectral shape and ISO velocity of a known sine") {
    // acceleration 2 g at 100 Hz, bin-centred (fs 1024, N 1024)
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline({gen(1024, 1024, {100}, {2.0}, 0),
                     block("spec", "analysis.spectrum", {{"window", "hann"}}, "src.out"),
                     block("tx", "features.time", {{"set", "extended"}}, "src.out"),
                     block("shape", "features.spectral", json::object(), "spec.out"),
                     block("vel", "features.velocity", {{"band_low_hz", 10}, {"band_high_hz", 400}}, "spec.out")}));
    REQUIRE(e.step());
    const auto* tx = e.find_output("tx.out");
    REQUIRE(tx->shape.names.size() == 10);
    CHECK(tx->shape.names[5] == "skewness");
    CHECK(std::fabs(tx->data[5]) < 1e-9);                                       // a sine is symmetric
    CHECK(tx->data[6] == doctest::Approx(4.0).epsilon(1e-9));                   // peak-to-peak
    // sampled sine: mean|x| differs from 2/pi by ~5e-5
    CHECK(tx->data[7] == doctest::Approx(3.14159265358979 / (2 * std::sqrt(2.0))).epsilon(1e-4));  // rms / mean|x|
    CHECK(tx->data[8] == doctest::Approx(3.14159265358979 / 2).epsilon(1e-4));  // peak / mean|x|
    const auto* sh = e.find_output("shape.out");
    CHECK(sh->data[0] == doctest::Approx(100.0).epsilon(1e-9));  // centroid of a symmetric line
    CHECK(sh->data[2] < 0.2);                                     // one line: low entropy
    const auto* v = e.find_output("vel.out");
    const double expect = 2.0 * 9.80665 / (2 * 3.14159265358979 * 100) * 1000 / std::sqrt(2.0);  // mm/s RMS
    // the Hann window spreads the line over bins 99-101, integrated with 1/f each: 5e-5
    CHECK(v->data[0] == doctest::Approx(expect).epsilon(1e-4));
    CHECK(v->data[1] == 3.0);                                     // 22 mm/s: zone D
    CHECK(e.find_output("vel.zone_d")->active);
}

TEST_CASE("features.formula: values, precedence, names and errors") {
    const auto& r = blocks::builtin_registry();
    auto one = [&](const std::string& expr, double x = 5.0) {
        engine::Engine e(r);
        e.load(pipeline({gen(1000, 64, {50}, {1}, 0), {{"id", "k"}, {"type", "source.constant"}, {"params", {{"value", x}}}},
                         block("f", "features.formula", {{"expression", expr}}, "k.out")}));
        REQUIRE(e.step());
        return std::make_pair(e.find_output("f.value")->data[0], e.find_output("f.alarm")->active);
    };
    CHECK(one("x * 2 + 1").first == 11);
    CHECK(one("2 + 3 * 4 ^ 2 / 8").first == 8);
    CHECK(one("-x ^ 2").first == -25);    // ^ binds tighter than the sign
    CHECK(one("2 ^ 3 ^ 2").first == 512);  // and to the right
    CHECK(one("2 ^ -1").first == 0.5);
    CHECK(one("10 % 4").first == 2);
    CHECK(one("(1 + 2) * x").first == 15);
    CHECK(one("1 < 2 and 3 >= 3").first == 1);
    CHECK(one("x > 4 && x <= 5 || 0").first == 1);
    CHECK(one("not (x > 4)").first == 0);
    CHECK(one("!0").first == 1);
    CHECK(one("x == 5").first == 1);
    CHECK(one("x != 5").first == 0);
    CHECK(one("min(x, 3, 7)").first == 3);
    CHECK(one("max(1, x)").first == 5);
    CHECK(one("clamp(x, 0, 2)").first == 2);
    CHECK(one("abs(-x) + sign(-x)").first == 4);
    CHECK(one("round(2.5) + floor(-0.5) + ceil(0.2)").first == 3);
    CHECK(one("sqrt(16) + log10(100) + log(exp(1)) + pow(2, 3)").first == doctest::Approx(15));
    CHECK(one("sin(pi / 2) + cos(0) + tan(0)").first == doctest::Approx(2));
    CHECK(one("if(x > 3, 10, 20)").first == 10);
    CHECK(one("if(x > 9, 10, 20)").first == 20);
    CHECK(one("x0 + value").first == 10);  // positional name, and a scalar is also 'value'
    CHECK(one("1.5e1").first == 15);
    // the alarm output: active while the value is not 0 (NaN is not active)
    CHECK(one("x > 4").second);
    CHECK_FALSE(one("x > 6").second);
    CHECK_FALSE(one("sqrt(-1)").second);
    CHECK(std::isnan(one("min(sqrt(-1), 1)").first));  // a missing value is not skipped

    // features: by name, and x is the first one
    {
        engine::Engine e(r);
        e.load(pipeline({gen(1000, 256, {50}, {2}, 0), block("tf", "features.time", json::object(), "src.out"),
                         block("f", "features.formula", {{"expression", "rms * 2 + peak - x"}}, "tf.out")}));
        REQUIRE(e.step());
        const auto* tf = e.find_output("tf.out");
        CHECK(e.find_output("f.value")->data[0] == doctest::Approx(tf->data[0] * 2 + tf->data[1] - tf->data[0]));
    }
    // an event: x is 1 while it is active
    {
        engine::Engine e(r);
        e.load(pipeline({gen(1000, 256, {50}, {2}, 0), block("tf", "features.time", json::object(), "src.out"),
                         block("thr", "detect.threshold", {{"feature", "rms"}, {"threshold", 0.5}}, "tf.out"),
                         block("f", "features.formula", {{"expression", "x * 7"}}, "thr.alarm")}));
        REQUIRE(e.step());
        CHECK(e.find_output("thr.alarm")->active);
        CHECK(e.find_output("f.value")->data[0] == 7);
    }
    // mistakes are reported at load, with where and why
    auto bad = [&](const std::string& expr, const char* why) {
        CAPTURE(expr);
        engine::Engine e(r);
        CHECK_THROWS_WITH_AS(e.load(pipeline({gen(1000, 256, {50}, {2}, 0), block("tf", "features.time", json::object(), "src.out"),
                                              block("f", "features.formula", {{"expression", expr}}, "tf.out")})),
                             doctest::Contains(why), sdk::ConfigError);
    };
    bad("", "empty");
    bad("rms +", "missing at the end");
    bad("rms * (2 + 1", "')' is missing");
    bad("foo(1)", "unknown function 'foo'");
    bad("max()", "max() takes at least 1 argument");
    bad("if(rms, 1)", "if() takes 3 arguments");
    bad("2rms", "write 2 * x");
    bad("rms = 1", "use '=='");
    bad("1 < rms < 3", "cannot be chained");
    bad("rms $ 2", "unexpected '$'");
    bad("Rms", "unknown name 'Rms' at column 1; the input has: rms, peak");
    bad("x9", "the input has 5 values");
    bad("rms and", "missing at the end");
    bad("[rms", "']' is missing");
    bad("[ ]", "a name is missing");
    bad("[Rms]", "unknown name 'Rms' at column 2");
    // [names] with spaces: a table's columns
    {
        const std::string csv = temp_path("formula_table.csv");
        std::ofstream(csv) << "Flow Rate;Pressure\n2.5;4\n3.5;6\n";
        engine::Engine e(r);
        e.load(pipeline({{{"id", "src"}, {"type", "source.table"}, {"params", {{"path", csv}}}},
                         block("f", "features.formula", {{"expression", "[ Flow Rate ] * 2 + Pressure - [Pressure]"}}, "src.out")}));
        REQUIRE(e.step());
        CHECK(e.find_output("f.value")->data[0] == 5);
        REQUIRE(e.step());
        CHECK(e.find_output("f.value")->data[0] == 7);
    }
}
