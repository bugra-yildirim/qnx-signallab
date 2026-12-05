#pragma once

// /dev/signallab (QNX) and dropping privileges: docs/adr/009-qnx-device-and-privileges.md.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace signallab {
namespace runtime {

// Published by the real-time loop after every step (relaxed atomics: the loop never waits).
struct LiveState {
    std::atomic<std::uint64_t> steps{0}, misses{0};
    std::atomic<double> t_s{0}, score{std::nan("")}, rul_s{std::nan("")}, loop_us{0}, loop_max_us{0};
    std::atomic<int> alarm{0}, due{0}, safe{0};
    // set before the device starts
    std::string pipeline, privileges;
    double period_s = 0;
    int priority = 0;
    std::atomic<int> uid{-1};
    std::function<std::string(int)> safe_text;  // safe cause code -> text ("" for none)
};

class DeviceServer {
public:
    DeviceServer();
    ~DeviceServer();
    // Attaches /dev/signallab/{health,status,ctl} and serves them from a thread at `prio`.
    // false with `why` if not possible (not QNX, no permission).
    bool start(LiveState* state, int prio, std::function<void()> ack, std::function<void()> stop, std::string* why);
    void stop();
    // Live tuning through write("set block.param value") and DCMD_SIGNALLAB_SET; returns "" or
    // the reason it was refused. Set before start().
    void set_tuner(std::function<std::string(const std::string&, const std::string&, double)> tuner);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The text of /dev/signallab/health and /dev/signallab/status (any platform; used in tests).
std::string device_health_line(const LiveState& s);
std::string device_status_json(const LiveState& s);

// Keeps only what the running loop needs, then leaves root (QNX; elsewhere a no-op).
// `user`: a name or uid; "root" keeps root. Fills `uid` and a one-line note.
bool drop_privileges(const std::string& user, int* uid, std::string* note);
// Whether drop_privileges() will find `user` (checked before any thread starts). Elsewhere true.
bool user_known(const std::string& user, std::string* why);

}  // namespace runtime
}  // namespace signallab
