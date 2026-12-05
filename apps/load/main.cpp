// signallab-load: CPU load generator for priority experiments.
//
//   signallab-load [--threads 4] [--prio 15] [--seconds 20] [--after 0]
//
// --after S waits S seconds first: started in the background from an ssh session, the load
// begins after the session has closed (a shell `sleep` in the background keeps it open on QNX,
// and once the load runs, sshd below its priority cannot finish the session).
// Spins `threads` busy threads for `seconds`. With --prio > 0 on QNX/POSIX they run as
// SCHED_FIFO at that priority: a real-time loop above that priority keeps its deadlines,
// one below it is starved. Always time-limited.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <pthread.h>
#include <sched.h>
#endif

namespace {

double arg(int argc, char** argv, const char* name, double def) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], name) == 0) return std::strtod(argv[i + 1], nullptr);
    }
    return def;
}

}  // namespace

int main(int argc, char** argv) {
    const int threads = static_cast<int>(arg(argc, argv, "--threads", 4));
    const int prio = static_cast<int>(arg(argc, argv, "--prio", 15));
    const double seconds = arg(argc, argv, "--seconds", 20);
    const double after = arg(argc, argv, "--after", 0);
    if (threads < 1 || seconds <= 0 || seconds > 600 || after < 0 || after > 600) {
        std::fprintf(stderr, "usage: signallab-load [--threads N] [--prio P] [--seconds S<=600] [--after S<=600]\n");
        return 2;
    }
    if (after > 0) std::this_thread::sleep_for(std::chrono::duration<double>(after));

    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    std::atomic<unsigned long long> spins{0};
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t) {
        pool.emplace_back([&] {
#if !defined(_WIN32)
            if (prio > 0) {
                sched_param sp{};
                sp.sched_priority = prio;
                pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
            }
#endif
            unsigned long long local = 0;
            volatile double x = 1.0;
            while (std::chrono::steady_clock::now() < until) {
                for (int i = 0; i < 10000; ++i) x = x * 1.0000001 + 1e-9;
                ++local;
            }
            spins.fetch_add(local);
        });
    }
    std::printf("signallab-load: %d threads, priority %d, %.0f s\n", threads, prio, seconds);
    std::fflush(stdout);
    for (auto& t : pool) t.join();
    std::printf("signallab-load: done (%llu work units)\n", spins.load());
    return 0;
}
