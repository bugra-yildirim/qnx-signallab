#include "signallab/plant/virtual_board.hpp"

#include "signallab/util/log.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace signallab {
namespace plant {

VirtualBoard::VirtualBoard(FanConfig cfg) : fan_(cfg), ring_(kRingSize, 0.0f) {
    pins_[kPwmPin] = fan_.duty() > 0;
    safe_pins_.fill(-1);
}

void VirtualBoard::advance_to(double now_s) {
    if (t0_ < 0) t0_ = now_s;
    // Scheduled commands first, each at its own sample time.
    while (!scheduled_.empty()) {
        auto next = std::min_element(scheduled_.begin(), scheduled_.end(),
                                     [](const Scheduled& a, const Scheduled& b) { return a.due_s < b.due_s; });
        if (next->due_s > now_s) break;
        const Scheduled s = *next;
        scheduled_.erase(next);
        generate_until(static_cast<std::uint64_t>(std::max(0.0, std::floor((s.due_s - t0_) * fs()))));
        std::string err;
        if (!apply(s.line, s.due_s, &err)) util::logf("scheduled '%s' failed: %s\n", s.line.c_str(), err.c_str());
    }
    const double elapsed = now_s - t0_;
    if (elapsed > 0) generate_until(static_cast<std::uint64_t>(std::floor(elapsed * fs())));
    update_stall(now_s);
    check_watchdog(now_s);
}

void VirtualBoard::update_stall(double now_s) {
    if (stalled_ && now_s >= stall_until_) {
        stalled_ = false;
        stall_end_sample_ = static_cast<std::uint64_t>(std::max(0.0, std::floor((stall_until_ - t0_) * fs())));
        stall_end_sample_ = std::max(stall_end_sample_, stall_start_sample_);
    }
}

std::uint64_t VirtualBoard::readable_end() const {
    return stalled_ ? std::min(written_, stall_start_sample_) : written_;
}

bool VirtualBoard::in_stall_gap(std::uint64_t cursor) const {
    return !stalled_ && cursor >= stall_start_sample_ && cursor < stall_end_sample_;
}

void VirtualBoard::check_watchdog(double now_s) {
    if (watchdog_ms_ <= 0 || tripped_) return;
    if ((now_s - last_kick_s_) * 1000.0 <= watchdog_ms_) return;
    tripped_ = true;
    ++trips_;
    for (int n = 0; n < kPins; ++n) {
        const signed char level = safe_pins_[static_cast<std::size_t>(n)];
        if (level < 0 || n == kTachPin) continue;
        const bool was = pins_[static_cast<std::size_t>(n)];
        pins_[static_cast<std::size_t>(n)] = level != 0;
        if (n == alarm_pin_ && level && !was && inject_pending_) {
            last_reaction_ms_ = (now_s - inject_time_s_) * 1000.0;
            inject_pending_ = false;
            ++reactions_;
        }
    }
    if (safe_pwm_ >= 0) {
        fan_.set_duty(safe_pwm_);
        pins_[kPwmPin] = safe_pwm_ > 0;
    }
    util::logf("watchdog tripped (no kick for %.0f ms): outputs in safe state\n", watchdog_ms_);
}

void VirtualBoard::generate_until(std::uint64_t due) {
    if (due <= written_) return;
    std::uint64_t todo = due - written_;
    // Generate in chunks straight into the ring.
    float chunk[256];
    while (todo > 0) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(todo, 256));
        fan_.generate(chunk, n);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint64_t k = written_ + i;
            ring_[k & (kRingSize - 1)] = (k >= glitch_start_ && k < glitch_end_) ? std::numeric_limits<float>::quiet_NaN() : chunk[i];
        }
        written_ += n;
        todo -= n;
    }
    pins_[kTachPin] = fan_.tach_level();
}

std::uint64_t VirtualBoard::available(std::uint64_t cursor) const {
    if (in_stall_gap(cursor)) cursor = stall_end_sample_;
    const std::uint64_t end = readable_end();
    return end > cursor ? end - cursor : 0;
}

std::size_t VirtualBoard::read(std::uint64_t& cursor, float* out, std::size_t n, std::uint64_t* dropped) {
    // Samples produced during a stall never reached the reader: skip them.
    if (in_stall_gap(cursor)) {
        const std::uint64_t gap = stall_end_sample_ - cursor;
        if (dropped) *dropped += gap;
        lost_ += gap;
        cursor = stall_end_sample_;
    }
    if (stalled_) {
        const std::uint64_t end = readable_end();
        const std::size_t k = static_cast<std::size_t>(std::min<std::uint64_t>(n, end > cursor ? end - cursor : 0));
        for (std::size_t i = 0; i < k; ++i) out[i] = ring_[(cursor + i) & (kRingSize - 1)];
        cursor += k;
        return k;
    }
    if (written_ > cursor + kRingSize) {
        const std::uint64_t lost = written_ - kRingSize - cursor;
        if (dropped) *dropped += lost;
        cursor += lost;
    }
    const std::size_t k = static_cast<std::size_t>(std::min<std::uint64_t>(n, available(cursor)));
    for (std::size_t i = 0; i < k; ++i) out[i] = ring_[(cursor + i) & (kRingSize - 1)];
    cursor += k;
    return k;
}

double VirtualBoard::time_of_sample(std::uint64_t index) const {
    return (t0_ < 0 ? 0.0 : t0_) + static_cast<double>(index) / fs();
}

bool VirtualBoard::pin(int n) const { return n >= 0 && n < kPins && pins_[static_cast<std::size_t>(n)]; }

bool VirtualBoard::set_pin(int n, bool level, double now_s, std::string* error) {
    if (n < 0 || n >= kPins) {
        if (error) *error = "no such pin";
        return false;
    }
    if (n == kTachPin) {
        if (error) *error = "GPIO23 is the fan tach input";
        return false;
    }
    if (tripped_ && safe_pins_[static_cast<std::size_t>(n)] >= 0) {
        if (error) *error = "watchdog tripped: output held in its safe state until the watchdog is re-armed";
        return false;
    }
    const bool was = pins_[static_cast<std::size_t>(n)];
    pins_[static_cast<std::size_t>(n)] = level;
    if (n == alarm_pin_ && level && !was && inject_pending_) {
        last_reaction_ms_ = (now_s - inject_time_s_) * 1000.0;
        inject_pending_ = false;
        ++reactions_;
    }
    return true;
}

void VirtualBoard::set_pwm(double duty) {
    if (tripped_ && safe_pwm_ >= 0) return;  // held in the safe state until re-armed
    fan_.set_duty(duty);
    pins_[kPwmPin] = duty > 0;
}

void VirtualBoard::stamp_injection(double now_s) {
    inject_pending_ = true;
    inject_time_s_ = now_s;
}

bool VirtualBoard::command(const std::string& line, double now_s, std::string* error) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "after") {
        double delay = 0;
        std::string rest;
        if (!(in >> delay) || !std::isfinite(delay) || delay < 0 || delay > 86400) {
            if (error) *error = "'after' needs a delay in seconds";
            return false;
        }
        std::getline(in, rest);
        const auto b = rest.find_first_not_of(' ');
        rest = b == std::string::npos ? "" : rest.substr(b);
        static const char* known[] = {"imbalance", "bearing", "wear_rate", "wear_growth", "duty",
                                      "alarm_pin", "reset", "sensor_stall", "sensor_glitch"};
        const std::string first = rest.substr(0, rest.find(' '));
        if (std::none_of(std::begin(known), std::end(known), [&](const char* k) { return first == k; })) {
            if (error) *error = "cannot schedule '" + rest + "'";
            return false;
        }
        scheduled_.push_back({now_s + delay, rest});
        return true;
    }
    return apply(line, now_s, error);
}

bool VirtualBoard::apply(const std::string& line, double now_s, std::string* error) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd.empty()) return true;
    // Scenario and watchdog changes go to the log (not the per-step kicks).
    if (cmd != "kick" && cmd.rfind("safe_", 0) != 0) util::logf("board t=%.3f s: %s", now_s - (t0_ < 0 ? now_s : t0_), line.c_str());
    if (cmd == "reset") {
        // A repaired fan: faults and wear cleared, still running at the current duty (no
        // spin-down / spin-up transient that a detector would see as an anomaly).
        FanConfig cfg = fan_.config();
        cfg.initial_duty = fan_.duty();
        fan_ = FanModel(cfg);
        inject_pending_ = false;
        return true;
    }
    if (cmd == "kick") {
        // A tripped watchdog refuses kicks until it is re-armed, so the runtime learns that the
        // board has taken over (the outputs are held in their safe state).
        if (tripped_) {
            if (error) *error = "watchdog tripped: re-arm it with 'watchdog <ms>'";
            return false;
        }
        last_kick_s_ = now_s;
        return true;
    }
    if (cmd == "safe_pin") {
        int pin = -1, level = -2;
        if (!(in >> pin >> level) || pin < 0 || pin >= kPins || pin == kTachPin || level < -1 || level > 1) {
            if (error) *error = "safe_pin needs a GPIO number and 0, 1 or -1";
            return false;
        }
        safe_pins_[static_cast<std::size_t>(pin)] = static_cast<signed char>(level);
        return true;
    }
    static const char* const kNumeric[] = {"imbalance", "bearing", "wear_rate", "wear_growth", "sensor_stall",
                                           "sensor_glitch", "watchdog", "safe_pwm", "duty", "alarm_pin"};
    if (std::find(std::begin(kNumeric), std::end(kNumeric), cmd) == std::end(kNumeric)) {
        if (error) *error = "unknown command '" + cmd + "'";
        return false;
    }
    double v = 0;
    if (!(in >> v) || !std::isfinite(v)) {
        if (error) *error = "'" + cmd + "' needs a number";
        return false;
    }
    if ((cmd == "imbalance" || cmd == "bearing" || cmd == "wear_rate" || cmd == "wear_growth") && v < 0) {
        if (error) *error = "'" + cmd + "' must not be negative";
        return false;
    }
    if (cmd == "imbalance") {
        if (v > fan_.imbalance()) stamp_injection(now_s);
        fan_.set_imbalance(v);
    } else if (cmd == "bearing") {
        if (v > fan_.bearing()) stamp_injection(now_s);
        fan_.set_bearing(v);
    } else if (cmd == "wear_rate") {
        fan_.set_wear_rate(v);
    } else if (cmd == "wear_growth") {
        fan_.set_wear_growth(v);
    } else if (cmd == "sensor_stall") {
        if (v < 0) {
            if (error) *error = "sensor_stall needs a duration >= 0";
            return false;
        }
        if (v == 0) {
            if (stalled_) stall_until_ = now_s;
            update_stall(now_s);
        } else {
            if (!stalled_) stall_start_sample_ = written_;
            stalled_ = true;
            stall_until_ = now_s + v;
        }
    } else if (cmd == "sensor_glitch") {
        if (v < 0 || v > 3600) {
            if (error) *error = "sensor_glitch needs a duration in seconds (0 ends it)";
            return false;
        }
        glitch_start_ = written_;
        glitch_end_ = written_ + static_cast<std::uint64_t>(v * fs());
    } else if (cmd == "watchdog") {
        if (v < 0) {
            if (error) *error = "watchdog needs a timeout in ms (0 disarms)";
            return false;
        }
        watchdog_ms_ = v;
        tripped_ = false;
        last_kick_s_ = now_s;
    } else if (cmd == "safe_pwm") {
        if (v > 100) {
            if (error) *error = "safe_pwm must be 0..100, or -1";
            return false;
        }
        safe_pwm_ = v < 0 ? -1 : v;
    } else if (cmd == "duty") {
        if (v < 0 || v > 100) {
            if (error) *error = "duty must be 0..100";
            return false;
        }
        set_pwm(v);
    } else if (cmd == "alarm_pin") {
        if (v < 0 || v >= kPins || v == kTachPin) {
            if (error) *error = "invalid alarm pin";
            return false;
        }
        alarm_pin_ = static_cast<int>(v);
    } else {
        if (error) *error = "unknown command '" + cmd + "'";
        return false;
    }
    return true;
}

std::string VirtualBoard::status_json(double now_s) const {
    char pins[kPins + 1];
    for (int i = 0; i < kPins; ++i) pins[i] = pins_[static_cast<std::size_t>(i)] ? '1' : '0';
    pins[kPins] = '\0';
    char buf[1024];
    std::snprintf(buf, sizeof buf,
                  "{\"t_s\":%.3f,\"samples\":%llu,\"fs\":%.1f,\"rpm\":%.2f,\"duty\":%.1f,"
                  "\"imbalance_g\":%.4f,\"bearing_g\":%.4f,\"wear_g\":%.5f,\"wear_rate\":%.6f,"
                  "\"wear_growth\":%.6f,\"sensor_stalled\":%s,\"sensor_glitch\":%s,\"samples_lost\":%llu,"
                  "\"watchdog_ms\":%.0f,\"watchdog_tripped\":%s,\"watchdog_trips\":%llu,"
                  "\"tach_pulses\":%llu,\"pins\":\"%s\",\"alarm_pin\":%d,\"inject_pending\":%s,"
                  "\"reaction_ms\":%s,\"reactions\":%llu,\"scheduled\":%zu}",
                  t0_ < 0 ? 0.0 : now_s - t0_, static_cast<unsigned long long>(written_), fs(), fan_.rpm(),
                  fan_.duty(), fan_.imbalance(), fan_.bearing(), fan_.wear(), fan_.wear_rate(),
                  fan_.wear_growth(), stalled_ ? "true" : "false", written_ < glitch_end_ ? "true" : "false",
                  static_cast<unsigned long long>(lost_),
                  watchdog_ms_, tripped_ ? "true" : "false", static_cast<unsigned long long>(trips_),
                  static_cast<unsigned long long>(fan_.tach_pulses()), pins, alarm_pin_,
                  inject_pending_ ? "true" : "false",
                  last_reaction_ms_ < 0 ? "null" : std::to_string(last_reaction_ms_).c_str(),
                  static_cast<unsigned long long>(reactions_), scheduled_.size());
    return buf;
}

}  // namespace plant
}  // namespace signallab
