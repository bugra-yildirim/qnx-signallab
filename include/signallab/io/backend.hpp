#pragma once

// Hardware abstraction layer. Blocks that touch "hardware" (sensor, tach, GPIO, PWM) go
// through an IoBackend, never through device paths directly.
//
//   VBoardBackend  QNX: talks to signallab-vboard via /dev/gpio/* and /dev/vboard/*
//   SimBackend     any platform: the same VirtualBoard in-process (Studio, tests, Windows)
//   (roadmap)      RpiBackend: QNX on a real Raspberry Pi (rpi_gpio, i2c)

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>

namespace signallab {
namespace io {

struct TachReading {
    std::uint64_t pulses = 0;  // cumulative tach pulses
    double time_s = 0;         // board time of the reading
};

// Thrown by read_accel() when no sensor data arrived within the read timeout.
class SensorTimeout : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class IoBackend {
public:
    virtual ~IoBackend() = default;

    // Longest wait for sensor data in read_accel() before it throws SensorTimeout
    // (0 = wait forever). On QNX the vboard backend arms a kernel timeout (TimerTimeout)
    // on the blocking read, so the real-time loop regains control even if the sensor
    // never answers.
    void set_read_timeout(double seconds) { read_timeout_s_ = seconds; }
    double read_timeout() const { return read_timeout_s_; }

    virtual std::string name() const = 0;

    virtual double sensor_rate() = 0;  // Hz
    // Blocks until n samples are available, then copies them (g). Returns samples lost to
    // overrun since the previous call (0 normally).
    virtual std::uint64_t read_accel(float* out, std::size_t n) = 0;
    virtual TachReading read_tach() = 0;

    virtual void digital_write(int pin, bool level) = 0;
    virtual bool digital_read(int pin) = 0;
    virtual void pwm_set(double duty_percent) = 0;

    // Scenario command for the simulated plant (e.g. "imbalance 0.5"). Throws on error.
    virtual void command(const std::string& line) = 0;
    virtual std::string status_json() = 0;

protected:
    double read_timeout_s_ = 0;
};

// Process-wide backend used by hardware blocks. Set it before loading a pipeline that
// contains hardware blocks; loading fails with a clear message otherwise.
void set_backend(std::shared_ptr<IoBackend> backend);
std::shared_ptr<IoBackend> backend();

// In-process simulator. `paced` = true: read_accel() waits for real time to pass (live
// behaviour on Windows). false: simulated time jumps forward instantly (tests, batch runs).
std::shared_ptr<IoBackend> make_sim_backend(bool paced, double initial_duty = 83.3);

// QNX resource-manager backend (only on POSIX targets). Throws if the device paths are missing.
std::shared_ptr<IoBackend> make_vboard_backend(const std::string& root = "/dev");

}  // namespace io
}  // namespace signallab
