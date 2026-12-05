#include "kevtrace.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace studio {
namespace kev {

namespace {

// <sys/trace.h>
constexpr std::uint32_t kStructMask = 0x3u << 30, kStructS = 0, kStructCB = 1u << 30, kStructCC = 2u << 30, kStructCE = 3u << 30;
constexpr int kClassControl = 1, kClassThread = 4, kClassUser = 6;  // internal classes (header bits 10..14)
constexpr int kControlTime = 1;
constexpr int kProcCreateName = 3 << 6, kThreadName = 5 << 6;
constexpr int kStateRunning = 1;

std::uint32_t rd32(const char* p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;  // little endian (TRACE_LITTLE_ENDIAN); x86 and aarch64 hosts
}

}  // namespace

std::string Trace::processName(std::uint32_t pid) const {
    const auto it = processes.find(pid);
    if (it == processes.end()) return "pid " + std::to_string(pid);
    const auto k = it->second.find_last_of('/');
    return k == std::string::npos ? it->second : it->second.substr(k + 1);
}

std::string Trace::threadName(std::uint32_t pid, std::uint32_t tid) const {
    const auto it = threadNames.find({pid, tid});
    return it == threadNames.end() ? "tid " + std::to_string(tid) : it->second;
}

const char* stateName(int s) {
    static const char* names[] = {"dead",       "running",  "ready",    "stopped", "send",     "receive",   "reply",
                                  "mq send",    "mq recv",  "waitpage", "sigsusp", "sigwait",  "nanosleep", "mutex",
                                  "condvar",    "join",     "intr",     "sem",     "waitctx",  "rwlock r",  "rwlock w",
                                  "barrier",    "pipe",     "",         "create",  "destroy",  "muon",      "tracebuffer"};
    return s >= 0 && s < static_cast<int>(sizeof names / sizeof names[0]) ? names[s] : "?";
}

bool parse(const std::string& b, Trace* out, std::string* why) {
    auto fail = [why](const char* m) {
        if (why) *why = m;
        return false;
    };
    Trace t;
    if (b.compare(0, 18, "TRACE_HEADER_BEGIN") != 0) return fail("not a QNX trace (no TRACE_HEADER_BEGIN)");
    const std::string endKey = "TRACE_HEADER_END::";
    const auto end = b.find(endKey);
    if (end == std::string::npos) return fail("trace header not terminated");
    // header attributes: TRACE_KEY::value, back to back
    for (std::size_t p = 0; p < end;) {
        const auto sep = b.find("::", p);
        if (sep == std::string::npos || sep > end) break;
        auto next = b.find("TRACE_", sep + 2);
        if (next == std::string::npos || next > end) next = end;
        t.header[b.substr(p, sep - p)] = b.substr(sep + 2, next - sep - 2);
        p = next;
    }
    if (t.header.count("TRACE_LITTLE_ENDIAN") == 0) return fail("only little-endian traces are supported");
    t.cyclesPerSec = std::atof(t.header["TRACE_CYCLES_PER_SEC"].c_str());
    t.cpus = std::atoi(t.header["TRACE_CPU_NUM"].c_str());
    const std::size_t syspage = static_cast<std::size_t>(std::atol(t.header["TRACE_SYSPAGE_LEN"].c_str()));
    if (!(t.cyclesPerSec > 0) || t.cpus < 1 || t.cpus > 64) return fail("trace header without clock or CPUs");
    const std::size_t first = end + endKey.size() + syspage;
    if (first > b.size()) return fail("trace truncated in the system page");

    // per CPU: the high word of the cycle counter and the last low word (wrap detection)
    std::vector<std::uint64_t> msb(static_cast<std::size_t>(t.cpus), 0);
    std::vector<std::uint32_t> lastLsb(static_cast<std::size_t>(t.cpus), 0);
    std::vector<bool> haveTime(static_cast<std::size_t>(t.cpus), false);
    struct Raw {
        std::uint64_t cyc;
        int cpu, cls, ev;
        std::uint32_t d1, d2;
    };
    std::vector<Raw> raw;
    // combined events (names): per CPU, the one being assembled
    struct Combined {
        bool open = false;
        int ev = 0;
        std::uint32_t a = 0, c = 0;
        std::string text;
    };
    std::vector<Combined> comb(static_cast<std::size_t>(t.cpus));
    for (std::size_t k = first; k + 16 <= b.size(); k += 16) {
        const std::uint32_t h = rd32(&b[k]), d0 = rd32(&b[k + 4]), d1 = rd32(&b[k + 8]), d2 = rd32(&b[k + 12]);
        const int cpu = static_cast<int>((h >> 24) & 0x3fu);
        const int cls = static_cast<int>((h >> 10) & 0x1fu);
        const int ev = static_cast<int>(h & 0x3ffu);
        const std::uint32_t st = h & kStructMask;
        if (h == 0 || cpu >= t.cpus) continue;  // padding at the end of a buffer
        ++t.events;
        const auto c = static_cast<std::size_t>(cpu);
        if (cls == kClassControl && ev == kControlTime) {  // d1 = high word, d2 = low word
            msb[c] = d1;
            lastLsb[c] = d2;
            haveTime[c] = true;
            continue;
        }
        if (!haveTime[c]) continue;
        if (d0 < lastLsb[c] && lastLsb[c] - d0 > 0x80000000u) ++msb[c];  // the low word wrapped
        lastLsb[c] = d0;
        const std::uint64_t cyc = (msb[c] << 32) | d0;
        if (cls == kClassThread && (ev == kProcCreateName || ev == kThreadName)) {
            Combined& cb = comb[c];
            if (st == kStructCB) {
                cb = Combined{true, ev, d1, d2, {}};
            } else if (cb.open && cb.ev == ev && (st == kStructCC || st == kStructCE)) {
                char bytes[8];
                std::memcpy(bytes, &d1, 4);
                std::memcpy(bytes + 4, &d2, 4);
                for (char ch : bytes) {
                    if (ch == 0) break;
                    cb.text.push_back(ch);
                }
                if (st == kStructCE) {
                    if (ev == kProcCreateName) t.processes[cb.c] = cb.text;  // a = ppid, c = pid
                    else t.threadNames[{cb.a, cb.c}] = cb.text;               // a = pid, c = tid
                    cb.open = false;
                }
            }
            continue;
        }
        if (st != kStructS) continue;
        if ((cls == kClassThread && ev < 64) || cls == kClassUser) raw.push_back({cyc, cpu, cls, ev, d1, d2});
    }
    if (raw.empty()) return fail("the trace has no thread or user events");
    std::stable_sort(raw.begin(), raw.end(), [](const Raw& x, const Raw& y) { return x.cyc < y.cyc; });
    const std::uint64_t t0 = raw.front().cyc;
    auto sec = [&](std::uint64_t cyc) { return static_cast<double>(cyc - t0) / t.cyclesPerSec; };
    t.duration = sec(raw.back().cyc);
    std::vector<int> open(static_cast<std::size_t>(t.cpus), -1);  // index in t.running per CPU
    for (const Raw& r : raw) {
        const double s = sec(r.cyc);
        if (r.cls == kClassUser) {
            t.user.push_back({s, r.cpu, r.ev, r.d1, r.d2});
            continue;
        }
        t.states.push_back({s, r.cpu, r.d1, r.d2, r.ev});
        if (r.ev == kStateRunning) {
            auto& o = open[static_cast<std::size_t>(r.cpu)];
            if (o >= 0) t.running[static_cast<std::size_t>(o)].t1 = s;
            t.running.push_back({r.cpu, s, s, r.d1, r.d2});
            o = static_cast<int>(t.running.size() - 1);
        }
    }
    for (int o : open) {
        if (o >= 0) t.running[static_cast<std::size_t>(o)].t1 = t.duration;
    }
    *out = std::move(t);
    return true;
}

Loop analyse(const Trace& t, const std::string& process, const std::string& thread) {
    Loop L;
    for (const auto& [key, name] : t.threadNames) {
        if (name != thread) continue;
        const std::string p = t.processName(key.first);
        if (p.size() >= process.size() && p.compare(p.size() - process.size(), process.size(), process) == 0) {
            L.found = true;
            L.pid = key.first;
            L.tid = key.second;
        }
    }
    if (!L.found) return L;
    std::vector<const State*> mine;
    for (const auto& s : t.states) {
        if (s.pid == L.pid && s.tid == L.tid) mine.push_back(&s);
    }
    // steps: a begin marker (100) followed by an end marker (101) of the loop's process
    double begin = -1;
    for (const auto& u : t.user) {
        if (u.code == 100) begin = u.t;
        if (u.code != 101 || begin < 0) continue;
        Step st;
        st.begin = begin;
        st.end = u.t;
        begin = -1;
        int lastCpu = -1;
        double runningSince = -1, ready = -1;
        for (const State* s : mine) {
            if (s->t < st.begin) {  // the state the step starts in
                runningSince = s->state == 1 ? st.begin : -1;
                if (s->state == 1) lastCpu = s->cpu;
                continue;
            }
            if (s->t > st.end) break;
            if (s->state == 2) {  // ready: preempted if it was running, else woken up
                if (runningSince >= 0) {
                    ++st.preemptions;
                    st.busy += s->t - runningSince;
                    runningSince = -1;
                }
                ready = s->t;
            } else if (s->state == 1) {
                if (ready >= 0) {  // the last ready -> running pair: the wake-up after the sensor wait
                    st.wake = ready;
                    st.run = s->t;
                    ready = -1;
                }
                if (lastCpu >= 0 && s->cpu != lastCpu) ++st.migrations;
                lastCpu = s->cpu;
                runningSince = s->t;
            } else if (runningSince >= 0) {  // blocked (e.g. waiting for the sensor)
                st.busy += s->t - runningSince;
                runningSince = -1;
            }
        }
        if (runningSince >= 0) st.busy += st.end - runningSince;
        if (st.wake >= 0 && st.run >= st.wake) st.latency = st.run - st.wake;
        if (st.run >= 0) st.processing = st.end - st.run;
        st.cpu = lastCpu;
        L.steps.push_back(st);
    }
    return L;
}

}  // namespace kev
}  // namespace studio
