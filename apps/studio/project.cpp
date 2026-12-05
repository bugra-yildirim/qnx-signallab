#include "project.h"

#include "signallab/ml/onnx.hpp"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <fstream>

namespace studio {

QString toQ(const std::string& s) { return QString::fromStdString(s); }
std::string fromQ(const QString& s) { return s.toStdString(); }

Project::Project(QObject* parent) : QObject(parent) {
    pipeline_ = {{"format", signallab::engine::kPipelineFormat}, {"name", "untitled"}, {"blocks", nlohmann::json::array()}};
}

QString Project::name() const { return toQ(pipeline_.value("name", "untitled")); }

void Project::fromPipelineFile(const QString& path) {
    nlohmann::json p = signallab::engine::read_json_file(fromQ(path));
    learned_ = nlohmann::json::object();
    for (auto& b : p["blocks"]) {
        if (b.contains("params") && b["params"].contains("learned")) {
            learned_[b.value("id", "")] = b["params"]["learned"];
            b["params"].erase("learned");
        }
    }
    pipeline_ = p;
    embedModels(QFileInfo(path).absolutePath());
    path_.clear();
    recording_.clear();
    clearHistory();
    // Nothing is changed yet: the pipeline is as in its file, so closing right away loses
    // nothing and does not ask to save (verification F-032). The first edit marks it.
    setModified(false);
    emit loaded();
    emit pipelineChanged();
    emit learnedChanged();
}

void Project::load(const QString& path) {
    const nlohmann::json j = signallab::engine::read_json_file(fromQ(path));
    if (j.value("format", "") != "signallab.project/1") {
        throw signallab::sdk::ConfigError("not a SignalLab project file");
    }
    pipeline_ = j.at("pipeline");
    embedModels(QFileInfo(path).absolutePath());
    learned_ = j.value("learned", nlohmann::json::object());
    recording_ = toQ(j.value("recording", ""));
    path_ = path;
    clearHistory();
    setModified(false);
    emit loaded();
    emit pipelineChanged();
    emit learnedChanged();
}

void Project::save(const QString& path) {
    const nlohmann::json j = {{"format", "signallab.project/1"},
                              {"pipeline", pipeline_},
                              {"learned", learned_},
                              {"recording", fromQ(recording_)}};
    std::ofstream out(fromQ(path));
    if (!out) throw signallab::sdk::ConfigError("cannot write " + fromQ(path));
    out << j.dump(2) << "\n";
    path_ = path;
    setModified(false);
}

void Project::clearHistory() {
    undo_.clear();
    redo_.clear();
    groupOpen_ = false;
    emit historyChanged();
}

void Project::restore(const State& s) {
    const bool learnedDiffers = s.learned != learned_;
    pipeline_ = s.pipeline;
    learned_ = s.learned;
    groupOpen_ = false;
    setModified(true);
    emit pipelineChanged();
    if (learnedDiffers) emit learnedChanged();
    emit historyChanged();
}

void Project::undo() {
    if (undo_.empty()) return;
    redo_.push_back({pipeline_, learned_});
    const State s = undo_.back();
    undo_.pop_back();
    restore(s);
}

void Project::redo() {
    if (redo_.empty()) return;
    undo_.push_back({pipeline_, learned_});
    const State s = redo_.back();
    redo_.pop_back();
    restore(s);
}

void Project::setPipeline(const nlohmann::json& p) {
    if (p == pipeline_) return;
    // One undo step per edit; quick successive edits (typing, spinning) join the open step.
    if (!groupOpen_ || !lastEdit_.isValid() || lastEdit_.elapsed() > 1000) {
        undo_.push_back({pipeline_, learned_});
        if (undo_.size() > 200) undo_.erase(undo_.begin());
    }
    redo_.clear();
    groupOpen_ = true;
    lastEdit_.restart();
    // Learned values of blocks that no longer exist, or whose input changed, are dropped.
    nlohmann::json keep = nlohmann::json::object();
    for (const auto& b : p["blocks"]) {
        const std::string id = b.value("id", "");
        if (!learned_.contains(id)) continue;
        bool same = false;
        for (const auto& old : pipeline_["blocks"]) {
            if (old.value("id", "") == id) same = old.value("inputs", nlohmann::json()) == b.value("inputs", nlohmann::json());
        }
        if (same) keep[id] = learned_[id];
    }
    const bool learned_changed = keep != learned_;
    learned_ = keep;
    pipeline_ = p;
    setModified(true);
    emit pipelineChanged();
    if (learned_changed) emit learnedChanged();
    emit historyChanged();
}

void Project::setLearned(const nlohmann::json& l) {
    learned_ = l.is_object() ? l : nlohmann::json::object();
    setModified(true);
    emit learnedChanged();
}

bool Project::needsFit() const {
    const auto& reg = signallab::blocks::builtin_registry();
    for (const auto& b : pipeline_["blocks"]) {
        const std::string type = b.value("type", "");
        if (reg.has(type) && reg.info(type).fittable && !learned_.contains(b.value("id", ""))) return true;
    }
    return false;
}

QString Project::resolveDataFile(const QString& name) const {
    if (name.isEmpty() || QFileInfo(name).isAbsolute()) return name;
    QStringList dirs;
    if (!path_.isEmpty()) dirs << QFileInfo(path_).absolutePath();
    const QString app = QCoreApplication::applicationDirPath();
    for (const QString& e : {app + "/examples", app + "/../../examples", app + "/../examples"}) dirs << e << e + "/recordings" << e + "/models" << e + "/data";
    dirs << QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath("SignalLab/data");
    for (const QString& d : qEnvironmentVariable("SIGNALLAB_DATA").split(';', Qt::SkipEmptyParts)) dirs << d;
    for (const QString& d : dirs) {
        const QString c = QDir(d).filePath(name);
        if (QFileInfo::exists(c)) return QDir::cleanPath(QFileInfo(c).absoluteFilePath());
    }
    return name;
}

void Project::embedModels(const QString& baseDir) {
    for (auto& b : pipeline_["blocks"]) {
        if (b.value("type", "") != "ml.onnx" || !b.contains("params")) continue;
        auto& o = b["params"]["onnx"];
        if (!o.is_object() || o.contains("data")) continue;
        const QString name = toQ(o.value("name", std::string()));
        QString file = QDir(baseDir).filePath("models/" + name);
        if (!QFileInfo::exists(file)) file = resolveDataFile(name);
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly)) continue;  // the block then says that it has no model
        const QByteArray bytes = f.readAll();
        o["data"] = signallab::ml::base64_encode(bytes.toStdString());
        o["size"] = bytes.size();
    }
}

nlohmann::json Project::pipelineForRun() const {
    nlohmann::json p = pipeline_;
    for (auto& b : p["blocks"]) {
        // Recordings named without a folder (examples, data sets) are looked up in the data folders.
        const std::string type = b.value("type", "");
        if ((type == "source.recording" || type == "source.table" || type == "source.rows") && b.contains("params") && b["params"].contains("path") &&
            b["params"]["path"].is_string()) {
            b["params"]["path"] = fromQ(resolveDataFile(toQ(b["params"]["path"].get<std::string>())));
        }
        const std::string id = b.value("id", "");
        if (learned_.contains(id)) {
            if (!b.contains("params")) b["params"] = nlohmann::json::object();
            b["params"]["learned"] = learned_[id];
        }
    }
    return p;
}

void Project::setRecording(const QString& path) {
    recording_ = path;
    setModified(true);
}

void Project::setModified(bool m) {
    if (modified_ == m) return;
    modified_ = m;
    emit modifiedChanged(m);
}

}  // namespace studio
