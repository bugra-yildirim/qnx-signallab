// signallab-vboard: a simulated Raspberry Pi with a fan, as a QNX resource manager.
//
//   /dev/gpio/<n>        n = 0..27   read "0\n"/"1\n", write "0"/"1"   (GPIO23 = fan tach, read-only)
//   /dev/vboard/accel    read: float32 acceleration samples (g); the reply is held until the
//                        requested number of samples exists, which paces the reader
//   /dev/vboard/tach     read: "<cumulative pulses> <board time s>\n"
//   /dev/vboard/pwm0     read/write fan PWM duty in percent
//   /dev/vboard/ctl      write scenario commands: imbalance <g> | bearing <g> | wear_rate <g/s>
//                        | duty <%> | alarm_pin <n> | reset
//   /dev/vboard/status   read: board state as JSON (speed, faults, pins, alarm reaction time)
//   /dev/vboard/fs       read: sensor sample rate in Hz
//
// Single-threaded: file requests and the 1 ms sensor tick (a timer pulse) are handled by
// one dispatch loop, so the simulated board needs no locking.
//
// Usage: signallab-vboard [--prio 30] [--duty 83.3] [--fs 3200] [--seed 1] [--tick-ms 1]
// Must run as root (it attaches paths under /dev).

#include "signallab/plant/virtual_board.hpp"
#include "signallab/util/log.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <list>
#include <string>
#include <vector>

#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <unistd.h>

struct DevAttr;
struct DevOcb;
#define IOFUNC_ATTR_T struct DevAttr
#define IOFUNC_OCB_T struct DevOcb
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

using signallab::plant::FanConfig;
using signallab::plant::VirtualBoard;

enum class Kind { Gpio, Accel, Tach, Ctl, Status, Pwm, Fs };

struct DevAttr {
    iofunc_attr_t attr;  // must be first
    Kind kind;
    int pin;
};

struct DevOcb {
    iofunc_ocb_t ocb;           // must be first
    std::uint64_t cursor = 0;   // accel: absolute sample index of the next sample to read
    std::string text;           // text devices: content generated at offset 0
    std::vector<float> samples; // accel: reply buffer
};

namespace {

VirtualBoard* g_board = nullptr;
std::uint64_t g_dropped = 0;

struct Pending {
    rcvid_t rcvid;
    DevOcb* ocb;
    std::size_t samples;
};
std::list<Pending> g_pending;

double now_s() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

std::string device_text(DevAttr* a) {
    char buf[64];
    switch (a->kind) {
        case Kind::Gpio:
            g_board->advance_to(now_s());
            return g_board->pin(a->pin) ? "1\n" : "0\n";
        case Kind::Tach: {
            const double t = now_s();
            g_board->advance_to(t);
            std::snprintf(buf, sizeof buf, "%llu %.6f\n", static_cast<unsigned long long>(g_board->tach_pulses()), t);
            return buf;
        }
        case Kind::Pwm:
            std::snprintf(buf, sizeof buf, "%.2f\n", g_board->pwm());
            return buf;
        case Kind::Status: {
            const double t = now_s();
            g_board->advance_to(t);
            std::string s = g_board->status_json(t);
            s.insert(s.size() - 1, ",\"dropped\":" + std::to_string(g_dropped) +
                                   ",\"waiting_readers\":" + std::to_string(g_pending.size()));
            return s + "\n";
        }
        case Kind::Fs:
            std::snprintf(buf, sizeof buf, "%.1f\n", g_board->fs());
            return buf;
        default:
            return "";
    }
}

// Copies `n` samples for `ocb` into its reply buffer. Returns false if not enough yet.
bool take_samples(DevOcb* ocb, std::size_t n) {
    if (g_board->sensor_stalled() && g_board->available(ocb->cursor) < n) return false;
    if (g_board->available(ocb->cursor) < n && g_board->samples_written() <= ocb->cursor + VirtualBoard::kRingSize) {
        return false;
    }
    ocb->samples.resize(n);
    std::size_t got = g_board->read(ocb->cursor, ocb->samples.data(), n, &g_dropped);
    return got == n;
}

// ---------------------------------------------------------------- resource manager handlers

DevOcb* ocb_calloc(resmgr_context_t*, DevAttr* attr) {
    auto* o = new DevOcb();
    if (attr->kind == Kind::Accel) o->cursor = g_board->samples_written();
    return o;
}

void ocb_free(DevOcb* o) { delete o; }

int io_read(resmgr_context_t* ctp, io_read_t* msg, DevOcb* ocb) {
    int status = iofunc_read_verify(ctp, msg, &ocb->ocb, nullptr);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    const std::size_t nbytes = _IO_READ_GET_NBYTES(msg);
    DevAttr* a = ocb->ocb.attr;

    if (a->kind == Kind::Accel) {
        if (nbytes % sizeof(float) != 0) return EINVAL;
        const std::size_t n = nbytes / sizeof(float);
        if (n == 0) {
            _IO_SET_READ_NBYTES(ctp, 0);
            return _RESMGR_NPARTS(0);
        }
        if (n > VirtualBoard::kRingSize / 2) return E2BIG;
        g_board->advance_to(now_s());
        if (take_samples(ocb, n)) {
            _IO_SET_READ_NBYTES(ctp, nbytes);
            SETIOV(ctp->iov, ocb->samples.data(), nbytes);
            return _RESMGR_NPARTS(1);
        }
        if (ocb->ocb.ioflag & O_NONBLOCK) return EAGAIN;
        g_pending.push_back({ctp->rcvid, ocb, n});  // replied from the tick handler
        return _RESMGR_NOREPLY;
    }

    if (a->kind == Kind::Ctl) return EBADF;

    // Text devices: (re)generate at offset 0, serve from the current offset.
    if (ocb->ocb.offset == 0) ocb->text = device_text(a);
    const std::size_t off = static_cast<std::size_t>(ocb->ocb.offset);
    const std::size_t n = off >= ocb->text.size() ? 0 : std::min(nbytes, ocb->text.size() - off);
    ocb->ocb.offset += n;
    _IO_SET_READ_NBYTES(ctp, n);
    if (n == 0) return _RESMGR_NPARTS(0);
    SETIOV(ctp->iov, ocb->text.data() + off, n);
    return _RESMGR_NPARTS(1);
}

int io_write(resmgr_context_t* ctp, io_write_t* msg, DevOcb* ocb) {
    int status = iofunc_write_verify(ctp, msg, &ocb->ocb, nullptr);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    const std::size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    char buf[256];
    const std::size_t n = std::min(nbytes, sizeof(buf) - 1);
    if (resmgr_msgget(ctp, buf, n, sizeof(msg->i)) < 0) return errno;
    buf[n] = '\0';
    std::string text(buf);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();

    DevAttr* a = ocb->ocb.attr;
    const double t = now_s();
    g_board->advance_to(t);
    std::string err;
    switch (a->kind) {
        case Kind::Gpio:
            if (text != "0" && text != "1") return EINVAL;
            if (!g_board->set_pin(a->pin, text == "1", t, &err)) return EPERM;
            break;
        case Kind::Pwm: {
            char* end = nullptr;
            const double d = std::strtod(text.c_str(), &end);
            if (end == text.c_str() || d < 0 || d > 100) return EINVAL;
            g_board->set_pwm(d);
            break;
        }
        case Kind::Ctl:
            if (!g_board->command(text, t, &err)) {
                // a kick on a tripped watchdog is refused every step: answer EPERM, do not log it
                if (text.rfind("kick", 0) == 0) return EPERM;
                signallab::util::logf("rejected '%s': %s\n", text.c_str(), err.c_str());
                return EINVAL;
            }
            break;
        default:
            return EBADF;
    }
    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    return _RESMGR_NPARTS(0);
}

// A reader held on /dev/vboard/accel asked to unblock (its TimerTimeout expired, or a
// signal): fail its read with ETIMEDOUT and forget it. Without this handler the client
// would stay blocked until data arrives, defeating its timeout.
int io_unblock(resmgr_context_t* ctp, io_pulse_t* msg, DevOcb* ocb) {
    const int status = iofunc_unblock_default(ctp, msg, &ocb->ocb);
    if (status != _RESMGR_DEFAULT) return status;
    const rcvid_t rcvid = ctp->rcvid;
    for (auto it = g_pending.begin(); it != g_pending.end(); ++it) {
        if (it->rcvid == rcvid) {
            MsgError(rcvid, ETIMEDOUT);
            g_pending.erase(it);
            break;
        }
    }
    return _RESMGR_NOREPLY;
}

int io_close_ocb(resmgr_context_t* ctp, void* reserved, DevOcb* ocb) {
    g_pending.remove_if([ocb](const Pending& p) { return p.ocb == ocb; });
    return iofunc_close_ocb_default(ctp, reserved, &ocb->ocb);
}

// Sensor tick: generate samples up to now, answer readers that now have enough.
int on_tick(message_context_t*, int, unsigned, void*) {
    g_board->advance_to(now_s());
    for (auto it = g_pending.begin(); it != g_pending.end();) {
        if (take_samples(it->ocb, it->samples)) {
            MsgReply(it->rcvid, static_cast<long>(it->samples * sizeof(float)), it->ocb->samples.data(),
                     it->samples * sizeof(float));
            it = g_pending.erase(it);
        } else {
            ++it;
        }
    }
    return 0;
}

double arg_double(int argc, char** argv, const char* name, double def) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], name) == 0) return std::strtod(argv[i + 1], nullptr);
    }
    return def;
}

}  // namespace

int main(int argc, char** argv) {
    signallab::util::log_init("signallab-vboard");
    signallab::util::set_thread_name("resmgr");
    const int prio = static_cast<int>(arg_double(argc, argv, "--prio", 30));
    const double tick_ms = arg_double(argc, argv, "--tick-ms", 1);  // = QNX clock tick

    FanConfig cfg;
    cfg.fs = arg_double(argc, argv, "--fs", 3200);
    cfg.seed = static_cast<std::uint64_t>(arg_double(argc, argv, "--seed", 1));
    cfg.initial_duty = arg_double(argc, argv, "--duty", 83.3);  // 2500 rpm
    static VirtualBoard board(cfg);
    g_board = &board;
    board.advance_to(now_s());

    sched_param sp{};
    sp.sched_priority = prio;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != EOK) {
        signallab::util::logf("cannot set SCHED_FIFO priority %d\n", prio);
    }

    dispatch_t* dpp = dispatch_create();
    if (!dpp) {
        std::perror("vboard: dispatch_create");
        return 1;
    }

    static resmgr_connect_funcs_t connect_funcs;
    static resmgr_io_funcs_t io_funcs;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;
    io_funcs.write = io_write;
    io_funcs.unblock = io_unblock;
    io_funcs.close_ocb = io_close_ocb;

    static iofunc_funcs_t ocb_funcs;
    std::memset(&ocb_funcs, 0, sizeof ocb_funcs);
    ocb_funcs.nfuncs = _IOFUNC_NFUNCS;
    ocb_funcs.ocb_calloc = ocb_calloc;
    ocb_funcs.ocb_free = ocb_free;
    static iofunc_mount_t mount;
    std::memset(&mount, 0, sizeof mount);
    mount.funcs = &ocb_funcs;

    resmgr_attr_t rattr;
    std::memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;

    static std::list<DevAttr> attrs;  // stable addresses
    auto attach = [&](const std::string& path, Kind kind, int pin, mode_t mode) {
        attrs.emplace_back();
        DevAttr& a = attrs.back();
        iofunc_attr_init(&a.attr, S_IFCHR | mode, nullptr, nullptr);
        a.attr.mount = &mount;
        a.kind = kind;
        a.pin = pin;
        if (resmgr_attach(dpp, &rattr, path.c_str(), _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &a) == -1) {
            signallab::util::logf("cannot attach %s: %s (run as root?)\n", path.c_str(), std::strerror(errno));
            std::exit(1);
        }
    };
    for (int pin = 0; pin < VirtualBoard::kPins; ++pin) {
        attach("/dev/gpio/" + std::to_string(pin), Kind::Gpio, pin, pin == VirtualBoard::kTachPin ? 0444 : 0666);
    }
    attach("/dev/vboard/accel", Kind::Accel, -1, 0444);
    attach("/dev/vboard/tach", Kind::Tach, -1, 0444);
    attach("/dev/vboard/pwm0", Kind::Pwm, -1, 0666);
    attach("/dev/vboard/ctl", Kind::Ctl, -1, 0222);
    attach("/dev/vboard/status", Kind::Status, -1, 0444);
    attach("/dev/vboard/fs", Kind::Fs, -1, 0444);

    // Sensor tick: a periodic timer delivering a pulse to our own dispatch channel.
    const int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_tick, nullptr);
    const int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (code < 0 || coid < 0) {
        std::perror("vboard: pulse setup");
        return 1;
    }
    sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, prio, code, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        std::perror("vboard: timer_create");
        return 1;
    }
    itimerspec its{};
    const long ns = static_cast<long>(tick_ms * 1e6);
    its.it_value.tv_sec = ns / 1000000000L;
    its.it_value.tv_nsec = ns % 1000000000L;
    its.it_interval = its.it_value;
    timer_settime(tid, 0, &its, nullptr);

    std::printf("signallab-vboard: fs=%.0f Hz, duty=%.1f %%, tick=%.1f ms, prio=%d; /dev/gpio/0..27, /dev/vboard/*\n",
                cfg.fs, cfg.initial_duty, tick_ms, prio);
    std::fflush(stdout);

    dispatch_context_t* ctp = dispatch_context_alloc(dpp);
    for (;;) {
        dispatch_context_t* next = dispatch_block(ctp);
        if (!next) {
            if (errno == EINTR) continue;
            std::perror("vboard: dispatch_block");
            return 1;
        }
        ctp = next;
        dispatch_handler(ctp);
    }
}
