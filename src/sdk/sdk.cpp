#include "signallab/sdk/params.hpp"
#include "signallab/sdk/registry.hpp"
#include "signallab/sdk/types.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace signallab {
namespace sdk {

const char* to_string(PortType t) {
    switch (t) {
        case PortType::Frame: return "frame";
        case PortType::Spectrum: return "spectrum";
        case PortType::Features: return "features";
        case PortType::Scalar: return "scalar";
        case PortType::Event: return "event";
    }
    return "?";
}

PortType port_type_from_string(const std::string& s) {
    if (s == "frame") return PortType::Frame;
    if (s == "spectrum") return PortType::Spectrum;
    if (s == "features") return PortType::Features;
    if (s == "scalar") return PortType::Scalar;
    if (s == "event") return PortType::Event;
    throw ConfigError("unknown port type '" + s + "'");
}

const char* to_string(ParamType t) {
    switch (t) {
        case ParamType::Number: return "number";
        case ParamType::Integer: return "integer";
        case ParamType::Bool: return "bool";
        case ParamType::Enum: return "enum";
        case ParamType::String: return "string";
        case ParamType::NumberList: return "number_list";
    }
    return "?";
}

ParamSpec number(std::string key, std::string label, double def, double min, double max,
                 std::string unit, std::string description) {
    ParamSpec p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.type = ParamType::Number;
    p.default_value = def;
    p.min = min;
    p.max = max;
    p.unit = std::move(unit);
    p.description = std::move(description);
    return p;
}

ParamSpec integer(std::string key, std::string label, long long def, long long min, long long max,
                  std::string unit, std::string description) {
    ParamSpec p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.type = ParamType::Integer;
    p.default_value = def;
    p.min = static_cast<double>(min);
    p.max = static_cast<double>(max);
    p.unit = std::move(unit);
    p.description = std::move(description);
    return p;
}

ParamSpec boolean(std::string key, std::string label, bool def, std::string description) {
    ParamSpec p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.type = ParamType::Bool;
    p.default_value = def;
    p.description = std::move(description);
    return p;
}

ParamSpec choice(std::string key, std::string label, std::vector<std::string> options,
                 std::string def, std::string description) {
    ParamSpec p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.type = ParamType::Enum;
    p.options = std::move(options);
    p.default_value = std::move(def);
    p.description = std::move(description);
    return p;
}

ParamSpec text(std::string key, std::string label, std::string def, std::string description) {
    ParamSpec p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.type = ParamType::String;
    p.default_value = std::move(def);
    p.description = std::move(description);
    return p;
}

ParamSpec number_list(std::string key, std::string label, std::vector<double> def,
                      std::string unit, std::string description) {
    ParamSpec p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.type = ParamType::NumberList;
    p.default_value = def;
    p.unit = std::move(unit);
    p.description = std::move(description);
    return p;
}

namespace {

[[noreturn]] void fail(const std::string& block_id, const std::string& key, const std::string& why) {
    throw ConfigError("block '" + block_id + "', parameter '" + key + "': " + why);
}

std::string range_text(const ParamSpec& s) {
    std::ostringstream os;
    os << "[" << s.min << ", " << s.max << "]";
    return os.str();
}

void check_range(const std::string& block_id, const ParamSpec& s, double v) {
    if (!std::isfinite(v)) fail(block_id, s.key, "must be finite");
    if (v < s.min || v > s.max) fail(block_id, s.key, "out of range " + range_text(s));
}

}  // namespace

nlohmann::json resolve_params(const std::string& block_id, const std::vector<ParamSpec>& specs,
                              const nlohmann::json& given) {
    if (!given.is_null() && !given.is_object()) {
        throw ConfigError("block '" + block_id + "': 'params' must be an object");
    }
    nlohmann::json out = nlohmann::json::object();

    for (const auto& s : specs) {
        const bool present = given.is_object() && given.contains(s.key);
        if (!present) {
            if (s.required || s.default_value.is_null()) fail(block_id, s.key, "is required");
            out[s.key] = s.default_value;
            continue;
        }
        const auto& v = given.at(s.key);
        switch (s.type) {
            case ParamType::Number:
                if (!v.is_number()) fail(block_id, s.key, "must be a number");
                check_range(block_id, s, v.get<double>());
                out[s.key] = v.get<double>();
                break;
            case ParamType::Integer: {
                if (!v.is_number_integer() &&
                    !(v.is_number_float() && std::floor(v.get<double>()) == v.get<double>())) {
                    fail(block_id, s.key, "must be an integer");
                }
                const double d = v.get<double>();
                check_range(block_id, s, d);
                out[s.key] = static_cast<long long>(d);
                break;
            }
            case ParamType::Bool:
                if (!v.is_boolean()) fail(block_id, s.key, "must be true or false");
                out[s.key] = v;
                break;
            case ParamType::Enum: {
                if (!v.is_string()) fail(block_id, s.key, "must be a string");
                const auto str = v.get<std::string>();
                if (std::find(s.options.begin(), s.options.end(), str) == s.options.end()) {
                    std::string opts;
                    for (const auto& o : s.options) opts += (opts.empty() ? "" : ", ") + o;
                    fail(block_id, s.key, "must be one of: " + opts);
                }
                out[s.key] = str;
                break;
            }
            case ParamType::String:
                if (!v.is_string()) fail(block_id, s.key, "must be a string");
                out[s.key] = v;
                break;
            case ParamType::NumberList:
                if (!v.is_array()) fail(block_id, s.key, "must be a list of numbers");
                for (const auto& e : v) {
                    if (!e.is_number()) fail(block_id, s.key, "must be a list of numbers");
                    if (!std::isfinite(e.get<double>())) fail(block_id, s.key, "values must be finite");
                }
                out[s.key] = v;
                break;
        }
    }

    if (given.is_object()) {
        for (auto it = given.begin(); it != given.end(); ++it) {
            // "learned": values learned from data; "python": the Python block that trained a
            // model (design time only, passed through, ignored by the blocks).
            const bool known = it.key() == "learned" || it.key() == "python" || it.key() == "onnx" ||
                               std::any_of(specs.begin(), specs.end(),
                                           [&](const ParamSpec& s) { return s.key == it.key(); });
            if (!known) fail(block_id, it.key(), "unknown parameter");
        }
        if (given.contains("learned")) out["learned"] = given.at("learned");
        if (given.contains("python")) out["python"] = given.at("python");
        if (given.contains("onnx")) out["onnx"] = given.at("onnx");  // ml.onnx: the model file (base64)
    }
    return out;
}

ParamSpec tunable(ParamSpec p) {
    p.tunable = true;
    return p;
}

nlohmann::json to_json(const ParamSpec& p) {
    nlohmann::json j = {{"key", p.key},           {"label", p.label},
                        {"type", to_string(p.type)}, {"default", p.default_value},
                        {"unit", p.unit},         {"description", p.description},
                        {"required", p.required}, {"tunable", p.tunable}};
    if (std::isfinite(p.min)) j["min"] = p.min;
    if (std::isfinite(p.max)) j["max"] = p.max;
    if (!p.options.empty()) j["options"] = p.options;
    return j;
}

void Registry::add(BlockInfo info, BlockFactory factory) {
    if (info.id.empty()) throw ConfigError("block id must not be empty");
    if (entries_.count(info.id)) throw ConfigError("block '" + info.id + "' registered twice");
    const std::string id = info.id;
    entries_.emplace(id, Entry{std::move(info), factory});
}

bool Registry::has(const std::string& id) const { return entries_.count(id) != 0; }

const BlockInfo& Registry::info(const std::string& id) const {
    auto it = entries_.find(id);
    if (it == entries_.end()) throw ConfigError("unknown block type '" + id + "'");
    return it->second.info;
}

std::unique_ptr<Block> Registry::create(const std::string& id) const {
    auto it = entries_.find(id);
    if (it == entries_.end()) throw ConfigError("unknown block type '" + id + "'");
    return it->second.factory();
}

std::vector<std::string> Registry::ids() const {
    std::vector<std::string> v;
    for (const auto& e : entries_) v.push_back(e.first);
    return v;
}

nlohmann::json Registry::catalog_json() const {
    nlohmann::json blocks = nlohmann::json::array();
    for (const auto& e : entries_) {
        const auto& i = e.second.info;
        nlohmann::json j = {{"id", i.id},
                            {"version", i.version},
                            {"category", i.category},
                            {"title", i.title},
                            {"description", i.description},
                            {"stateful", i.stateful},
                            {"fittable", i.fittable},
                            {"realtime_safe", i.realtime_safe},
                            {"self_paced", i.self_paced},
                            {"hardware", i.hardware}};
        for (const auto& p : i.inputs) {
            nlohmann::json accepts = nlohmann::json::array({to_string(p.type)});
            for (auto t : p.also_accepts) accepts.push_back(to_string(t));
            j["inputs"].push_back({{"name", p.name}, {"type", to_string(p.type)}, {"accepts", accepts},
                                   {"description", p.description}});
        }
        for (const auto& p : i.outputs)
            j["outputs"].push_back({{"name", p.name}, {"type", to_string(p.type)}, {"description", p.description}});
        if (!j.contains("inputs")) j["inputs"] = nlohmann::json::array();
        if (!j.contains("outputs")) j["outputs"] = nlohmann::json::array();
        j["params"] = nlohmann::json::array();
        for (const auto& p : i.params) j["params"].push_back(to_json(p));
        blocks.push_back(std::move(j));
    }
    return {{"format", "signallab.catalog/1"}, {"blocks", blocks}};
}

}  // namespace sdk
}  // namespace signallab
