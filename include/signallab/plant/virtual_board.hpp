#pragma once

// A simulated Raspberry Pi with a fan attached. Platform-independent core shared by:
//   - signallab-vboard on QNX (exposes it as a resource manager under /dev/gpio and /dev/vboard)
//   - the in-process simulator backend on Windows (Studio, tests)
//
// Not thread-safe: the owner serialises access (the QNX resource manager is single-threaded).
//
// Time: the owner passes the current time (seconds, monotonic) to advance_to(); the board
// generates sensor samples up to that time into a ring buffer. The same clock stamps fault
// injections and alarm-pin edges, so the alarm reaction time is measured in one clock domain.

#include "signallab/plant/fan_model.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace signallab {
namespace plant {

class VirtualBoard {
public:
    static constexpr int kPins = 28;        // BCM GPIO 0..27 on the 40-pin header
    static constexpr int kTachPin = 23;     // driven by the fan (input)
    static constexpr int kPwmPin = 18;      // fan PWM (shown as a pin, driven via pwm)
    static constexpr std::size_t kRingSize = 1u << 16;  // ~20 s at 3200 Hz

    explicit VirtualBoard(FanConfig cfg = {});

    double fs() const { return fan_.config().fs; }

    // Generates samples up to `now_s` (first call sets the time origin).
    void advance_to(double now_s);

    // Sensor stream. `cursor` is the reader's absolute sample index (start with samples_written()).
    std::uint64_t samples_written() const { return written_; }
    std::uint64_t available(std::uint64_t cursor) const;
    // Copies up to n samples; if the reader fell behind the ring, skips ahead and adds the
    // number of lost samples to *dropped.
    std::size_t read(std::uint64_t& cursor, float* out, std::size_t n, std::uint64_t* dropped);
    // Time at which `count` more samples beyond samples_written() will exist.
    double time_of_sample(std::uint64_t index) const;

    // GPIO. Writing the tach pin is refused. Returns false and sets *error on failure.
    bool pin(int n) const;
    bool set_pin(int n, bool level, double now_s, std::string* error);

    // Fan PWM, 0..100 %.
    void set_pwm(double duty);
    double pwm() const { return fan_.duty(); }

    // Text commands (as written to /dev/vboard/ctl):
    //   imbalance <g> | bearing <g> | wear_rate <g/s> | wear_growth <1/s> | duty <percent>
    //   alarm_pin <n> | reset
    //   sensor_stall <s>            the accelerometer delivers nothing for s seconds (0 ends it);
    //                               samples of that period are lost, as on a failed bus
    //   sensor_glitch <s>           the accelerometer delivers NaN for s seconds (a sensor or bus
    //                               fault that produces garbage instead of nothing)
    //   watchdog <ms>               arm the board watchdog (0 disarms; arming clears a trip)
    //   kick                        restart the watchdog period
    //   safe_pin <n> <0|1|-1>       level the watchdog applies to GPIO n when it trips (-1: none)
    //   safe_pwm <percent|-1>       fan duty the watchdog applies when it trips (-1: none)
    //   after <seconds> <command>   schedule a command on the board's own clock
    // Raising imbalance or bearing stamps a fault-injection time for the reaction measurement.
    // Scheduled commands take effect at the exact sample time, independent of how quickly
    // the sender is scheduled, so the reaction time stays correct under CPU load.
    bool command(const std::string& line, double now_s, std::string* error);

    std::uint64_t tach_pulses() const { return fan_.tach_pulses(); }
    const FanModel& fan() const { return fan_; }

    // Reaction time: injection -> first rising edge of the alarm pin.
    bool injection_pending() const { return inject_pending_; }
    double last_reaction_ms() const { return last_reaction_ms_; }  // < 0 if none yet
    int alarm_pin() const { return alarm_pin_; }
    std::uint64_t reactions() const { return reactions_; }

    // Snapshot as one JSON object (no trailing newline).
    std::string status_json(double now_s) const;

    // Sensor stall (sensor_stall command): no samples become readable while it lasts.
    bool sensor_stalled() const { return stalled_; }

    // Watchdog: armed with a timeout; trips when no kick arrives within it, then forces the
    // configured safe outputs and refuses writes to them until it is re-armed. Like a
    // hardware watchdog it does not depend on the runtime: if the runtime crashes or hangs,
    // the board still reaches a defined state.
    double watchdog_ms() const { return watchdog_ms_; }
    bool watchdog_tripped() const { return tripped_; }
    std::uint64_t watchdog_trips() const { return trips_; }

private:
    void stamp_injection(double now_s);
    void generate_until(std::uint64_t sample_count);
    bool apply(const std::string& line, double now_s, std::string* error);

    struct Scheduled {
        double due_s;
        std::string line;
    };
    std::vector<Scheduled> scheduled_;
    void check_watchdog(double now_s);
    void update_stall(double now_s);
    std::uint64_t readable_end() const;
    bool in_stall_gap(std::uint64_t cursor) const;

    double stall_until_ = -1;  // board time when the stall ends
    bool stalled_ = false;
    std::uint64_t stall_start_sample_ = 0, stall_end_sample_ = 0;
    std::uint64_t lost_ = 0;   // samples lost to stalls
    std::uint64_t glitch_start_ = 0, glitch_end_ = 0;  // samples written as NaN

    double watchdog_ms_ = 0, last_kick_s_ = 0;
    bool tripped_ = false;
    std::uint64_t trips_ = 0;
    std::array<signed char, kPins> safe_pins_{};  // -1 = not managed by the watchdog
    double safe_pwm_ = -1;

    FanModel fan_;
    std::vector<float> ring_;
    std::uint64_t written_ = 0;
    double t0_ = -1.0;
    std::array<bool, kPins> pins_{};
    int alarm_pin_ = 17;
    bool inject_pending_ = false;
    double inject_time_s_ = 0;
    double last_reaction_ms_ = -1;
    std::uint64_t reactions_ = 0;
};

}  // namespace plant
}  // namespace signallab
