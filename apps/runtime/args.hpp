// Checked command-line numbers for signallab-runtime: the whole text must be a number inside the
// stated range, otherwise a usage error (exit 2) names the option and the range. std::stoull and
// friends accepted "-1" (wrapping to 2^64 - 1) and trailing text.
#pragma once

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace runtime_args {

inline std::string fmt(double v) {
    std::string s = std::to_string(v);
    s.erase(s.find_last_not_of('0') + 1);
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

// A whole number lo <= x <= hi.
inline long long whole(const std::string& option, const std::string& text, long long lo, long long hi) {
    char* end = nullptr;
    errno = 0;
    const long long x = std::strtoll(text.c_str(), &end, 10);
    if (text.empty() || end != text.c_str() + text.size() || errno == ERANGE || x < lo || x > hi) {
        throw std::invalid_argument(option + " must be a whole number from " + std::to_string(lo) + " to " +
                                    std::to_string(hi) + " (got '" + text + "')");
    }
    return x;
}

// A finite number lo <= x <= hi, or lo < x <= hi when lo_open.
inline double number(const std::string& option, const std::string& text, double lo, double hi, bool lo_open = false) {
    char* end = nullptr;
    errno = 0;
    const double x = std::strtod(text.c_str(), &end);
    const bool below = lo_open ? !(x > lo) : !(x >= lo);
    if (text.empty() || end != text.c_str() + text.size() || errno == ERANGE || !std::isfinite(x) || below || x > hi) {
        throw std::invalid_argument(option + " must be a number " + (lo_open ? "above " : "from ") + fmt(lo) + " to " +
                                    fmt(hi) + " (got '" + text + "')");
    }
    return x;
}

}  // namespace runtime_args
