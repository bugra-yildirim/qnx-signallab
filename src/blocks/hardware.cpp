// Hardware blocks: sensor, tach, GPIO and PWM through the io::IoBackend
// (virtual board on QNX, in-process simulator elsewhere).

#include "blocks_internal.hpp"

#include "signallab/io/backend.hpp"

#include <memory>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

std::shared_ptr<io::IoBackend> require_backend(const char* block) {
    auto b = io::backend();
    if (!b) throw ConfigError(std::string(block) + " needs a board: run live (signallab-runtime live) or select a simulator");
    return b;
}

class Accelerometer : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "source.accel";
        i.category = "Source";
        i.title = "Accelerometer";
        i.description = "Vibration sensor on the board (simulated ADXL345-like, +-16 g). "
                        "Waits for each frame, so it paces a live pipeline.";
        i.outputs = {{"out", PortType::Frame, "acceleration in g"}};
        i.params = {integer("frame_size", "Frame size", 512, 16, 65536, "samples")};
        i.self_paced = true;
        i.hardware = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        frame_ = static_cast<std::size_t>(p["frame_size"].get<long long>());
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        backend_ = require_backend("source.accel");
        raw_.assign(frame_, 0.0f);
        Shape s;
        s.type = PortType::Frame;
        s.size = frame_;
        s.rate = backend_->sensor_rate();
        return {s};
    }

    std::vector<PinUse> pins() const override {
        return {{2, "I2C SDA", false}, {3, "I2C SCL", false}};
    }

    void process(const Buffer* const*, Buffer* const* out) override {
        dropped_ += backend_->read_accel(raw_.data(), frame_);
        double* y = out[0]->data.data();
        for (std::size_t i = 0; i < frame_; ++i) y[i] = raw_[i];
    }

private:
    std::size_t frame_ = 512;
    std::vector<float> raw_;
    std::shared_ptr<io::IoBackend> backend_;
    std::uint64_t dropped_ = 0;
};

class Tachometer : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "source.tach";
        i.category = "Source";
        i.title = "Tachometer";
        i.description = "Fan speed from the tach pulses on GPIO23, counted over a sliding window "
                        "(one pulse more or less in a short frame would be a large error).";
        i.outputs = {{"rpm", PortType::Scalar, "revolutions per minute"}};
        i.params = {integer("pulses_per_rev", "Pulses per revolution", 2, 1, 64),
                    number("window_s", "Averaging window", 1.0, 0.05, 60, "s")};
        i.hardware = true;
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        ppr_ = static_cast<double>(p["pulses_per_rev"].get<long long>());
        window_s_ = p["window_s"];
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        backend_ = require_backend("source.tach");
        history_.assign(kHistory, io::TachReading{});
        Shape s;
        s.type = PortType::Scalar;
        s.size = 1;
        return {s};
    }

    std::vector<PinUse> pins() const override { return {{23, "fan tach", false}}; }

    void reset() override {
        count_ = 0;
        head_ = 0;
        last_rpm_ = 0;
    }

    void process(const Buffer* const*, Buffer* const* out) override {
        const auto r = backend_->read_tach();
        if (count_ > 0) {
            // A counter that went backwards (board reset, counter wrap) restarts the window;
            // otherwise the unsigned difference would read as an absurd speed.
            const auto& prev = history_[(head_ + kHistory - 1) % kHistory];
            if (r.pulses < prev.pulses || r.time_s < prev.time_s) {
                count_ = 0;
                head_ = 0;
            }
        }
        history_[head_] = r;
        head_ = (head_ + 1) % kHistory;
        if (count_ < kHistory) ++count_;
        // Oldest earlier reading that is still inside the window (at least the previous one).
        const io::TachReading* oldest = nullptr;
        for (std::size_t k = 1; k < count_; ++k) {
            const auto& h = history_[(head_ + kHistory - 1 - k) % kHistory];
            if (oldest && r.time_s - h.time_s > window_s_) break;
            oldest = &h;
        }
        if (oldest && r.time_s > oldest->time_s) {
            last_rpm_ = static_cast<double>(r.pulses - oldest->pulses) / ppr_ / (r.time_s - oldest->time_s) * 60.0;
        }
        out[0]->data[0] = last_rpm_;
    }

private:
    static constexpr std::size_t kHistory = 512;
    double ppr_ = 2, window_s_ = 1.0;
    std::shared_ptr<io::IoBackend> backend_;
    std::vector<io::TachReading> history_;
    std::size_t head_ = 0, count_ = 0;
    double last_rpm_ = 0;
};

class GpioOut : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "output.gpio";
        i.category = "Output";
        i.title = "GPIO output";
        i.description = "Drives a board pin from an event (e.g. an alarm LED on GPIO17). "
                        "Writes only when the state changes.";
        i.inputs = {{"in", PortType::Event, "event to show on the pin"}};
        i.params = {integer("pin", "GPIO (BCM)", 17, 0, 27), boolean("active_high", "Active high", true),
                    text("function", "Function", "", "what the pin drives, e.g. 'alarm LED' (shown on the pin panel)"),
                    choice("safe_state", "On loss of control", {"off", "on"}, "off",
                           "pin state when the runtime loses control (sensor stopped, deadlines missed, stop)")};
        i.hardware = true;
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        pin_ = static_cast<int>(p["pin"].get<long long>());
        active_high_ = p["active_high"];
        function_ = p["function"];
        safe_on_ = p["safe_state"] == "on";
        if (pin_ == 23) throw ConfigError("GPIO23 is the fan tach input");
        if (pin_ == 18) throw ConfigError("GPIO18 drives the fan PWM; use the Fan PWM block");
    }

    std::vector<PinUse> pins() const override {
        return {{pin_, function_.empty() ? "digital output" : function_, true}};
    }

    void safe_state() override {
        if (!backend_) return;
        backend_->digital_write(pin_, safe_on_ ? active_high_ : !active_high_);
        state_ = -1;
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        backend_ = require_backend("output.gpio");
        return {};
    }

    void reset() override {
        state_ = -1;
        if (backend_) {
            backend_->digital_write(pin_, !active_high_);
            state_ = 0;
        }
    }

    void process(const Buffer* const* in, Buffer* const*) override {
        const int want = in[0]->active ? 1 : 0;
        if (want != state_) {
            backend_->digital_write(pin_, active_high_ ? want == 1 : want == 0);
            state_ = want;
        }
    }

private:
    int pin_ = 17;
    bool active_high_ = true, safe_on_ = false;
    std::string function_;
    int state_ = -1;
    std::shared_ptr<io::IoBackend> backend_;
};

class PwmOut : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "output.pwm";
        i.category = "Output";
        i.title = "Fan PWM";
        i.description = "Sets the fan PWM duty: normal duty, or a protective duty while the event is active.";
        i.inputs = {{"in", PortType::Event, "protect while active"}};
        i.params = {number("normal_duty", "Normal duty", 83.3, 0, 100, "%"),
                    number("protect_duty", "Protective duty", 40, 0, 100, "%"),
                    number("safe_duty", "Duty on loss of control", 40, 0, 100, "%",
                           "duty when the runtime loses control (sensor stopped, deadlines missed, stop)")};
        i.hardware = true;
        i.stateful = true;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        normal_ = p["normal_duty"];
        protect_ = p["protect_duty"];
        safe_ = p["safe_duty"];
    }

    std::vector<PinUse> pins() const override { return {{18, "fan PWM", true}}; }

    void safe_state() override {
        if (!backend_) return;
        backend_->pwm_set(safe_);
        state_ = -1;
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        backend_ = require_backend("output.pwm");
        return {};
    }

    void reset() override {
        state_ = -1;
        if (backend_) {
            backend_->pwm_set(normal_);
            state_ = 0;
        }
    }

    void process(const Buffer* const* in, Buffer* const*) override {
        const int want = in[0]->active ? 1 : 0;
        if (want != state_) {
            backend_->pwm_set(want ? protect_ : normal_);
            state_ = want;
        }
    }

private:
    double normal_ = 83.3, protect_ = 40, safe_ = 40;
    int state_ = -1;
    std::shared_ptr<io::IoBackend> backend_;
};

}  // namespace

void register_hardware(sdk::Registry& r) {
    r.add(Accelerometer::info(), &sdk::create<Accelerometer>);
    r.add(Tachometer::info(), &sdk::create<Tachometer>);
    r.add(GpioOut::info(), &sdk::create<GpioOut>);
    r.add(PwmOut::info(), &sdk::create<PwmOut>);
}

}  // namespace blocks
}  // namespace signallab
