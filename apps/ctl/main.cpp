// signallab-ctl: a small QNX client of the running SignalLab runtime, through its resource
// manager and devctl() (docs/adr/009-qnx-device-and-privileges.md).
//
//   signallab-ctl status      devctl(DCMD_SIGNALLAB_STATUS) on /dev/signallab/status, printed
//   signallab-ctl health      the one-line health text
//   signallab-ctl watch [s]   the health line every s seconds (default 1) until Ctrl-C
//   signallab-ctl ack         devctl(DCMD_SIGNALLAB_ACK) on /dev/signallab/ctl
//   signallab-ctl stop        devctl(DCMD_SIGNALLAB_STOP) on /dev/signallab/ctl
//   signallab-ctl set B P V   devctl(DCMD_SIGNALLAB_SET): block B's tunable parameter P = V
//
// Exit code 0 on success, 1 if the runtime is not running, 2 on usage errors.

#include "signallab/qnx_device.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <unistd.h>

namespace {

int open_path(const char* name, int flags) {
    const std::string path = std::string(SIGNALLAB_DEVICE) + "/" + name;
    const int fd = open(path.c_str(), flags);
    if (fd < 0) std::fprintf(stderr, "signallab-ctl: %s: %s (is signallab-runtime live running?)\n", path.c_str(), std::strerror(errno));
    return fd;
}

int print_health() {
    const int fd = open_path("health", O_RDONLY);
    if (fd < 0) return 1;
    char buf[512];
    const ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 1;
    buf[n] = '\0';
    std::fputs(buf, stdout);
    std::fflush(stdout);
    return 0;
}

const char* state_text(int s) { return s == SIGNALLAB_STATE_SAFE ? "SAFE STATE" : s == SIGNALLAB_STATE_ALARM ? "ALARM" : "normal"; }

}  // namespace

int main(int argc, char** argv) {
    const std::string cmd = argc > 1 ? argv[1] : "status";
    if (cmd == "health") return print_health();
    if (cmd == "watch") {
        const double every = argc > 2 ? std::atof(argv[2]) : 1.0;
        for (;;) {
            if (print_health() != 0) return 1;
            usleep(static_cast<useconds_t>(std::max(every, 0.05) * 1e6));
        }
    }
    if (cmd == "status") {
        const int fd = open_path("status", O_RDONLY);
        if (fd < 0) return 1;
        signallab_status s;
        const int rc = devctl(fd, DCMD_SIGNALLAB_STATUS, &s, sizeof s, nullptr);
        close(fd);
        if (rc != EOK) {
            std::fprintf(stderr, "signallab-ctl: devctl: %s\n", std::strerror(rc));
            return 1;
        }
        std::printf("pipeline        %s\n", s.pipeline);
        std::printf("state           %s%s%s\n", state_text(s.state), s.safe_cause[0] ? ": " : "", s.safe_cause);
        std::printf("steps           %llu (period %.1f ms, %.1f s)\n", static_cast<unsigned long long>(s.steps), s.period_s * 1000, s.t_s);
        std::printf("deadline misses %llu\n", static_cast<unsigned long long>(s.deadline_misses));
        std::printf("loop time       %.1f us (max %.1f us), SCHED_FIFO %d\n", s.loop_us, s.loop_max_us, s.priority);
        if (!std::isnan(s.score)) std::printf("score           %.4g\n", s.score);
        if (!std::isnan(s.rul_s)) std::printf("remaining life  %.0f s%s\n", s.rul_s, s.maintenance_due ? "  (maintenance due)" : "");
        std::printf("runtime uid     %d\n", s.uid);
        return 0;
    }
    if (cmd == "ack" || cmd == "stop") {
        const int fd = open_path("ctl", O_WRONLY);
        if (fd < 0) return 1;
        const int rc = devctl(fd, cmd == "ack" ? DCMD_SIGNALLAB_ACK : DCMD_SIGNALLAB_STOP, nullptr, 0, nullptr);
        close(fd);
        if (rc != EOK) {
            std::fprintf(stderr, "signallab-ctl: devctl: %s\n", std::strerror(rc));
            return 1;
        }
        std::printf("%s sent\n", cmd.c_str());
        return 0;
    }
    if (cmd == "set" && argc == 5) {
        signallab_set t;
        std::memset(&t, 0, sizeof t);
        std::snprintf(t.block, sizeof t.block, "%s", argv[2]);
        std::snprintf(t.param, sizeof t.param, "%s", argv[3]);
        char* end = nullptr;
        t.value = std::strtod(argv[4], &end);
        if (!end || *end) {
            std::fprintf(stderr, "signallab-ctl: '%s' is not a number\n", argv[4]);
            return 2;
        }
        const int fd = open_path("ctl", O_WRONLY);
        if (fd < 0) return 1;
        const int rc = devctl(fd, DCMD_SIGNALLAB_SET, &t, sizeof t, nullptr);
        close(fd);
        if (rc != EOK) {
            std::fprintf(stderr, "signallab-ctl: devctl: %s\n", std::strerror(rc));
            return 1;
        }
        if (!t.ok) {
            std::fprintf(stderr, "signallab-ctl: refused: %s\n", t.error);
            return 1;
        }
        std::printf("%s.%s = %g\n", t.block, t.param, t.value);
        return 0;
    }
    std::fprintf(stderr, "usage: signallab-ctl status | health | watch [s] | ack | stop | set <block> <param> <value>\n");
    return 2;
}
