// /dev/signallab: the live runtime as a QNX resource manager, and least privilege
// (docs/adr/009-qnx-device-and-privileges.md).

#include "device.hpp"

#include "signallab/qnx_device.h"
#include "signallab/util/log.hpp"

#include <cstdio>
#include <cstring>
#include <thread>

#if defined(__QNX__)
#include <cerrno>
#include <iterator>
#include <list>

#include <pthread.h>
#include <grp.h>
#include <pwd.h>
#include <sched.h>
#include <sys/procmgr.h>
#include <unistd.h>

struct SlAttr;
struct SlOcb;
#define IOFUNC_ATTR_T struct SlAttr
#define IOFUNC_OCB_T struct SlOcb
#include <sys/iofunc.h>  // before sys/dispatch.h: it sets the resource manager's OCB type
#include <sys/dispatch.h>
#include <sys/neutrino.h>

enum class SlKind { Health, Status, Ctl };

struct SlAttr {
    iofunc_attr_t attr;  // must be first
    SlKind kind;
};

struct SlOcb {
    iofunc_ocb_t ocb;  // must be first
    std::string text;
};
#endif

namespace signallab {
namespace runtime {

namespace {

const char* state_name(int s) { return s == SIGNALLAB_STATE_SAFE ? "safe" : s == SIGNALLAB_STATE_ALARM ? "alarm" : "normal"; }

int state_of(const LiveState& s) {
    if (s.safe.load(std::memory_order_relaxed) != 0) return SIGNALLAB_STATE_SAFE;
    if (s.alarm.load(std::memory_order_relaxed) != 0) return SIGNALLAB_STATE_ALARM;
    return SIGNALLAB_STATE_NORMAL;
}

std::string number(double v, const char* fmt = "%.6g") {
    if (std::isnan(v)) return "null";
    char b[48];
    std::snprintf(b, sizeof b, fmt, v);
    return b;
}

std::string health_line(const LiveState& s) {
    char b[256];
    std::snprintf(b, sizeof b, "state=%s score=%s rul_s=%s due=%d steps=%llu misses=%llu loop_us=%.1f\n", state_name(state_of(s)),
                  std::isnan(s.score.load()) ? "-" : number(s.score.load(), "%.4g").c_str(),
                  std::isnan(s.rul_s.load()) ? "-" : number(s.rul_s.load(), "%.0f").c_str(), s.due.load(),
                  static_cast<unsigned long long>(s.steps.load()), static_cast<unsigned long long>(s.misses.load()), s.loop_us.load());
    return b;
}

std::string status_json(const LiveState& s) {
    const int safe = s.safe.load();
    std::string j = "{\"pipeline\":\"" + s.pipeline + "\",\"state\":\"" + state_name(state_of(s)) + "\"";
    j += ",\"steps\":" + std::to_string(s.steps.load()) + ",\"deadline_misses\":" + std::to_string(s.misses.load());
    j += ",\"t_s\":" + number(s.t_s.load()) + ",\"period_s\":" + number(s.period_s);
    j += ",\"score\":" + number(s.score.load()) + ",\"rul_s\":" + number(s.rul_s.load());
    j += ",\"maintenance_due\":" + std::string(s.due.load() ? "true" : "false");
    j += ",\"loop_us\":" + number(s.loop_us.load(), "%.1f") + ",\"loop_max_us\":" + number(s.loop_max_us.load(), "%.1f");
    j += ",\"safe_state\":\"" + (safe && s.safe_text ? s.safe_text(safe) : std::string()) + "\"";
    j += ",\"priority\":" + std::to_string(s.priority) + ",\"uid\":" + std::to_string(s.uid.load());
    j += ",\"privileges\":\"" + s.privileges + "\"}\n";
    return j;
}

}  // namespace

#if defined(__QNX__)

namespace {

LiveState* g_state = nullptr;
std::function<void()> g_ack, g_stop;
std::function<std::string(const std::string&, const std::string&, double)> g_tuner;
volatile bool g_quit = false;

void fill(signallab_status& o, const LiveState& s) {
    std::memset(&o, 0, sizeof o);
    o.version = 1;
    o.state = state_of(s);
    o.maintenance_due = s.due.load();
    o.priority = s.priority;
    o.steps = s.steps.load();
    o.deadline_misses = s.misses.load();
    o.t_s = s.t_s.load();
    o.period_s = s.period_s;
    o.score = s.score.load();
    o.rul_s = s.rul_s.load();
    o.loop_us = s.loop_us.load();
    o.loop_max_us = s.loop_max_us.load();
    o.uid = s.uid.load();
    std::snprintf(o.pipeline, sizeof o.pipeline, "%s", s.pipeline.c_str());
    const int safe = s.safe.load();
    if (safe && s.safe_text) std::snprintf(o.safe_cause, sizeof o.safe_cause, "%s", s.safe_text(safe).c_str());
}

SlOcb* ocb_calloc(resmgr_context_t*, SlAttr*) { return new SlOcb(); }
void ocb_free(SlOcb* o) { delete o; }

int io_read(resmgr_context_t* ctp, io_read_t* msg, SlOcb* ocb) {
    int status = iofunc_read_verify(ctp, msg, &ocb->ocb, nullptr);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    SlAttr* a = ocb->ocb.attr;
    if (a->kind == SlKind::Ctl) return EBADF;
    if (ocb->ocb.offset == 0) ocb->text = a->kind == SlKind::Health ? health_line(*g_state) : status_json(*g_state);
    const std::size_t nbytes = _IO_READ_GET_NBYTES(msg);
    const std::size_t off = static_cast<std::size_t>(ocb->ocb.offset);
    const std::size_t n = off >= ocb->text.size() ? 0 : std::min(nbytes, ocb->text.size() - off);
    ocb->ocb.offset += n;
    _IO_SET_READ_NBYTES(ctp, n);
    if (n == 0) return _RESMGR_NPARTS(0);
    SETIOV(ctp->iov, ocb->text.data() + off, n);
    return _RESMGR_NPARTS(1);
}

int io_write(resmgr_context_t* ctp, io_write_t* msg, SlOcb* ocb) {
    int status = iofunc_write_verify(ctp, msg, &ocb->ocb, nullptr);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    if (ocb->ocb.attr->kind != SlKind::Ctl) return EBADF;
    const std::size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    char buf[160];
    const std::size_t n = std::min(nbytes, sizeof(buf) - 1);
    if (resmgr_msgget(ctp, buf, n, sizeof(msg->i)) < 0) return errno;
    buf[n] = '\0';
    std::string text(buf);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
    if (text == "ack") {
        g_ack();
    } else if (text == "stop") {
        g_stop();
    } else if (text.rfind("set ", 0) == 0 && g_tuner) {  // set block.param value
        char ref[100];
        double v = 0;
        if (std::sscanf(text.c_str() + 4, "%99s %lf", ref, &v) != 2) return EINVAL;
        const std::string r(ref);
        const auto dot = r.find('.');
        if (dot == std::string::npos) return EINVAL;
        const std::string err = g_tuner(r.substr(0, dot), r.substr(dot + 1), v);
        if (!err.empty()) {
            util::logf("/dev/signallab/ctl: %s refused: %s\n", text.c_str(), err.c_str());
            return EINVAL;
        }
    } else {
        return EINVAL;
    }
    util::logf("/dev/signallab/ctl: %s\n", text.c_str());
    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    return _RESMGR_NPARTS(0);
}

int io_devctl(resmgr_context_t* ctp, io_devctl_t* msg, SlOcb* ocb) {
    int status = iofunc_devctl_default(ctp, msg, &ocb->ocb);
    if (status != static_cast<int>(_RESMGR_DEFAULT)) return status;
    switch (msg->i.dcmd) {
        case DCMD_SIGNALLAB_STATUS: {
            auto* out = static_cast<signallab_status*>(_DEVCTL_DATA(msg->i));
            fill(*out, *g_state);
            std::memset(&msg->o, 0, sizeof msg->o);
            msg->o.ret_val = 0;
            msg->o.nbytes = sizeof(signallab_status);
            return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + sizeof(signallab_status));
        }
        case DCMD_SIGNALLAB_SET: {
            if (!(ocb->ocb.ioflag & _IO_FLAG_WR)) return EPERM;
            auto* t = static_cast<signallab_set*>(_DEVCTL_DATA(msg->i));
            t->block[sizeof t->block - 1] = '\0';
            t->param[sizeof t->param - 1] = '\0';
            const std::string err = g_tuner ? g_tuner(t->block, t->param, t->value) : std::string("not available");
            t->ok = err.empty() ? 1 : 0;
            std::snprintf(t->error, sizeof t->error, "%s", err.c_str());
            std::memset(&msg->o, 0, sizeof msg->o);
            msg->o.nbytes = sizeof(signallab_set);
            return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + sizeof(signallab_set));
        }
        case DCMD_SIGNALLAB_ACK:
        case DCMD_SIGNALLAB_STOP:
            // commands need a descriptor opened for writing (on /dev/signallab/ctl)
            if (!(ocb->ocb.ioflag & _IO_FLAG_WR)) return EPERM;
            if (msg->i.dcmd == DCMD_SIGNALLAB_ACK) g_ack();
            else g_stop();
            std::memset(&msg->o, 0, sizeof msg->o);
            return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);
        default:
            return ENOSYS;
    }
}

int on_quit(message_context_t*, int, unsigned, void*) {
    g_quit = true;
    return 0;
}

}  // namespace

struct DeviceServer::Impl {
    dispatch_t* dpp = nullptr;
    int coid = -1, code = -1;
    std::thread thread;
    std::list<SlAttr> attrs;
    resmgr_connect_funcs_t connect_funcs{};
    resmgr_io_funcs_t io_funcs{};
    iofunc_funcs_t ocb_funcs{};
    iofunc_mount_t mount{};
};

DeviceServer::DeviceServer() : impl_(std::make_unique<Impl>()) {}
DeviceServer::~DeviceServer() { stop(); }

void DeviceServer::set_tuner(std::function<std::string(const std::string&, const std::string&, double)> tuner) {
    g_tuner = std::move(tuner);
}

bool DeviceServer::start(LiveState* state, int prio, std::function<void()> ack, std::function<void()> stop_fn, std::string* why) {
    g_state = state;
    g_ack = std::move(ack);
    g_stop = std::move(stop_fn);
    Impl& d = *impl_;
    d.dpp = dispatch_create();
    if (!d.dpp) {
        *why = std::string("dispatch_create: ") + std::strerror(errno);
        return false;
    }
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &d.connect_funcs, _RESMGR_IO_NFUNCS, &d.io_funcs);
    d.io_funcs.read = io_read;
    d.io_funcs.write = io_write;
    d.io_funcs.devctl = io_devctl;
    d.ocb_funcs.nfuncs = _IOFUNC_NFUNCS;
    d.ocb_funcs.ocb_calloc = ocb_calloc;
    d.ocb_funcs.ocb_free = ocb_free;
    d.mount.funcs = &d.ocb_funcs;
    resmgr_attr_t rattr;
    std::memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    const struct {
        const char* path;
        SlKind kind;
        mode_t mode;
    } paths[] = {{SIGNALLAB_DEVICE "/health", SlKind::Health, 0444},
                 {SIGNALLAB_DEVICE "/status", SlKind::Status, 0444},
                 {SIGNALLAB_DEVICE "/ctl", SlKind::Ctl, 0220}};  // commands: root and its group
    for (const auto& p : paths) {
        d.attrs.emplace_back();
        SlAttr& a = d.attrs.back();
        iofunc_attr_init(&a.attr, S_IFCHR | p.mode, nullptr, nullptr);
        a.attr.mount = &d.mount;
        a.kind = p.kind;
        if (resmgr_attach(d.dpp, &rattr, p.path, _FTYPE_ANY, 0, &d.connect_funcs, &d.io_funcs, &a) == -1) {
            *why = std::string("cannot attach ") + p.path + ": " + std::strerror(errno);
            return false;
        }
    }
    d.code = pulse_attach(d.dpp, MSG_FLAG_ALLOC_PULSE, 0, on_quit, nullptr);
    d.coid = message_connect(d.dpp, MSG_FLAG_SIDE_CHANNEL);
    g_quit = false;
    d.thread = std::thread([&d, prio] {
        util::set_thread_name("dev-signallab");
        sched_param sp{};
        sp.sched_priority = prio;
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
        dispatch_context_t* ctp = dispatch_context_alloc(d.dpp);
        while (!g_quit) {
            dispatch_context_t* next = dispatch_block(ctp);
            if (!next) {
                if (errno == EINTR) continue;
                break;
            }
            ctp = next;
            dispatch_handler(ctp);
        }
        dispatch_context_free(ctp);
    });
    return true;
}

void DeviceServer::stop() {
    Impl& d = *impl_;
    if (!d.thread.joinable()) return;
    if (d.coid >= 0) MsgSendPulse(d.coid, -1, d.code, 0);
    d.thread.join();
    dispatch_destroy(d.dpp);  // detaches the paths
    d.dpp = nullptr;
}

bool drop_privileges(const std::string& user, int* uid, std::string* note) {
    *uid = static_cast<int>(geteuid());
    if (user == "root" || geteuid() != 0) {
        *note = geteuid() == 0 ? "root (kept: --user root)" : "uid " + std::to_string(geteuid()) + " (not started as root)";
        return true;
    }
    uid_t u = 1000;
    gid_t g = 1000;
    const std::string name = user.empty() ? "qnxuser" : user;
    if (const passwd* pw = getpwnam(name.c_str())) {
        u = pw->pw_uid;
        g = pw->pw_gid;
    } else if (!name.empty() && name.size() <= 9 && name.find_first_not_of("0123456789") == std::string::npos) {
        u = static_cast<uid_t>(std::stoul(name));
        g = u;
    } else if (!user.empty()) {
        *note = "unknown user '" + user + "'";
        return false;
    }
    // While still root: fix what the non-root runtime may do, and lock it, so that nothing
    // (not even this process) can widen it later. Allowed: setting priorities. Denied: what a
    // monitoring loop never needs, starting with every way back to root.
    static const unsigned denied[] = {
        PROCMGR_AID_SPAWN,  PROCMGR_AID_FORK,     PROCMGR_AID_SPAWN_SETUID, PROCMGR_AID_SPAWN_SETGID, PROCMGR_AID_SETUID,
        PROCMGR_AID_SETGID, PROCMGR_AID_PATHSPACE, PROCMGR_AID_SIGNAL,      PROCMGR_AID_PGRP,         PROCMGR_AID_SESSION,
        PROCMGR_AID_REBOOT, PROCMGR_AID_CPUMODE,  PROCMGR_AID_RUNSTATE,     PROCMGR_AID_CONFSET,      PROCMGR_AID_CLOCKSET,
        PROCMGR_AID_MOUNTIFS, PROCMGR_AID_CHROOT, PROCMGR_AID_IO,           PROCMGR_AID_INTERRUPT,    PROCMGR_AID_MEM_PHYS,
        PROCMGR_AID_TRACE,  PROCMGR_AID_XPROCESS_DEBUG, PROCMGR_AID_XPROCESS_MEM_READ, PROCMGR_AID_UNTRUSTED_EXEC,
        PROCMGR_AID_PROT_WRITE_AND_EXEC};
    int failed = 0;
    for (unsigned aid : denied) {
        if (procmgr_ability(0, PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | aid, PROCMGR_AID_EOL) != EOK) ++failed;
    }
    if (procmgr_ability(0, PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AOP_LOCK | PROCMGR_AID_PRIORITY, PROCMGR_AID_EOL) != EOK) {
        *note = std::string("procmgr_ability(priority): ") + std::strerror(errno);
        return false;
    }
    // Leave root: supplementary groups first, then group, then user (real, effective, saved).
    if (setgroups(0, nullptr) != 0 || setgid(g) != 0 || setuid(u) != 0) {
        *note = std::string("leaving root: ") + std::strerror(errno);
        return false;
    }
    const bool noWayBack = setuid(0) != 0;  // must fail
    *uid = static_cast<int>(geteuid());
    const passwd* pw = getpwuid(geteuid());
    *note = "uid " + std::to_string(*uid) + (pw ? std::string(" (") + pw->pw_name + ")" : std::string()) +
            ", abilities locked: priority allowed, " + std::to_string(std::size(denied) - static_cast<std::size_t>(failed)) +
            " denied (spawn, fork, setuid, pathspace, signal, …)" + (noWayBack ? ", setuid(0) refused" : ", WARNING: setuid(0) allowed");
    return noWayBack;
}

bool user_known(const std::string& user, std::string* why) {
    if (user.empty() || user == "root" || geteuid() != 0) return true;
    if (getpwnam(user.c_str())) return true;
    if (user.size() <= 9 && user.find_first_not_of("0123456789") == std::string::npos) return true;
    *why = "--user: unknown user '" + user + "' (a name from /etc/passwd, a uid, or root)";
    return false;
}

#else  // not QNX

struct DeviceServer::Impl {};
DeviceServer::DeviceServer() : impl_(std::make_unique<Impl>()) {}
DeviceServer::~DeviceServer() = default;
void DeviceServer::set_tuner(std::function<std::string(const std::string&, const std::string&, double)>) {}

bool DeviceServer::start(LiveState*, int, std::function<void()>, std::function<void()>, std::string* why) {
    *why = "/dev/signallab exists on QNX only";
    return false;
}
void DeviceServer::stop() {}
bool drop_privileges(const std::string&, int* uid, std::string* note) {
    *uid = -1;
    *note = "unchanged (not QNX)";
    return true;
}
bool user_known(const std::string&, std::string*) { return true; }

#endif

// Kept for tests on any platform: the text and JSON the device serves.
std::string device_health_line(const LiveState& s) { return health_line(s); }
std::string device_status_json(const LiveState& s) { return status_json(s); }

}  // namespace runtime
}  // namespace signallab
