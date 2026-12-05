// SDK and engine: parameter validation, wiring errors, extensibility, fitting.
#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace signallab;
using nlohmann::json;
using sdk::Block;
using sdk::BlockInfo;
using sdk::Buffer;
using sdk::ConfigError;
using sdk::PortType;
using sdk::Shape;

namespace {

// A user-defined block, registered next to the built-ins: proves that adding a block
// needs nothing but a class and one registration call.
class Gain : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "test.gain";
        i.category = "Filter";
        i.title = "Gain";
        i.inputs = {{"in", PortType::Frame, ""}};
        i.outputs = {{"out", PortType::Frame, ""}};
        i.params = {sdk::number("k", "Gain", 2.0, -100, 100)};
        return i;
    }
    void configure(const json& p) override { k_ = p["k"]; }
    std::vector<Shape> prepare(const std::vector<Shape>& in) override { return {in[0]}; }
    void process(const Buffer* const* in, Buffer* const* out) override {
        for (std::size_t i = 0; i < in[0]->data.size(); ++i) out[0]->data[i] = k_ * in[0]->data[i];
    }

private:
    double k_ = 1;
};

// Fittable block: learns the mean RMS of its input frames, outputs rms - learned mean.
class MeanCentre : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "test.mean_centre";
        i.category = "Detect";
        i.title = "Mean centre";
        i.inputs = {{"in", PortType::Frame, ""}};
        i.outputs = {{"out", PortType::Scalar, ""}};
        i.fittable = true;
        return i;
    }
    void configure(const json& p) override {
        mean_ = p.contains("learned") && !p["learned"].is_null() ? p["learned"]["mean"].get<double>() : 0.0;
    }
    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        Shape s;
        s.type = PortType::Scalar;
        s.size = 1;
        return {s};
    }
    static double rms(const Buffer& b) {
        double s = 0;
        for (double v : b.data) s += v * v;
        return std::sqrt(s / static_cast<double>(b.data.size()));
    }
    void process(const Buffer* const* in, Buffer* const* out) override { out[0]->data[0] = rms(*in[0]) - mean_; }
    void fit_begin() override { sum_ = 0; n_ = 0; }
    void fit_accumulate(const Buffer* const* in) override { sum_ += rms(*in[0]); ++n_; }
    json fit_end() override { return {{"mean", n_ ? sum_ / n_ : 0.0}}; }

private:
    double mean_ = 0, sum_ = 0;
    int n_ = 0;
};

// Passes its input through, but every third step one sample is NaN: a sensor or model that
// delivers garbage now and then.
class Glitch : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "test.glitch";
        i.category = "Filter";
        i.title = "Glitch";
        i.inputs = {{"in", PortType::Frame, ""}};
        i.outputs = {{"out", PortType::Frame, ""}};
        i.stateful = true;
        return i;
    }
    void configure(const json&) override {}
    std::vector<Shape> prepare(const std::vector<Shape>& in) override { return {in[0]}; }
    void reset() override { n_ = 0; }
    void process(const Buffer* const* in, Buffer* const* out) override {
        std::copy(in[0]->data.begin(), in[0]->data.end(), out[0]->data.begin());
        if (++n_ % 3 == 0) out[0]->data[5] = std::nan("");
    }

private:
    int n_ = 0;
};

sdk::Registry make_registry() {
    sdk::Registry r;
    blocks::register_builtin_blocks(r);
    r.add(Gain::info(), &sdk::create<Gain>);
    r.add(MeanCentre::info(), &sdk::create<MeanCentre>);
    r.add(Glitch::info(), &sdk::create<Glitch>);
    return r;
}

json generator(double duration_s = 1.0) {
    return {{"id", "src"},
            {"type", "source.generator"},
            {"params", {{"fs", 1024}, {"frame_size", 256}, {"tone_freqs_hz", {32.0}}, {"tone_amps", {1.0}},
                        {"noise_std", 0.0}, {"duration_s", duration_s}}}};
}

// Note: nlohmann turns a one-element brace list {x} into x itself, not [x]; wrap it.
json pipeline(json blocks) {
    if (blocks.is_object()) blocks = json::array({blocks});
    return {{"format", engine::kPipelineFormat}, {"blocks", blocks}};
}

std::string load_error(const sdk::Registry& r, const json& p) {
    engine::Engine e(r);
    try {
        e.load(p);
    } catch (const ConfigError& ex) {
        return ex.what();
    }
    return "";
}

}  // namespace

TEST_CASE("parameters: defaults, ranges, types and unknown keys") {
    const auto& specs = blocks::builtin_registry().info("filter.butterworth").params;
    auto p = sdk::resolve_params("bp", specs, json::object());
    CHECK(p["order"] == 4);
    CHECK(p["kind"] == "bandpass");

    CHECK_THROWS_WITH_AS(sdk::resolve_params("bp", specs, {{"order", 9}}),
                         doctest::Contains("'order': out of range"), ConfigError);
    CHECK_THROWS_WITH_AS(sdk::resolve_params("bp", specs, {{"order", 2.5}}),
                         doctest::Contains("must be an integer"), ConfigError);
    CHECK_THROWS_WITH_AS(sdk::resolve_params("bp", specs, {{"kind", "notch"}}),
                         doctest::Contains("must be one of"), ConfigError);
    CHECK_THROWS_WITH_AS(sdk::resolve_params("bp", specs, {{"gain", 1}}),
                         doctest::Contains("unknown parameter"), ConfigError);

    const auto& rec = blocks::builtin_registry().info("source.recording").params;
    CHECK_THROWS_WITH_AS(sdk::resolve_params("r", rec, json::object()), doctest::Contains("'path': is required"),
                         ConfigError);
}

TEST_CASE("engine reports wiring mistakes clearly") {
    const auto r = make_registry();
    CHECK(load_error(r, json{{"blocks", json::array()}}).find("format") != std::string::npos);
    CHECK(load_error(r, pipeline({generator(), {{"id", "x"}, {"type", "nope.block"}}}))
              .find("unknown block type 'nope.block'") != std::string::npos);
    CHECK(load_error(r, pipeline({generator(), generator()})).find("used twice") != std::string::npos);
    CHECK(load_error(r, pipeline({generator(), {{"id", "f"}, {"type", "filter.fir"}}}))
              .find("input 'in' is not connected") != std::string::npos);
    CHECK(load_error(r, pipeline({{{"id", "f"}, {"type", "filter.fir"}, {"inputs", {{"in", "src.out"}}}}, generator()}))
              .find("not an earlier block") != std::string::npos);
    CHECK(load_error(r, pipeline({generator(),
                                  {{"id", "s"}, {"type", "analysis.spectrum"}, {"inputs", {{"in", "src.out"}}}},
                                  {{"id", "f"}, {"type", "filter.fir"}, {"inputs", {{"in", "s.out"}}}}}))
              .find("expects frame but 's.out' is spectrum") != std::string::npos);
    CHECK(load_error(r, pipeline({generator(), {{"id", "f"}, {"type", "filter.fir"}, {"inputs", {{"in", "src.nope"}}}}}))
              .find("has no output 'nope'") != std::string::npos);
    // Design-time errors that depend on the input (cut-off above Nyquist) name the block.
    CHECK(load_error(r, pipeline({generator(),
                                  {{"id", "lp"}, {"type", "filter.butterworth"},
                                   {"params", {{"kind", "lowpass"}, {"cutoff_hz", 600}}},
                                   {"inputs", {{"in", "src.out"}}}}}))
              .find("block 'lp'") != std::string::npos);
}

TEST_CASE("a custom block plugs into the engine") {
    const auto r = make_registry();
    engine::Engine e(r);
    e.load(pipeline({generator(), {{"id", "g"}, {"type", "test.gain"}, {"params", {{"k", 3.0}}},
                                   {"inputs", {{"in", "src.out"}}}}}));
    REQUIRE(e.step());
    const auto* src = e.find_output("src.out");
    const auto* g = e.find_output("g.out");
    REQUIRE(src);
    REQUIRE(g);
    for (std::size_t i = 0; i < src->data.size(); ++i) CHECK(g->data[i] == doctest::Approx(3.0 * src->data[i]));
}

TEST_CASE("sources end the run; reset starts over") {
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline({generator(1.0)}));  // 1024 samples = 4 frames of 256
    int n = 0;
    while (e.step()) ++n;
    CHECK(n == 4);
    CHECK_FALSE(e.step());
    e.reset();
    CHECK(e.step());
}

TEST_CASE("fit feeds fittable blocks and returns what they learned") {
    const auto r = make_registry();
    json p = pipeline({generator(1.0), {{"id", "mc"}, {"type", "test.mean_centre"}, {"inputs", {{"in", "src.out"}}}}});
    engine::Engine e(r);
    e.load(p);
    const json learned = e.fit(100);
    REQUIRE(learned.contains("mc"));
    const double mean = learned["mc"]["mean"];
    CHECK(mean == doctest::Approx(1.0 / std::sqrt(2.0)).epsilon(1e-9));  // unit sine, whole cycles

    p["blocks"][1]["params"] = {{"learned", learned["mc"]}};
    e.load(p);
    REQUIRE(e.step());
    CHECK(std::fabs(e.find_output("mc.out")->data[0]) < 1e-9);
}

TEST_CASE("catalogue lists every built-in block with its parameters") {
    const json c = blocks::builtin_registry().catalog_json();
    CHECK(c["format"] == "signallab.catalog/1");
    std::vector<std::string> ids;
    for (const auto& b : c["blocks"]) ids.push_back(b["id"]);
    for (const char* id : {"source.generator", "source.recording", "filter.butterworth", "filter.fir",
                           "analysis.spectrum", "features.time", "features.band", "detect.threshold",
                           "output.recorder", "source.constant", "analysis.envelope", "features.order",
                           "detect.mahalanobis", "prognosis.rul"}) {
        CHECK_MESSAGE(std::find(ids.begin(), ids.end(), id) != ids.end(), id);
    }
}

TEST_CASE("bad data: a non-finite output is not passed on, and is counted") {
    const auto r = make_registry();
    engine::Engine e(r);
    e.load(pipeline({generator(4.0), {{"id", "gl"}, {"type", "test.glitch"}, {"inputs", {{"in", "src.out"}}}},
                     {{"id", "t"}, {"type", "features.time"}, {"inputs", {{"in", "gl.out"}}}},
                     {{"id", "alarm"}, {"type", "detect.threshold"}, {"inputs", {{"in", "t.out"}}},
                      {"params", {{"feature", "rms"}, {"threshold", 0.5}}}}}));
    int good = 0, bad = 0;
    for (int k = 1; k <= 12; ++k) {
        REQUIRE(e.step());
        const auto* t = e.find_output("t.out");
        const auto* a = e.find_output("alarm.alarm");
        if (k % 3 == 0) {
            ++bad;
            CHECK(e.last_step_bad());
            CHECK(e.bad_data_block() == "gl");
            CHECK_FALSE(t->valid);   // the blocks behind it skipped the step
            CHECK_FALSE(a->valid);
        } else {
            ++good;
            CHECK_FALSE(e.last_step_bad());
            REQUIRE(t->valid);
            CHECK(std::isfinite(t->data[0]));
            CHECK(a->active);        // rms of a unit sine (0.707) is above 0.5
        }
    }
    CHECK(e.bad_data_steps() == static_cast<std::uint64_t>(bad));
    CHECK(good == 8);
}

TEST_CASE("live tuning: tunable parameters change between steps, the others are refused") {
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline({generator(4.0), {{"id", "t"}, {"type", "features.time"}, {"inputs", {{"in", "src.out"}}}},
                     {{"id", "alarm"}, {"type", "detect.threshold"}, {"inputs", {{"in", "t.out"}}},
                      {"params", {{"feature", "rms"}, {"threshold", 0.5}}}}}));
    REQUIRE(e.step());
    CHECK(e.find_output("alarm.alarm")->active);  // rms 0.707 > 0.5
    CHECK(e.set_param("alarm", "threshold", 2.0).empty());
    REQUIRE(e.step());
    CHECK_FALSE(e.find_output("alarm.alarm")->active);
    CHECK(e.resolved_pipeline()["blocks"][2]["params"]["threshold"] == 2.0);
    CHECK(e.set_param("alarm", "feature", "peak").find("cannot change while running") != std::string::npos);
    CHECK(e.set_param("alarm", "threshold", "high").find("threshold") != std::string::npos);  // type checked
    CHECK(e.set_param("nope", "threshold", 1.0).find("no block") != std::string::npos);
    CHECK(e.set_param("alarm", "nope", 1.0).find("no parameter") != std::string::npos);
}
