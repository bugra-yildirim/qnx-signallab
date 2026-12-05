#include "signallab/build_info.hpp"
#include "signallab/build_config.hpp"

#include <cmath>
#include <cstdio>
#include <sstream>

namespace signallab {
namespace {

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c; break;
        }
    }
    return out;
}

}  // namespace

BuildInfo build_info() {
    BuildInfo info;
    info.version = SIGNALLAB_VERSION;
    info.target_system = SIGNALLAB_SYSTEM_NAME;
    info.target_processor = SIGNALLAB_SYSTEM_PROCESSOR;
    info.compiler_id = SIGNALLAB_COMPILER_ID;
    info.compiler_version = SIGNALLAB_COMPILER_VERSION;
    info.build_type = SIGNALLAB_BUILD_TYPE;
#if defined(_MSVC_LANG)
    info.cxx_standard = static_cast<long>(_MSVC_LANG);
#else
    info.cxx_standard = static_cast<long>(__cplusplus);
#endif
    info.pointer_bits = static_cast<unsigned>(sizeof(void*) * 8);
    return info;
}

std::string to_json(const BuildInfo& info) {
    std::ostringstream os;
    os << "{\n"
       << "  \"version\": \"" << json_escape(info.version) << "\",\n"
       << "  \"target_system\": \"" << json_escape(info.target_system) << "\",\n"
       << "  \"target_processor\": \"" << json_escape(info.target_processor) << "\",\n"
       << "  \"compiler_id\": \"" << json_escape(info.compiler_id) << "\",\n"
       << "  \"compiler_version\": \"" << json_escape(info.compiler_version) << "\",\n"
       << "  \"build_type\": \"" << json_escape(info.build_type) << "\",\n"
       << "  \"cxx_standard\": " << info.cxx_standard << ",\n"
       << "  \"pointer_bits\": " << info.pointer_bits << "\n"
       << "}";
    return os.str();
}

double smoke_checksum() {
    // A small Hann-windowed sine sum: touches cos/sin and accumulation order,
    // the same kind of operations the real DSP pipeline will use.
    constexpr int n = 1024;
    constexpr double pi = 3.14159265358979323846;
    double acc = 0.0;
    for (int i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * pi * i / n);  // periodic Hann
        const double x = std::sin(2.0 * pi * 50.0 * i / 12000.0);
        acc += w * x * x;
    }
    return acc;
}

}  // namespace signallab
