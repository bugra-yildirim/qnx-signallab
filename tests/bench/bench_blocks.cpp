// Block benchmark for the algorithm analysis (docs/process/ALGORITHM_ANALYSIS_PLAN.md, WP3 / WP4).
//
//   signallab-bench fft <n> <reps>
//       pocketfft as the blocks call it (a plan is built inside every call) against a plan
//       built once and reused; microseconds per transform.
//   signallab-bench pipeline <pipeline.json> [--fit N] [--warmup N] [--steps N]
//       runs the pipeline, then reports per block: mean / p50 / p99 / p99.9 / max time of
//       process(), and the number of operator-new allocations per step after warm-up.
//
// Output: one JSON object on stdout.
#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"

#include <nlohmann/json.hpp>

#include "pocketfft_hdronly.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
#include <vector>

namespace {
std::atomic<long long> g_allocs{0};
std::atomic<bool> g_counting{false};
}  // namespace

// operator new is replaced by malloc and delete by free, a matching pair GCC cannot see
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void* operator new(std::size_t n) {
    if (g_counting.load(std::memory_order_relaxed)) g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
using Clock = std::chrono::steady_clock;

double us_since(Clock::time_point t0) {
    return std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
}

double pct(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const double pos = q * static_cast<double>(v.size() - 1);
    const auto i = static_cast<std::size_t>(pos);
    const double f = pos - static_cast<double>(i);
    return i + 1 < v.size() ? v[i] * (1 - f) + v[i + 1] * f : v[i];
}

int bench_fft(std::size_t n, int reps) {
    std::vector<double> x(n), y(n);
    for (std::size_t i = 0; i < n; ++i) x[i] = std::sin(0.01 * static_cast<double>(i * i % 977));
    std::vector<std::complex<double>> out(n / 2 + 1);
    const pocketfft::shape_t shape{n};
    const pocketfft::stride_t si{static_cast<std::ptrdiff_t>(sizeof(double))};
    const pocketfft::stride_t so{static_cast<std::ptrdiff_t>(sizeof(std::complex<double>))};
    // as the blocks call it
    std::vector<double> t_call;
    for (int r = 0; r < reps; ++r) {
        const auto t0 = Clock::now();
        pocketfft::r2c(shape, si, so, {0}, pocketfft::FORWARD, x.data(), out.data(), 1.0);
        t_call.push_back(us_since(t0));
    }
    // plan built once (halfcomplex output; same work)
    pocketfft::detail::pocketfft_r<double> plan(n);
    std::vector<double> t_plan;
    for (int r = 0; r < reps; ++r) {
        std::copy(x.begin(), x.end(), y.begin());
        const auto t0 = Clock::now();
        plan.exec(y.data(), 1.0, true);
        t_plan.push_back(us_since(t0));
    }
    // plan construction alone
    std::vector<double> t_make;
    for (int r = 0; r < std::min(reps, 200); ++r) {
        const auto t0 = Clock::now();
        pocketfft::detail::pocketfft_r<double> p(n);
        t_make.push_back(us_since(t0));
        if (p.length() != n) return 1;
    }
    nlohmann::json j = {{"n", n},
                        {"call_us_p50", pct(t_call, 0.5)},
                        {"call_us_p99", pct(t_call, 0.99)},
                        {"reused_plan_us_p50", pct(t_plan, 0.5)},
                        {"reused_plan_us_p99", pct(t_plan, 0.99)},
                        {"plan_build_us_p50", pct(t_make, 0.5)}};
    std::cout << j.dump() << "\n";
    return 0;
}

int bench_pipeline(const std::string& path, std::uint64_t fit, int warmup, int steps) {
    signallab::sdk::Registry reg;
    signallab::blocks::register_builtin_blocks(reg);
    signallab::engine::Engine eng(reg);
    nlohmann::json pipeline = signallab::engine::read_json_file(path);
    eng.load(pipeline);
    if (fit > 0) {
        // as the runtime does: reload with what was learned
        const nlohmann::json learned = eng.fit(fit);
        for (auto& blk : pipeline["blocks"]) {
            const std::string id = blk.value("id", "");
            if (learned.contains(id)) blk["params"]["learned"] = learned[id];
        }
        eng.load(pipeline);
    }
    eng.reset();
    for (int i = 0; i < warmup; ++i) {
        if (!eng.step()) break;
    }
    const std::size_t nb = eng.size();
    std::vector<std::vector<double>> t(nb);
    std::vector<long long> allocs_per_step;
    std::vector<double> step_us;
    for (int s = 0; s < steps; ++s) {
        g_allocs = 0;
        g_counting = true;
        const auto t0 = Clock::now();
        const bool more = eng.step();
        const double dt = us_since(t0);
        g_counting = false;
        if (!more) break;
        step_us.push_back(dt);
        allocs_per_step.push_back(g_allocs.load());
        for (std::size_t b = 0; b < nb; ++b) t[b].push_back(eng.block_stats(b).last_us);
    }
    nlohmann::json blocks = nlohmann::json::array();
    for (std::size_t b = 0; b < nb; ++b) {
        double sum = 0;
        for (double v : t[b]) sum += v;
        blocks.push_back({{"id", eng.block_id(b)},
                          {"type", eng.block_type(b)},
                          {"mean_us", t[b].empty() ? 0.0 : sum / static_cast<double>(t[b].size())},
                          {"p50_us", pct(t[b], 0.5)},
                          {"p99_us", pct(t[b], 0.99)},
                          {"p999_us", pct(t[b], 0.999)},
                          {"max_us", t[b].empty() ? 0.0 : *std::max_element(t[b].begin(), t[b].end())}});
    }
    long long amax = 0, asum = 0;
    for (long long a : allocs_per_step) {
        amax = std::max(amax, a);
        asum += a;
    }
    nlohmann::json j = {{"pipeline", path},
                        {"steps", step_us.size()},
                        {"step_us_p50", pct(step_us, 0.5)},
                        {"step_us_p999", pct(step_us, 0.999)},
                        {"allocs_per_step_mean",
                         allocs_per_step.empty() ? 0.0 : static_cast<double>(asum) / static_cast<double>(allocs_per_step.size())},
                        {"allocs_per_step_max", amax},
                        {"blocks", blocks}};
    std::cout << j.dump() << "\n";
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc >= 4 && std::string(argv[1]) == "fft") {
            return bench_fft(std::stoul(argv[2]), std::stoi(argv[3]));
        }
        if (argc >= 3 && std::string(argv[1]) == "pipeline") {
            std::uint64_t fit = 0;
            int warmup = 50, steps = 1000;
            for (int i = 3; i + 1 < argc; i += 2) {
                const std::string a = argv[i];
                if (a == "--fit") fit = std::stoull(argv[i + 1]);
                else if (a == "--warmup") warmup = std::stoi(argv[i + 1]);
                else if (a == "--steps") steps = std::stoi(argv[i + 1]);
            }
            return bench_pipeline(argv[2], fit, warmup, steps);
        }
        std::fprintf(stderr, "usage: signallab-bench fft <n> <reps> | pipeline <file> [--fit N] [--warmup N] [--steps N]\n");
        return 2;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
