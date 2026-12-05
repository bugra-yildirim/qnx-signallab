// Rotating machinery (docs/UPDATE_PACK.md, U26): order tracking, synchronous average, gear metrics.
#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"
#include "signallab/sdk/block.hpp"
#include "signallab/sdk/params.hpp"
#include "signallab/sdk/registry.hpp"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using namespace signallab;
using nlohmann::json;

namespace {

// A shaft whose speed ramps linearly; the vibration is exact in angle: orders, a gear mesh and,
// optionally, a local tooth fault (a short burst at one angle). "rpm" is the speed at the end of
// the frame, as a tachometer would report it.
class Shaft : public sdk::Block {
public:
    static sdk::BlockInfo info() {
        sdk::BlockInfo i;
        i.id = "test.shaft";
        i.category = "Source";
        i.title = "Test shaft";
        i.outputs = {{"out", sdk::PortType::Frame, "vibration"}, {"rpm", sdk::PortType::Scalar, "speed"}};
        i.params = {sdk::number("rpm_from", "From", 1200, 1, 1e5), sdk::number("rpm_to", "To", 2400, 1, 1e5),
                    sdk::number("ramp_s", "Ramp", 20, 0.01, 1e5), sdk::number_list("orders", "Orders", {3}),
                    sdk::number_list("amps", "Amplitudes", {1}), sdk::number("noise", "Noise", 0, 0, 100),
                    sdk::number("fault", "Fault", 0, 0, 100)};
        return i;
    }
    void configure(const json& p) override {
        from_ = p["rpm_from"], to_ = p["rpm_to"], ramp_ = p["ramp_s"], noise_ = p["noise"], fault_ = p["fault"];
        orders_ = p["orders"].get<std::vector<double>>();
        amps_ = p["amps"].get<std::vector<double>>();
    }
    std::vector<sdk::Shape> prepare(const std::vector<sdk::Shape>&) override {
        sdk::Shape f;
        f.type = sdk::PortType::Frame;
        f.size = 512;
        f.rate = 5120;
        sdk::Shape s;
        s.type = sdk::PortType::Scalar;
        s.size = 1;
        return {f, s};
    }
    void process(const sdk::Buffer* const*, sdk::Buffer* const* out) override {
        double* y = out[0]->data.data();
        for (int k = 0; k < 512; ++k) {
            const double t = static_cast<double>(n_) / 5120.0;
            const double rpm = t < ramp_ ? from_ + (to_ - from_) * t / ramp_ : to_;
            double v = 0.0;
            for (std::size_t j = 0; j < orders_.size(); ++j) v += amps_[j] * std::sin(6.283185307179586 * orders_[j] * theta_);
            const double a = theta_ - std::floor(theta_);  // angle within the revolution
            if (fault_ > 0 && a > 0.30 && a < 0.31) v += fault_;
            seed_ = seed_ * 6364136223846793005ull + 1442695040888963407ull;
            v += noise_ * ((static_cast<double>(seed_ >> 11) / 9007199254740992.0) - 0.5) * 3.4641;
            y[k] = v;
            theta_ += rpm / 60.0 / 5120.0;
            ++n_;
            rpm_ = rpm;
        }
        const double t = static_cast<double>(n_) / 5120.0;
        out[1]->data[0] = t < ramp_ ? from_ + (to_ - from_) * t / ramp_ : to_;
    }

private:
    double from_ = 0, to_ = 0, ramp_ = 1, noise_ = 0, fault_ = 0, theta_ = 0, rpm_ = 0;
    std::vector<double> orders_, amps_;
    std::uint64_t n_ = 0, seed_ = 7;
};

sdk::Registry& registry() {
    static sdk::Registry r = [] {
        sdk::Registry x;
        blocks::register_builtin_blocks(x);
        x.add(Shaft::info(), &sdk::create<Shaft>);
        return x;
    }();
    return r;
}

json pipeline(std::vector<json> blocks) {
    json a = json::array();
    for (auto& b : blocks) a.push_back(b);
    return {{"format", engine::kPipelineFormat}, {"blocks", a}};
}

}  // namespace

TEST_CASE("order tracking: an order stays in its bin while the speed doubles") {
    engine::Engine e(registry());
    e.load(pipeline({{{"id", "shaft"}, {"type", "test.shaft"}, {"params", {{"orders", {3.0}}, {"amps", {1.0}}}}},
                     {{"id", "ot"}, {"type", "analysis.order_track"}, {"inputs", {{"in", "shaft.out"}, {"rpm", "shaft.rpm"}}},
                      {"params", {{"samples_per_rev", 32}, {"revolutions", 16}}}},
                     {{"id", "os"}, {"type", "analysis.spectrum"}, {"inputs", {{"in", "ot.out"}}}, {"params", {{"window", "hann"}}}},
                     {{"id", "ts"}, {"type", "analysis.spectrum"}, {"inputs", {{"in", "shaft.out"}}}, {"params", {{"window", "hann"}}}}}));
    const auto* os = e.find_output("os.out");
    CHECK(e.find_output("ot.out")->shape.rate == 32.0);
    CHECK(os->shape.rate == doctest::Approx(1.0 / 16));  // one bin = 1/16 order
    double worst = 1.0, best = 0.0;
    for (int step = 0; step < 400; ++step) {
        REQUIRE(e.step());
        if (step < 40) continue;  // the ring fills
        // the order-3 line: bin 3 x 16 = 48 holds the amplitude (Hann, exactly on a bin)
        const auto& a = os->data;
        std::size_t peak = 1;
        for (std::size_t k = 1; k < a.size(); ++k) if (a[k] > a[peak]) peak = k;
        CHECK(peak == 48u);
        worst = std::min(worst, a[48]);
        best = std::max(best, a[48]);
    }
    // while the speed ramps from 1200 to 2400 rpm the amplitude stays at 1 within 3 %
    MESSAGE("order 3 amplitude from " << worst << " to " << best);
    CHECK(worst > 0.99);
    CHECK(best < 1.01);
}

TEST_CASE("synchronous average and gear metrics: a cracked tooth raises FM4, noise averages out") {
    auto run = [](double fault, double noise) {
        engine::Engine e(registry());
        e.load(pipeline({{{"id", "shaft"}, {"type", "test.shaft"},
                          {"params", {{"rpm_from", 1500}, {"rpm_to", 1800}, {"ramp_s", 30}, {"orders", {1.0, 20.0, 40.0}},
                                      {"amps", {0.5, 1.0, 0.3}}, {"noise", noise}, {"fault", fault}}}},
                         {{"id", "ot"}, {"type", "analysis.order_track"}, {"inputs", {{"in", "shaft.out"}, {"rpm", "shaft.rpm"}}},
                          {"params", {{"samples_per_rev", 256}, {"revolutions", 32}}}},
                         {{"id", "tsa"}, {"type", "analysis.tsa"}, {"inputs", {{"in", "ot.out"}}}},
                         {{"id", "gear"}, {"type", "features.gear"}, {"inputs", {{"in", "tsa.out"}}},
                          {"params", {{"teeth", 20}, {"harmonics", 2}, {"sidebands", 1}}}}}));
        for (int i = 0; i < 300; ++i) REQUIRE(e.step());
        const auto* g = e.find_output("gear.out");
        REQUIRE(g->shape.names[1] == "fm4");
        return std::vector<double>(g->data.begin(), g->data.end());
    };
    const auto healthy = run(0.0, 0.5), cracked = run(1.5, 0.5);
    MESSAGE("healthy fm0 " << healthy[0] << " fm4 " << healthy[1] << " na4 " << healthy[2] << " m6a " << healthy[3] << " rms " << healthy[4]
            << " residual " << healthy[5] << " mesh " << healthy[6]);
    MESSAGE("cracked fm0 " << cracked[0] << " fm4 " << cracked[1] << " na4 " << cracked[2] << " m6a " << cracked[3]);
    // healthy: Gaussian-like difference signal (kurtosis about 3); a local fault: a peak in it
    CHECK(healthy[1] < 3.6);
    CHECK(cracked[1] > 2 * healthy[1]);
    CHECK(cracked[2] > healthy[2]);
    // the mesh amplitude survives the averaging; the noise (std 0.5) is reduced by sqrt(32)
    CHECK(std::fabs(healthy[6] - 1.3) < 0.02 * 1.3);
    CHECK(healthy[5] < 0.5 / std::sqrt(32.0) * 1.5);
    // FM0: peak-to-peak against the mesh amplitude
    CHECK(healthy[0] > 1.0);

    // the mesh above the angle resolution is refused
    engine::Engine e(registry());
    CHECK_THROWS_AS(e.load(pipeline({{{"id", "shaft"}, {"type", "test.shaft"}},
                                     {{"id", "ot"}, {"type", "analysis.order_track"}, {"inputs", {{"in", "shaft.out"}, {"rpm", "shaft.rpm"}}},
                                      {"params", {{"samples_per_rev", 32}, {"revolutions", 4}}}},
                                     {{"id", "tsa"}, {"type", "analysis.tsa"}, {"inputs", {{"in", "ot.out"}}}},
                                     {{"id", "gear"}, {"type", "features.gear"}, {"inputs", {{"in", "tsa.out"}}}, {"params", {{"teeth", 20}}}}})),
                    sdk::ConfigError);
}

TEST_CASE("speed estimate without a tachometer follows the shaft through a ramp") {
    engine::Engine e(registry());
    e.load(pipeline({{{"id", "shaft"}, {"type", "test.shaft"},
                      {"params", {{"rpm_from", 1200}, {"rpm_to", 2400}, {"ramp_s", 20}, {"orders", {1.0, 2.0, 3.0}},
                                  {"amps", {1.0, 0.4, 0.25}}, {"noise", 0.3}}}},
                     {{"id", "speed"}, {"type", "analysis.speed_estimate"}, {"inputs", {{"in", "shaft.out"}}},
                      {"params", {{"min_rpm", 900}, {"max_rpm", 3000}, {"window", 4096}}}}}));
    double worst = 0;
    for (int i = 0; i < 300; ++i) {  // 30 s: the ramp and 10 s at 2400 rpm
        REQUIRE(e.step());
        if (i < 8) continue;  // the window fills
        // the speed in the middle of the window (0.8 s, ending with this frame)
        const double t = (i + 1) * 512.0 / 5120.0 - 0.4;
        const double truth = t < 20 ? 1200 + 1200 * t / 20 : 2400;
        worst = std::max(worst, std::fabs(e.find_output("speed.rpm")->data[0] - truth) / truth);
        CHECK(e.find_output("speed.confidence")->data[0] > 3);
    }
    MESSAGE("largest speed error " << worst * 100 << " %");
    CHECK(worst < 0.005);
}

TEST_CASE("speed estimate does not lock onto half the speed after speed steps (verification F-029)") {
    // The simulated fan: 2500 rpm, protective slow-down to 40 % at 10 s, full speed at 22 s.
    // With a tracking range of +-20 % the estimate used to settle on half the speed (1500 rpm
    // at 3000 rpm) and stay there.
    auto sim = io::make_sim_backend(false, 83.3);
    sim->command("after 10 duty 40");
    sim->command("after 22 duty 100");
    io::set_backend(sim);
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline({{{"id", "accel"}, {"type", "source.accel"}, {"params", {{"frame_size", 512}}}},
                     {{"id", "tach"}, {"type", "source.tach"}},
                     {{"id", "speed"}, {"type", "analysis.speed_estimate"}, {"inputs", {{"in", "accel.out"}}},
                      {"params", {{"window", 4096}, {"min_rpm", 600}, {"max_rpm", 3600}, {"harmonics", 3}}}}}));
    double worst = 0;
    for (int i = 0; i < 280; ++i) {  // 44.8 s
        REQUIRE(e.step());
        const double t = (i + 1) * 0.16;
        // compare where the speed has been steady for the whole window (1.28 s) plus the fan's settling
        const bool steady = (t > 6 && t < 10) || (t > 16 && t < 22) || (t > 28);
        if (!steady) continue;
        const double est = e.find_output("speed.rpm")->data[0], tach = e.find_output("tach.rpm")->data[0];
        worst = std::max(worst, std::fabs(est - tach) / tach);
    }
    io::set_backend(nullptr);
    MESSAGE("largest difference to the tach where the speed is steady " << worst * 100 << " %");
    CHECK(worst < 0.03);  // the tach itself is quantised to about 1.6 %
}
