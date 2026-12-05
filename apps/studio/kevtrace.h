#pragma once

// QNX system-profiler traces (.kev files written by tracelogger), read without the SDP's
// traceparser library: the text header, the system page, then 16-byte events
// (<sys/trace.h>: header with CPU, structure, class and event; three data words). Kept are what
// the timing view needs: which thread runs on each CPU, the states of every thread, process and
// thread names, and user events (the runtime's step markers, codes 100 and 101).

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace studio {
namespace kev {

struct Running {  // a thread on a CPU from t0 to t1 (seconds from the first event)
    int cpu = 0;
    double t0 = 0, t1 = 0;
    std::uint32_t pid = 0, tid = 0;
};
struct State {  // a thread entering a state
    double t = 0;
    int cpu = 0;
    std::uint32_t pid = 0, tid = 0;
    int state = 0;  // STATE_* of <sys/states.h>: 1 running, 2 ready, 4 send, 5 receive, 6 reply, ...
};
struct User {
    double t = 0;
    int cpu = 0;
    int code = 0;
    std::uint32_t d1 = 0, d2 = 0;
};

struct Trace {
    double cyclesPerSec = 0;
    int cpus = 0;
    double duration = 0;
    std::size_t events = 0;
    std::vector<Running> running;  // per CPU, in time order
    std::vector<State> states;     // all threads, in time order
    std::vector<User> user;        // in time order
    std::map<std::uint32_t, std::string> processes;                                // pid -> path
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::string> threadNames;    // (pid, tid) -> name
    std::map<std::string, std::string> header;                                     // TRACE_* attributes

    std::string processName(std::uint32_t pid) const;  // the last path component
    std::string threadName(std::uint32_t pid, std::uint32_t tid) const;
};

// Returns false with the reason if the bytes are not a readable trace.
bool parse(const std::string& bytes, Trace* out, std::string* why);

const char* stateName(int state);

// The real-time loop in the trace: the thread named `thread` of the process whose name ends in
// `process`, and per step (between the runtime's markers 100 and 101):
struct Step {
    double begin = 0, end = 0;  // markers
    double wake = -1;           // the loop thread became runnable (READY) for the last time before it ran
    double run = -1;            // ... and then running
    double latency = -1;        // run - wake: scheduling latency (s)
    double processing = -1;     // end - run: the step's work after the wake-up (s)
    double busy = 0;            // time the loop thread ran inside the step (s)
    int preemptions = 0;        // RUNNING -> READY inside the step
    int cpu = -1;               // CPU it ended on
    int migrations = 0;         // CPU changes inside the step
};
struct Loop {
    bool found = false;
    std::uint32_t pid = 0, tid = 0;
    std::vector<Step> steps;
};
Loop analyse(const Trace& t, const std::string& process = "signallab-runtime", const std::string& thread = "rt-loop");

}  // namespace kev
}  // namespace studio
