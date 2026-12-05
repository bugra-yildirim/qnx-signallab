#pragma once

// Data that flows between blocks. Qt-free; shared by Studio (Windows) and the
// runtime (QNX).

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace signallab {
namespace sdk {

// What a port carries.
//   Frame    : time samples; `rate` = sample rate in Hz
//   Spectrum : single-sided amplitude per bin; `rate` = bin spacing in Hz (bin k is k*rate)
//   Features : named values; `names` gives the order
//   Scalar   : one value in data[0]
//   Event    : `active` flag; data[0] holds the value that caused it
enum class PortType { Frame, Spectrum, Features, Scalar, Event };

const char* to_string(PortType t);
PortType port_type_from_string(const std::string& s);

// Static description of a buffer, fixed after prepare().
struct Shape {
    PortType type = PortType::Frame;
    std::size_t size = 0;            // number of values in `data`
    double rate = 0.0;               // see PortType
    std::vector<std::string> names;  // Features only
    double enbw_bins = 1.0;          // Spectrum only: window equivalent noise bandwidth, in bins
    // Steps per second of the stream this buffer belongs to (0 = unknown). Set by the engine:
    // a Frame gives rate / size, other outputs inherit it from their inputs. Blocks that need
    // time (trends, remaining useful life) read it from their input shape.
    double step_hz = 0.0;
};

// A port's runtime buffer. Allocated in prepare(); process() only writes into it.
struct Buffer {
    Shape shape;
    std::vector<double> data;
    bool active = false;      // Event state
    bool valid = false;       // false until the producer has written this step
    std::uint64_t step = 0;   // engine step that produced the current contents

    void allocate(const Shape& s) {
        shape = s;
        data.assign(s.size, 0.0);
        active = false;
        valid = false;
        step = 0;
    }
};

// Errors that point at the pipeline definition (bad parameter, wrong wiring).
class ConfigError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

}  // namespace sdk
}  // namespace signallab
