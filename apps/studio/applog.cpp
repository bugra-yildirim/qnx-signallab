#include "applog.h"

#include "signallab/build_info.hpp"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTextStream>

#include <cstdio>
#include <cstring>
#include <exception>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#endif

namespace studio {
namespace applog {
namespace {

constexpr qint64 kMaxBytes = 5 * 1024 * 1024;
constexpr int kKeepDays = 14;

QMutex g_mutex;
QFile* g_file = nullptr;
QString g_dir;
QtMessageHandler g_previous = nullptr;
#ifdef _WIN32
wchar_t g_dumpDir[MAX_PATH] = L"";
wchar_t g_marker[MAX_PATH] = L"";
#endif

QString markerPath() { return QDir(g_dir).filePath("last-run-crashed.txt"); }

void openFile() {
    const QString name = QDir(g_dir).filePath("studio-" + QDate::currentDate().toString("yyyyMMdd") + ".log");
    auto* f = new QFile(name);
    // a day's file that hit the size limit continues in studio-YYYYMMDD-2.log, -3, ...
    for (int i = 2; QFileInfo(f->fileName()).size() >= kMaxBytes && i < 100; ++i) {
        f->setFileName(QDir(g_dir).filePath(QString("studio-%1-%2.log").arg(QDate::currentDate().toString("yyyyMMdd")).arg(i)));
    }
    if (!f->open(QIODevice::Append | QIODevice::Text)) {
        delete f;
        return;
    }
    g_file = f;
}

void removeOld() {
    const QDateTime limit = QDateTime::currentDateTime().addDays(-kKeepDays);
    for (const QFileInfo& fi : QDir(g_dir).entryInfoList({"studio-*.log", "crash-*.dmp"}, QDir::Files)) {
        if (fi.lastModified() < limit) QFile::remove(fi.absoluteFilePath());
    }
}

void messageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    const char* level = "debug";
    switch (type) {
    case QtDebugMsg: level = "debug"; break;
    case QtInfoMsg: level = "info"; break;
    case QtWarningMsg: level = "qt-warning"; break;
    case QtCriticalMsg: level = "qt-critical"; break;
    case QtFatalMsg: level = "qt-fatal"; break;
    }
    if (type != QtDebugMsg) write(level, msg);
    if (g_previous) g_previous(type, ctx, msg);
}

#ifdef _WIN32
// Runs in a crashed process: no Qt, no allocation beyond what the OS calls need.
LONG WINAPI onCrash(EXCEPTION_POINTERS* info) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t dump[MAX_PATH];
    swprintf_s(dump, L"%s\\crash-%04d%02d%02d-%02d%02d%02d.dmp", g_dumpDir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
               t.wSecond);
    HANDLE f = CreateFileW(dump, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{GetCurrentThreadId(), info, FALSE};
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f, MiniDumpNormal, &mei, nullptr, nullptr);
        CloseHandle(f);
    }
    HANDLE m = CreateFileW(g_marker, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (m != INVALID_HANDLE_VALUE) {
        char line[512];
        const int n = std::snprintf(line, sizeof line, "exception 0x%08lX at %p; dump: %ls\r\n",
                                    info->ExceptionRecord->ExceptionCode, info->ExceptionRecord->ExceptionAddress, dump);
        DWORD w = 0;
        WriteFile(m, line, static_cast<DWORD>(n > 0 ? n : 0), &w, nullptr);
        CloseHandle(m);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

void onTerminate() {
    QString what = "std::terminate";
    if (auto e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& ex) {
            what = QString("uncaught exception: %1").arg(ex.what());
        } catch (...) {
            what = "uncaught exception";
        }
    }
    write("fatal", what);
    QFile m(markerPath());
    if (m.open(QIODevice::WriteOnly | QIODevice::Text)) m.write(what.toUtf8() + "\n");
    std::abort();
}

}  // namespace

QString directory() { return g_dir; }

QString currentFile() {
    QMutexLocker lock(&g_mutex);
    return g_file ? g_file->fileName() : QString();
}

void write(const char* level, const QString& text) {
    QMutexLocker lock(&g_mutex);
    if (!g_file) return;
    if (g_file->size() >= kMaxBytes) {
        g_file->close();
        delete g_file;
        g_file = nullptr;
        openFile();
        if (!g_file) return;
    }
    QTextStream s(g_file);
    s << QTime::currentTime().toString("HH:mm:ss.zzz") << ' ' << level << ' ' << QString(text).replace('\n', " | ") << '\n';
    s.flush();
}

void init() {
    if (g_file) return;
    g_dir = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("logs");
    QDir().mkpath(g_dir);
    removeOld();
    openFile();
    const auto bi = signallab::build_info();
    write("info", QString("SignalLab Studio %1 started (%2 %3, Qt %4, %5)")
                      .arg(QString::fromStdString(bi.version), QString::fromStdString(bi.compiler_id),
                           QString::fromStdString(bi.compiler_version), qVersion(), QSysInfo::prettyProductName()));
    g_previous = qInstallMessageHandler(messageHandler);
    std::set_terminate(onTerminate);
#ifdef _WIN32
    const QString dir = QDir::toNativeSeparators(g_dir);
    const QString marker = QDir::toNativeSeparators(markerPath());
    if (dir.size() < MAX_PATH - 40 && marker.size() < MAX_PATH) {
        dir.toWCharArray(g_dumpDir);
        g_dumpDir[dir.size()] = L'\0';
        marker.toWCharArray(g_marker);
        g_marker[marker.size()] = L'\0';
        SetUnhandledExceptionFilter(onCrash);
    }
#endif
}

QString takeCrashReport() {
    QFile m(markerPath());
    if (!m.exists() || !m.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    const QString text = QString::fromUtf8(m.readAll()).trimmed();
    m.close();
    QFile::remove(markerPath());
    write("info", "previous run crashed: " + text);
    return text;
}

}  // namespace applog
}  // namespace studio
