// Relative paths of a pipeline (shared by run, validate and live).
#include "paths.hpp"

#include "signallab/ml/onnx.hpp"
#include "signallab/sdk/types.hpp"

#include <fstream>
#include <iterator>

#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace signallab {
namespace runtime {

using nlohmann::json;
using signallab::sdk::ConfigError;

bool is_absolute(const std::string& p) {
    return (!p.empty() && (p[0] == '/' || p[0] == '\\')) || (p.size() > 1 && p[1] == ':');
}

std::string dir_of(const std::string& p) {
    const auto k = p.find_last_of("/\\");
    return k == std::string::npos ? std::string(".") : p.substr(0, k);
}

std::string join(const std::string& dir, const std::string& p) {
    if (p.empty() || is_absolute(p) || dir.empty() || dir == ".") return p;
    return dir + "/" + p;
}

// Creates the folder and any missing parent folders (an existing one is fine).
void make_dir(const std::string& d) {
    auto one = [](const std::string& p) {
#if defined(_WIN32)
        _mkdir(p.c_str());
#else
        mkdir(p.c_str(), 0755);
#endif
    };
    for (std::size_t i = 1; i < d.size(); ++i) {
        if ((d[i] == '/' || d[i] == '\\') && d[i - 1] != ':') one(d.substr(0, i));
    }
    one(d);
}

void resolve_paths(json& pipeline, const std::string& pipeline_path, const std::string& out_dir,
                   const std::string& input_override) {
    const std::string base = dir_of(pipeline_path);
    bool input_used = input_override.empty();
    for (auto& b : pipeline["blocks"]) {
        const std::string type = b.value("type", "");
        if (!b.contains("params")) b["params"] = json::object();
        auto& p = b["params"];
        if (type == "source.recording" || type == "source.table" || type == "source.rows") {
            if (!input_used) {
                p["path"] = input_override;
                input_used = true;
            } else if (p.contains("path") && p["path"].is_string()) {
                p["path"] = join(base, p["path"].get<std::string>());
            }
        } else if (type == "output.recorder" && p.contains("path") && p["path"].is_string()) {
            p["path"] = join(out_dir, p["path"].get<std::string>());
        } else if (type == "ml.onnx" && p.contains("onnx") && p["onnx"].is_object() && !p["onnx"].contains("data")) {
            // A model named by file: next to the pipeline or in its models/ folder
            const std::string name = p["onnx"].value("name", std::string());
            for (const std::string& c : {join(base, "models/" + name), join(base, name)}) {
                std::ifstream f(c, std::ios::binary);
                if (!f) continue;
                const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                p["onnx"]["data"] = signallab::ml::base64_encode(bytes);
                break;
            }
            if (!p["onnx"].contains("data")) throw ConfigError("ONNX model '" + name + "' not found next to the pipeline or in models/");
        }
    }
    if (!input_used) throw ConfigError("--input given but the pipeline has no file source (source.recording, .table, .rows)");
}

}  // namespace runtime
}  // namespace signallab
