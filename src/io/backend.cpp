#include "signallab/io/backend.hpp"

#include "signallab/plant/virtual_board.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <stdexcept>
#include <thread>

namespace signallab {
namespace io {

namespace {
std::mutex g_mutex;
std::shared_ptr<IoBackend> g_backend;
}  // namespace

void set_backend(std::shared_ptr<IoBackend> backend) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_backend = std::move(backend);
}

std::shared_ptr<IoBackend> backend() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_backend;
}

namespace {

// In-process virtual board. A mutex serialises the real-time loop and control commands.
class SimBackend : public IoBackend {
public:
    // The fan starts at steady speed for `duty`, as on signallab-vboard: a spin-up during the
    // first frames would otherwise end up in a learned healthy baseline.
    SimBackend(bool paced, double duty)
        : paced_(paced), start_(std::chrono::steady_clock::now()), board_(fan_config(duty)) {
        board_.set_pwm(duty);
        board_.advance_to(0.0);
        cursor_ = board_.samples_written();
    }

    std::string name() const override { return paced_ ? "sim (paced)" : "sim (unpaced)"; }
    double sensor_rate() override { return board_.fs(); }

    std::uint64_t read_accel(float* out, std::size_t n) override {
        std::unique_lock<std::mutex> lock(m_);
        std::uint64_t dropped = 0;
        const double limit = read_timeout_s_ > 0 ? read_timeout_s_ : 3600.0;
        if (!paced_) {
            // Simulated time jumps to when the samples exist; during a sensor stall it moves
            // on in small steps until data returns or the read timeout (in simulated time).
            const double start = virtual_time_;
            virtual_time_ = std::max(virtual_time_, board_.time_of_sample(cursor_ + n) + 1e-9);
            board_.advance_to(virtual_time_);
            while (board_.available(cursor_) < n) {
                if (virtual_time_ - start > limit) throw SensorTimeout(timeout_text(limit));
                virtual_time_ += 0.01;
                board_.advance_to(virtual_time_);
            }
        } else {
            const double start = now();
            for (;;) {
                board_.advance_to(now());
                if (board_.available(cursor_) >= n) break;
                if (now() - start > limit) throw SensorTimeout(timeout_text(limit));
                const double ready_at = board_.time_of_sample(cursor_ + n);
                lock.unlock();
                std::this_thread::sleep_for(std::chrono::duration<double>(std::clamp(ready_at - now(), 0.0005, 0.01)));
                lock.lock();
            }
        }
        board_.read(cursor_, out, n, &dropped);
        return dropped;
    }

    TachReading read_tach() override {
        std::lock_guard<std::mutex> lock(m_);
        const double t = time();
        board_.advance_to(t);
        return {board_.tach_pulses(), t};
    }

    void digital_write(int pin, bool level) override {
        std::lock_guard<std::mutex> lock(m_);
        std::string err;
        if (!board_.set_pin(pin, level, time(), &err)) throw std::runtime_error("GPIO" + std::to_string(pin) + ": " + err);
    }

    bool digital_read(int pin) override {
        std::lock_guard<std::mutex> lock(m_);
        board_.advance_to(time());
        return board_.pin(pin);
    }

    void pwm_set(double duty) override {
        std::lock_guard<std::mutex> lock(m_);
        board_.set_pwm(duty);
    }

    void command(const std::string& line) override {
        std::lock_guard<std::mutex> lock(m_);
        std::string err;
        if (!board_.command(line, time(), &err)) throw std::runtime_error(err);
    }

    std::string status_json() override {
        std::lock_guard<std::mutex> lock(m_);
        return board_.status_json(time());
    }

private:
    static plant::FanConfig fan_config(double duty) {
        plant::FanConfig c;
        c.initial_duty = duty;
        return c;
    }
    static std::string timeout_text(double s) {
        return "no sensor data for " + std::to_string(static_cast<long long>(s * 1000.0 + 0.5)) + " ms";
    }
    double now() const { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count(); }
    double time() const { return paced_ ? now() : virtual_time_; }

    bool paced_;
    std::chrono::steady_clock::time_point start_;
    double virtual_time_ = 0;
    std::mutex m_;
    plant::VirtualBoard board_;
    std::uint64_t cursor_ = 0;
};

}  // namespace

std::shared_ptr<IoBackend> make_sim_backend(bool paced, double initial_duty) {
    return std::make_shared<SimBackend>(paced, initial_duty);
}

}  // namespace io
}  // namespace signallab
