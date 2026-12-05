#pragma once

// Studio's log file and crash handler.
//
// Every console line and every Qt warning goes to a log file in
//   %LOCALAPPDATA%\SignalLab\SignalLab Studio\logs\studio-YYYYMMDD.log
// (one file per day, at most 5 MB, files older than 14 days removed). On Windows a crash writes
// a minidump (crash-*.dmp) and a line to the log, and the next start reports it.

#include <QString>

namespace studio {
namespace applog {

// Opens the log, installs the Qt message handler and the crash handler. Call once after
// QApplication exists.
void init();

QString directory();
QString currentFile();

// One line in the log: "HH:mm:ss.zzz LEVEL text". Thread-safe.
void write(const char* level, const QString& text);

// The crash report of the previous run ("" if it ended normally). Cleared after reading.
QString takeCrashReport();

}  // namespace applog
}  // namespace studio
