#pragma once

// Parameter descriptions. Studio builds its settings panels from these, and the
// engine validates pipeline files against them.

#include <nlohmann/json.hpp>

#include <limits>
#include <string>
#include <vector>

namespace signallab {
namespace sdk {

enum class ParamType { Number, Integer, Bool, Enum, String, NumberList };

const char* to_string(ParamType t);

struct ParamSpec {
    std::string key;
    std::string label;
    ParamType type = ParamType::Number;
    nlohmann::json default_value;
    double min = -std::numeric_limits<double>::infinity();
    double max = std::numeric_limits<double>::infinity();
    std::string unit;
    std::vector<std::string> options;  // Enum only
    std::string description;
    bool required = false;             // no default; the pipeline must set it
    bool tunable = false;              // may change while running: configure() alone applies it,
                                       // keeping what the block learned and its state
};

// Fluent helpers so block definitions stay short and readable.
ParamSpec number(std::string key, std::string label, double def, double min, double max,
                 std::string unit = "", std::string description = "");
ParamSpec integer(std::string key, std::string label, long long def, long long min, long long max,
                  std::string unit = "", std::string description = "");
ParamSpec boolean(std::string key, std::string label, bool def, std::string description = "");
ParamSpec choice(std::string key, std::string label, std::vector<std::string> options,
                 std::string def, std::string description = "");
ParamSpec text(std::string key, std::string label, std::string def, std::string description = "");
ParamSpec number_list(std::string key, std::string label, std::vector<double> def,
                      std::string unit = "", std::string description = "");

// The same parameter, marked as changeable on a running pipeline (Engine::set_param).
ParamSpec tunable(ParamSpec p);

// Merges `given` over the defaults and checks types, ranges and options.
// Throws ConfigError naming the block and the offending key.
nlohmann::json resolve_params(const std::string& block_id, const std::vector<ParamSpec>& specs,
                              const nlohmann::json& given);

nlohmann::json to_json(const ParamSpec& p);

}  // namespace sdk
}  // namespace signallab
