#include "pythonblocks.h"

#include "mainwindow.h"
#include "pipelinepage.h"
#include "project.h"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"
#include "signallab/ml/model.hpp"
#include "signallab/ml/onnx.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace studio::python {

using nlohmann::json;

namespace {

QString g_cachedText;
bool g_cachedOk = false;
bool g_cached = false;

json readJson(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return nullptr;
    try {
        return json::parse(f.readAll().toStdString());
    } catch (const std::exception&) {
        return nullptr;
    }
}

bool writeJson(const QString& path, const json& j) {
    std::ofstream out(QFile::encodeName(path).toStdString(), std::ios::binary);
    out << j.dump();
    return out.good();
}

QString docs() { return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation); }

}  // namespace

QString venvDir() { return QDir(docs()).filePath("SignalLab/python"); }
QString userBlocksDir() { return QDir(docs()).filePath("SignalLab/blocks"); }

QString sdkDir() {
    const QString app = QCoreApplication::applicationDirPath();
    for (const QString& c : {app + "/python", app + "/../../python", app + "/../python"}) {
        if (QFileInfo::exists(c + "/signallab/__init__.py")) return QDir(c).absolutePath();
    }
    return QString();
}

QString interpreter() {
    const QString set = QSettings().value("python/interpreter").toString();
    if (!set.isEmpty() && QFileInfo::exists(set)) return set;
    const QString env = qEnvironmentVariable("SIGNALLAB_PYTHON");
    if (!env.isEmpty() && QFileInfo::exists(env)) return env;
    const QString venv = QDir(venvDir()).filePath("Scripts/python.exe");
    if (QFileInfo::exists(venv)) return venv;
    const QString ex = MainWindow::examplesDir();
    if (!ex.isEmpty()) {
        const QString repo = QDir(ex).filePath("../.venv/Scripts/python.exe");
        if (QFileInfo::exists(repo)) return QDir::cleanPath(repo);
    }
    const QString py = QStandardPaths::findExecutable("py");
    if (!py.isEmpty()) return py;
    const QString p = QStandardPaths::findExecutable("python");
    // The Microsoft Store alias opens the Store instead of running Python.
    if (!p.isEmpty() && !p.contains("WindowsApps", Qt::CaseInsensitive)) return p;
    return QString();
}

QStringList interpreterArgs() {
    return QFileInfo(interpreter()).baseName().compare("py", Qt::CaseInsensitive) == 0 ? QStringList{"-3"} : QStringList{};
}

QString configuredInterpreter() { return QSettings().value("python/interpreter").toString(); }

void setInterpreter(const QString& path) {
    QSettings().setValue("python/interpreter", path);
    g_cached = false;
}

namespace {

QProcessEnvironment pythonEnv() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString sdk = sdkDir();
    const QString old = env.value("PYTHONPATH");
    env.insert("PYTHONPATH", old.isEmpty() ? sdk : sdk + ";" + old);
    env.insert("PYTHONIOENCODING", "utf-8");
    env.insert("PYTHONDONTWRITEBYTECODE", "1");
    return env;
}

struct Proc {
    int code = -1;
    QString out, err;
    bool timedOut = false;
};

Proc runPython(const QStringList& args, int timeoutMs) {
    Proc r;
    const QString exe = interpreter();
    if (exe.isEmpty()) {
        r.err = "no Python interpreter found";
        return r;
    }
    QProcess p;
    p.setProcessEnvironment(pythonEnv());
    p.start(exe, interpreterArgs() + args);
    if (!p.waitForStarted(10000)) {
        r.err = "cannot start " + exe;
        return r;
    }
    p.closeWriteChannel();
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(3000);
        r.timedOut = true;
        r.err = QString("timed out after %1 s").arg(timeoutMs / 1000);
        return r;
    }
    r.code = p.exitCode();
    r.out = QString::fromUtf8(p.readAllStandardOutput());
    r.err = QString::fromUtf8(p.readAllStandardError());
    return r;
}

}  // namespace

Check check() {
    if (g_cached) return {g_cachedOk, g_cachedText};
    Check c;
    if (interpreter().isEmpty()) {
        c.text = "No Python found. Use Set up Python, or set SIGNALLAB_PYTHON to a python.exe.";
    } else if (sdkDir().isEmpty()) {
        c.text = "The SignalLab Python SDK (python/signallab) was not found next to Studio.";
    } else {
        const Proc p = runPython({"-c", "import sys, numpy, sklearn, signallab; "
                                        "print('Python ' + sys.version.split()[0] + ' · scikit-learn ' + sklearn.__version__)"},
                                 60000);
        c.ok = p.code == 0;
        c.text = c.ok ? p.out.trimmed() : "Python found (" + interpreter() + ") but " +
                                              (p.err.contains("No module named") ? p.err.trimmed().section('\n', -1)
                                                                                 : QString("it failed: ") + p.err.trimmed().right(200));
    }
    g_cached = true;
    g_cachedOk = c.ok;
    g_cachedText = c.text;
    return c;
}

Check setupEnvironment(const std::function<void(const QString&)>& progress) {
    // A base interpreter to create the venv from: the py launcher or python on PATH.
    QString base = QStandardPaths::findExecutable("py");
    QStringList baseArgs = {"-3"};
    if (base.isEmpty()) {
        base = QStandardPaths::findExecutable("python");
        baseArgs.clear();
        if (base.contains("WindowsApps", Qt::CaseInsensitive)) base.clear();
    }
    if (base.isEmpty()) return {false, "Install Python 3.10 or later from python.org first (with the py launcher)."};
    const QString lock = QDir(sdkDir()).filePath("requirements.lock.txt");
    if (!QFileInfo::exists(lock)) return {false, "requirements.lock.txt not found next to the SDK"};
    auto step = [&](const QString& exe, const QStringList& args, int timeoutMs) -> Proc {
        progress(QFileInfo(exe).fileName() + " " + args.join(' '));
        QProcess p;
        p.start(exe, args);
        Proc r;
        if (!p.waitForStarted(10000) || !p.waitForFinished(timeoutMs)) {
            p.kill();
            r.err = "did not finish";
            return r;
        }
        r.code = p.exitCode();
        r.out = QString::fromLocal8Bit(p.readAllStandardOutput());
        r.err = QString::fromLocal8Bit(p.readAllStandardError());
        return r;
    };
    QDir().mkpath(QFileInfo(venvDir()).absolutePath());
    Proc v = step(base, baseArgs + QStringList{"-m", "venv", venvDir()}, 180000);
    if (v.code != 0) return {false, "creating the venv failed: " + v.err.right(300)};
    const QString py = QDir(venvDir()).filePath("Scripts/python.exe");
    Proc i = step(py, {"-m", "pip", "install", "--disable-pip-version-check", "-r", lock}, 900000);
    if (i.code != 0) return {false, "installing the packages failed: " + (i.err + i.out).right(400)};
    setInterpreter(py);
    const Check c = check();
    progress(c.text);
    return c;
}

Result run(const QString& command, const json& job, int timeoutMs) {
    Result r;
    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        r.error = "no temporary folder";
        return r;
    }
    const QString jobPath = tmp.filePath("job.json"), outPath = tmp.filePath("result.json");
    if (!writeJson(jobPath, job)) {
        r.error = "cannot write the job file";
        return r;
    }
    const Proc p = runPython({"-m", "signallab.worker", command, jobPath, outPath}, timeoutMs);
    r.data = readJson(outPath);
    if (r.data.is_object()) {
        r.ok = r.data.value("ok", false);
        if (!r.ok) r.error = QString::fromStdString(r.data.value("error", "Python job failed"));
        return r;
    }
    r.error = p.err.isEmpty() ? QString("the Python job wrote no result") : p.err.trimmed().right(600);
    return r;
}

Result describe(const QString& name, const QString& code) {
    Result r = run("describe", {{"name", name.toStdString()}, {"code", code.toStdString()}}, 60000);
    if (r.ok) r.data = r.data["block"];
    return r;
}

BlockFile readBlockFile(const QString& path) {
    BlockFile b;
    b.path = path;
    b.name = QFileInfo(path).fileName();
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) b.code = QString::fromUtf8(f.readAll());
    QString stem = b.name;
    stem.chop(QString(".slblock.py").size());
    const QDir dir = QFileInfo(path).absoluteDir();
    b.block = readJson(dir.filePath(stem + ".block.json"));
    b.model = readJson(dir.filePath(stem + ".model.json"));
    return b;
}

std::vector<BlockFile> blockFiles() {
    std::vector<BlockFile> out;
    const QString ex = MainWindow::examplesDir();
    if (!ex.isEmpty()) {
        const QDir d(QDir(ex).filePath("blocks"));
        for (const QString& f : d.entryList({"*.slblock.py"}, QDir::Files, QDir::Name)) {
            out.push_back(readBlockFile(d.filePath(f)));
            out.back().example = true;
        }
    }
    const QDir u(userBlocksDir());
    for (const QString& f : u.entryList({"*.slblock.py"}, QDir::Files, QDir::Name)) out.push_back(readBlockFile(u.filePath(f)));
    return out;
}

std::vector<Segment> defaultSegments(const QString& task) {
    // Classifiers learn each class at full and at the protective fan speed, so they still
    // recognise a fault after the protection has slowed the fan.
    if (task != "classify") return {Segment{"healthy", false, {}, 83.3}};
    std::vector<Segment> out;
    for (double duty : {83.3, 40.0}) {
        out.push_back(Segment{"healthy", false, {}, duty});
        out.push_back(Segment{"imbalance", false, {"imbalance 0.5"}, duty});
        out.push_back(Segment{"bearing", false, {"bearing 0.3"}, duty});
    }
    return out;
}

QString Segment::describe() const {
    if (recording) {
        return QString("%1  %2–%3 s").arg(QFileInfo(path).fileName()).arg(t0, 0, 'g', 6).arg(t1 > 0 ? QString::number(t1, 'g', 6) : QString("end"));
    }
    return QString("%1duty %2 %").arg(commands.isEmpty() ? QString() : commands.join("; ") + " · ").arg(duty, 0, 'f', 1);
}

TrainingData collectSegments(const json& pipeline, const std::string& ref, const std::vector<Segment>& segments,
                             int framesPerSegment, std::vector<int>* segmentOf) {
    TrainingData d;
    if (ref.empty()) {
        d.error = "connect the block's input to a features output first";
        return d;
    }
    // The board is driven by the segment alone: output blocks (alarm pins, protective PWM) are
    // left out, so the fan runs at the segment's speed.
    const auto& reg = signallab::blocks::builtin_registry();
    json base = pipeline;
    json kept = json::array();
    for (const auto& b : base["blocks"]) {
        const std::string type = b.value("type", "");
        if (reg.has(type) && reg.info(type).category == "Output") continue;
        kept.push_back(b);
    }
    base["blocks"] = kept;
    try {
        for (std::size_t si = 0; si < segments.size(); ++si) {
            const Segment& sg = segments[si];
            json pipe = base;
            if (sg.recording) {
                // The recording replaces the sensor: same block id, same frame size.
                bool replaced = false;
                for (auto& b : pipe["blocks"]) {
                    const std::string type = b.value("type", "");
                    if (type == "source.accel" || type == "source.recording") {
                        const json p = b.value("params", json::object());
                        b["type"] = "source.recording";
                        b["params"] = {{"path", fromQ(sg.path)},
                                       {"frame_size", p.value("frame_size", 512)},
                                       {"frame_interval_s", p.value("frame_interval_s", 0.0)}};
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) {
                    d.error = "the pipeline has no sensor source to replace with the recording";
                    return d;
                }
            }
            auto board = signallab::io::make_sim_backend(false, sg.duty);
            signallab::engine::Engine e(reg);
            {
                std::lock_guard<std::mutex> lock(backendMutex());
                signallab::io::set_backend(board);
                e.load(pipe);
            }
            for (const auto& c : sg.commands) board->command(c.toStdString());
            const double period = e.frame_period_s();
            const int warmup = sg.recording ? 0 : 6;  // filters and the fan settle after a start
            int taken = 0;
            for (int i = 0; taken < framesPerSegment; ++i) {
                if (!e.step()) break;
                const double t = static_cast<double>(i) * period;
                if (i < warmup || (sg.recording && t < sg.t0)) continue;
                if (sg.recording && sg.t1 > 0 && t >= sg.t1) break;
                const signallab::sdk::Buffer* b = e.find_output(ref);
                if (!b) {
                    d.error = "the output '" + QString::fromStdString(ref) + "' does not exist";
                    return d;
                }
                if (!b->valid) continue;
                if (d.names.empty()) {
                    d.names = b->shape.type == signallab::sdk::PortType::Features ? b->shape.names : std::vector<std::string>{"value"};
                }
                d.X.push_back(b->data);
                d.y.push_back(sg.label.toStdString());
                if (segmentOf) segmentOf->push_back(static_cast<int>(si));
                ++taken;
            }
            if (std::find(d.classes.begin(), d.classes.end(), sg.label.toStdString()) == d.classes.end()) {
                d.classes.push_back(sg.label.toStdString());
            }
        }
    } catch (const std::exception& ex) {
        d.error = QString::fromUtf8(ex.what());
        return d;
    }
    QStringList parts;
    for (const auto& sg : segments) parts << sg.label + ": " + sg.describe();
    d.source = parts.join("; ");
    if (d.X.size() < 2) d.error = "no feature frames were produced";
    return d;
}

TrainingData collect(const json& pipeline, int row, const QString& task, int framesPerScenario) {
    const auto& blocks = pipeline["blocks"];
    if (row < 0 || row >= static_cast<int>(blocks.size())) {
        TrainingData d;
        d.error = "no such block";
        return d;
    }
    const std::string ref = blocks[row].value("inputs", json::object()).value("in", "");
    const int frames = task == "classify" ? std::max(10, framesPerScenario / 2) : framesPerScenario;
    TrainingData d = collectSegments(pipeline, ref, defaultSegments(task), frames);
    if (task != "classify") {
        d.y.clear();
        d.classes.clear();
    }
    return d;
}

Training train(const json& pipeline, int row, int framesPerScenario) {
    Training t;
    const json& block = pipeline["blocks"][row];
    const json py = block.value("params", json::object()).value("python", json::object());
    if (!py.contains("code")) {
        t.error = "this block has no Python code";
        return t;
    }
    std::string task = py.value("block", json::object()).value("task", "");
    if (task.empty()) {
        const Result d = describe(QString::fromStdString(py.value("name", "block.slblock.py")), QString::fromStdString(py["code"]));
        if (!d.ok) {
            t.error = d.error;
            return t;
        }
        task = d.data.value("task", "anomaly");
    }
    if (task == "regress") {
        t.error = "regression blocks need labelled target values; training them from Studio comes with the Learner (v1.4)";
        return t;
    }
    const TrainingData data = collect(pipeline, row, QString::fromStdString(task), framesPerScenario);
    if (!data.error.isEmpty()) {
        t.error = data.error;
        return t;
    }
    json job = {{"name", py.value("name", "block.slblock.py")}, {"code", py["code"]}, {"params", py.value("params", json::object())},
                {"X", data.X}, {"names", data.names}, {"source", data.source.toStdString()}};
    if (!data.y.empty()) {
        job["y"] = data.y;
        job["classes"] = data.classes;
    }
    const Result r = run("train", job, 600000);
    if (!r.ok) {
        t.error = r.error;
        return t;
    }
    t.model = r.data["model"];
    const auto pyOut = r.data["python_out"].get<std::vector<std::vector<double>>>();
    try {
        // The same frames through the C++ engine that runs on QNX.
        signallab::ml::Model m = signallab::ml::Model::from_json(t.model);
        std::vector<std::size_t> idx;
        for (const auto& f : m.features()) {
            idx.push_back(static_cast<std::size_t>(std::find(data.names.begin(), data.names.end(), f) - data.names.begin()));
        }
        std::vector<double> x(idx.size()), y(m.output_size());
        double worst = 0;
        for (std::size_t i = 0; i < data.X.size() && i < pyOut.size(); ++i) {
            for (std::size_t j = 0; j < idx.size(); ++j) x[j] = data.X[i][idx[j]];
            m.evaluate(x.data(), y.data());
            for (std::size_t j = 0; j < y.size() && j < pyOut[i].size(); ++j) {
                worst = std::max(worst, std::fabs(y[j] - pyOut[i][j]) / std::max(1.0, std::fabs(pyOut[i][j])));
            }
        }
        t.maxDiff = worst;
    } catch (const std::exception& ex) {
        t.error = QString("the model does not load in the C++ engine: %1").arg(ex.what());
        return t;
    }
    t.frames = static_cast<int>(data.X.size());
    t.model["trained"]["check"] = {{"max_rel_diff", t.maxDiff}, {"ok", t.maxDiff <= 1e-9}, {"frames", t.frames}};
    t.model["trained"]["when"] = QDateTime::currentDateTime().toString(Qt::ISODate).toStdString();
    t.ok = true;
    return t;
}

QString modelSummary(const json& model) {
    if (!model.is_object()) return "Not trained";
    const json pr = model.value("producer", json::object());
    const json tr = model.value("trained", json::object());
    QString s = QString::fromStdString(pr.value("estimator", "model"));
    if (pr.contains("library")) {
        s += " · " + QString::fromStdString(pr.value("library", "")) + " " + QString::fromStdString(pr.value("version", ""));
    }
    if (tr.contains("frames")) s += QString(" · %1 frames").arg(tr.value("frames", 0));
    if (tr.contains("check")) {
        const json c = tr["check"];
        s += c.value("ok", false) ? QString(" · Python = C++ ✓ (max %1)").arg(c.value("max_rel_diff", 0.0), 0, 'g', 2)
                                  : QString(" · Python ≠ C++ (max %1)").arg(c.value("max_rel_diff", 0.0), 0, 'g', 3);
    }
    return s;
}

// ---- ONNX

json OnnxCheck::toJson() const {
    json j = {{"ok", ok}, {"max_rel", maxRel}, {"frames", frames}, {"us_per_frame", usPerFrame}, {"runtime", runtime.toStdString()}};
    if (!error.isEmpty()) j["error"] = error.toStdString();
    return j;
}

QString onnxSummary(const json& onnxParam, QString* error) {
    try {
        const auto bytes = signallab::ml::base64_decode(onnxParam.value("data", std::string()));
        const auto m = signallab::ml::OnnxModel::from_bytes(bytes);
        QString shape;
        for (auto d : m.input_shape()) shape += (shape.isEmpty() ? "" : " x ") + QString::number(d);
        QStringList outs;
        for (const auto& o : m.outputs()) outs << QString("%1 (%2)").arg(QString::fromStdString(o.name)).arg(o.size);
        QString s = QString("%1 · %2 KB · %3\ninput %4 [%5] · outputs %6\n%7")
                        .arg(QString::fromStdString(onnxParam.value("name", std::string("model.onnx"))))
                        .arg((bytes.size() + 1023) / 1024)
                        .arg(QString::fromStdString(m.producer()).trimmed().isEmpty() ? QString("unknown producer") : QString::fromStdString(m.producer()))
                        .arg(QString::fromStdString(m.input_name()), shape, outs.join(", "), QString::fromStdString(m.summary()));
        if (!m.class_labels().empty()) {
            QStringList l;
            for (const auto& c : m.class_labels()) l << QString::fromStdString(c);
            s += "\nclasses: " + l.join(", ");
        }
        return s;
    } catch (const std::exception& e) {
        if (error) *error = QString::fromUtf8(e.what());
        return QString();
    }
}

OnnxCheck checkOnnx(const json& pipeline, int row, int framesPerSegment) {
    OnnxCheck r;
    const auto& blocks = pipeline["blocks"];
    if (row < 0 || row >= static_cast<int>(blocks.size()) || blocks[row].value("type", "") != "ml.onnx") {
        r.error = "not an ONNX block";
        return r;
    }
    const json& b = blocks[row];
    const json onnx = b.value("params", json::object()).value("onnx", json::object());
    const std::string ref = b.value("inputs", json::object()).value("in", "");
    if (ref.empty()) {
        r.error = "connect the block's input first";
        return r;
    }
    try {
        const std::string bytes = signallab::ml::base64_decode(onnx.value("data", std::string()));
        signallab::ml::OnnxModel model = signallab::ml::OnnxModel::from_bytes(bytes);
        // The block's input on the simulated board: healthy and faulty, so every part of the model is used
        TrainingData d = collectSegments(pipeline, ref, defaultSegments("classify"), framesPerSegment);
        if (!d.error.isEmpty()) {
            r.error = d.error;
            return r;
        }
        // the block's feature selection
        std::vector<std::size_t> cols;
        const std::string wanted = b.value("params", json::object()).value("features", std::string());
        if (!wanted.empty()) {
            std::stringstream ss(wanted);
            std::string f;
            while (std::getline(ss, f, ',')) {
                const auto p0 = f.find_first_not_of(' '), p1 = f.find_last_not_of(' ');
                if (p0 == std::string::npos) continue;
                const auto it = std::find(d.names.begin(), d.names.end(), f.substr(p0, p1 - p0 + 1));
                if (it == d.names.end()) {
                    r.error = "the input has no feature '" + QString::fromStdString(f) + "'";
                    return r;
                }
                cols.push_back(static_cast<std::size_t>(it - d.names.begin()));
            }
        }
        std::vector<std::vector<double>> X;
        for (const auto& row0 : d.X) {
            if (cols.empty()) {
                X.push_back(row0);
            } else {
                std::vector<double> v;
                for (auto c : cols) v.push_back(row0[c]);
                X.push_back(v);
            }
        }
        if (X.empty() || X[0].size() != model.input_size()) {
            r.error = QString("the model expects %1 values, the input gives %2").arg(model.input_size()).arg(X.empty() ? 0 : X[0].size());
            return r;
        }
        std::vector<std::vector<double>> ours(X.size(), std::vector<double>(model.output_size()));
        QElapsedTimer clock;
        clock.start();
        int evals = 0;
        do {
            for (std::size_t k = 0; k < X.size(); ++k, ++evals) model.evaluate(X[k].data(), ours[k].data());
        } while (evals < 200 && clock.elapsed() < 2000);
        r.usPerFrame = static_cast<double>(clock.nsecsElapsed()) / 1000.0 / evals;

        QTemporaryDir tmp;
        const QString path = tmp.filePath("model.onnx");
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes.data(), static_cast<qint64>(bytes.size())) != static_cast<qint64>(bytes.size())) {
            r.error = "cannot write the model for ONNX Runtime";
            return r;
        }
        f.close();
        const Result res = run("onnx", {{"model", path.toStdString()}, {"X", X}}, 180000);
        if (!res.ok) {
            r.error = res.error;
            return r;
        }
        const auto ref2 = res.data.value("outputs", json::array());
        if (ref2.size() != ours.size()) {
            r.error = "ONNX Runtime returned a different number of frames";
            return r;
        }
        for (std::size_t k = 0; k < ours.size(); ++k) {
            const auto o = ref2[k].get<std::vector<double>>();
            if (o.size() != ours[k].size()) {
                r.error = "ONNX Runtime returned a different number of outputs";
                return r;
            }
            double scale = 1, worst = 0;
            for (double v : o) scale = std::max(scale, std::abs(v));
            for (std::size_t j = 0; j < o.size(); ++j) worst = std::max(worst, std::abs(o[j] - ours[k][j]));
            r.maxRel = std::max(r.maxRel, worst / scale);
        }
        r.frames = static_cast<int>(X.size());
        r.runtime = "onnxruntime " + QString::fromStdString(res.data.value("onnxruntime", std::string()));
        r.ok = r.maxRel <= 1e-4;
        if (!r.ok) r.error = QString("C++ and ONNX Runtime differ by %1 (relative)").arg(r.maxRel, 0, 'g', 3);
    } catch (const std::exception& e) {
        r.error = QString::fromUtf8(e.what());
    }
    return r;
}

}  // namespace studio::python
