// IoBackend over the signallab-vboard resource manager (QNX). Plain POSIX file I/O:
// every call is a QNX message to the resource manager.

#include "signallab/io/backend.hpp"

#include <stdexcept>
#include <string>

#if defined(_WIN32)

namespace signallab {
namespace io {
std::shared_ptr<IoBackend> make_vboard_backend(const std::string&) {
    throw std::runtime_error("the vboard backend is only available on QNX");
}
}  // namespace io
}  // namespace signallab

#else

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#if defined(__QNX__)
#include <sys/neutrino.h>
#include <time.h>
#endif

#include <array>
#include <mutex>

namespace signallab {
namespace io {
namespace {

std::string errno_text(const std::string& what) { return what + ": " + std::strerror(errno); }

int open_or_throw(const std::string& path, int flags) {
    const int fd = ::open(path.c_str(), flags);
    if (fd < 0) throw std::runtime_error(errno_text("cannot open " + path + " (is signallab-vboard running?)"));
    return fd;
}

// Reads a small text file from offset 0.
std::string read_text(int fd) {
    if (::lseek(fd, 0, SEEK_SET) < 0) throw std::runtime_error(errno_text("lseek"));
    char buf[1024];
    std::string out;
    for (;;) {
        const ssize_t k = ::read(fd, buf, sizeof buf);
        if (k < 0) throw std::runtime_error(errno_text("read"));
        if (k == 0) break;
        out.append(buf, static_cast<std::size_t>(k));
    }
    return out;
}

void write_text(int fd, const std::string& s, const std::string& what) {
    if (::write(fd, s.data(), s.size()) < 0) throw std::runtime_error(errno_text(what));
}

class VBoardBackend : public IoBackend {
public:
    explicit VBoardBackend(const std::string& root) : root_(root) {
        accel_ = open_or_throw(root + "/vboard/accel", O_RDONLY);
        tach_ = open_or_throw(root + "/vboard/tach", O_RDONLY);
        ctl_ = open_or_throw(root + "/vboard/ctl", O_WRONLY);
        status_ = open_or_throw(root + "/vboard/status", O_RDONLY);
        pwm_ = open_or_throw(root + "/vboard/pwm0", O_RDWR);
        gpio_.fill(-1);
        const std::string fs = read_text(open_keep(root + "/vboard/fs"));
        rate_ = std::strtod(fs.c_str(), nullptr);
        if (!(rate_ > 0)) throw std::runtime_error("vboard reported an invalid sample rate");
    }

    ~VBoardBackend() override {
        for (int fd : {accel_, tach_, ctl_, status_, pwm_, fs_}) if (fd >= 0) ::close(fd);
        for (int fd : gpio_) if (fd >= 0) ::close(fd);
    }

    std::string name() const override { return "vboard (" + root_ + ")"; }
    double sensor_rate() override { return rate_; }

    std::uint64_t read_accel(float* out, std::size_t n) override {
        // The resource manager holds the reply until n samples exist: this read paces the loop.
        // With a read timeout, a kernel timeout (TimerTimeout on the send and reply states)
        // bounds the wait; the resource manager answers the unblock request (io_unblock).
        std::size_t bytes = n * sizeof(float), got = 0;
        auto* p = reinterpret_cast<char*>(out);
        timespec start{};
        clock_gettime(CLOCK_MONOTONIC, &start);
        while (got < bytes) {
            bool timed = false;
#if defined(__QNX__)
            if (read_timeout_s_ > 0) {
                timespec now{};
                clock_gettime(CLOCK_MONOTONIC, &now);
                const double elapsed = static_cast<double>(now.tv_sec - start.tv_sec) +
                                       static_cast<double>(now.tv_nsec - start.tv_nsec) * 1e-9;
                const double left = read_timeout_s_ - elapsed;
                if (left <= 0) throw SensorTimeout(timeout_text());
                const std::uint64_t ns = static_cast<std::uint64_t>(left * 1e9);
                TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, nullptr, &ns, nullptr);
                timed = true;
            }
#endif
            const ssize_t k = ::read(accel_, p + got, bytes - got);
            if (k < 0) {
                if (timed && (errno == ETIMEDOUT || errno == EINTR)) throw SensorTimeout(timeout_text());
                if (errno == EINTR) continue;
                throw std::runtime_error(errno_text("read /vboard/accel"));
            }
            if (k == 0) throw std::runtime_error("sensor stream closed");
            got += static_cast<std::size_t>(k);
        }
        return 0;  // overruns are reported by the board status
    }

    TachReading read_tach() override {
        std::lock_guard<std::mutex> lock(m_);
        const std::string s = read_text(tach_);
        TachReading r;
        char* end = nullptr;
        r.pulses = std::strtoull(s.c_str(), &end, 10);
        r.time_s = std::strtod(end, nullptr);
        return r;
    }

    void digital_write(int pin, bool level) override {
        std::lock_guard<std::mutex> lock(m_);
        write_text(gpio_fd(pin), level ? "1" : "0", "write GPIO" + std::to_string(pin));
    }

    bool digital_read(int pin) override {
        std::lock_guard<std::mutex> lock(m_);
        const std::string s = read_text(gpio_fd(pin));
        return !s.empty() && s[0] == '1';
    }

    void pwm_set(double duty) override {
        std::lock_guard<std::mutex> lock(m_);
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.2f", duty);
        write_text(pwm_, buf, "write pwm0");
    }

    void command(const std::string& line) override {
        std::lock_guard<std::mutex> lock(m_);
        if (::write(ctl_, line.data(), line.size()) < 0) {
            throw std::runtime_error("board rejected '" + line + "': " + std::strerror(errno));
        }
    }

    std::string status_json() override {
        std::lock_guard<std::mutex> lock(m_);
        std::string s = read_text(status_);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        return s;
    }

private:
    std::string timeout_text() const {
        return "no sensor data for " + std::to_string(static_cast<long long>(read_timeout_s_ * 1000.0 + 0.5)) + " ms";
    }

    int open_keep(const std::string& path) {
        fs_ = open_or_throw(path, O_RDONLY);
        return fs_;
    }

    int gpio_fd(int pin) {
        if (pin < 0 || pin >= static_cast<int>(gpio_.size())) throw std::runtime_error("no such GPIO " + std::to_string(pin));
        auto& fd = gpio_[static_cast<std::size_t>(pin)];
        if (fd < 0) fd = open_or_throw(root_ + "/gpio/" + std::to_string(pin), O_RDWR);
        return fd;
    }

    std::string root_;
    int accel_ = -1, tach_ = -1, ctl_ = -1, status_ = -1, pwm_ = -1, fs_ = -1;
    std::array<int, 28> gpio_{};
    double rate_ = 0;
    std::mutex m_;
};

}  // namespace

std::shared_ptr<IoBackend> make_vboard_backend(const std::string& root) {
    return std::make_shared<VBoardBackend>(root);
}

}  // namespace io
}  // namespace signallab

#endif
