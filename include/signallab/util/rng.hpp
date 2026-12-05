#pragma once

// Counter-based random numbers: the value for (seed, index) never depends on call
// order, so a simulated signal can be regenerated identically on any platform.

#include <cmath>
#include <cstdint>

namespace signallab {
namespace util {

inline std::uint64_t splitmix64(std::uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

// Uniform in (0, 1].
inline double uniform01(std::uint64_t seed, std::uint64_t index) {
    return (static_cast<double>(splitmix64(seed * 0x100000001B3ULL + index) >> 11) + 1.0) * 0x1.0p-53;
}

// Standard normal (Box-Muller) for sample `index`.
inline double gaussian(std::uint64_t seed, std::uint64_t index) {
    const double u1 = uniform01(seed, 2 * index);
    const double u2 = uniform01(seed, 2 * index + 1);
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * 3.14159265358979323846 * u2);
}

}  // namespace util
}  // namespace signallab
