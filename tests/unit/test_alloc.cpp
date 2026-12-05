// No allocation in the real-time loop (docs/UPDATE_PACK.md, U04): every built-in block runs
// 200 steps after warm-up and must not call operator new in Engine::step(). Hardware blocks run
// on the simulated board. A block that needs to allocate per step fails here.
#include "udp_sender.hpp"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"
#include "signallab/sdk/registry.hpp"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <thread>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <set>
#include <string>
#include <vector>

using namespace signallab;
using nlohmann::json;

namespace {
std::atomic<long long> g_new{0};
std::atomic<bool> g_count{false};
}  // namespace

// operator new is replaced by malloc and delete by free, a matching pair GCC cannot see
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void* operator new(std::size_t n) {
    if (g_count.load(std::memory_order_relaxed)) g_new.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

std::string fixture_dir() {
    const char* env = std::getenv("SIGNALLAB_FIXTURE_DIR");
    return (env && *env) ? env : SIGNALLAB_DEFAULT_FIXTURE_DIR;
}

std::string tmp_path(const std::string& name) {
    const char* env = std::getenv("SIGNALLAB_TMP_DIR");
    return std::string((env && *env) ? env : SIGNALLAB_TEST_TMP_DIR) + "/" + name;
}

json gen(int n) {
    return {{"id", "src"},
            {"type", "source.generator"},
            {"params", {{"fs", 3200}, {"frame_size", n}, {"tone_freqs_hz", {41.7, 83.4}}, {"tone_amps", {1.0, 0.3}},
                        {"noise_std", 0.05}, {"impulse_rate_hz", 147.0}, {"impulse_amp", 0.6}, {"resonance_hz", 1200},
                        {"decay_ms", 2}, {"seed", 7}, {"duration_s", 10000}}}};
}

json table(int cols) {
    const std::string path = tmp_path("alloc_t" + std::to_string(cols) + ".csv");
    std::ofstream f(path);
    for (int c = 0; c < cols; ++c) f << (c ? "," : "") << "f" << c;
    f << "\n";
    for (int r = 0; r < 600; ++r) {
        for (int c = 0; c < cols; ++c) f << (c ? "," : "") << ((r * 7 + c * 13) % 17) * 0.1 + 0.01 * c;
        f << "\n";
    }
    return {{"id", "src"}, {"type", "source.table"}, {"params", {{"path", path}}}};
}

json pipeline(std::vector<json> blocks) {
    json a = json::array();
    for (auto& b : blocks) a.push_back(b);
    return {{"format", engine::kPipelineFormat}, {"blocks", a}};
}

// Loads, fits (and reloads with what was learned, as the runtime does), warms up, then counts
// allocations over 200 steps. Returns the types of the blocks that ran.
long long allocations(json p, std::uint64_t fit, std::set<std::string>* covered) {
    engine::Engine e(blocks::builtin_registry());
    e.load(p);
    if (fit > 0) {
        const json learned = e.fit(fit);
        for (auto& b : p["blocks"]) {
            const std::string id = b.value("id", "");
            if (learned.contains(id)) b["params"]["learned"] = learned[id];
        }
        e.load(p);
    }
    REQUIRE(e.unready_blocks().empty());
    for (int i = 0; i < 20; ++i) REQUIRE(e.step());
    g_new = 0;
    g_count = true;
    for (int i = 0; i < 200; ++i) {
        if (!e.step()) break;
    }
    g_count = false;
    for (std::size_t i = 0; i < e.size(); ++i) covered->insert(e.block_type(i));
    return g_new.load();
}

}  // namespace

TEST_CASE("no allocation in the loop: every built-in block") {
    std::set<std::string> covered;
    const json tf = {{"id", "tf"}, {"type", "features.time"}, {"inputs", {{"in", "src.out"}}}};
    const json spec = {{"id", "sp"}, {"type", "analysis.spectrum"}, {"inputs", {{"in", "src.out"}}}};
    struct Case {
        const char* name;
        json pipeline;
        std::uint64_t fit;
    };
    std::vector<Case> cases;
    for (int n : {256, 1024, 4096}) {
        cases.push_back({"filters and analysis",
                         pipeline({gen(n),
                                   {{"id", "bw"}, {"type", "filter.butterworth"}, {"inputs", {{"in", "src.out"}}},
                                    {"params", {{"kind", "bandpass"}, {"cutoff_hz", 800}, {"cutoff_high_hz", 1500}}}},
                                   {{"id", "fir"}, {"type", "filter.fir"}, {"inputs", {{"in", "src.out"}}}, {"params", {{"taps", 129}}}},
                                   spec,
                                   {{"id", "sp2"}, {"type", "analysis.spectrum"}, {"inputs", {{"in", "src.out"}}}, {"params", {{"average_frames", 8}}}},
                                   {{"id", "env"}, {"type", "analysis.envelope"}, {"inputs", {{"in", "src.out"}}}},
                                   tf}),
                         0});
    }
    cases.push_back({"features and detectors",
                     pipeline({gen(1024), spec, tf,
                               {{"id", "rpm"}, {"type", "source.constant"}, {"params", {{"value", 2500}}}},
                               {{"id", "band"}, {"type", "features.band"}, {"inputs", {{"in", "sp.out"}}}},
                               {{"id", "shape"}, {"type", "features.spectral"}, {"inputs", {{"in", "sp.out"}}}},
                               {{"id", "vel"}, {"type", "features.velocity"}, {"inputs", {{"in", "sp.out"}}}},
                               {{"id", "tx"}, {"type", "features.time"}, {"inputs", {{"in", "src.out"}}}, {"params", {{"set", "extended"}}}},
                               {{"id", "ord"}, {"type", "features.order"}, {"inputs", {{"spectrum", "sp.out"}, {"rpm", "rpm.out"}}}},
                               {{"id", "m"}, {"type", "features.merge"}, {"inputs", {{"a", "band.out"}, {"b", "tf.out"}}}},
                               {{"id", "fx"}, {"type", "features.formula"}, {"inputs", {{"in", "tf.out"}}},
                                {"params", {{"expression", "if(rms > 2 * std and not (peak < 0), max(rms, peak, crest) ^ 2, -sqrt(abs(kurtosis)))"}}}},
                               {{"id", "win"}, {"type", "features.window"}, {"inputs", {{"in", "tf.out"}}}, {"params", {{"length", 5}}}},
                               {{"id", "z"}, {"type", "detect.zscore"}, {"inputs", {{"in", "m.out"}}}},
                               {{"id", "mh"}, {"type", "detect.mahalanobis"}, {"inputs", {{"in", "m.out"}}}},
                               {{"id", "lim"}, {"type", "detect.limit"}, {"inputs", {{"in", "tf.out"}}}, {"params", {{"feature", "rms"}}}},
                               {{"id", "ew"}, {"type", "detect.ewma"}, {"inputs", {{"in", "tf.out"}}}},
                               {{"id", "cu"}, {"type", "detect.cusum"}, {"inputs", {{"in", "tf.out"}}}},
                               {{"id", "thr"}, {"type", "detect.threshold"}, {"inputs", {{"in", "z.score"}}}, {"params", {{"threshold", 5}}}},
                               {{"id", "rul"}, {"type", "prognosis.rul"}, {"inputs", {{"in", "tf.out"}}},
                                {"params", {{"feature", "rms"}, {"failure_threshold", 100}, {"onset_sigma", 0.0}, {"min_points", 3}}}}}),
                     30});
    {
        // ONNX and Python-trained models from the fixtures
        std::ifstream fo(fixture_dir() + "/onnx_cases.json");
        const json onnx = json::parse(fo);
        json mlp;
        for (const auto& c : onnx["cases"]) {
            if (c["name"] == "torch_cnn1d") mlp = c;
        }
        REQUIRE(!mlp.is_null());
        std::ifstream fm(fixture_dir() + "/ml_cases.json");
        const json ml = json::parse(fm);
        json forest;
        for (const auto& c : ml["cases"]) {
            if (c["name"] == "isolation_forest") forest = c;
        }
        REQUIRE(!forest.is_null());
        const int nf = static_cast<int>(forest["model"]["features"].size());
        cases.push_back({"onnx", pipeline({gen(64), {{"id", "o"}, {"type", "ml.onnx"}, {"inputs", {{"in", "src.out"}}},
                                                     {"params", {{"onnx", {{"name", "cnn.onnx"}, {"data", mlp["model"]}}}}}}}),
                         0});
        cases.push_back({"python model", pipeline({table(nf), {{"id", "mm"}, {"type", "ml.model"}, {"inputs", {{"in", "src.out"}}},
                                                               {"params", {{"learned", forest["model"]}, {"python", {{"name", "f.slblock.py"}}}}}}}),
                         0});
    }
    // rotating machinery: order tracking at a constant speed, synchronous average, gear metrics
    for (int n : {256, 1024}) {
        cases.push_back({"rotating machinery",
                         pipeline({gen(n), {{"id", "rpm"}, {"type", "source.constant"}, {"params", {{"value", 2502}}}},
                                   {{"id", "ot"}, {"type", "analysis.order_track"}, {"inputs", {{"in", "src.out"}, {"rpm", "rpm.out"}}},
                                    {"params", {{"samples_per_rev", 128}, {"revolutions", 8}}}},
                                   {{"id", "tsa"}, {"type", "analysis.tsa"}, {"inputs", {{"in", "ot.out"}}}, {"params", {{"average_frames", 4}}}},
                                   {{"id", "gear"}, {"type", "features.gear"}, {"inputs", {{"in", "tsa.out"}}}, {"params", {{"teeth", 12}}}},
                                   {{"id", "speed"}, {"type", "analysis.speed_estimate"}, {"inputs", {{"in", "src.out"}}},
                                    {"params", {{"window", 4096}, {"min_rpm", 600}, {"max_rpm", 3600}}}}}),
                         0});
    }

    for (const auto& c : cases) {
        CAPTURE(c.name);
        CAPTURE(c.pipeline.dump().substr(0, 200));
        CHECK(allocations(c.pipeline, c.fit, &covered) == 0);
    }

    // hardware blocks on the simulated board
    {
        auto sim = io::make_sim_backend(false, 83.3);
        io::set_backend(sim);
        const json p = pipeline({{{"id", "accel"}, {"type", "source.accel"}, {"params", {{"frame_size", 512}}}},
                                 {{"id", "tach"}, {"type", "source.tach"}},
                                 {{"id", "tf"}, {"type", "features.time"}, {"inputs", {{"in", "accel.out"}}}},
                                 {{"id", "thr"}, {"type", "detect.threshold"}, {"inputs", {{"in", "tf.out"}}},
                                  {"params", {{"feature", "rms"}, {"threshold", 0.01}}}},
                                 {{"id", "led"}, {"type", "output.gpio"}, {"params", {{"pin", 17}}}, {"inputs", {{"in", "thr.alarm"}}}},
                                 {{"id", "pwm"}, {"type", "output.pwm"}, {"inputs", {{"in", "thr.alarm"}}}}});
        CHECK(allocations(p, 0, &covered) == 0);
        io::set_backend(nullptr);
    }

    // source.udp, fed by a sender thread that does not allocate either
    {
        const json p = pipeline({{{"id", "udp"}, {"type", "source.udp"},
                                  {"params", {{"port", 31880}, {"bind", "127.0.0.1"}, {"fs", 51200}, {"frame_size", 512}}}},
                                 {{"id", "tf"}, {"type", "features.time"}, {"inputs", {{"in", "udp.out"}}}}});
        std::atomic<bool> stop{false};
        auto* sender = new signallab_test::UdpSender(31880);  // before counting starts
        std::thread tx([&] {
            float v[256];
            for (int i = 0; i < 256; ++i) v[i] = static_cast<float>(i % 17) * 0.1f;
            while (!stop.load()) {
                sender->send(v, sizeof v);
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
        });
        CHECK(allocations(p, 0, &covered) == 0);
        stop = true;
        tx.join();
        delete sender;
    }

    // source.udp_rows, fed with "SLR1" rows (3 channels) by a sender thread
    {
        const json p = pipeline({{{"id", "rows"}, {"type", "source.udp_rows"},
                                  {"params", {{"port", 31879}, {"bind", "127.0.0.1"}, {"channels", "a, b, c"}, {"rate", 1000}}}},
                                 {{"id", "thr"}, {"type", "detect.threshold"}, {"inputs", {{"in", "rows.out"}}},
                                  {"params", {{"feature", "a"}, {"threshold", 0.5}}}}});
        std::atomic<bool> stop{false};
        auto* sender = new signallab_test::UdpSender(31879);
        std::thread tx([&] {
            unsigned char d[16 + 12] = {'S', 'L', 'R', '1'};
            d[12] = 3;
            std::uint64_t seq = 0;
            while (!stop.load()) {
                ++seq;
                for (int b = 0; b < 8; ++b) d[4 + b] = static_cast<unsigned char>((seq >> (8 * b)) & 0xff);
                const float v[3] = {0.1f * static_cast<float>(seq % 7), 1.0f, 2.0f};
                std::memcpy(d + 16, v, sizeof v);  // little-endian hosts (x86, aarch64)
                sender->send(d, sizeof d);
                std::this_thread::sleep_for(std::chrono::microseconds(300));
            }
        });
        CHECK(allocations(p, 0, &covered) == 0);
        stop = true;
        tx.join();
        delete sender;
    }

    // which built-in blocks are not covered (output.recorder writes files; sources that
    // read whole files load them in prepare())
    std::vector<std::string> missing;
    for (const auto& id : blocks::builtin_registry().ids()) {
        if (!covered.count(id) && id != "output.recorder" && id != "source.recording" && id != "source.rows") missing.push_back(id);
    }
    CAPTURE(missing.size());
    for (const auto& m : missing) MESSAGE("not covered: " << m);
    CHECK(missing.empty());
}
