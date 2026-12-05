#include "signallab/util/log.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#if defined(__QNX__)
#include <pthread.h>
#include <sys/slog2.h>
#elif !defined(_WIN32)
#include <pthread.h>
#endif

namespace signallab {
namespace util {

namespace {
char g_name[48] = "signallab";
#if defined(__QNX__)
slog2_buffer_t g_buffer = nullptr;
#endif
}  // namespace

void log_init(const char* name) {
    std::snprintf(g_name, sizeof g_name, "%s", name);
#if defined(__QNX__)
    slog2_buffer_set_config_t config{};
    config.buffer_set_name = g_name;
    config.num_buffers = 1;
    config.verbosity_level = SLOG2_INFO;
    config.buffer_config[0].buffer_name = "events";
    config.buffer_config[0].num_pages = 4;
    slog2_buffer_t handles[1] = {nullptr};
    if (slog2_register(&config, handles, 0) == 0) g_buffer = handles[0];
#endif
}

void logf(const char* fmt, ...) {
    char msg[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, args);
    va_end(args);
    std::size_t n = std::strlen(msg);
    while (n > 0 && (msg[n - 1] == '\n' || msg[n - 1] == '\r')) msg[--n] = '\0';
    std::fprintf(stderr, "%s: %s\n", g_name, msg);
#if defined(__QNX__)
    if (g_buffer) {
        const bool warning = std::strncmp(msg, "warning", 7) == 0 || std::strncmp(msg, "SAFE STATE", 10) == 0 ||
                             std::strncmp(msg, "watchdog", 8) == 0;
        slog2c(g_buffer, 0, warning ? SLOG2_WARNING : SLOG2_INFO, msg);
    }
#endif
}

void set_thread_name(const char* name) {
#if defined(__QNX__) || defined(__linux__)
    pthread_setname_np(pthread_self(), name);
#else
    (void)name;
#endif
}

}  // namespace util
}  // namespace signallab
