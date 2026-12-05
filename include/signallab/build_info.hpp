#pragma once

#include <string>

namespace signallab {

// Facts about the binary that produced a result. Every run report embeds these
// so that Windows and QNX results can be traced back to the exact build.
struct BuildInfo {
    std::string version;
    std::string target_system;     // CMAKE_SYSTEM_NAME, e.g. "Windows" or "QNX"
    std::string target_processor;  // e.g. "AMD64", "x86_64", "aarch64"
    std::string compiler_id;
    std::string compiler_version;
    std::string build_type;
    long cxx_standard = 0;         // value of __cplusplus (MSVC: _MSVC_LANG)
    unsigned pointer_bits = 0;
};

BuildInfo build_info();

// Minimal JSON rendering; replaced by a real JSON library once one is vendored.
std::string to_json(const BuildInfo& info);

// Deterministic float64 workload. Its bit pattern is compared between hosts
// in the first Windows <-> QNX smoke test.
double smoke_checksum();

}  // namespace signallab
