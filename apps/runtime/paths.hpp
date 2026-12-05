#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace signallab {
namespace runtime {

bool is_absolute(const std::string& p);
// The folder of a file path ("." when it has none).
std::string dir_of(const std::string& p);
// dir/p, or p unchanged when it is empty or absolute, or dir is empty or ".".
std::string join(const std::string& dir, const std::string& p);
// Creates the folder and any missing parent folders (an existing one is fine).
void make_dir(const std::string& d);

// Rewrites the relative paths of a pipeline: file sources (source.recording, .table, .rows)
// relative to the pipeline file, output.recorder relative to out_dir; loads an ml.onnx model
// named by file (next to the pipeline or in its models/ folder). input_override, when given,
// replaces the path of the first file source.
void resolve_paths(nlohmann::json& pipeline, const std::string& pipeline_path, const std::string& out_dir,
                   const std::string& input_override);

}  // namespace runtime
}  // namespace signallab
