// Fan model physics, virtual board behaviour, hardware blocks through the simulator backend.
#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"
#include "signallab/plant/fan_model.hpp"
#include "signallab/plant/virtual_board.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <complex>
#include <string>
#include <vector>

using namespace signallab;
using nlohmann::json;

namespace {

constexpr double kPi = 3.14159265358979323846;

// Amplitude of a tone at frequency f in x (Hann-weighted single-bin DFT).
double tone_amplitude(const std::vector<float>& x, double f, double fs) {
    std::complex<double> acc = 0;
    double wsum = 0;
    const std::size_t n = x.size();
    for (std::size_t i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2 * kPi * i / n);
        acc += w * static_cast<double>(x[i]) * std::exp(std::complex<double>(0, -2 * kPi * f * i / fs));
        wsum += w;
    }
    return 2.0 * std::abs(acc) / wsum;
}

double excess_kurtosis(const std::vector<float>& x) {
    double m = 0;
    for (float v : x) m += v;
    m /= x.size();
    double m2 = 0, m4 = 0;
    for (float v : x) {
        const double d = v - m;
        m2 += d * d;
        m4 += d * d * d * d;
    }
    m2 /= x.size();
    m4 /= x.size();
    return m4 / (m2 * m2) - 3.0;
}

json pipeline(json blocks) {
    if (blocks.is_object()) blocks = json::array({blocks});
    return {{"format", engine::kPipelineFormat}, {"blocks", blocks}};
}

// Installs a backend for the duration of a test.
struct BackendScope {
    explicit BackendScope(std::shared_ptr<io::IoBackend> b) { io::set_backend(std::move(b)); }
    ~BackendScope() { io::set_backend(nullptr); }
};

}  // namespace

TEST_CASE("fan model: speed, 1x imbalance amplitude, tach, determinism") {
    plant::FanConfig cfg;
    cfg.initial_duty = 83.3;
    plant::FanModel fan(cfg);
    const double fs = cfg.fs;
    std::vector<float> x(static_cast<std::size_t>(fs * 4));
    fan.generate(x.data(), x.size());
    CHECK(fan.rpm() == doctest::Approx(2499).epsilon(0.001));
    // 4 s at 2499 rpm = 166.6 revolutions = 333 pulses
    CHECK(fan.tach_pulses() == doctest::Approx(4 * 2 * 2499.0 / 60.0).epsilon(0.01));

    const double fr = 2499.0 / 60.0;
    const double expected = cfg.imbalance_g * std::pow(2499.0 / cfg.max_rpm, 2);
    CHECK(tone_amplitude(x, fr, fs) == doctest::Approx(expected).epsilon(0.1));

    fan.set_imbalance(0.5);
    fan.generate(x.data(), x.size());
    CHECK(tone_amplitude(x, fr, fs) == doctest::Approx(0.5 * std::pow(2499.0 / cfg.max_rpm, 2)).epsilon(0.05));

    fan.set_duty(40);
    std::vector<float> settle(static_cast<std::size_t>(fs * 6));
    fan.generate(settle.data(), settle.size());  // 6 s = 7.5 time constants
    CHECK(fan.rpm() == doctest::Approx(1200).epsilon(0.01));

    plant::FanModel a(cfg), b(cfg);
    std::vector<float> xa(1000), xb(1000);
    a.generate(xa.data(), xa.size());
    b.generate(xb.data(), xb.size());
    CHECK(xa == xb);
}

TEST_CASE("fan model: a bearing defect makes the signal impulsive") {
    plant::FanConfig cfg;
    cfg.initial_duty = 83.3;
    plant::FanModel healthy(cfg);
    cfg.bearing_g = 0.8;
    plant::FanModel damaged(cfg);
    std::vector<float> h(6400), d(6400);
    healthy.generate(h.data(), h.size());
    damaged.generate(d.data(), d.size());
    // Impulses at BPFO (~147 Hz, 2 ms decay) occupy about a third of the time, so the
    // excess kurtosis rises clearly but stays moderate.
    CHECK(excess_kurtosis(h) < 0.5);
    CHECK(excess_kurtosis(d) > excess_kurtosis(h) + 1.0);
}

TEST_CASE("virtual board: pins, commands, reaction time on one clock") {
    plant::VirtualBoard board;
    std::string err;
    board.advance_to(0.0);
    CHECK_FALSE(board.set_pin(23, true, 0.1, &err));
    CHECK(err.find("tach") != std::string::npos);
    CHECK_FALSE(board.command("imbalance", 0.1, &err));
    CHECK_FALSE(board.command("explode 1", 0.1, &err));
    CHECK_FALSE(board.command("duty 120", 0.1, &err));

    CHECK(board.command("imbalance 0.5", 1.0, &err));
    CHECK(board.injection_pending());
    CHECK(board.set_pin(17, true, 1.25, &err));
    CHECK(board.last_reaction_ms() == doctest::Approx(250.0));
    CHECK_FALSE(board.injection_pending());

    // A rising edge on another pin does not count.
    CHECK(board.command("imbalance 0.9", 2.0, &err));
    CHECK(board.set_pin(27, true, 2.1, &err));
    CHECK(board.injection_pending());
}

TEST_CASE("virtual board: scheduled faults happen on the board clock") {
    plant::VirtualBoard board;
    std::string err;
    board.advance_to(10.0);
    REQUIRE(board.command("after 2 imbalance 0.5", 10.0, &err));
    CHECK_FALSE(board.command("after 1 explode", 10.0, &err));
    board.advance_to(11.9);
    CHECK(board.fan().imbalance() == doctest::Approx(0.05));
    board.advance_to(12.5);  // the sender may be late; the fault still happened at 12.0
    CHECK(board.fan().imbalance() == doctest::Approx(0.5));
    CHECK(board.set_pin(17, true, 12.3, &err));
    CHECK(board.last_reaction_ms() == doctest::Approx(300.0));
}

TEST_CASE("virtual board: sensor ring, blocking-read bookkeeping and overrun") {
    plant::VirtualBoard board;
    board.advance_to(0.0);
    std::uint64_t cursor = board.samples_written();
    board.advance_to(0.5);
    CHECK(board.available(cursor) == 1600);
    std::vector<float> buf(512);
    std::uint64_t dropped = 0;
    CHECK(board.read(cursor, buf.data(), buf.size(), &dropped) == 512);
    CHECK(dropped == 0);
    board.advance_to(60.0);  // far more than the ring holds
    CHECK(board.read(cursor, buf.data(), buf.size(), &dropped) == 512);
    CHECK(dropped > 0);
    CHECK(board.available(cursor) == plant::VirtualBoard::kRingSize - 512);
}

TEST_CASE("hardware blocks on the simulator: tach, z-score fit, latched alarm, GPIO") {
    auto sim = io::make_sim_backend(false, 83.3);
    BackendScope scope(sim);
    json p = pipeline({
        {{"id", "accel"}, {"type", "source.accel"}, {"params", {{"frame_size", 512}}}},
        {{"id", "tach"}, {"type", "source.tach"}},
        {{"id", "spec"}, {"type", "analysis.spectrum"}, {"inputs", {{"in", "accel.out"}}}},
        {{"id", "bands"}, {"type", "features.band"}, {"params", {{"bands_hz", {35, 50, 900, 1500}}}}, {"inputs", {{"in", "spec.out"}}}},
        {{"id", "z"}, {"type", "detect.zscore"}, {"inputs", {{"in", "bands.out"}}}},
        {{"id", "alarm"}, {"type", "detect.threshold"},
         {"params", {{"threshold", 6.0}, {"on_frames", 2}, {"latch", true}}}, {"inputs", {{"in", "z.score"}}}},
        {{"id", "led"}, {"type", "output.gpio"}, {"params", {{"pin", 17}}}, {"inputs", {{"in", "alarm.alarm"}}}},
    });

    engine::Engine e(blocks::builtin_registry());
    e.load(p);
    CHECK(e.self_paced());
    CHECK(e.frame_period_s() == doctest::Approx(0.16));
    REQUIRE(e.unready_blocks().size() == 1);  // z-score not fitted yet

    const json learned = e.fit(20);
    p["blocks"][4]["params"] = {{"learned", learned["z"]}};
    e.load(p);
    CHECK(e.unready_blocks().empty());

    for (int i = 0; i < 10; ++i) REQUIRE(e.step());
    CHECK(e.find_output("tach.rpm")->data[0] == doctest::Approx(2499).epsilon(0.01));
    CHECK(e.find_output("z.score")->data[0] < 6.0);
    CHECK_FALSE(e.find_output("alarm.alarm")->active);
    CHECK_FALSE(sim->digital_read(17));

    sim->command("imbalance 0.5");
    for (int i = 0; i < 4; ++i) REQUIRE(e.step());
    CHECK(e.find_output("alarm.alarm")->active);
    CHECK(sim->digital_read(17));
    const json status = json::parse(sim->status_json());
    CHECK(status["reaction_ms"].is_number());

    sim->command("imbalance 0.05");  // fault removed: a latched alarm stays raised...
    for (int i = 0; i < 10; ++i) REQUIRE(e.step());
    CHECK(e.find_output("alarm.alarm")->active);
    e.reset_block("alarm");  // ...until acknowledged
    for (int i = 0; i < 3; ++i) REQUIRE(e.step());
    CHECK_FALSE(e.find_output("alarm.alarm")->active);
    CHECK_FALSE(sim->digital_read(17));
}

TEST_CASE("tachometer survives a board reset (counter going backwards)") {
    auto sim = io::make_sim_backend(false, 83.3);
    BackendScope scope(sim);
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline({{{"id", "accel"}, {"type", "source.accel"}}, {{"id", "tach"}, {"type", "source.tach"}}}));
    for (int i = 0; i < 40; ++i) REQUIRE(e.step());  // spin-up from standstill (tau 0.8 s)
    CHECK(e.find_output("tach.rpm")->data[0] == doctest::Approx(2499).epsilon(0.01));
    sim->command("reset");  // repaired fan: pulse counter restarts, speed stays
    for (int i = 0; i < 20; ++i) {
        REQUIRE(e.step());
        CHECK(e.find_output("tach.rpm")->data[0] < 3100.0);
    }
    CHECK(e.find_output("tach.rpm")->data[0] == doctest::Approx(2499).epsilon(0.01));
}

TEST_CASE("hardware blocks refuse to load without a board") {
    io::set_backend(nullptr);
    engine::Engine e(blocks::builtin_registry());
    CHECK_THROWS_WITH_AS(e.load(pipeline({{"id", "accel"}, {"type", "source.accel"}})),
                         doctest::Contains("needs a board"), sdk::ConfigError);
}
