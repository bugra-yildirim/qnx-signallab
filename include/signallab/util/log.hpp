#pragma once

// Event log for the SignalLab programs: every message goes to stderr, and on QNX also to the
// system log (slog2), where `slog2info` shows it next to the messages of the OS services:
//
//   slog2info -b signallab-runtime        # or signallab-vboard
//
// Messages starting with "warning" or "SAFE STATE" are logged as warnings. Intended for
// events (start, safe-state transitions, faults), not for every frame; it formats into a
// fixed buffer and does not allocate.

namespace signallab {
namespace util {

// Registers the slog2 buffer set `name` (QNX); elsewhere only remembers the name. Optional:
// without it messages go to stderr only.
void log_init(const char* name);

#if defined(__GNUC__) || defined(__clang__)
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
#else
void logf(const char* fmt, ...);
#endif

// Names the calling thread (shown by `pidin` on QNX); no effect where unsupported.
void set_thread_name(const char* name);

}  // namespace util
}  // namespace signallab
