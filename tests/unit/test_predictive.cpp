// v1.0 predictive-maintenance blocks, safety (pins, safe state, board watchdog, sensor
// stall) and the small linear algebra they use. Expectations are analytic.
#include "signallab/blocks/builtin.hpp"
#include "signallab/dsp/linalg.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"
#include "signallab/plant/fan_model.hpp"
#include "signallab/plant/virtual_board.hpp"
#include "signallab/sdk/registry.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <string>
#include <vector>

using namespace signallab;
using nlohmann::json;

namespace {

json pipeline(json blocks) {
    if (blocks.is_object()) blocks = json::array({blocks});
    return {{"format", engine::kPipelineFormat}, {"blocks", blocks}};
}

json gen(double fs, long long frame, std::vector<double> freqs, std::vector<double> amps, double noise,
         json extra = json::object()) {
    json p = {{"fs", fs}, {"frame_size", frame}, {"tone_freqs_hz", freqs}, {"tone_amps", amps},
              {"noise_std", noise}, {"seed", 5}};
    for (auto it = extra.begin(); it != extra.end(); ++it) p[it.key()] = it.value();
    return {{"id", "src"}, {"type", "source.generator"}, {"params", p}};
}

json constant(const std::string& id, double v) {
    return {{"id", id}, {"type", "source.constant"}, {"params", {{"value", v}}}};
}

struct BackendScope {
    explicit BackendScope(std::shared_ptr<io::IoBackend> b) { io::set_backend(std::move(b)); }
    ~BackendScope() { io::set_backend(nullptr); }
};

// Test-only source: a health indicator that is flat (with a small deterministic ripple) and
// grows exponentially or linearly from `onset_s`. Ten steps per second.
class HealthRamp : public sdk::Block {
public:
    static sdk::BlockInfo info() {
        sdk::BlockInfo i;
        i.id = "test.ramp";
        i.category = "Source";
        i.title = "test ramp";
        i.outputs = {{"out", sdk::PortType::Scalar, "health"}};
        i.params = {sdk::text("model", "model", "exponential")};
        return i;
    }
    void configure(const json& p) override { exp_ = p["model"] == "exponential"; }
    std::vector<sdk::Shape> prepare(const std::vector<sdk::Shape>&) override {
        sdk::Shape s;
        s.type = sdk::PortType::Scalar;
        s.size = 1;
        s.step_hz = 10.0;
        return {s};
    }
    void reset() override { n_ = 0; }
    void process(const sdk::Buffer* const*, sdk::Buffer* const* out) override {
        const double t = static_cast<double>(n_++) / 10.0;
        double h = 0.1 + 0.001 * std::sin(1.3 * static_cast<double>(n_));
        if (onset_ >= 0 && t >= onset_) h += exp_ ? 0.01 * std::exp(0.05 * (t - onset_)) : 0.01 * (t - onset_);
        out[0]->data[0] = h;
    }
    static inline double onset_ = -1;

private:
    bool exp_ = true;
    long long n_ = 0;
};

}  // namespace

TEST_CASE("linear algebra: Cholesky, triangular solve, Mahalanobis distance, normal quantile") {
    // A = [[4, 2, 0.4], [2, 5, 1], [0.4, 1, 3]]
    std::vector<double> a = {4, 2, 0.4, 2, 5, 1, 0.4, 1, 3};
    const std::vector<double> orig = a;
    REQUIRE(dsp::cholesky(a, 3));
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            double s = 0;
            for (std::size_t k = 0; k < 3; ++k) s += a[i * 3 + k] * a[j * 3 + k];
            CHECK(s == doctest::Approx(orig[i * 3 + j]).epsilon(1e-14));
        }
    }
    CHECK(a[0 * 3 + 1] == 0.0);
    // d^T A^-1 d for d = A * [1, -1, 2] equals [1,-1,2] . d
    const double v[3] = {1, -1, 2};
    double d[3];
    for (int i = 0; i < 3; ++i) d[i] = orig[i * 3] * v[0] + orig[i * 3 + 1] * v[1] + orig[i * 3 + 2] * v[2];
    double work[3];
    const double expect = std::sqrt(v[0] * d[0] + v[1] * d[1] + v[2] * d[2]);
    CHECK(dsp::mahalanobis_distance(a, 3, d, work) == doctest::Approx(expect).epsilon(1e-13));

    std::vector<double> not_pd = {1, 2, 2, 1};
    CHECK_FALSE(dsp::cholesky(not_pd, 2));
    CHECK(dsp::normal_two_sided_z(0.95) == doctest::Approx(1.959963985).epsilon(1e-9));
    CHECK(dsp::normal_two_sided_z(0.90) == doctest::Approx(1.644853627).epsilon(1e-9));
}

TEST_CASE("engine propagates the step rate from frames to derived outputs") {
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline({gen(3200, 512, {50}, {1}, 0),
                     {{"id", "spec"}, {"type", "analysis.spectrum"}, {"inputs", {{"in", "src.out"}}}},
                     {{"id", "stats"}, {"type", "features.time"}, {"inputs", {{"in", "src.out"}}}}}));
    CHECK(e.find_output("src.out")->shape.step_hz == doctest::Approx(6.25));
    CHECK(e.find_output("spec.out")->shape.step_hz == doctest::Approx(6.25));
    CHECK(e.find_output("stats.out")->shape.step_hz == doctest::Approx(6.25));
}

TEST_CASE("order amplitudes follow the speed, are scallop-free and can be speed-normalised") {
    // 2400 rpm = 40 Hz shaft: 1x at 40 Hz (12.8 bins, between bins), 2x at 80 Hz.
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline({gen(3200, 1024, {40, 80}, {0.3, 0.1}, 0.0), constant("rpm", 2400),
                     {{"id", "spec"}, {"type", "analysis.spectrum"}, {"inputs", {{"in", "src.out"}}}},
                     {{"id", "ord"}, {"type", "features.order"}, {"params", {{"orders", {1, 2, 3}}}},
                      {"inputs", {{"spectrum", "spec.out"}, {"rpm", "rpm.out"}}}},
                     {{"id", "norm"}, {"type", "features.order"},
                      {"params", {{"orders", {1}}, {"normalize", "speed_squared"}, {"reference_rpm", 1200}}},
                      {"inputs", {{"spectrum", "spec.out"}, {"rpm", "rpm.out"}}}}}));
    for (int i = 0; i < 3; ++i) REQUIRE(e.step());
    const auto* o = e.find_output("ord.out");
    REQUIRE(o->shape.names == std::vector<std::string>{"order_1", "order_2", "order_3"});
    CHECK(o->data[0] == doctest::Approx(0.3).epsilon(0.01));
    CHECK(o->data[1] == doctest::Approx(0.1).epsilon(0.01));
    CHECK(o->data[2] < 0.005);  // nothing at 3x
    CHECK(e.find_output("norm.out")->data[0] == doctest::Approx(0.3 * 0.25).epsilon(0.01));
}

TEST_CASE("envelope spectrum reveals the impulse rate of a bearing defect") {
    auto run = [](double impulse_amp) {
        engine::Engine e(blocks::builtin_registry());
        const json extra = {{"impulse_rate_hz", 70.4}, {"impulse_amp", impulse_amp}, {"resonance_hz", 1200},
                            {"decay_ms", 2}};
        e.load(pipeline({gen(3200, 1024, {20}, {0.2}, 0.02, extra), constant("rpm", 1200),
                         {{"id", "env"}, {"type", "analysis.envelope"},
                          {"params", {{"band_low_hz", 800}, {"band_high_hz", 1500}}}, {"inputs", {{"in", "src.out"}}}},
                         {{"id", "ord"}, {"type", "features.order"}, {"params", {{"orders", {3.52, 2.6}}}},
                          {"inputs", {{"spectrum", "env.spectrum"}, {"rpm", "rpm.out"}}}}}));
        for (int i = 0; i < 6; ++i) REQUIRE(e.step());
        const auto* o = e.find_output("ord.out");
        CHECK(e.find_output("env.envelope")->shape.size == 1024u);
        return std::vector<double>{o->data[0], o->data[1]};
    };
    const auto faulty = run(0.5), healthy = run(0.0);
    CHECK(faulty[0] > 10 * faulty[1]);    // a line at BPFO (3.52 x 20 Hz), not elsewhere
    CHECK(faulty[0] > 20 * healthy[0]);   // and only with the defect
}

TEST_CASE("chi-square distribution and the robust covariance (MCD)") {
    CHECK(dsp::chi2_cdf(3.841458820694124, 1) == doctest::Approx(0.95).epsilon(1e-10));
    CHECK(dsp::chi2_quantile(0.5, 2) == doctest::Approx(2 * std::log(2.0)).epsilon(1e-10));
    CHECK(dsp::chi2_quantile(0.975, 1) == doctest::Approx(5.023886187314888).epsilon(1e-10));
    CHECK(dsp::chi2_quantile(0.975, 3) == doctest::Approx(9.348403604496148).epsilon(1e-10));
    CHECK(dsp::chi2_quantile(0.5, 10) == doctest::Approx(9.341817765591966).epsilon(1e-10));

    // 3 correlated features, 600 healthy frames and 100 faulty ones (shifted by 5 sigma)
    // in the "healthy" baseline
    std::uint64_t s = 12345;
    auto uni = [&s] {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return (static_cast<double>(s >> 11) + 0.5) / 9007199254740992.0;
    };
    auto normal = [&] { return std::sqrt(-2 * std::log(uni())) * std::cos(6.283185307179586 * uni()); };
    const std::size_t n = 3, good = 600, bad = 100;
    std::vector<double> x;
    for (std::size_t r = 0; r < good + bad; ++r) {
        const double a = normal(), b = normal(), c = normal();
        const double shift = r < good ? 0.0 : 5.0;
        x.push_back(10 + a + shift);
        x.push_back(-2 + 0.8 * a + 0.6 * b + shift);
        x.push_back(0.5 * c);
    }
    const auto r = dsp::min_cov_det(x, good + bad, n, 0.75);
    std::vector<std::size_t> all(good + bad);
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = i;
    double classic0 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) classic0 += x[i * n] / static_cast<double>(all.size());
    CHECK(std::fabs(classic0 - 10) > 0.6);       // the faulty frames pull the classical mean
    CHECK(std::fabs(r.mean[0] - 10) < 0.15);      // not the robust one
    CHECK(std::fabs(r.mean[1] + 2) < 0.15);
    CHECK(r.cov[0] == doctest::Approx(1.0).epsilon(0.2));
    CHECK(r.cov[1] == doctest::Approx(0.8).epsilon(0.25));
    CHECK(r.cov[8] == doctest::Approx(0.25).epsilon(0.2));
    CHECK(r.outliers >= bad);
    CHECK(r.outliers < bad + 40);
    CHECK(r.support == 525u);
    // deterministic: the same data give the same estimate
    const auto again = dsp::min_cov_det(x, good + bad, n, 0.75);
    CHECK(again.mean == r.mean);
    CHECK(again.cov == r.cov);
    CHECK_THROWS(dsp::min_cov_det(std::vector<double>(9, 1.0), 3, 3));
}

TEST_CASE("Mahalanobis anomaly: learns a baseline, small when healthy, large when changed") {
  for (const std::string estimator : {"classic", "mcd"}) {
    CAPTURE(estimator);
    auto make = [&](double amp) {
        return pipeline({gen(3200, 512, {50, 300}, {amp, 0.2}, 0.05),
                         {{"id", "stats"}, {"type", "features.time"}, {"inputs", {{"in", "src.out"}}}},
                         {{"id", "m"}, {"type", "detect.mahalanobis"},
                          {"params", {{"features", "rms, kurtosis"}, {"estimator", estimator}}},
                          {"inputs", {{"in", "stats.out"}}}}});
    };
    engine::Engine e(blocks::builtin_registry());
    json p = make(1.0);
    e.load(p);
    CHECK(e.unready_blocks().size() == 1);
    const json learned = e.fit(60);
    REQUIRE(learned["m"]["names"] == json({"rms", "kurtosis"}));
    CHECK(learned["m"].value("estimator", "classic") == estimator);
    CHECK(learned["m"]["cov"].size() == 4u);
    p["blocks"][2]["params"]["learned"] = learned["m"];
    e.load(p);
    CHECK(e.unready_blocks().empty());
    double worst = 0;
    for (int i = 0; i < 30; ++i) {
        REQUIRE(e.step());
        worst = std::max(worst, e.find_output("m.score")->data[0]);
    }
    CHECK(worst < 6.0);

    json changed = make(1.3);
    changed["blocks"][2]["params"]["learned"] = learned["m"];
    e.load(changed);
    REQUIRE(e.step());
    CHECK(e.find_output("m.score")->data[0] > 20.0);

    json bad = make(1.0);
    bad["blocks"][2]["params"] = {{"features", "rms, nope"}};
    CHECK_THROWS_WITH_AS(e.load(bad), doctest::Contains("no feature 'nope'"), sdk::ConfigError);
  }
}

TEST_CASE("Mahalanobis does not depend on feature units; refuses fewer frames than features (F-016, F-030)") {
    // The whole signal x 1e6: rms grows by 1e6 (variance by 1e12), kurtosis stays. The distance
    // must stay the same.
    auto scores = [&](double scale) {
        json p = pipeline({gen(3200, 512, {50, 300}, {1.0 * scale, 0.2 * scale}, 0.05 * scale),
                           {{"id", "stats"}, {"type", "features.time"}, {"inputs", {{"in", "src.out"}}}},
                           {{"id", "m"}, {"type", "detect.mahalanobis"},
                            {"params", {{"features", "rms, kurtosis"}}},
                            {"inputs", {{"in", "stats.out"}}}}});
        engine::Engine e(blocks::builtin_registry());
        e.load(p);
        p["blocks"][2]["params"]["learned"] = e.fit(60)["m"];
        e.load(p);
        std::vector<double> s;
        for (int i = 0; i < 30 && e.step(); ++i) s.push_back(e.find_output("m.score")->data[0]);
        return s;
    };
    const auto a = scores(1.0), b = scores(1e6);
    REQUIRE(a.size() == 30u);
    REQUIRE(b.size() == 30u);
    for (std::size_t i = 0; i < a.size(); ++i) CHECK(b[i] == doctest::Approx(a[i]).epsilon(1e-6));

    json few = pipeline({gen(3200, 512, {50, 300}, {1.0, 0.2}, 0.05),
                         {{"id", "stats"}, {"type", "features.time"}, {"inputs", {{"in", "src.out"}}}},
                         {{"id", "m"}, {"type", "detect.mahalanobis"},
                          {"params", {{"features", "rms, kurtosis"}}},
                          {"inputs", {{"in", "stats.out"}}}}});
    engine::Engine e(blocks::builtin_registry());
    e.load(few);
    CHECK_THROWS_WITH_AS(e.fit(2), doctest::Contains("more baseline frames than features"), sdk::ConfigError);
    CHECK_NOTHROW(e.fit(3));
}

TEST_CASE("remaining useful life: exponential and linear degradation, confidence band, warning") {
    sdk::Registry r;
    blocks::register_builtin_blocks(r);
    r.add(HealthRamp::info(), &sdk::create<HealthRamp>);
    for (const std::string method : {"least_squares", "bayesian"})
    for (const std::string model : {"exponential", "linear"}) {
        CAPTURE(method);
        CAPTURE(model);
        json p = pipeline({{{"id", "hi"}, {"type", "test.ramp"}, {"params", {{"model", model}}}},
                           {{"id", "rul"}, {"type", "prognosis.rul"},
                            {"params", {{"failure_threshold", 1.0}, {"model", model}, {"window_s", 60},
                                        {"warn_s", 30}, {"method", method}}},
                            {"inputs", {{"in", "hi.out"}}}}});
        engine::Engine e(r);
        HealthRamp::onset_ = -1;
        e.load(p);
        CHECK(e.unready_blocks().size() == 1);
        const json learned = e.fit(50);
        CHECK(learned["rul"]["mean"].get<double>() == doctest::Approx(0.1).epsilon(0.01));
        p["blocks"][1]["params"]["learned"] = learned["rul"];
        HealthRamp::onset_ = 5.0;
        e.load(p);
        REQUIRE(e.unready_blocks().empty());
        for (int i = 0; i < 30; ++i) REQUIRE(e.step());  // 3 s, before the onset
        const auto* o = e.find_output("rul.out");
        CHECK(o->data[0] == doctest::Approx(86400));
        CHECK_FALSE(e.find_output("rul.due")->active);

        // Exponential: 0.01 e^{0.05 tau} = 0.9  -> failure 90.0 s after the onset (t = 95 s).
        // Linear:      0.01 tau = 0.9           -> failure 90 s after the onset.
        for (int i = 0; i < 420; ++i) REQUIRE(e.step());  // now t = 44.9 s
        const double expect = 95.0 - 44.9;
        CHECK(o->data[0] == doctest::Approx(expect).epsilon(0.03));
        CHECK(o->data[1] <= o->data[0]);
        CHECK(o->data[2] >= o->data[0]);
        CHECK(o->data[3] > 0.1);
        CHECK_FALSE(e.find_output("rul.due")->active);
        for (int i = 0; i < 300; ++i) REQUIRE(e.step());  // t = 74.9 s, ~20 s left
        CHECK(o->data[0] == doctest::Approx(95.0 - 74.9).epsilon(0.05));
        CHECK(e.find_output("rul.due")->active);

        HealthRamp::onset_ = 1e9;  // the part is replaced: the indicator is back at its baseline
        for (int i = 0; i < 20; ++i) REQUIRE(e.step());
        CHECK(o->data[0] == doctest::Approx(86400));
        CHECK_FALSE(e.find_output("rul.due")->active);
    }
    HealthRamp::onset_ = -1;
}

TEST_CASE("pins: the engine lists them and refuses conflicts") {
    auto sim = io::make_sim_backend(false, 83.3);
    BackendScope scope(sim);
    json p = pipeline({{{"id", "accel"}, {"type", "source.accel"}},
                       {{"id", "tach"}, {"type", "source.tach"}},
                       {{"id", "stats"}, {"type", "features.time"}, {"inputs", {{"in", "accel.out"}}}},
                       {{"id", "alarm"}, {"type", "detect.threshold"}, {"inputs", {{"in", "stats.out"}}}},
                       {{"id", "led"}, {"type", "output.gpio"}, {"params", {{"pin", 17}, {"function", "alarm LED"}}},
                        {"inputs", {{"in", "alarm.alarm"}}}},
                       {{"id", "fan"}, {"type", "output.pwm"}, {"inputs", {{"in", "alarm.alarm"}}}}});
    engine::Engine e(blocks::builtin_registry());
    e.load(p);
    std::vector<int> gpios;
    for (const auto& a : e.pins()) gpios.push_back(a.gpio);
    CHECK(gpios == std::vector<int>{2, 3, 17, 18, 23});
    CHECK(e.pins()[2].function == "alarm LED");
    CHECK(e.pins()[2].output);

    p["blocks"].push_back({{"id", "buzzer"}, {"type", "output.gpio"}, {"params", {{"pin", 17}}},
                           {"inputs", {{"in", "alarm.alarm"}}}});
    CHECK_THROWS_WITH_AS(e.load(p), doctest::Contains("GPIO17 is used twice"), sdk::ConfigError);
    p["blocks"][6]["params"]["pin"] = 2;
    CHECK_THROWS_WITH_AS(e.load(p), doctest::Contains("GPIO2 is used twice"), sdk::ConfigError);
}

TEST_CASE("safe state: outputs go to their safe values and stay until the operator leaves it") {
    auto sim = io::make_sim_backend(false, 83.3);
    BackendScope scope(sim);
    json p = pipeline({{{"id", "accel"}, {"type", "source.accel"}},
                       {{"id", "stats"}, {"type", "features.time"}, {"inputs", {{"in", "accel.out"}}}},
                       {{"id", "alarm"}, {"type", "detect.threshold"}, {"params", {{"threshold", 100.0}}},
                        {"inputs", {{"in", "stats.out"}}}},
                       {{"id", "led"}, {"type", "output.gpio"}, {"params", {{"pin", 17}, {"safe_state", "on"}}},
                        {"inputs", {{"in", "alarm.alarm"}}}},
                       {{"id", "fan"}, {"type", "output.pwm"}, {"params", {{"safe_duty", 25.0}}},
                        {"inputs", {{"in", "alarm.alarm"}}}}});
    engine::Engine e(blocks::builtin_registry());
    e.load(p);
    for (int i = 0; i < 3; ++i) REQUIRE(e.step());
    CHECK_FALSE(sim->digital_read(17));
    CHECK(json::parse(sim->status_json())["duty"].get<double>() == doctest::Approx(83.3));

    e.enter_safe_state("test");
    CHECK(e.in_safe_state());
    CHECK(e.safe_reason() == "test");
    for (int i = 0; i < 3; ++i) REQUIRE(e.step());  // the pipeline keeps running...
    CHECK(sim->digital_read(17));                    // ...but the outputs stay safe
    CHECK(json::parse(sim->status_json())["duty"].get<double>() == doctest::Approx(25.0));

    e.leave_safe_state();
    REQUIRE(e.step());
    CHECK_FALSE(sim->digital_read(17));
    CHECK(json::parse(sim->status_json())["duty"].get<double>() == doctest::Approx(83.3));
}

TEST_CASE("board watchdog applies the safe outputs when the kicks stop") {
    plant::VirtualBoard b;
    std::string err;
    b.advance_to(0.0);
    REQUIRE(b.command("safe_pin 17 1", 0.0, &err));
    REQUIRE(b.command("safe_pwm 30", 0.0, &err));
    REQUIRE(b.command("watchdog 100", 0.0, &err));
    REQUIRE(b.set_pin(17, false, 0.0, &err));
    b.set_pwm(80);
    for (int i = 1; i <= 9; ++i) {  // kicks every 50 ms up to t = 0.45 s
        const double t = 0.05 * i;
        b.advance_to(t);
        REQUIRE(b.command("kick", t, &err));
    }
    CHECK_FALSE(b.watchdog_tripped());
    b.advance_to(0.56);  // 110 ms after the last kick
    CHECK(b.watchdog_tripped());
    CHECK(b.pin(17));
    CHECK(b.pwm() == doctest::Approx(30));
    CHECK_FALSE(b.set_pin(17, false, 0.6, &err));  // held until re-armed
    CHECK(err.find("watchdog") != std::string::npos);
    b.set_pwm(80);
    CHECK(b.pwm() == doctest::Approx(30));
    // a tripped watchdog refuses kicks, so the runtime learns that the board has taken over
    CHECK_FALSE(b.command("kick", 0.62, &err));
    CHECK(err.find("tripped") != std::string::npos);
    CHECK(b.watchdog_tripped());
    // re-arming clears the trip; then kicks and outputs are accepted again (the runtime's ack)
    REQUIRE(b.command("watchdog 100", 0.65, &err));
    CHECK_FALSE(b.watchdog_tripped());
    CHECK(b.command("kick", 0.66, &err));
    CHECK(b.set_pin(17, false, 0.66, &err));
    REQUIRE(b.command("watchdog 0", 0.7, &err));
    CHECK_FALSE(b.watchdog_tripped());
    CHECK(b.set_pin(17, false, 0.7, &err));
    CHECK(json::parse(b.status_json(0.7))["watchdog_trips"] == 1);
}

TEST_CASE("sensor stall: no data while it lasts, the gap is lost, reads time out") {
    plant::VirtualBoard b;
    std::string err;
    b.advance_to(0.0);
    b.advance_to(1.0);
    std::uint64_t cursor = 0, dropped = 0;
    std::vector<float> buf(4000);
    REQUIRE(b.read(cursor, buf.data(), 3200, &dropped) == 3200);
    REQUIRE(b.command("sensor_stall 0.5", 1.0, &err));
    b.advance_to(1.4);
    CHECK(b.sensor_stalled());
    CHECK(b.available(cursor) == 0u);
    b.advance_to(2.0);
    CHECK_FALSE(b.sensor_stalled());
    CHECK(b.read(cursor, buf.data(), 100, &dropped) == 100);
    CHECK(dropped == 1600u);  // 0.5 s at 3200 Hz
    CHECK(cursor == 3200u + 1600u + 100u);

    // Through the simulator backend the blocking read gives up after the read timeout.
    auto sim = io::make_sim_backend(false, 83.3);
    sim->set_read_timeout(0.3);
    std::vector<float> frame(512);
    sim->read_accel(frame.data(), 512);
    sim->command("sensor_stall 1.0");
    CHECK_THROWS_AS(sim->read_accel(frame.data(), 512), io::SensorTimeout);
}

TEST_CASE("fan model: wear can grow exponentially") {
    plant::FanConfig cfg;
    cfg.initial_duty = 50;
    plant::FanModel m(cfg);
    m.set_wear_rate(0.001);
    m.set_wear_growth(0.1);
    std::vector<float> x(3200);
    for (int i = 0; i < 10; ++i) m.generate(x.data(), x.size());  // 10 s
    CHECK(m.wear() == doctest::Approx(0.01 * (std::exp(1.0) - 1.0)).epsilon(0.002));
}

TEST_CASE("remaining useful life, Bayesian: a prior from a fleet gives a sound estimate from the first points") {
    sdk::Registry r;
    blocks::register_builtin_blocks(r);
    r.add(HealthRamp::info(), &sdk::create<HealthRamp>);
    // The ramp: excess = 0.01 e^{0.05 tau}: ln(excess) = ln 0.01 + 0.05 tau. Prior centred on it.
    const double a = std::log(0.01), b = 0.05;
    json p = pipeline({{{"id", "hi"}, {"type", "test.ramp"}, {"params", {{"model", "exponential"}}}},
                       {{"id", "rul"}, {"type", "prognosis.rul"},
                        {"params", {{"failure_threshold", 1.0}, {"method", "bayesian"}, {"min_points", 3},
                                    {"prior", {a, b, 0.05, 0.0, 1e-4, 1e-3}}}},
                        {"inputs", {{"in", "hi.out"}}}}});
    engine::Engine e(r);
    HealthRamp::onset_ = -1;
    e.load(p);
    p["blocks"][1]["params"]["learned"] = e.fit(50)["rul"];
    HealthRamp::onset_ = 5.0;
    e.load(p);
    for (int i = 0; i < 53; ++i) REQUIRE(e.step());  // t = 5.2 s: three points after the onset
    const auto* o = e.find_output("rul.out");
    CHECK(o->data[0] == doctest::Approx(95.0 - 5.2).epsilon(0.05));
    CHECK(o->data[1] < o->data[0]);
    CHECK(o->data[2] > o->data[0]);
    CHECK(o->data[4] == doctest::Approx(b).epsilon(0.05));  // rate
    // a malformed prior is refused
    p["blocks"][1]["params"]["prior"] = {1.0, 2.0};
    CHECK_THROWS_AS(e.load(p), sdk::ConfigError);
    HealthRamp::onset_ = -1;
}
