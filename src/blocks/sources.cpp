// Source blocks: produce consecutive, non-overlapping frames.

#include "blocks_internal.hpp"

#include "signallab/util/rng.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;
constexpr double kPi = 3.14159265358979323846;

using util::gaussian;

// ---------------------------------------------------------------------------
class Generator : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "source.generator";
        i.category = "Source";
        i.title = "Signal generator";
        i.description = "Sum of sine tones, Gaussian noise and decaying resonance impulses "
                        "(e.g. a bearing defect). Deterministic for a given seed.";
        i.outputs = {{"out", PortType::Frame, "generated samples"}};
        i.params = {
            number("fs", "Sample rate", 3200, 100, 200000, "Hz"),
            integer("frame_size", "Frame size", 1024, 16, 65536, "samples"),
            number_list("tone_freqs_hz", "Tone frequencies", {41.7}, "Hz"),
            number_list("tone_amps", "Tone amplitudes", {1.0}, "", "one amplitude per tone"),
            number("noise_std", "Noise std. deviation", 0.05, 0, 1e6),
            number("impulse_rate_hz", "Impulse rate", 0, 0, 100000, "Hz", "0 disables impulses"),
            number("impulse_amp", "Impulse amplitude", 0, 0, 1e6),
            number("resonance_hz", "Impulse resonance", 1200, 1, 100000, "Hz"),
            number("decay_ms", "Impulse decay time", 2, 0.01, 1000, "ms"),
            integer("seed", "Random seed", 1, 0, 2147483647),
            number("duration_s", "Duration", 0, 0, 1e7, "s", "0 = endless"),
        };
        return i;
    }

    void configure(const nlohmann::json& p) override {
        fs_ = p["fs"];
        frame_ = static_cast<std::size_t>(p["frame_size"].get<long long>());
        freqs_ = p["tone_freqs_hz"].get<std::vector<double>>();
        amps_ = p["tone_amps"].get<std::vector<double>>();
        if (freqs_.size() != amps_.size()) {
            throw ConfigError("tone_freqs_hz and tone_amps must have the same length");
        }
        for (double f : freqs_) {
            if (f < 0 || f >= fs_ / 2) throw ConfigError("tone frequencies must be in [0, fs/2)");
        }
        noise_ = p["noise_std"];
        impulse_rate_ = p["impulse_rate_hz"];
        impulse_amp_ = p["impulse_amp"];
        resonance_ = p["resonance_hz"];
        decay_s_ = p["decay_ms"].get<double>() / 1000.0;
        seed_ = static_cast<std::uint64_t>(p["seed"].get<long long>());
        const double duration = p["duration_s"];
        total_samples_ = duration > 0 ? static_cast<std::uint64_t>(std::llround(duration * fs_)) : 0;
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        Shape s;
        s.type = PortType::Frame;
        s.size = frame_;
        s.rate = fs_;
        return {s};
    }

    void reset() override { next_ = 0; }

    bool end_of_stream() const override {
        return total_samples_ != 0 && next_ + frame_ > total_samples_;
    }

    void process(const Buffer* const*, Buffer* const* out) override {
        double* y = out[0]->data.data();
        for (std::size_t i = 0; i < frame_; ++i) {
            const std::uint64_t n = next_ + i;
            const double t = static_cast<double>(n) / fs_;
            double v = 0.0;
            for (std::size_t k = 0; k < freqs_.size(); ++k) v += amps_[k] * std::sin(2.0 * kPi * freqs_[k] * t);
            if (noise_ > 0) v += noise_ * gaussian(seed_, n);
            if (impulse_rate_ > 0 && impulse_amp_ > 0) {
                const double tp = std::fmod(t, 1.0 / impulse_rate_);
                v += impulse_amp_ * std::exp(-tp / decay_s_) * std::sin(2.0 * kPi * resonance_ * tp);
            }
            y[i] = v;
        }
        next_ += frame_;
    }

private:
    double fs_ = 0, noise_ = 0, impulse_rate_ = 0, impulse_amp_ = 0, resonance_ = 0, decay_s_ = 0;
    std::size_t frame_ = 0;
    std::vector<double> freqs_, amps_;
    std::uint64_t seed_ = 0, next_ = 0, total_samples_ = 0;
};

// ---------------------------------------------------------------------------
// CSV recording: optional '# fs=<Hz>' comment, optional header row, ',' separated.
class Recording : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "source.recording";
        i.category = "Source";
        i.title = "Recording (CSV)";
        i.description = "Plays back one column of a CSV file in consecutive frames. "
                        "A '# fs=<Hz>' comment line in the file sets the sample rate.";
        i.outputs = {{"out", PortType::Frame, "recorded samples"}};
        i.params = {
            text("path", "File", "", "CSV file to play back"),
            text("column", "Column", "0", "column name (from the header) or zero-based index"),
            number("fs", "Sample rate", 0, 0, 1e7, "Hz", "0 = read '# fs=' from the file"),
            integer("frame_size", "Frame size", 1024, 16, 65536, "samples"),
            boolean("loop", "Loop", false, "start over at the end of the file"),
            number("frame_interval_s", "Frame interval", 0, 0, 1e7, "s",
                   "time between frames for snapshot recordings (e.g. 600: one snapshot every 10 minutes); "
                   "0 = the frames follow each other"),
        };
        i.params[0].required = true;
        i.params[0].default_value = nullptr;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        path_ = p["path"];
        frame_ = static_cast<std::size_t>(p["frame_size"].get<long long>());
        loop_ = p["loop"];
        interval_ = p["frame_interval_s"];
        double fs = p["fs"];
        load(path_, p["column"].get<std::string>(), fs);
        fs_ = fs;
        if (samples_.empty()) throw ConfigError("'" + path_ + "' contains no samples");
        if (!loop_ && samples_.size() < frame_) {
            throw ConfigError("'" + path_ + "' has " + std::to_string(samples_.size()) +
                              " samples, fewer than one frame (" + std::to_string(frame_) + ")");
        }
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        Shape s;
        s.type = PortType::Frame;
        s.size = frame_;
        s.rate = fs_;
        // Snapshot recordings: each frame is a short excerpt taken every `interval_` seconds,
        // so time-based blocks (trends, remaining useful life) work in real time.
        if (interval_ > 0) s.step_hz = 1.0 / interval_;
        return {s};
    }

    void reset() override { pos_ = 0; }

    bool end_of_stream() const override { return !loop_ && pos_ + frame_ > samples_.size(); }

    void process(const Buffer* const*, Buffer* const* out) override {
        double* y = out[0]->data.data();
        for (std::size_t i = 0; i < frame_; ++i) {
            if (pos_ >= samples_.size()) pos_ = 0;  // only reached when looping
            y[i] = samples_[pos_++];
        }
    }

    double sample_rate() const { return fs_; }

private:
    // Columns are separated by ',' or, when the first row contains one, by ';' or a tab. With ';'
    // or tab a decimal comma is accepted (the format of Excel on many non-English systems).
    static std::vector<std::string> split(const std::string& line, char sep) {
        std::vector<std::string> out;
        std::string cur;
        std::istringstream ss(line);
        while (std::getline(ss, cur, sep)) {
            const auto b = cur.find_first_not_of(" \t\"");
            const auto e = cur.find_last_not_of(" \t\"");
            std::string cell = b == std::string::npos ? "" : cur.substr(b, e - b + 1);
            if (sep != ',') std::replace(cell.begin(), cell.end(), ',', '.');
            out.push_back(std::move(cell));
        }
        return out;
    }

    static bool parse_double(const std::string& s, double& v) {
        if (s.empty()) return false;
        char* end = nullptr;
        v = std::strtod(s.c_str(), &end);
        return end == s.c_str() + s.size();
    }

    void load(const std::string& path, const std::string& column, double& fs) {
        std::ifstream in(path);
        if (!in) throw ConfigError("cannot open recording '" + path + "'");
        std::string line;
        std::size_t line_no = 0;
        long col = -1;
        bool header_seen = false;
        double file_fs = 0.0;
        char sep = 0;            // decided by the first row
        std::size_t fields = 0;  // every row must have as many fields as the first one
        samples_.clear();

        while (std::getline(in, line)) {
            ++line_no;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.find_first_not_of(" \t") == std::string::npos) continue;
            if (line[line.find_first_not_of(" \t")] == '#') {
                const auto k = line.find("fs=");
                if (k != std::string::npos) file_fs = std::strtod(line.c_str() + k + 3, nullptr);
                continue;
            }
            if (sep == 0) sep = line.find(';') != std::string::npos ? ';' : line.find('\t') != std::string::npos ? '\t' : ',';
            const auto cells = split(line, sep);
            if (fields == 0) {
                fields = cells.size();
            } else if (cells.size() != fields) {
                std::string msg = "'" + path + "' line " + std::to_string(line_no) + " has " + std::to_string(cells.size()) +
                                  " fields, the first row has " + std::to_string(fields);
                if (sep == ',' && cells.size() > fields) {
                    msg += ": is ',' the decimal separator? Write numbers with '.', or separate the columns with ';'";
                }
                throw ConfigError(msg);
            }
            if (col < 0) {
                double tmp;
                bool numeric = true;
                for (const auto& c : cells) numeric = numeric && parse_double(c, tmp);
                const bool col_is_index = !column.empty() && column.find_first_not_of("0123456789") == std::string::npos;
                if (!numeric) {
                    header_seen = true;
                    if (col_is_index) {
                        col = std::stol(column);
                    } else {
                        for (std::size_t i = 0; i < cells.size(); ++i) if (cells[i] == column) col = static_cast<long>(i);
                        if (col < 0) throw ConfigError("'" + path + "' has no column named '" + column + "'");
                    }
                    if (static_cast<std::size_t>(col) >= cells.size()) {
                        throw ConfigError("'" + path + "' has only " + std::to_string(cells.size()) + " columns");
                    }
                    continue;
                }
                if (!col_is_index) throw ConfigError("'" + path + "' has no header row, so column '" + column + "' cannot be found; use an index");
                col = std::stol(column);
            }
            if (static_cast<std::size_t>(col) >= cells.size()) {
                throw ConfigError("'" + path + "' line " + std::to_string(line_no) + ": missing column " + std::to_string(col));
            }
            double v;
            if (!parse_double(cells[static_cast<std::size_t>(col)], v) || !std::isfinite(v)) {
                throw ConfigError("'" + path + "' line " + std::to_string(line_no) + ": '" +
                                  cells[static_cast<std::size_t>(col)] + "' is not a finite number");
            }
            samples_.push_back(v);
        }
        (void)header_seen;
        if (fs <= 0) {
            if (file_fs <= 0) throw ConfigError("sample rate unknown: set 'fs' or add '# fs=<Hz>' to '" + path + "'");
            fs = file_fs;
        }
    }

    std::string path_;
    std::size_t frame_ = 0, pos_ = 0;
    bool loop_ = false;
    double interval_ = 0;
    double fs_ = 0;
    std::vector<double> samples_;
};

// A fixed value, e.g. the shaft speed of a recording made at constant speed.
class Constant : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "source.constant";
        i.category = "Source";
        i.title = "Constant";
        i.description = "A fixed value every step, e.g. the shaft speed of a recording made at constant speed.";
        i.outputs = {{"out", PortType::Scalar, "the value"}};
        i.params = {number("value", "Value", 0, -1e300, 1e300)};
        return i;
    }
    void configure(const nlohmann::json& p) override { value_ = p["value"]; }
    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        Shape s;
        s.type = PortType::Scalar;
        s.size = 1;
        return {s};
    }
    void process(const Buffer* const*, Buffer* const* out) override { out[0]->data[0] = value_; }

private:
    double value_ = 0;
};

// ---------------------------------------------------------------------------
// Text tables shared by source.table and source.rows: cells separated by ',', ';', tab or
// spaces; '#' starts a comment line.

std::vector<std::string> split_cells(const std::string& line) {
    char sep = ' ';
    if (line.find(';') != std::string::npos) sep = ';';
    else if (line.find(',') != std::string::npos) sep = ',';
    else if (line.find('\t') != std::string::npos) sep = '\t';
    std::vector<std::string> out;
    if (sep == ' ') {
        std::istringstream ss(line);
        std::string c;
        while (ss >> c) out.push_back(c);
        return out;
    }
    std::string cur;
    std::istringstream ss(line);
    while (std::getline(ss, cur, sep)) {
        const auto b = cur.find_first_not_of(" \t\"");
        const auto e = cur.find_last_not_of(" \t\"");
        std::string cell = b == std::string::npos ? "" : cur.substr(b, e - b + 1);
        if (sep != ',') std::replace(cell.begin(), cell.end(), ',', '.');  // decimal comma
        out.push_back(std::move(cell));
    }
    return out;
}

bool to_number(const std::string& s, double& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    v = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size() && std::isfinite(v);
}

std::vector<std::string> list_of(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream ss(text);
    std::string c;
    while (std::getline(ss, c, ',')) {
        const auto b = c.find_first_not_of(' '), e = c.find_last_not_of(' ');
        if (b != std::string::npos) out.push_back(c.substr(b, e - b + 1));
    }
    return out;
}

// A table with a header row; each row is one step's feature vector (e.g. one engine cycle,
// one second of a test rig). `group_column`/`group` select the rows of one unit or experiment.
class Table : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "source.table";
        i.category = "Source";
        i.title = "Table (CSV)";
        i.description = "Plays back the rows of a table with a header, one row per step, as named features "
                        "(e.g. one engine cycle or one second of sensor readings).";
        i.outputs = {{"out", PortType::Features, "the selected columns of the current row"},
                     {"row", PortType::Scalar, "index of the current row among the file's data rows"}};
        i.params = {
            text("path", "File", "", "CSV file with a header row (',' ';' tab or space separated)"),
            text("columns", "Columns", "", "comma-separated column names; empty = every numeric column"),
            text("exclude", "Exclude", "", "columns left out when Columns is empty (e.g. labels)"),
            text("group_column", "Group column", "", "column naming the unit or experiment of each row"),
            text("group", "Group", "", "play only the rows of this unit; empty = all rows"),
            number("frame_interval_s", "Row interval", 1.0, 0, 1e7, "s", "time between two rows (0: unknown)"),
            boolean("loop", "Loop", false, "start over at the end of the table"),
        };
        i.params[0].required = true;
        i.params[0].default_value = nullptr;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        path_ = p["path"];
        interval_ = p["frame_interval_s"];
        loop_ = p["loop"];
        load(list_of(p["columns"]), list_of(p["exclude"]), p["group_column"], p["group"]);
        if (rows_.empty()) throw ConfigError("'" + path_ + "' has no rows" + (p["group"].get<std::string>().empty() ? "" : " in that group"));
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        Shape s;
        s.type = PortType::Features;
        s.names = names_;
        s.size = names_.size();
        if (interval_ > 0) s.step_hz = 1.0 / interval_;
        Shape r;
        r.type = PortType::Scalar;
        r.size = 1;
        if (interval_ > 0) r.step_hz = 1.0 / interval_;
        return {s, r};
    }

    void reset() override { pos_ = 0; }
    bool end_of_stream() const override { return !loop_ && pos_ >= rows_.size(); }

    void process(const Buffer* const*, Buffer* const* out) override {
        if (pos_ >= rows_.size()) pos_ = 0;  // only reached when looping
        const std::size_t w = names_.size();
        std::copy(values_.begin() + static_cast<std::ptrdiff_t>(pos_ * w), values_.begin() + static_cast<std::ptrdiff_t>((pos_ + 1) * w),
                  out[0]->data.begin());
        out[1]->data[0] = static_cast<double>(rows_[pos_]);
        ++pos_;
    }

private:
    void load(const std::vector<std::string>& wanted, const std::vector<std::string>& exclude, const std::string& groupColumn,
              const std::string& group) {
        std::ifstream in(path_);
        if (!in) throw ConfigError("cannot open table '" + path_ + "'");
        std::string line;
        std::vector<std::string> header;
        std::vector<std::vector<std::string>> cells;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto first = line.find_first_not_of(" \t");
            if (first == std::string::npos || line[first] == '#') continue;
            auto c = split_cells(line);
            if (header.empty()) header = std::move(c);
            else cells.push_back(std::move(c));
        }
        if (header.empty()) throw ConfigError("'" + path_ + "' has no header row");
        auto index_of = [&](const std::string& name) -> long {
            for (std::size_t k = 0; k < header.size(); ++k) if (header[k] == name) return static_cast<long>(k);
            return -1;
        };
        long gcol = -1;
        if (!groupColumn.empty()) {
            gcol = index_of(groupColumn);
            if (gcol < 0) throw ConfigError("'" + path_ + "' has no column '" + groupColumn + "'");
        }
        std::vector<std::size_t> cols;
        if (!wanted.empty()) {
            for (const auto& w : wanted) {
                const long k = index_of(w);
                if (k < 0) throw ConfigError("'" + path_ + "' has no column '" + w + "'");
                cols.push_back(static_cast<std::size_t>(k));
            }
        } else {  // every column that is numeric in every row
            for (std::size_t k = 0; k < header.size(); ++k) {
                if (static_cast<long>(k) == gcol || std::find(exclude.begin(), exclude.end(), header[k]) != exclude.end()) continue;
                bool numeric = !cells.empty();
                double v;
                for (const auto& r : cells) numeric = numeric && k < r.size() && to_number(r[k], v);
                if (numeric) cols.push_back(k);
            }
            if (cols.empty()) throw ConfigError("'" + path_ + "' has no numeric columns");
        }
        names_.clear();
        for (auto k : cols) names_.push_back(header[k]);
        values_.clear();
        rows_.clear();
        double gv = 0;
        const bool gnum = to_number(group, gv);
        for (std::size_t r = 0; r < cells.size(); ++r) {
            const auto& c = cells[r];
            if (gcol >= 0 && !group.empty()) {
                const std::string& g = static_cast<std::size_t>(gcol) < c.size() ? c[static_cast<std::size_t>(gcol)] : std::string();
                double x;
                if (!(g == group || (gnum && to_number(g, x) && x == gv))) continue;
            }
            for (auto k : cols) {
                double v;
                if (k >= c.size() || !to_number(c[k], v)) {
                    throw ConfigError("'" + path_ + "' data row " + std::to_string(r + 1) + ": column '" + header[k] + "' is not a number");
                }
                values_.push_back(v);
            }
            rows_.push_back(r);
        }
    }

    std::string path_;
    double interval_ = 1;
    bool loop_ = false;
    std::vector<std::string> names_;
    std::vector<double> values_;     // rows x columns
    std::vector<std::size_t> rows_;  // data-row index of each played row
    std::size_t pos_ = 0;
};

// A text file whose every line is one frame (e.g. one 60 s cycle of a test rig sampled at
// 10 Hz: 600 values per line).
class Rows : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "source.rows";
        i.category = "Source";
        i.title = "Rows as frames";
        i.description = "Plays back a text file in which every line is one frame of samples (e.g. one load "
                        "cycle of a test rig per line).";
        i.outputs = {{"out", PortType::Frame, "the samples of the current line"},
                     {"row", PortType::Scalar, "index of the current line among the data lines"}};
        i.params = {
            text("path", "File", "", "text file, one frame per line (tab, space, ',' or ';' separated)"),
            number("fs", "Sample rate", 1.0, 1e-6, 1e7, "Hz"),
            number("frame_interval_s", "Line interval", 0, 0, 1e7, "s", "time between two lines; 0 = the frames follow each other"),
            boolean("loop", "Loop", false, "start over at the end of the file"),
        };
        i.params[0].required = true;
        i.params[0].default_value = nullptr;
        return i;
    }

    void configure(const nlohmann::json& p) override {
        path_ = p["path"];
        fs_ = p["fs"];
        interval_ = p["frame_interval_s"];
        loop_ = p["loop"];
        std::ifstream in(path_);
        if (!in) throw ConfigError("cannot open '" + path_ + "'");
        samples_.clear();
        width_ = 0;
        lines_ = 0;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto first = line.find_first_not_of(" \t");
            if (first == std::string::npos || line[first] == '#') continue;
            const auto c = split_cells(line);
            if (width_ == 0) width_ = c.size();
            if (c.size() != width_) {
                throw ConfigError("'" + path_ + "' line " + std::to_string(lines_ + 1) + " has " + std::to_string(c.size()) +
                                  " values, the first line " + std::to_string(width_));
            }
            for (const auto& s : c) {
                double v;
                if (!to_number(s, v)) throw ConfigError("'" + path_ + "' line " + std::to_string(lines_ + 1) + ": '" + s + "' is not a number");
                samples_.push_back(static_cast<float>(v));
            }
            ++lines_;
        }
        if (lines_ == 0 || width_ < 2) throw ConfigError("'" + path_ + "' has no frames");
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        Shape s;
        s.type = PortType::Frame;
        s.size = width_;
        s.rate = fs_;
        if (interval_ > 0) s.step_hz = 1.0 / interval_;
        Shape r;
        r.type = PortType::Scalar;
        r.size = 1;
        return {s, r};
    }

    void reset() override { pos_ = 0; }
    bool end_of_stream() const override { return !loop_ && pos_ >= lines_; }

    void process(const Buffer* const*, Buffer* const* out) override {
        if (pos_ >= lines_) pos_ = 0;  // only reached when looping
        const float* src = samples_.data() + pos_ * width_;
        for (std::size_t k = 0; k < width_; ++k) out[0]->data[k] = static_cast<double>(src[k]);
        out[1]->data[0] = static_cast<double>(pos_);
        ++pos_;
    }

private:
    std::string path_;
    double fs_ = 1, interval_ = 0;
    bool loop_ = false;
    std::vector<float> samples_;  // float: a few hundred MB of text stays a few tens of MB
    std::size_t width_ = 0, lines_ = 0, pos_ = 0;
};

}  // namespace

void register_sources(sdk::Registry& r) {
    r.add(Generator::info(), &sdk::create<Generator>);
    r.add(Recording::info(), &sdk::create<Recording>);
    r.add(Constant::info(), &sdk::create<Constant>);
    r.add(Table::info(), &sdk::create<Table>);
    r.add(Rows::info(), &sdk::create<Rows>);
}

}  // namespace blocks
}  // namespace signallab
