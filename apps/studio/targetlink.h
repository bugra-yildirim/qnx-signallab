#pragma once

// Talking to the QNX target from Windows: OpenSSH (ssh.exe / scp.exe), VirtualBox
// (VBoxManage.exe) and the per-machine target settings. All calls are synchronous;
// pages run them through QtConcurrent so the UI stays responsive.

#include <nlohmann/json.hpp>

#include <QString>
#include <QStringList>

namespace studio {

struct TargetSettings {
    QString host = "192.168.56.10";
    QString key;            // private key file; "~/" = the user's home folder
    QString vm = "signallab-qnx";
    QString vboxManage;     // VBoxManage.exe
    QString qnxBinDir;      // folder with the QNX builds of signallab-runtime / -vboard / -load
    int priority = 20;
    int fitFrames = 20;

    static TargetSettings load();
    void save() const;
};

// "~/x" -> <home folder>/x; other paths unchanged.
QString expandHome(const QString& path);

struct CmdResult {
    int code = -1;
    QString out;
    QString err;
    bool ok() const { return code == 0; }
    QString text() const { return (out + (err.isEmpty() ? "" : "\n" + err)).trimmed(); }
};

class TargetLink {
public:
    explicit TargetLink(TargetSettings s) : s_(std::move(s)) {}

    CmdResult ssh(const QString& command, int timeoutMs = 20000) const;
    CmdResult scp(const QStringList& localFiles, const QString& remoteDir, int timeoutMs = 60000) const;
    // Copies files from the target into a local folder.
    CmdResult fetch(const QStringList& remoteFiles, const QString& localDir, int timeoutMs = 60000) const;
    CmdResult vbox(const QStringList& args, int timeoutMs = 30000) const;

    // "running", "poweroff", ... or "" if VirtualBox / the VM is not found.
    QString vmState() const;

    // Copies the QNX programs and makes them executable (stops running ones first), and
    // records which local build they came from (bin/build.id).
    CmdResult install() const;
    // Identity of the local QNX build (sizes and times of the program files), "" if missing.
    QString localBuildId() const;
    // True if the target runs exactly the local QNX build.
    bool installedBuildIsCurrent() const;

    static QString remoteRoot() { return "/data/signallab"; }
    // The recordings and tables a pipeline reads (source.recording, .table, .rows; paths on this
    // PC) are named in <root>/data on the target: rewrites their paths and returns the local
    // files to copy there (one per file name).
    static QStringList rewriteDataPaths(nlohmann::json& pipeline);
    // Copies the files to <root>/data, skipping those already there with the same size.
    CmdResult uploadData(const QStringList& localFiles) const;
    static QString detectQnxBinDir();
    static QString detectVBoxManage();
    static QString localRuntime();  // signallab-runtime.exe next to Studio

    const TargetSettings& settings() const { return s_; }

private:
    QStringList sshOptions() const;
    TargetSettings s_;
};

CmdResult runProcess(const QString& program, const QStringList& args, int timeoutMs);

// Whether a Windows hypervisor runs (Hyper-V, WSL 2, memory integrity): VirtualBox then runs on
// top of it and QNX hangs at boot (README). 1 = on, 0 = off, -1 = cannot tell. Takes ~1 s.
int windowsHypervisor();
// What to do about it, one line
extern const char* const kHypervisorFix;
// VirtualBox refuses a VM's saved state made with other settings (e.g. made while the Windows
// hypervisor was on): true if `r` is that error
bool savedStateMismatch(const CmdResult& r);

}  // namespace studio
