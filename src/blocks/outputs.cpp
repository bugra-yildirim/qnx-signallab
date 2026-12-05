// Output blocks.

#include "blocks_internal.hpp"

#include <fstream>
#include <iomanip>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

// Writes one CSV row per step. Not realtime-safe (file I/O): use it offline or in Studio.
class Recorder : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "output.recorder";
        i.category = "Output";
        i.title = "CSV recorder";
        i.description = "Writes features, scalars, events or spectra to a CSV file, one row per frame.";
        i.inputs = {{"in", PortType::Features, "values to record",
                     {PortType::Scalar, PortType::Event, PortType::Spectrum}}};
        i.params = {text("path", "File", "", "output CSV path")};
        i.params[0].required = true;
        i.params[0].default_value = nullptr;
        i.realtime_safe = false;
        return i;
    }

    void configure(const nlohmann::json& p) override { path_ = p["path"]; }

    std::vector<Shape> prepare(const std::vector<Shape>& in) override {
        // The file is created on the first step, not here: loading or validating a pipeline
        // (e.g. in Studio) must not create files.
        shape_ = in[0];
        type_ = in[0].type;
        file_.reset();
        if (path_.empty()) throw ConfigError("'path' must not be empty");
        return {};
    }

    void reset() override { file_.reset(); }

    void process(const Buffer* const* in, Buffer* const*) override {
        if (!file_) open();
        const Buffer& b = *in[0];
        *file_ << b.step;
        if (type_ == PortType::Event) {
            *file_ << "," << (b.active ? 1 : 0) << "," << b.data[0];
        } else {
            for (double v : b.data) *file_ << "," << v;
        }
        *file_ << "\n";
    }

private:
    void open() {
        file_ = std::make_unique<std::ofstream>(path_, std::ios::out | std::ios::trunc);
        if (!*file_) throw std::runtime_error("cannot write '" + path_ + "'");
        *file_ << std::setprecision(17);
        *file_ << "step";
        if (type_ == PortType::Features) {
            for (const auto& n : shape_.names) *file_ << "," << n;
        } else if (type_ == PortType::Event) {
            *file_ << ",active,value";
        } else if (type_ == PortType::Scalar) {
            *file_ << ",value";
        } else {
            for (std::size_t k = 0; k < shape_.size; ++k) *file_ << ",f" << (static_cast<double>(k) * shape_.rate);
        }
        *file_ << "\n";
    }

    std::string path_;
    Shape shape_;
    PortType type_ = PortType::Features;
    std::unique_ptr<std::ofstream> file_;
};

}  // namespace

void register_outputs(sdk::Registry& r) { r.add(Recorder::info(), &sdk::create<Recorder>); }

}  // namespace blocks
}  // namespace signallab
