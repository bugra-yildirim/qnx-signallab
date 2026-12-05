#include "targetlink.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>

namespace studio {

TargetSettings TargetSettings::load() {
    QSettings q;
    TargetSettings s;
    s.host = q.value("target/host", s.host).toString();
    // Shown and stored as "~/..." when under the home folder (no user name on screen);
    // expanded when ssh is run.
    s.key = QDir::fromNativeSeparators(q.value("target/key", "~/.ssh/id_ed25519").toString());
    const QString home = QDir::homePath() + "/";
    if (s.key.startsWith(home, Qt::CaseInsensitive)) s.key = "~/" + s.key.mid(home.size());
    s.vm = q.value("target/vm", s.vm).toString();
    s.vboxManage = q.value("target/vboxManage", TargetLink::detectVBoxManage()).toString();
    s.qnxBinDir = q.value("target/qnxBinDir", TargetLink::detectQnxBinDir()).toString();
    s.priority = q.value("target/priority", s.priority).toInt();
    s.fitFrames = q.value("target/fitFrames", s.fitFrames).toInt();
    if (s.qnxBinDir.isEmpty()) s.qnxBinDir = TargetLink::detectQnxBinDir();
    return s;
}

void TargetSettings::save() const {
    QSettings q;
    q.setValue("target/host", host);
    q.setValue("target/key", key);
    q.setValue("target/vm", vm);
    q.setValue("target/vboxManage", vboxManage);
    q.setValue("target/qnxBinDir", qnxBinDir);
    q.setValue("target/priority", priority);
    q.setValue("target/fitFrames", fitFrames);
}

CmdResult runProcess(const QString& program, const QStringList& args, int timeoutMs) {
    QProcess p;
    p.start(program, args);
    CmdResult r;
    if (!p.waitForStarted(5000)) {
        r.err = "cannot start " + program;
        return r;
    }
    p.closeWriteChannel();
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(2000);
        r.err = QString("timed out after %1 s").arg(timeoutMs / 1000);
        r.code = -2;
        return r;
    }
    r.code = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
    r.out = QString::fromLocal8Bit(p.readAllStandardOutput());
    r.err = QString::fromLocal8Bit(p.readAllStandardError());
    return r;
}

QString expandHome(const QString& path) {
    if (path == "~") return QDir::homePath();
    if (path.startsWith("~/") || path.startsWith("~\\")) return QDir::home().filePath(path.mid(2));
    return path;
}

QStringList TargetLink::sshOptions() const {
    return {"-o", "BatchMode=yes", "-o", "ConnectTimeout=8", "-o", "LogLevel=ERROR",
            // Windows' own OpenSSH (9.5) corrupts umac-128-etm, which QNX's sshd prefers.
            "-o", "MACs=hmac-sha2-256-etm@openssh.com,hmac-sha2-256",
            "-o", "StrictHostKeyChecking=accept-new", "-i", expandHome(s_.key)};
}

// A failed connection while the configured key file does not exist: say what to do instead of
// only ssh's own text (verification F-032). ssh still tries the agent and the default keys.
static void addKeyHint(CmdResult& r, const QString& key) {
    if (r.ok() || QFileInfo::exists(expandHome(key))) return;
    r.err = QString("The SSH key %1 does not exist. Create one with  ssh-keygen -t ed25519  and give the target "
                    "its public key (docs/ENVIRONMENT.md), or choose another key on the Target page.\n%2")
                .arg(QDir::toNativeSeparators(key), r.err);
}

CmdResult TargetLink::ssh(const QString& command, int timeoutMs) const {
    QStringList a = sshOptions();
    a << ("root@" + s_.host) << command;
    CmdResult r = runProcess("ssh", a, timeoutMs);
    if (r.code == 255 || r.code == -2) addKeyHint(r, s_.key);
    return r;
}

CmdResult TargetLink::scp(const QStringList& files, const QString& remoteDir, int timeoutMs) const {
    QStringList a = {"-q"};
    a << sshOptions() << files << ("root@" + s_.host + ":" + remoteDir + "/");
    CmdResult r = runProcess("scp", a, timeoutMs);
    if (!r.ok()) addKeyHint(r, s_.key);
    return r;
}

CmdResult TargetLink::fetch(const QStringList& remoteFiles, const QString& localDir, int timeoutMs) const {
    // Destination "." inside the target folder: a Windows path such as C:/x given to scp
    // could be read as host "C" by some scp builds.
    QStringList a = {"-q"};
    a << sshOptions();
    for (const auto& f : remoteFiles) a << ("root@" + s_.host + ":" + f);
    a << ".";
    QProcess p;
    p.setWorkingDirectory(localDir);
    p.start("scp", a);
    CmdResult r;
    if (!p.waitForStarted(5000)) {
        r.err = "cannot start scp";
        return r;
    }
    p.closeWriteChannel();
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(2000);
        r.err = QString("timed out after %1 s").arg(timeoutMs / 1000);
        r.code = -2;
        return r;
    }
    r.code = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
    r.out = QString::fromLocal8Bit(p.readAllStandardOutput());
    r.err = QString::fromLocal8Bit(p.readAllStandardError());
    return r;
}

CmdResult TargetLink::vbox(const QStringList& args, int timeoutMs) const {
    if (s_.vboxManage.isEmpty() || !QFileInfo::exists(s_.vboxManage)) {
        CmdResult r;
        r.err = "VBoxManage.exe not found; set its path on the Target page";
        return r;
    }
    return runProcess(s_.vboxManage, args, timeoutMs);
}

QString TargetLink::vmState() const {
    const CmdResult r = vbox({"showvminfo", s_.vm, "--machinereadable"}, 10000);
    if (!r.ok()) return QString();
    for (const auto& line : r.out.split('\n')) {
        if (line.startsWith("VMState=")) return line.mid(8).trimmed().remove('"');
    }
    return QString();
}

CmdResult TargetLink::install() const {
    const QDir d(s_.qnxBinDir);
    QStringList files;
    for (const char* n : {"signallab-runtime", "signallab-vboard", "signallab-load", "signallab-ctl"}) {
        const QString f = d.filePath(n);
        if (!QFileInfo::exists(f)) {
            CmdResult r;
            r.err = "missing " + f + " (build the QNX target first, or set the folder on the Target page)";
            return r;
        }
        files << f;
    }
    const QString root = remoteRoot();
    // Running programs cannot be overwritten on QNX ("text busy").
    // Remove the old files first: scp cannot always reopen a program that was running a
    // moment ago ("dest open ... Failure"), while unlinking it always works.
    ssh("for p in signallab-runtime signallab-vboard signallab-load signallab-ctl; do slay -f $p 2>/dev/null; done; sleep 0.3; "
        "mkdir -p " + root + "/bin " + root + "/projects " + root + "/runs; "
        "rm -f " + root + "/bin/signallab-runtime " + root + "/bin/signallab-vboard " + root + "/bin/signallab-load " + root + "/bin/signallab-ctl");
    CmdResult r = scp(files, root + "/bin");
    if (!r.ok()) return r;
    return ssh("chmod +x " + root + "/bin/* && echo '" + localBuildId() + "' > " + root + "/bin/build.id && " + root +
               "/bin/signallab-runtime --version");
}

QString TargetLink::localBuildId() const {
    QStringList parts;
    for (const char* n : {"signallab-runtime", "signallab-vboard", "signallab-load", "signallab-ctl"}) {
        const QFileInfo f(QDir(s_.qnxBinDir).filePath(n));
        if (!f.exists()) return QString();
        parts << QString("%1:%2:%3").arg(n).arg(f.size()).arg(f.lastModified().toMSecsSinceEpoch());
    }
    return parts.join(' ');
}

bool TargetLink::installedBuildIsCurrent() const {
    const QString want = localBuildId();
    if (want.isEmpty()) return false;
    const CmdResult r = ssh("cat " + remoteRoot() + "/bin/build.id 2>/dev/null");
    return r.ok() && r.out.trimmed() == want;
}

QStringList TargetLink::rewriteDataPaths(nlohmann::json& pipeline) {
    QStringList files, names;
    if (!pipeline.contains("blocks") || !pipeline["blocks"].is_array()) return files;
    for (auto& b : pipeline["blocks"]) {
        const std::string type = b.value("type", "");
        if (type != "source.recording" && type != "source.table" && type != "source.rows") continue;
        if (!b.contains("params") || !b["params"].contains("path") || !b["params"]["path"].is_string()) continue;
        const QFileInfo fi(QString::fromStdString(b["params"]["path"].get<std::string>()));
        if (!fi.isFile()) continue;  // the runtime then names the missing file
        if (!names.contains(fi.fileName())) {
            names << fi.fileName();
            files << fi.absoluteFilePath();
        }
        b["params"]["path"] = (remoteRoot() + "/data/" + fi.fileName()).toStdString();
    }
    return files;
}

CmdResult TargetLink::uploadData(const QStringList& localFiles) const {
    CmdResult r;
    r.code = 0;
    if (localFiles.isEmpty()) return r;
    const QString root = remoteRoot();
    // one line per file: its size on the target, empty when it is not there
    QString cmd = "mkdir -p " + root + "/data";
    for (const QString& f : localFiles) cmd += "; echo \"$(wc -c < '" + root + "/data/" + QFileInfo(f).fileName() + "' 2>/dev/null)\"";
    const CmdResult sizes = ssh(cmd);
    const QStringList lines = sizes.out.split('\n');
    QStringList send;
    for (int i = 0; i < localFiles.size(); ++i) {
        bool ok = false;
        const qint64 there = lines.value(i).trimmed().toLongLong(&ok);
        if (!sizes.ok() || !ok || there != QFileInfo(localFiles[i]).size()) send << localFiles[i];
    }
    if (send.isEmpty()) return r;
    r = scp(send, root + "/data", 300000);
    if (!r.ok()) r.err = "copying the data files: " + r.err;
    return r;
}

QString TargetLink::detectQnxBinDir() {
    const QString app = QCoreApplication::applicationDirPath();
    for (const QString& c : {app + "/qnx-x86_64", app + "/../qnx-x86_64-release", app + "/../../build/qnx-x86_64-release"}) {
        if (QFileInfo::exists(c + "/signallab-runtime")) return QDir(c).absolutePath();
    }
    return QString();
}

QString TargetLink::detectVBoxManage() {
    for (const QString& c : {QString("C:/Program Files/Oracle/VirtualBox/VBoxManage.exe"),
                             QString("C:/Program Files (x86)/Oracle/VirtualBox/VBoxManage.exe")}) {
        if (QFileInfo::exists(c)) return c;
    }
    return QString();
}

QString TargetLink::localRuntime() {
    return QDir(QCoreApplication::applicationDirPath()).filePath("signallab-runtime.exe");
}

const char* const kHypervisorFix =
    "In a Command Prompt run as administrator: bcdedit /set hypervisorlaunchtype off, then restart Windows (README). "
    "WSL 2 and Docker Desktop do not run while it is off; installing or updating them can turn it on again.";

int windowsHypervisor() {
#ifdef Q_OS_WIN
    const CmdResult hv = runProcess("powershell.exe", {"-NoProfile", "-NonInteractive", "-Command",
                                                      "(Get-CimInstance Win32_ComputerSystem).HypervisorPresent"}, 30000);
    if (!hv.ok()) return -1;
    const QString v = hv.out.trimmed();
    if (v.compare("True", Qt::CaseInsensitive) == 0) return 1;
    if (v.compare("False", Qt::CaseInsensitive) == 0) return 0;
    return -1;
#else
    return -1;
#endif
}

bool savedStateMismatch(const CmdResult& r) {
    const QString t = r.out + r.err;
    return t.contains("VERR_SSM_LOAD_CONFIG_MISMATCH") || t.contains("Saved state", Qt::CaseInsensitive);
}

}  // namespace studio
