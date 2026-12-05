// Live mode: runs a pipeline continuously on the board, as a real-time loop, and serves
// telemetry and control over TCP (one client at a time, one JSON object per line).
//
//   signallab-runtime live <pipeline.json> [--board vboard|sim] [--port 5170] [--bind ADDR]
//                          [--prio 20] [--fit N] [--duration S] [--out DIR]
//                          [--sensor-timeout S] [--safe-misses N] [--watchdog-ms MS]
//                          [--telemetry-prio N] [--user NAME|UID] [--no-device]
//
// QNX: the runtime serves /dev/signallab (health, status, ctl; devctl) and, once set up,
// leaves root: it keeps only the ability to set priorities and runs as --user (default
// qnxuser; "root" keeps root). docs/adr/009-qnx-device-and-privileges.md.
//
// Safe state: the hardware outputs go to their configured safe state (and stay there until
// the operator acknowledges) when
//   - no sensor data arrives for --sensor-timeout seconds (default 3 frame periods),
//   - --safe-misses consecutive steps miss their deadline (default 3; 0 disables),
//   - the board refuses an output, or the run stops.
// Independently, the board's watchdog is kicked every step; if the runtime crashes or
// hangs, the board itself applies the same safe outputs after --watchdog-ms
// (default 3 frame periods + 100 ms; 0 disables).
//
// Threads:
//   real-time loop  SCHED_FIFO --prio; paced by the sensor (blocking read) or, for sources
//                   that do not pace themselves, by a periodic QNX timer pulse
//   telemetry       --telemetry-prio (default: loop priority - 2, below the loop but above
//                   ordinary load, so the operator keeps seeing data when the CPU is busy);
//                   formats snapshots handed over through a lock-free single-producer/
//                   single-consumer queue (the loop never allocates or blocks on it)
//   control         same priority as telemetry; accepts the client and executes its commands
//
// Protocol: docs/PROTOCOL.md.

#include "live.hpp"

#include "device.hpp"

#include "args.hpp"
#include "net.hpp"
#include "paths.hpp"

#include "signallab/blocks/builtin.hpp"
#include "signallab/build_info.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"
#include "signallab/util/log.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#endif
#if defined(__QNX__)
#include <sys/neutrino.h>
#include <sys/trace.h>
#include <time.h>
#endif

namespace signallab {
namespace runtime {
namespace {

// User trace event codes of a loop step (QNX tracelogger; docs/PROTOCOL.md)
constexpr int kTraceStepBegin = 100, kTraceStepEnd = 101;

using nlohmann::json;
using sdk::PortType;

std::atomic<bool> g_stop{false};
std::atomic<bool> g_ack{false};  // acknowledge latched alarms; executed by the real-time loop
extern "C" void on_signal(int) { g_stop.store(true); }

double now_s() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// ------------------------------------------------------------------ priority and pacing

bool set_realtime_priority(int prio, std::string& note) {
    if (prio <= 0) {
        note = "default priority";
        return true;
    }
#if defined(_WIN32)
    const bool ok = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0;
    note = ok ? "Windows THREAD_PRIORITY_HIGHEST (not real-time)" : "could not raise priority";
    return ok;
#else
    sched_param sp{};
    sp.sched_priority = prio;
    const int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    note = rc == 0 ? "SCHED_FIFO " + std::to_string(prio) : "SCHED_FIFO failed (" + std::to_string(rc) + ")";
    return rc == 0;
#endif
}

// Telemetry and control threads (POSIX only; on Windows they keep the default priority).
void set_service_priority(int prio) {
#if !defined(_WIN32)
    if (prio <= 0) return;
    sched_param sp{};
    sp.sched_priority = prio;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
#else
    (void)prio;
#endif
}

// Paces sources that do not wait for data themselves (generator, recording).
class Pacer {
public:
    Pacer(double period_s, int prio) : period_(period_s) {
#if defined(__QNX__)
        chid_ = ChannelCreate(_NTO_CHF_PRIVATE);
        coid_ = ConnectAttach(0, 0, chid_, _NTO_SIDE_CHANNEL, 0);
        sigevent ev;
        SIGEV_PULSE_INIT(&ev, coid_, prio > 0 ? prio : SIGEV_PULSE_PRIO_INHERIT, _PULSE_CODE_MINAVAIL, 0);
        if (timer_create(CLOCK_MONOTONIC, &ev, &timer_) == -1) throw std::runtime_error("timer_create failed");
        itimerspec its{};
        const long long ns = static_cast<long long>(period_s * 1e9);
        its.it_value.tv_sec = static_cast<time_t>(ns / 1000000000LL);
        its.it_value.tv_nsec = static_cast<long>(ns % 1000000000LL);
        its.it_interval = its.it_value;
        timer_settime(timer_, 0, &its, nullptr);
#else
        (void)prio;
        next_ = std::chrono::steady_clock::now();
#endif
    }
    ~Pacer() {
#if defined(__QNX__)
        timer_delete(timer_);
        ConnectDetach(coid_);
        ChannelDestroy(chid_);
#endif
    }
    void wait() {
#if defined(__QNX__)
        _pulse p;
        MsgReceivePulse(chid_, &p, sizeof p, nullptr);
#else
        next_ += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(period_));
        std::this_thread::sleep_until(next_);
#endif
    }
    const char* mechanism() const {
#if defined(__QNX__)
        return "QNX timer pulse (timer_create + SIGEV_PULSE + MsgReceivePulse)";
#else
        return "std::this_thread::sleep_until";
#endif
    }

private:
    double period_;
#if defined(__QNX__)
    int chid_ = -1, coid_ = -1;
    timer_t timer_{};
#else
    std::chrono::steady_clock::time_point next_;
#endif
};

// ------------------------------------------------------------------ telemetry hand-over

struct PortView {
    std::string ref;
    PortType type;
    const sdk::Buffer* buf;
    std::size_t stride;
    std::size_t out_size;
};

// Why the outputs are in their safe state (codes keep the real-time loop allocation-free).
enum class SafeCause : int { None = 0, SensorTimeout, DeadlineMisses, BoardError, PipelineError, Stopped, BadData, WatchdogTripped };

const char* safe_cause_text(SafeCause c) {
    switch (c) {
        case SafeCause::SensorTimeout: return "sensor data stopped";
        case SafeCause::DeadlineMisses: return "consecutive deadline misses";
        case SafeCause::BoardError: return "board refused an output";
        case SafeCause::WatchdogTripped: return "board watchdog tripped";
        case SafeCause::PipelineError: return "pipeline error";
        case SafeCause::Stopped: return "stopped";
        case SafeCause::BadData: return "bad data";
        default: return "";
    }
}

struct Snapshot {
    std::uint64_t step = 0;
    double t_s = 0, proc_us = 0, interval_us = 0;
    std::uint64_t misses = 0;
    SafeCause safe = SafeCause::None;
    bool data = true;  // false for a step without sensor data (timeout)
    std::vector<std::vector<double>> values;
    std::vector<unsigned char> active, valid;
};

// Single producer (real-time loop), single consumer (telemetry thread). All storage is
// allocated up front; push never allocates and never waits.
class SnapshotQueue {
public:
    void init(std::size_t slots, const std::vector<PortView>& ports) {
        slots_.resize(slots);
        for (auto& s : slots_) {
            s.values.resize(ports.size());
            for (std::size_t i = 0; i < ports.size(); ++i) s.values[i].assign(ports[i].out_size, 0.0);
            s.active.assign(ports.size(), 0);
            s.valid.assign(ports.size(), 0);
        }
    }
    Snapshot* begin_push() {
        const std::size_t h = head_.load(std::memory_order_relaxed);
        if ((h + 1) % slots_.size() == tail_.load(std::memory_order_acquire)) return nullptr;
        return &slots_[h];
    }
    void commit_push() { head_.store((head_.load(std::memory_order_relaxed) + 1) % slots_.size(), std::memory_order_release); }
    Snapshot* front() {
        const std::size_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) return nullptr;
        return &slots_[t];
    }
    void pop() { tail_.store((tail_.load(std::memory_order_relaxed) + 1) % slots_.size(), std::memory_order_release); }

private:
    std::vector<Snapshot> slots_;
    std::atomic<std::size_t> head_{0}, tail_{0};
};

// ------------------------------------------------------------------ client connection

class Client {
public:
    void set(net::socket_t s) {
        std::lock_guard<std::mutex> l(m_);
        s_ = s;
    }
    void clear() {
        std::lock_guard<std::mutex> l(m_);
        s_ = net::kInvalid;
    }
    bool connected() {
        std::lock_guard<std::mutex> l(m_);
        return s_ != net::kInvalid;
    }
    void send(const json& j) {
        std::lock_guard<std::mutex> l(m_);
        if (s_ == net::kInvalid) return;
        if (!net::send_all(s_, j.dump() + "\n")) net::shutdown_socket(s_);
    }
    void shutdown() {
        std::lock_guard<std::mutex> l(m_);
        net::shutdown_socket(s_);
    }

private:
    std::mutex m_;
    net::socket_t s_ = net::kInvalid;
};

const char* type_name(PortType t) { return sdk::to_string(t); }

json percentiles(std::vector<double> v) {
    if (v.empty()) return nullptr;
    std::sort(v.begin(), v.end());
    const double last = static_cast<double>(v.size() - 1);
    auto q = [&](double p) { return v[static_cast<std::size_t>(std::min(last, std::floor(p * last)))]; };
    double sum = 0;
    for (double x : v) sum += x;
    return {{"n", v.size()}, {"mean", sum / static_cast<double>(v.size())}, {"p50", q(0.50)}, {"p95", q(0.95)},
            {"p99", q(0.99)}, {"max", v.back()}, {"min", v.front()}};
}

}  // namespace

int cmd_live(const std::vector<std::string>& args) {
    std::string pipeline_path, out_dir, board_kind;
    int port = 5170, prio = 20, telemetry_prio = -1;
    std::uint64_t fit_steps = 0;
    double duration = 0;
    double sensor_timeout = -1, watchdog_ms = -1;
    int safe_misses = 3;
    int safe_bad = 3;  // consecutive steps with non-finite data before the safe state (0 = never)
    // Safety options given on the command line win over the pipeline's "runtime" section.
    bool cli_timeout = false, cli_watchdog = false, cli_misses = false, cli_bad = false;
    std::string run_user, bind_addr;
    bool use_device = true;
#if defined(_WIN32)
    const long long kPrioMax = 255;  // only "above 0" matters on Windows (THREAD_PRIORITY_HIGHEST)
#else
    const long long kPrioMax = sched_get_priority_max(SCHED_FIFO);
#endif
#if defined(__QNX__)
    board_kind = "vboard";
#else
    board_kind = "sim";
#endif
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& a = args[i];
        auto next = [&](const char* name) -> std::string {
            if (i + 1 >= args.size()) throw std::invalid_argument(std::string(name) + " needs a value");
            return args[++i];
        };
        using runtime_args::number;
        using runtime_args::whole;
        if (a == "--board") board_kind = next("--board");
        else if (a == "--port") port = static_cast<int>(whole(a, next("--port"), 0, 65535));
        else if (a == "--bind") bind_addr = next("--bind");
        else if (a == "--prio") prio = static_cast<int>(whole(a, next("--prio"), 0, kPrioMax));
        else if (a == "--telemetry-prio") telemetry_prio = static_cast<int>(whole(a, next("--telemetry-prio"), 0, kPrioMax));
        else if (a == "--fit") fit_steps = static_cast<std::uint64_t>(whole(a, next("--fit"), 0, 1000000000LL));
        else if (a == "--duration") duration = number(a, next("--duration"), 0, 1e9, true);  // omit it to run until stopped
        else if (a == "--out") out_dir = next("--out");
        else if (a == "--sensor-timeout") sensor_timeout = number(a, next("--sensor-timeout"), 0, 3600, true), cli_timeout = true;
        else if (a == "--safe-misses") safe_misses = static_cast<int>(whole(a, next("--safe-misses"), 0, 1000000)), cli_misses = true;
        else if (a == "--safe-bad-data") safe_bad = static_cast<int>(whole(a, next("--safe-bad-data"), 0, 1000000)), cli_bad = true;
        else if (a == "--watchdog-ms") watchdog_ms = number(a, next("--watchdog-ms"), 0, 3600000), cli_watchdog = true;
        else if (a == "--user") run_user = next("--user");
        else if (a == "--no-device") use_device = false;
        else if (!a.empty() && a[0] == '-') throw std::invalid_argument("unknown option " + a);
        else if (pipeline_path.empty()) pipeline_path = a;
        else throw std::invalid_argument("unexpected argument " + a);
    }
    if (pipeline_path.empty()) throw std::invalid_argument("live needs a pipeline file");
    if (!bind_addr.empty() && !net::is_ipv4(bind_addr)) {
        throw std::invalid_argument("--bind: '" + bind_addr + "' is not an IPv4 address");
    }
    {
        std::string why;
        if (!user_known(run_user, &why)) throw std::invalid_argument(why);
    }
    util::log_init("signallab-runtime");
    if (telemetry_prio < 0) telemetry_prio = prio > 2 ? prio - 2 : 0;

    // Board
    if (board_kind == "vboard") io::set_backend(io::make_vboard_backend());
    else if (board_kind == "sim") io::set_backend(io::make_sim_backend(true));
    else if (board_kind != "none") throw std::invalid_argument("--board must be vboard, sim or none");
    auto board = io::backend();
    // A previous run may have left the watchdog armed or tripped: start from a clean board.
    if (board) {
        try {
            board->command("watchdog 0");
        } catch (const std::exception& e) {
            util::logf("warning: cannot reset the board watchdog: %s\n", e.what());
        }
    }

    // Pipeline (+ optional learning on live data)
    json pipeline = engine::read_json_file(pipeline_path);
    resolve_paths(pipeline, pipeline_path, out_dir.empty() ? std::string(".") : out_dir, "");
    if (pipeline.contains("runtime")) {
        // Pipeline-level safety settings, the defaults of --safe-bad-data, --safe-misses,
        // --sensor-timeout and --watchdog-ms (see docs/PROTOCOL.md).
        const json& rt = pipeline["runtime"];
        if (!rt.is_object()) throw sdk::ConfigError("pipeline 'runtime' must be an object");
        auto num = [&](const char* key, double lo, double hi, bool whole_number) {
            const json& v = rt[key];
            if (!v.is_number() || (whole_number && !v.is_number_integer())) throw sdk::ConfigError(std::string("pipeline runtime.") + key + (whole_number ? " must be a whole number" : " must be a number"));
            const double d = v.get<double>();
            if (!(d >= lo && d <= hi)) {
                throw sdk::ConfigError(std::string("pipeline runtime.") + key + " must be in [" + std::to_string(lo) + ", " +
                                       std::to_string(hi) + "]");
            }
            return d;
        };
        for (auto it = rt.begin(); it != rt.end(); ++it) {
            const std::string& k = it.key();
            if (k == "safe_bad_data") {
                const double v = num("safe_bad_data", 0, 1000000, true);
                if (!cli_bad) safe_bad = static_cast<int>(v);
            } else if (k == "safe_misses") {
                const double v = num("safe_misses", 0, 1000000, true);
                if (!cli_misses) safe_misses = static_cast<int>(v);
            } else if (k == "sensor_timeout_s") {
                const double v = num("sensor_timeout_s", 0, 3600, false);
                if (!cli_timeout) sensor_timeout = v;
            } else if (k == "watchdog_ms") {
                const double v = num("watchdog_ms", 0, 3600000, false);
                if (!cli_watchdog) watchdog_ms = v;
            } else {
                throw sdk::ConfigError("pipeline runtime: unknown setting '" + k +
                                       "' (safe_bad_data, safe_misses, sensor_timeout_s, watchdog_ms)");
            }
        }
    }
    engine::Engine eng(blocks::builtin_registry());
    eng.load(pipeline);
    json learned = nullptr;
    if (fit_steps > 0) {
        util::logf("learning a healthy baseline from %llu frames...\n",
                     static_cast<unsigned long long>(fit_steps));
        learned = eng.fit(fit_steps);
        for (auto& b : pipeline["blocks"]) {
            const std::string id = b.value("id", "");
            if (learned.contains(id)) b["params"]["learned"] = learned[id];
        }
        eng.load(pipeline);
    }
    const auto unready = eng.unready_blocks();
    if (!unready.empty()) {
        std::string msg = "pipeline not ready:";
        for (const auto& u : unready) msg += " [" + u + "]";
        throw sdk::ConfigError(msg);
    }
    for (const auto& id : eng.non_realtime_blocks()) {
        util::logf("warning: block '%s' is not real-time safe (file I/O in the loop)\n", id.c_str());
    }
    const double period = eng.frame_period_s();
    if (!(period > 0)) throw sdk::ConfigError("pipeline has no frame source; cannot determine the loop period");
    const bool self_paced = eng.self_paced();
    if (sensor_timeout < 0) sensor_timeout = 3.0 * period;
    if (watchdog_ms < 0) watchdog_ms = 3.0 * period * 1000.0 + 100.0;
    if (watchdog_ms > 0 && watchdog_ms <= period * 1000.0) {
        // The loop kicks once per step: a shorter timeout would trip on every step.
        throw std::invalid_argument("--watchdog-ms must be 0 (off) or longer than the frame period (" +
                                    runtime_args::fmt(period * 1000.0) + " ms)");
    }
    if (board) board->set_read_timeout(sensor_timeout);

    // Board watchdog: the safe outputs of the pipeline's output blocks now; it is armed right
    // before the first step, so a slow setup (threads, /dev/signallab, privileges) cannot trip it.
    bool watchdog = false;
    if (board && watchdog_ms > 0) {
        try {
            for (const auto& b : eng.resolved_pipeline()["blocks"]) {
                const std::string type = b.value("type", "");
                const auto& p = b["params"];
                if (type == "output.gpio") {
                    const bool on = p.value("safe_state", "off") == "on";
                    const bool high = p.value("active_high", true);
                    board->command("safe_pin " + std::to_string(p.value("pin", 0)) + " " + ((on == high) ? "1" : "0"));
                } else if (type == "output.pwm") {
                    board->command("safe_pwm " + std::to_string(p.value("safe_duty", 40.0)));
                }
            }
            watchdog = true;
        } catch (const std::exception& e) {
            util::logf("warning: board watchdog not available: %s\n", e.what());
        }
    }

    // Telemetry ports: everything except intermediate frames; source frames decimated.
    std::vector<PortView> ports;
    for (std::size_t i = 0; i < eng.size(); ++i) {
        const auto& info = eng.block_info(i);
        for (std::size_t p = 0; p < eng.output_count(i); ++p) {
            const auto& buf = eng.output(i, p);
            const bool is_source = info.inputs.empty();
            if (buf.shape.type == PortType::Frame && !is_source) continue;
            PortView v{eng.block_id(i) + "." + info.outputs[p].name, buf.shape.type, &buf, 1, buf.data.size()};
            if (buf.shape.type == PortType::Frame) {
                // Full resolution up to 2048 samples (recording in Studio), decimated above.
                v.stride = buf.data.size() <= 2048 ? 1 : (buf.data.size() + 1023) / 1024;
                v.out_size = (buf.data.size() + v.stride - 1) / v.stride;
            }
            ports.push_back(v);
        }
    }
    SnapshotQueue queue;
    queue.init(64, ports);

    const auto bi = build_info();
    json hello = {{"type", "hello"},
                  {"proto", 1},
                  {"pipeline", pipeline.value("name", "")},
                  {"platform", {{"system", bi.target_system}, {"processor", bi.target_processor},
                                {"compiler", bi.compiler_id + " " + bi.compiler_version}, {"version", bi.version}}},
                  {"board", board ? board->name() : "none"},
                  {"frame_period_s", period},
                  {"self_paced", self_paced},
                  {"safety", {{"sensor_timeout_ms", sensor_timeout * 1000.0},
                              {"safe_after_misses", safe_misses},
                              {"safe_after_bad_steps", safe_bad},
                              {"watchdog_ms", watchdog ? watchdog_ms : 0.0}}},
                  {"telemetry_priority", telemetry_prio},
                  {"pins", json::array()},
                  {"ports", json::array()}};
    if (!learned.is_null()) hello["learned"] = learned;

    // State for /dev/signallab: the value the first alarm block watches, the RUL, the alarms.
    LiveState live_state;
    live_state.pipeline = pipeline.value("name", "");
    live_state.period_s = period;
    live_state.priority = prio;
    live_state.safe_text = [](int c) { return std::string(safe_cause_text(static_cast<SafeCause>(c))); };
    const sdk::Buffer* score_buf = nullptr;
    const sdk::Buffer* rul_buf = nullptr;
    const sdk::Buffer* due_buf = nullptr;
    std::vector<const sdk::Buffer*> alarm_bufs;
    for (std::size_t i = 0; i < eng.size(); ++i) {
        const auto& info = eng.block_info(i);
        const std::string& type = eng.block_type(i);
        for (std::size_t p = 0; p < eng.output_count(i); ++p) {
            const auto& buf = eng.output(i, p);
            const std::string& pname = info.outputs[p].name;
            if (!score_buf && (type == "detect.threshold" || type == "detect.limit") && pname == "value") score_buf = &buf;
            if (info.category == "Detect" && buf.shape.type == PortType::Event) alarm_bufs.push_back(&buf);
            if (type == "prognosis.rul" && pname == "out" && !rul_buf) rul_buf = &buf;
            if (type == "prognosis.rul" && buf.shape.type == PortType::Event && !due_buf) due_buf = &buf;
        }
    }
    for (const auto& p : eng.pins()) {
        hello["pins"].push_back({{"gpio", p.gpio}, {"block", p.block}, {"function", p.function}, {"output", p.output}});
    }
    for (const auto& v : ports) {
        json pj = {{"ref", v.ref}, {"type", type_name(v.type)}, {"size", v.out_size}, {"rate", v.buf->shape.rate}};
        if (v.type == PortType::Features) pj["names"] = v.buf->shape.names;
        if (v.type == PortType::Frame) pj["stride"] = v.stride;
        hello["ports"].push_back(pj);
    }

    // Shared counters (read by the control thread for status replies)
    std::atomic<std::uint64_t> steps{0}, misses{0}, telemetry_drops{0}, safe_events{0};
    std::atomic<int> safe_cause{0};

    // Live tuning: other threads queue a request and wait for the loop, which applies it
    // between two steps (never inside a step; it does not wait for the lock).
    struct TuneRequest {
        std::string block, key;
        json value;
        std::promise<std::string> done;
    };
    std::mutex tuneMutex;
    std::vector<std::shared_ptr<TuneRequest>> tuneQueue;
    auto tune = [&](const std::string& block, const std::string& key, const json& value) -> std::string {
        auto r = std::make_shared<TuneRequest>();
        r->block = block;
        r->key = key;
        r->value = value;
        auto f = r->done.get_future();
        {
            std::lock_guard<std::mutex> lock(tuneMutex);
            tuneQueue.push_back(r);
        }
        if (f.wait_for(std::chrono::seconds(3)) != std::future_status::ready) return "the loop did not take the change (not running?)";
        return f.get();
    };

    // ---- network threads: below the loop, above ordinary load (QNX; Windows keeps them normal)
    net::startup();
    const net::socket_t listener = port > 0 ? net::listen_tcp(port, bind_addr) : net::kInvalid;
    Client client;

    std::atomic<bool> closing{false};  // set by the main thread once the summary is sent
    std::thread control([&] {
        util::set_thread_name("control");
        set_service_priority(telemetry_prio);
        if (listener == net::kInvalid) return;
        // One client at a time. The listener and the client are watched together (200 ms
        // steps), so a second client is told at once that the port is busy, and the thread
        // notices `closing` (on Windows a blocked recv does not return when another thread
        // shuts the socket down). The client stays until it leaves or the summary is sent, so a
        // "stop" command still receives the summary.
        net::socket_t c = net::kInvalid;
        std::string buffer, line;
        bool skipping = false;
        auto drop = [&] {
            client.clear();
            net::close_socket(c);
            c = net::kInvalid;
            buffer.clear();
            skipping = false;
        };
        while (!closing.load()) {
            if (c == net::kInvalid && g_stop.load()) break;
            bool newcomer = false, data = false;
            if (net::wait_readable(listener, c, 200, &newcomer, &data) < 0) break;
            if (newcomer) {
                const net::socket_t n = net::accept_client(listener);
                if (n == net::kInvalid) break;
                if (c != net::kInvalid) {  // busy: say so and close
                    net::send_all(n, json{{"type", "reply"}, {"ok", false}, {"error", "another client is connected"}}.dump() + "\n");
                    net::close_socket(n);
                } else {
                    c = n;
                    client.set(c);
                    client.send(hello);
                }
            }
            if (!data || c == net::kInvalid) continue;
            if (net::recv_some(c, buffer) <= 0) {
                drop();
                continue;
            }
            if (skipping) {  // the rest of a refused long line
                const auto nl = buffer.find('\n');
                if (nl == std::string::npos) {
                    buffer.clear();
                    continue;
                }
                buffer.erase(0, nl + 1);
                skipping = false;
            }
            if (buffer.size() > net::kMaxLine && buffer.find('\n') == std::string::npos) {
                client.send({{"type", "reply"}, {"ok", false},
                             {"error", "line longer than " + std::to_string(net::kMaxLine) + " bytes: ignored"}});
                buffer.clear();
                skipping = true;
                continue;
            }
            for (std::size_t nl; c != net::kInvalid && (nl = buffer.find('\n')) != std::string::npos;) {
                line = buffer.substr(0, nl);
                buffer.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                json reply = {{"type", "reply"}, {"ok", true}};
                try {
                    const json cmd = json::parse(line);
                    const std::string name = cmd.value("cmd", "");
                    reply["cmd"] = name;
                    if (name == "board") {
                        if (!board) throw std::runtime_error("no board");
                        board->command(cmd.at("line").get<std::string>());
                    } else if (name == "status") {
                        reply["steps"] = steps.load();
                        reply["deadline_misses"] = misses.load();
                        reply["telemetry_drops"] = telemetry_drops.load();
                        reply["safe_state"] = safe_cause_text(static_cast<SafeCause>(safe_cause.load()));
                        reply["privileges"] = live_state.privileges;
                        if (board) reply["board"] = json::parse(board->status_json());
                    } else if (name == "set") {
                        const std::string err = tune(cmd.at("block").get<std::string>(), cmd.at("param").get<std::string>(), cmd.at("value"));
                        if (!err.empty()) throw std::runtime_error(err);
                        reply["block"] = cmd["block"];
                        reply["param"] = cmd["param"];
                        reply["value"] = cmd["value"];
                    } else if (name == "ack") {
                        g_ack.store(true);
                    } else if (name == "stop") {
                        g_stop.store(true);
                    } else if (name != "ping") {
                        throw std::runtime_error("unknown command '" + name + "'");
                    }
                } catch (const std::exception& e) {
                    reply["ok"] = false;
                    reply["error"] = e.what();
                }
                client.send(reply);
            }
        }
        if (c != net::kInvalid) drop();
    });

    std::thread telemetry([&] {
        util::set_thread_name("telemetry");
        set_service_priority(telemetry_prio);
        double last_board = 0;
        while (!g_stop.load()) {
            Snapshot* s = queue.front();
            if (!s) {
                if (board && client.connected() && now_s() - last_board > 0.5) {
                    last_board = now_s();
                    try {
                        client.send({{"type", "board"}, {"status", json::parse(board->status_json())}});
                    } catch (const std::exception&) {
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            if (client.connected()) {
                json j = {{"type", "frame"}, {"step", s->step}, {"t", s->t_s}, {"proc_us", s->proc_us},
                          {"interval_us", s->interval_us}, {"misses", s->misses}, {"data", s->data}};
                if (s->safe != SafeCause::None) j["safe"] = safe_cause_text(s->safe);
                json pj = json::object();
                for (std::size_t i = 0; i < ports.size(); ++i) {
                    if (!s->valid[i]) continue;
                    const auto& vals = s->values[i];
                    switch (ports[i].type) {
                        case PortType::Scalar: pj[ports[i].ref] = {{"v", vals[0]}}; break;
                        case PortType::Event: pj[ports[i].ref] = {{"active", s->active[i] != 0}, {"v", vals[0]}}; break;
                        default: pj[ports[i].ref] = {{"v", vals}}; break;
                    }
                }
                j["ports"] = std::move(pj);
                client.send(j);
            }
            queue.pop();
        }
    });

    // Stops and joins the network threads, also when setup fails below (a joinable std::thread
    // destroyed by an exception would abort the process).
    bool threads_stopped = false;
    auto stop_threads = [&] {
        if (threads_stopped) return;
        threads_stopped = true;
        g_stop.store(true);
        closing.store(true);
        client.shutdown();
        net::shutdown_socket(listener);
        telemetry.join();
        control.join();
        net::close_socket(listener);
    };
    struct StopGuard {
        std::function<void()> f;
        ~StopGuard() { f(); }
    } stop_guard{stop_threads};

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    // ---- real-time loop
    std::string prio_note;
    util::set_thread_name("rt-loop");
    if (!set_realtime_priority(prio, prio_note)) {
        // A monitoring loop without its priority is not the system the user asked for.
        throw std::runtime_error("cannot run the loop at --prio " + std::to_string(prio) + ": " + prio_note +
                                 " (run as root, or pass --prio 0 for the default priority)");
    }
    std::unique_ptr<Pacer> pacer;
    if (!self_paced) pacer = std::make_unique<Pacer>(period, prio);
    const std::string pacing = self_paced ? "source (blocking read: the board's sample clock or an incoming stream)" : pacer->mechanism();

    DeviceServer device;
    std::string device_note = "off";
    if (use_device) {
        std::string why;
        device.set_tuner([&](const std::string& b, const std::string& k, double v) { return tune(b, k, json(v)); });
        if (device.start(&live_state, telemetry_prio, [] { g_ack.store(true); }, [] { g_stop.store(true); }, &why)) {
            device_note = "/dev/signallab";
        } else {
            device_note = why;
        }
    }
    {
        int uid = -1;
        std::string note;
        if (!drop_privileges(run_user, &uid, &note)) throw std::runtime_error("cannot drop privileges: " + note);
        live_state.uid.store(uid);
        live_state.privileges = note;
        util::logf("device: %s; running as %s\n", device_note.c_str(), note.c_str());
    }
    util::logf("'%s' on board '%s', period %.1f ms, %s, paced by %s, port %d\n",
                 pipeline.value("name", "").c_str(), board ? board->name().c_str() : "none", period * 1000.0,
                 prio_note.c_str(), pacing.c_str(), port);

    const std::size_t cap = 1u << 20;
    std::vector<double> proc_samples, interval_samples;
    proc_samples.reserve(cap);
    interval_samples.reserve(cap);
    const double t_start = now_s();
    double prev_arrival = -1;
    int consecutive_misses = 0;
    int consecutive_bad = 0;
    std::vector<unsigned char> was_active(ports.size(), 0);  // event transitions go to the log
    SafeCause cause = SafeCause::None;
    std::vector<json> safe_log;  // filled only on the (rare) transitions
    safe_log.reserve(64);
    auto enter_safe = [&](SafeCause c, const char* detail) {
        if (cause != SafeCause::None) return;
        cause = c;
        safe_cause.store(static_cast<int>(c));
        safe_events.fetch_add(1);
        try {
            eng.enter_safe_state(safe_cause_text(c));
        } catch (const std::exception& e) {
            util::logf("safe state: %s\n", e.what());
        }
        if (safe_log.size() < 64) safe_log.push_back({{"t_s", now_s() - t_start}, {"cause", safe_cause_text(c)}, {"detail", detail}});
        util::logf("SAFE STATE (%s): %s\n", safe_cause_text(c), detail);
    };
    auto push_gap = [&](double t) {
        if (Snapshot* s = queue.begin_push()) {
            s->step = eng.steps();
            s->t_s = t - t_start;
            s->proc_us = 0;
            s->interval_us = 0;
            s->misses = misses.load();
            s->safe = cause;
            s->data = false;
            for (std::size_t i = 0; i < ports.size(); ++i) s->valid[i] = 0;
            queue.commit_push();
        }
    };

    bool shortWait = false;  // a sensor timeout happened: the reads wait one period until data returns
    // The loop kicks the board watchdog every step once it is armed. A self-paced pipeline (an
    // incoming stream) arms it after its first step: until the first data arrives the loop
    // waits in the source (its start-up wait), which is not a stalled loop.
    bool armed = false;
    auto arm_watchdog = [&]() {
        try {
            board->command("watchdog " + std::to_string(watchdog_ms));
            armed = true;
        } catch (const std::exception& e) {
            util::logf("warning: board watchdog not available: %s\n", e.what());
            watchdog = false;
        }
    };
    if (watchdog && !self_paced) arm_watchdog();
    else if (watchdog) util::logf("waiting for the first data; the board watchdog is armed with it\n");
    while (!g_stop.load()) {
        live_state.safe.store(static_cast<int>(cause), std::memory_order_relaxed);
        if (duration > 0 && now_s() - t_start >= duration) break;
        if (pacer) pacer->wait();
        if (watchdog && armed) {
            try {
                board->command("kick");
            } catch (const std::exception& e) {
                // The board refuses kicks once its watchdog has tripped (EPERM on QNX): the loop got
                // no CPU for longer than the watchdog timeout, and the board now holds the safe
                // outputs. Any other failure means the board itself is gone or broken.
                const std::string what = e.what();
                if (what.find("tripped") != std::string::npos || what.find("not permitted") != std::string::npos) {
                    enter_safe(SafeCause::WatchdogTripped,
                               "the loop was not served for longer than the watchdog timeout; acknowledge to re-arm");
                } else {
                    enter_safe(SafeCause::BoardError, e.what());
                }
            }
        }
        if (tuneMutex.try_lock()) {  // live tuning between steps
            std::vector<std::shared_ptr<TuneRequest>> todo;
            todo.swap(tuneQueue);
            tuneMutex.unlock();
            for (auto& r : todo) {
                const std::string err = eng.set_param(r->block, r->key, r->value);
                if (err.empty()) util::logf("parameter %s.%s = %s\n", r->block.c_str(), r->key.c_str(), r->value.dump().c_str());
                else util::logf("parameter %s.%s refused: %s\n", r->block.c_str(), r->key.c_str(), err.c_str());
                r->done.set_value(err);
            }
        }
        if (g_ack.exchange(false)) {
            for (std::size_t i = 0; i < eng.size(); ++i) {
                if (eng.block_type(i) == "detect.threshold" || eng.block_type(i) == "detect.limit") eng.reset_block(eng.block_id(i));
            }
            if (cause != SafeCause::None) {
                try {
                    // re-arm first: it clears a trip, so the board accepts the outputs again
                    if (watchdog) board->command("watchdog " + std::to_string(watchdog_ms));
                    eng.leave_safe_state();
                    cause = SafeCause::None;
                    safe_cause.store(0);
                    consecutive_misses = 0;
                    consecutive_bad = 0;
                    util::logf("safe state cleared by the operator\n");
                } catch (const std::exception& e) {
                    util::logf("cannot leave the safe state: %s\n", e.what());
                }
            }
        }
        const double t0 = now_s();
        try {
#if defined(__QNX__)
            // QNX system profiler: step begin / end as user events (Studio's timing trace reads
            // them from a tracelogger capture; without a capture running they cost a kernel call)
            trace_logi(kTraceStepBegin, static_cast<unsigned>(eng.steps()), 0);
            const bool more = eng.step();
            trace_logi(kTraceStepEnd, static_cast<unsigned>(eng.steps()), 0);
            if (!more) break;
#else
            if (!eng.step()) break;
#endif
        } catch (const io::SensorTimeout& e) {
            enter_safe(SafeCause::SensorTimeout, e.what());
            push_gap(now_s());
            prev_arrival = -1;
            // Already safe: until data returns, wait one period per step, not the whole sensor
            // timeout, so the board watchdog is kicked well inside its timeout.
            if (board && !shortWait && period < sensor_timeout) {
                board->set_read_timeout(period);
                shortWait = true;
            }
            continue;
        } catch (const std::exception& e) {
            const std::string what = e.what();
            enter_safe(what.find("watchdog") != std::string::npos || what.find("GPIO") != std::string::npos ||
                               what.find("pwm") != std::string::npos
                           ? SafeCause::BoardError
                           : SafeCause::PipelineError,
                       e.what());
            push_gap(now_s());
            if (!self_paced) continue;
            std::this_thread::sleep_for(std::chrono::duration<double>(period));  // do not spin on a persistent error
            continue;
        }
        if (watchdog && !armed) arm_watchdog();
        if (shortWait) {  // data flows again: the full sensor timeout detects the next stop
            board->set_read_timeout(sensor_timeout);
            shortWait = false;
        }
        double src_us = 0, proc_us = 0;
        for (std::size_t i = 0; i < eng.size(); ++i) {
            const double us = eng.block_stats(i).last_us;
            (eng.block_info(i).inputs.empty() ? src_us : proc_us) += us;
        }
        const double arrival = t0 + src_us * 1e-6;
        const double interval_us = prev_arrival > 0 ? (arrival - prev_arrival) * 1e6 : period * 1e6;
        prev_arrival = arrival;
        for (std::size_t i = 0; i < ports.size(); ++i) {
            if (ports[i].type != PortType::Event) continue;
            const auto* b = ports[i].buf;
            if (!b->valid || b->step != eng.steps()) continue;
            const unsigned char a = b->active ? 1 : 0;
            if (a != was_active[i]) {
                util::logf("%s %s (value %.3g, step %llu)", ports[i].ref.c_str(), a ? "raised" : "cleared", b->data[0],
                           static_cast<unsigned long long>(eng.steps()));
                was_active[i] = a;
            }
        }
        if (eng.last_step_bad()) {
            if (safe_bad > 0 && ++consecutive_bad >= safe_bad && cause == SafeCause::None) {
                const std::string why = "non-finite output of block '" + eng.bad_data_block() + "'";
                enter_safe(SafeCause::BadData, why.c_str());
            }
        } else {
            consecutive_bad = 0;
        }
        // A deadline is missed when the step's work overruns the period, or when the step itself
        // comes more than one period late (the loop was starved of CPU and the data waited). A
        // late step counts every release it skipped: a loop starved for 15 s at 100 ms has missed
        // about 150 deadlines, not one (a starved thread cannot count its own missing steps).
        std::uint64_t missed = proc_us > period * 1e6 ? 1 : 0;
        if (interval_us > 2.0 * period * 1e6) {
            missed += static_cast<std::uint64_t>(std::max(1.0, std::round(interval_us / (period * 1e6)) - 1.0));
        }
        if (missed > 0) {
            misses.fetch_add(missed);
            consecutive_misses += static_cast<int>(std::min<std::uint64_t>(missed, 1000000)) - 1;
            if (safe_misses > 0 && ++consecutive_misses >= safe_misses) {
                enter_safe(SafeCause::DeadlineMisses, "steps overran the frame period or came more than a period late");
            }
        } else {
            consecutive_misses = 0;
        }
        steps.fetch_add(1);
        {
            auto& ls = live_state;
            ls.steps.store(steps.load(), std::memory_order_relaxed);
            ls.misses.store(misses.load(), std::memory_order_relaxed);
            ls.t_s.store(arrival - t_start, std::memory_order_relaxed);
            ls.loop_us.store(proc_us, std::memory_order_relaxed);
            if (proc_us > ls.loop_max_us.load(std::memory_order_relaxed)) ls.loop_max_us.store(proc_us, std::memory_order_relaxed);
            if (score_buf && score_buf->valid) ls.score.store(score_buf->data[0], std::memory_order_relaxed);
            if (rul_buf && rul_buf->valid) ls.rul_s.store(rul_buf->data[0], std::memory_order_relaxed);
            if (due_buf && due_buf->valid) ls.due.store(due_buf->active ? 1 : 0, std::memory_order_relaxed);
            int any = 0;
            for (const auto* b : alarm_bufs) any |= (b->valid && b->active) ? 1 : 0;
            ls.alarm.store(any, std::memory_order_relaxed);
        }
        if (proc_samples.size() < cap) {
            proc_samples.push_back(proc_us);
            if (steps.load() > 1) interval_samples.push_back(interval_us);
        }

        if (Snapshot* s = queue.begin_push()) {
            s->step = eng.steps();
            s->t_s = arrival - t_start;
            s->proc_us = proc_us;
            s->interval_us = interval_us;
            s->misses = misses.load();
            s->safe = cause;
            s->data = true;
            for (std::size_t i = 0; i < ports.size(); ++i) {
                const auto* b = ports[i].buf;
                s->valid[i] = b->valid && b->step == eng.steps();
                s->active[i] = b->active;
                auto& dst = s->values[i];
                for (std::size_t k = 0, j = 0; k < dst.size(); ++k, j += ports[i].stride) dst[k] = b->data[j];
            }
            queue.commit_push();
        } else {
            telemetry_drops.fetch_add(1);
        }
    }

    // ---- shutdown and summary: outputs to their defined safe state, then release the watchdog
    if (cause == SafeCause::None) {
        try {
            eng.enter_safe_state("stopped");
        } catch (const std::exception& e) {
            util::logf("safe state on stop: %s\n", e.what());
        }
    }
    if (board && watchdog) {
        try {
            board->command("watchdog 0");
        } catch (const std::exception&) {
        }
    }
    g_stop.store(true);
    device.stop();
    json jitter = nullptr;
    if (!interval_samples.empty()) {
        std::vector<double> dev;
        dev.reserve(interval_samples.size());
        for (double v : interval_samples) dev.push_back(std::fabs(v - period * 1e6));
        jitter = percentiles(dev);
    }
    json summary = {{"type", "summary"},
                    {"pipeline", pipeline.value("name", "")},
                    {"steps", steps.load()},
                    {"duration_s", now_s() - t_start},
                    {"frame_period_ms", period * 1000.0},
                    {"priority", prio_note},
                    {"pacing", pacing},
                    {"deadline_misses", misses.load()},
                    {"bad_data_steps", eng.bad_data_steps()},
                    {"telemetry_drops", telemetry_drops.load()},
                    {"safe_events", safe_log},
                    {"safety", hello["safety"]},
                    {"processing_us", percentiles(proc_samples)},
                    {"interval_us", percentiles(interval_samples)},
                    {"abs_period_deviation_us", jitter},
                    {"platform", hello["platform"]},
                    {"board", hello["board"]},
                    {"device", device_note},
                    {"privileges", live_state.privileges}};
    if (board) {
        try {
            summary["board_status"] = json::parse(board->status_json());
        } catch (const std::exception&) {
        }
    }
    if (!learned.is_null()) summary["learned"] = learned;
    client.send(summary);
    stop_threads();

    if (!out_dir.empty()) {
        std::ofstream f(out_dir + "/live_summary.json");
        f << summary.dump(2) << "\n";
        if (!f) util::logf("warning: cannot write %s/live_summary.json (the runtime runs as %s)\n", out_dir.c_str(), live_state.privileges.c_str());
    }
    std::cout << summary.dump(2) << "\n";
    return 0;
}

}  // namespace runtime
}  // namespace signallab
