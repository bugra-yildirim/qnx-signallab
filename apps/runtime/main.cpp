// signallab-runtime: runs SignalLab pipelines. Same source for Windows and QNX.
//
//   signallab-runtime info                       build information (JSON)
//   signallab-runtime smoke                      deterministic float64 checksum
//   signallab-runtime blocks                     block catalogue (JSON)
//   signallab-runtime validate <pipeline.json>   load and check a pipeline
//   signallab-runtime run <pipeline.json> [--out DIR] [--input CSV] [--max-steps N] [--fit N]
//                         [--board sim] [--board-cmd "<command>"]... [--trace FILE] [--seconds S]
//     --board sim     hardware blocks use the simulated board in simulated time (as fast as
//                     possible, deterministic: the same run gives the same samples everywhere)
//     --board-cmd     board command before the run, e.g. "after 20 imbalance 0.5" (repeatable)
//     --trace FILE    every output except frames, every step, as JSON lines: the input of
//                     the Windows/QNX comparison
//     --seconds S     run S seconds of signal (instead of --max-steps)
//   signallab-runtime live <pipeline.json> [--board vboard|sim] [--port 5170] [--bind ADDR]
//                          [--prio 20] [--fit N] [--duration S] [--out DIR]
//   signallab-runtime stream <recording.csv> [--host 127.0.0.1] [--port 5180] [--column C]
//                          [--fs HZ] [--chunk 256] [--format float32|text] [--speed X]
//                          [--loop] [--seconds S] [--nan-at S]
//     sends one column of a CSV recording over UDP at its sample rate (times --speed), the
//     input of a source.udp block; --nan-at sends one chunk of NaN (bad data) at S seconds
//   signallab-runtime stream <table.csv> --rows [--rate R] [--exclude COLS] [--nan-at S]
//                          [--drop-at S] [--dup-at S] ...
//     sends each row of a table as one datagram with a sequence number (source.udp_rows)
//
// Relative 'path' parameters: source.recording paths are relative to the pipeline file,
// output.recorder paths are relative to --out (default: current directory).
// Exit codes: 0 ok, 2 usage, 3 pipeline/config error, 4 runtime error.

#include "args.hpp"
#include "live.hpp"
#include "net.hpp"
#include "paths.hpp"

#include "signallab/blocks/builtin.hpp"
#include "signallab/build_info.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"
#include "signallab/ml/onnx.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
#endif
#include <sstream>
#include <cmath>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace {

using nlohmann::json;
using signallab::sdk::ConfigError;

enum Exit { kOk = 0, kUsage = 2, kConfig = 3, kRuntime = 4 };

void usage(std::FILE* to = stderr) {
    std::fputs(
        "Usage: signallab-runtime <command>\n"
        "  --version                     the version\n"
        "  help, --help, -h              this text\n"
        "  info                          build information (JSON)\n"
        "  smoke                         deterministic float64 checksum\n"
        "  blocks                        block catalogue (JSON)\n"
        "  validate <pipeline.json>      load and check a pipeline\n"
        "  run <pipeline.json> [--out DIR] [--input CSV] [--max-steps N] [--fit N]\n"
        "      [--board sim] [--board-cmd \"<command>\"]... [--trace FILE]\n"
        "  onnx <model.onnx> [--input CSV] [--repeat N] [--profile]\n"
        "                                check an ONNX model: summary, outputs per input row, time\n"
        "  live <pipeline.json> [--board vboard|sim|none] [--port 5170] [--bind ADDR] [--prio 20] ...\n"
        "                                real-time loop with telemetry (see docs/PROTOCOL.md)\n"
        "  stream <recording.csv> [--host IP] [--port 5180] [--column C] [--fs HZ] [--chunk N]\n"
        "      [--format float32|text] [--speed X] [--loop] [--seconds S] [--nan-at S]\n"
        "                                replay a recording over UDP to a source.udp block\n"
        "  stream <table.csv> --rows [--host IP] [--port 5181] [--rate R] [--exclude COLS] [--loop]\n"
        "      [--seconds S] [--nan-at S] [--drop-at S] [--dup-at S]\n"
        "                                replay the rows of a table (with sequence numbers) to a\n"
        "                                source.udp_rows block\n"
        "Every option of live and stream: docs/PROTOCOL.md\n"
        "Exit codes: 0 ok, 2 usage, 3 pipeline or file error, 4 runtime error.\n",
        to);
}

using signallab::runtime::dir_of;
using signallab::runtime::is_absolute;
using signallab::runtime::join;
using signallab::runtime::make_dir;
using signallab::runtime::resolve_paths;

// signallab-runtime onnx MODEL [--input CSV] [--repeat N]: loads a model with SignalLab's
// interpreter, prints its summary, evaluates every row of the CSV (the model's input
// flattened, ',' separated, no header) or zeros, and times the evaluation.
// signallab-runtime stream CSV --rows: replays the rows of a table (read by a source.table
// block: header, ',' ';' or tab separated) over UDP, one "SLR1" datagram per row with a sequence
// number, for a source.udp_rows block. --rate rows per second; --exclude columns (labels);
// --nan-at, --drop-at and --dup-at S put a NaN into one row, leave one row out, or send one row
// twice at S seconds of the replay (tests of the receiver's data checks).
int cmd_stream_rows(const std::vector<std::string>& args) {
    std::string host = "127.0.0.1", exclude;
    int port = 5181;
    double rate = 1, seconds = 0, nan_at = -1, drop_at = -1, dup_at = -1;
    bool loop = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const auto next = [&]() -> const std::string& {
            if (i + 1 >= args.size()) throw std::invalid_argument(args[i] + " needs a value");
            return args[++i];
        };
        const std::string& a = args[i];
        if (a == "--rows") continue;
        else if (a == "--host") host = next();
        else if (a == "--port") port = static_cast<int>(runtime_args::whole("--port", next(), 1, 65535));
        else if (a == "--exclude") exclude = next();
        else if (a == "--rate") rate = runtime_args::number("--rate", next(), 0, 100000, true);
        else if (a == "--seconds") seconds = runtime_args::number("--seconds", next(), 0, 1e7, true);
        else if (a == "--nan-at") nan_at = runtime_args::number("--nan-at", next(), 0, 1e7);
        else if (a == "--drop-at") drop_at = runtime_args::number("--drop-at", next(), 0, 1e7);
        else if (a == "--dup-at") dup_at = runtime_args::number("--dup-at", next(), 0, 1e7);
        else if (a == "--loop") loop = true;
        else throw std::invalid_argument("unknown option " + a + " (with --rows)");
    }
    const json pipeline = {{"format", signallab::engine::kPipelineFormat},
                           {"name", "stream_rows"},
                           {"blocks", json::array({{{"id", "rows"},
                                                    {"type", "source.table"},
                                                    {"params", {{"path", args[0]}, {"exclude", exclude}, {"loop", loop},
                                                                {"frame_interval_s", 1.0 / rate}}}}})}};
    signallab::engine::Engine eng(signallab::blocks::builtin_registry());
    eng.load(pipeline);
    const auto& out = eng.output(0, 0);
    const std::size_t n = out.data.size();
    std::string names;
    for (const auto& nm : out.shape.names) names += (names.empty() ? "" : ",") + nm;
    signallab::net::startup();
    const auto s = signallab::net::open_udp(host, port);
    std::fprintf(stderr, "streaming rows of '%s' to %s:%d: %zu channels (%s), %.6g rows/s%s\n", args[0].c_str(), host.c_str(),
                 port, n, names.c_str(), rate, loop ? ", looping" : "");
    std::vector<unsigned char> d(16 + 4 * n, 0);
    std::memcpy(d.data(), "SLR1", 4);
    d[12] = static_cast<unsigned char>(n & 0xff);
    d[13] = static_cast<unsigned char>((n >> 8) & 0xff);
    const auto start = std::chrono::steady_clock::now();
    const auto period = std::chrono::duration<double>(1.0 / rate);
    std::uint64_t seq = 0, sent = 0;
    bool nan_done = false, drop_done = false, dup_done = false;
    for (std::uint64_t k = 0;; ++k) {
        const double t = static_cast<double>(k) / rate;
        if (seconds > 0 && t >= seconds) break;
        if (!eng.step()) break;
        ++seq;
        const bool bad = nan_at >= 0 && !nan_done && t >= nan_at;
        if (bad) nan_done = true;
        for (int b = 0; b < 8; ++b) d[4 + b] = static_cast<unsigned char>((seq >> (8 * b)) & 0xff);
        for (std::size_t c = 0; c < n; ++c) {
            const float f = bad && c == 0 ? std::nanf("") : static_cast<float>(out.data[c]);
            std::uint32_t u;
            std::memcpy(&u, &f, sizeof u);
            for (int b = 0; b < 4; ++b) d[16 + 4 * c + b] = static_cast<unsigned char>((u >> (8 * b)) & 0xff);
        }
        const bool drop = drop_at >= 0 && !drop_done && t >= drop_at;
        if (drop) drop_done = true;
        else if (signallab::net::send_datagram(s, d.data(), d.size())) ++sent;
        if (!drop && dup_at >= 0 && !dup_done && t >= dup_at) {
            dup_done = true;
            signallab::net::send_datagram(s, d.data(), d.size());
        }
        std::this_thread::sleep_until(start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(period * static_cast<double>(k + 1)));
    }
    signallab::net::close_socket(s);
    std::printf("%s\n", json{{"status", "ok"}, {"rows", seq}, {"datagrams", sent}, {"channels", n}, {"rate", rate},
                             {"nan_row_sent", nan_done}, {"row_dropped", drop_done}, {"row_duplicated", dup_done}}
                            .dump()
                            .c_str());
    return kOk;
}

// signallab-runtime stream CSV: replays one column over UDP in real time. The CSV is read by
// a source.recording block, so it accepts the same files ('# fs=' comment, header, column).
int cmd_stream(const std::vector<std::string>& args) {
    if (args.empty()) throw std::invalid_argument("stream needs a CSV recording");
    if (std::find(args.begin(), args.end(), "--rows") != args.end()) return cmd_stream_rows(args);
    std::string host = "127.0.0.1", column = "0", format = "float32";
    int port = 5180;
    long long chunk = 256;
    double fs = 0, speed = 1, seconds = 0, nan_at = -1;
    bool loop = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const auto next = [&]() -> const std::string& {
            if (i + 1 >= args.size()) throw std::invalid_argument(args[i] + " needs a value");
            return args[++i];
        };
        const std::string& a = args[i];
        if (a == "--host") host = next();
        else if (a == "--port") port = static_cast<int>(runtime_args::whole("--port", next(), 1, 65535));
        else if (a == "--column") column = next();
        else if (a == "--fs") fs = runtime_args::number("--fs", next(), 0, 1e7, true);
        else if (a == "--chunk") chunk = runtime_args::whole("--chunk", next(), 1, 8192);
        else if (a == "--format") format = next();
        else if (a == "--speed") speed = runtime_args::number("--speed", next(), 0, 1000, true);
        else if (a == "--seconds") seconds = runtime_args::number("--seconds", next(), 0, 1e7, true);
        else if (a == "--nan-at") nan_at = runtime_args::number("--nan-at", next(), 0, 1e7);
        else if (a == "--loop") loop = true;
        else throw std::invalid_argument("unknown option " + a);
    }
    if (format != "float32" && format != "text") throw std::invalid_argument("--format must be float32 or text");

    const json pipeline = {{"format", signallab::engine::kPipelineFormat},
                           {"name", "stream"},
                           {"blocks", json::array({{{"id", "rec"},
                                                    {"type", "source.recording"},
                                                    {"params", {{"path", args[0]}, {"column", column}, {"fs", fs},
                                                                {"frame_size", std::max<long long>(chunk, 16)}, {"loop", loop}}}}})}};
    signallab::engine::Engine eng(signallab::blocks::builtin_registry());
    eng.load(pipeline);
    const auto& out = eng.output(0, 0);
    const double rate = out.shape.rate;
    const std::size_t n = out.data.size();
    signallab::net::startup();
    const auto s = signallab::net::open_udp(host, port);
    std::fprintf(stderr, "streaming '%s' column %s to %s:%d: %.6g Hz, %zu samples per datagram (%s), speed x%g%s\n",
                 args[0].c_str(), column.c_str(), host.c_str(), port, rate, n, format.c_str(), speed, loop ? ", looping" : "");
    std::vector<float> f32(n);
    std::string txt;
    const auto start = std::chrono::steady_clock::now();
    const auto period = std::chrono::duration<double>(static_cast<double>(n) / rate / speed);
    std::uint64_t sent = 0, samples = 0;
    bool nan_sent = false;
    for (std::uint64_t k = 0;; ++k) {
        const double t = static_cast<double>(samples) / rate;
        if (seconds > 0 && t >= seconds) break;
        if (!eng.step()) break;
        const bool bad = nan_at >= 0 && !nan_sent && t >= nan_at;
        if (bad) nan_sent = true;
        if (format == "float32") {
            for (std::size_t i = 0; i < n; ++i) f32[i] = bad ? std::nanf("") : static_cast<float>(out.data[i]);
            if (signallab::net::send_datagram(s, f32.data(), n * sizeof(float))) ++sent;
        } else {
            txt.clear();
            char b[32];
            for (std::size_t i = 0; i < n; ++i) {
                if (bad) std::snprintf(b, sizeof b, "%snan", i ? "," : "");
                else std::snprintf(b, sizeof b, "%s%.9g", i ? "," : "", out.data[i]);
                txt += b;
            }
            txt += "\n";
            if (signallab::net::send_datagram(s, txt.data(), txt.size())) ++sent;
        }
        samples += n;
        std::this_thread::sleep_until(start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(period * static_cast<double>(k + 1)));
    }
    signallab::net::close_socket(s);
    std::printf("%s\n", json{{"status", "ok"}, {"datagrams", sent}, {"samples", samples}, {"seconds", static_cast<double>(samples) / rate},
                             {"nan_chunk_sent", nan_sent}}.dump().c_str());
    return kOk;
}

int cmd_onnx(const std::vector<std::string>& args) {
    std::string model_path, input;
    int repeat = 100;
    bool profile = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if ((args[i] == "--input" || args[i] == "--repeat") && i + 1 >= args.size()) throw std::invalid_argument(args[i] + " needs a value");
        if (args[i] == "--input") input = args[++i];
        else if (args[i] == "--repeat") repeat = static_cast<int>(runtime_args::whole("--repeat", args[++i], 1, 10000000));
        else if (args[i] == "--profile") profile = true;
        else if (!args[i].empty() && args[i][0] == '-') throw std::invalid_argument("unknown option " + args[i]);
        else if (model_path.empty()) model_path = args[i];
        else throw std::invalid_argument("unexpected argument " + args[i]);
    }
    if (model_path.empty()) throw std::invalid_argument("onnx needs a model file");
    std::ifstream f(model_path, std::ios::binary);
    if (!f) throw ConfigError("cannot read '" + model_path + "'");  // a missing input file: exit 3, as validate and run
    const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto m = signallab::ml::OnnxModel::from_bytes(bytes);
    std::printf("%s\n%s\n", m.producer().c_str(), m.summary().c_str());
    std::vector<std::vector<double>> rows;
    if (!input.empty()) {
        std::ifstream in(input);
        if (!in) throw ConfigError("cannot read '" + input + "'");
        std::string line;
        while (std::getline(in, line)) {
            std::vector<double> r;
            std::stringstream ss(line);
            std::string c;
            while (std::getline(ss, c, ',')) {
                const auto b = c.find_first_not_of(" \t\r"), e = c.find_last_not_of(" \t\r");
                if (b == std::string::npos) continue;
                c = c.substr(b, e - b + 1);
                char* end = nullptr;
                const double v = std::strtod(c.c_str(), &end);
                if (end != c.c_str() + c.size()) throw ConfigError("'" + input + "': '" + c + "' is not a number");
                r.push_back(v);
            }
            if (!r.empty()) rows.push_back(r);
        }
    } else {
        rows.emplace_back(m.input_size(), 0.0);
    }
    std::vector<double> y(m.output_size());
    for (const auto& r : rows) {
        if (r.size() != m.input_size()) throw ConfigError("an input row has " + std::to_string(r.size()) + " values, the model needs " +
                                                          std::to_string(m.input_size()));
        m.evaluate(r.data(), y.data());
        for (std::size_t k = 0; k < y.size(); ++k) std::printf("%s%.9g", k ? "," : "", y[k]);
        std::printf("\n");
    }
    const auto t0 = std::chrono::steady_clock::now();
    for (int k = 0; k < repeat; ++k) m.evaluate(rows[static_cast<std::size_t>(k) % rows.size()].data(), y.data());
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / std::max(repeat, 1);
    std::fprintf(stderr, "%.1f us per evaluation\n", us);
    if (profile) {
        for (const auto& [label, t] : m.profile(rows[0].data(), repeat)) std::fprintf(stderr, "%10.2f us  %s\n", t, label.c_str());
    }
    return 0;
}

int cmd_smoke() {
    const double value = signallab::smoke_checksum();
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    std::printf("{\n  \"smoke_checksum\": %.17g,\n  \"bits\": \"0x%016" PRIx64 "\"\n}\n", value, bits);
    return kOk;
}

int cmd_validate(const std::string& path) {
    signallab::engine::Engine eng(signallab::blocks::builtin_registry());
    json p = signallab::engine::read_json_file(path);
    resolve_paths(p, path, ".", "");
    eng.load(p);
    // A block that only learning on data makes ready (`run --fit N`) is listed; one that no run
    // can make ready (an AI block without its model) fails validation, as `live` refuses it.
    json needs_fit = json::array();
    std::string missing;
    for (const auto& u : eng.unready_blocks()) {
        if (u.find("--fit") != std::string::npos) needs_fit.push_back(u);
        else missing += " [" + u + "]";
    }
    if (!missing.empty()) throw ConfigError("pipeline not ready:" + missing);
    json out = {{"status", "ok"}, {"blocks", eng.size()}};
    if (!needs_fit.empty()) out["needs_fit"] = needs_fit;
    const auto nrt = eng.non_realtime_blocks();
    if (!nrt.empty()) out["not_realtime_safe"] = nrt;
    std::cout << out.dump(2) << "\n";
    return kOk;
}

int cmd_run(const std::vector<std::string>& args) {
    std::string pipeline_path, out_dir = ".", input, board_kind, trace_path;
    std::vector<std::string> board_cmds;
    std::uint64_t max_steps = 0, fit_steps = 0;
    double seconds = 0;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& a = args[i];
        auto next = [&](const char* name) -> std::string {
            if (i + 1 >= args.size()) throw std::invalid_argument(std::string(name) + " needs a value");
            return args[++i];
        };
        if (a == "--out") out_dir = next("--out");
        else if (a == "--input") input = next("--input");
        else if (a == "--max-steps") max_steps = static_cast<std::uint64_t>(runtime_args::whole("--max-steps", next("--max-steps"), 1, 1000000000000LL));
        else if (a == "--fit") fit_steps = static_cast<std::uint64_t>(runtime_args::whole("--fit", next("--fit"), 1, 1000000000LL));
        else if (a == "--board") board_kind = next("--board");
        else if (a == "--board-cmd") board_cmds.push_back(next("--board-cmd"));
        else if (a == "--trace") trace_path = next("--trace");
        else if (a == "--seconds") seconds = runtime_args::number("--seconds", next("--seconds"), 0, 1e9, true);
        else if (!a.empty() && a[0] == '-') throw std::invalid_argument("unknown option " + a);
        else if (pipeline_path.empty()) pipeline_path = a;
        else throw std::invalid_argument("unexpected argument " + a);
    }
    if (pipeline_path.empty()) throw std::invalid_argument("run needs a pipeline file");
    if (max_steps > 0 && seconds > 0) throw std::invalid_argument("use --max-steps or --seconds, not both");
    if (!board_kind.empty() && board_kind != "sim") throw std::invalid_argument("run supports --board sim only");
    if (board_kind == "sim") {
        auto board = signallab::io::make_sim_backend(false);
        for (const auto& c : board_cmds) {
            try {
                board->command(c);
            } catch (const std::exception& e) {
                throw std::invalid_argument("--board-cmd '" + c + "': " + e.what());
            }
        }
        signallab::io::set_backend(board);
    } else if (!board_cmds.empty()) {
        throw std::invalid_argument("--board-cmd needs --board sim");
    }

    make_dir(out_dir);
    json pipeline = signallab::engine::read_json_file(pipeline_path);
    resolve_paths(pipeline, pipeline_path, out_dir, input);

    signallab::engine::Engine eng(signallab::blocks::builtin_registry());
    eng.load(pipeline);

    json learned = nullptr;
    if (fit_steps > 0) {
        learned = eng.fit(fit_steps);
        for (auto& b : pipeline["blocks"]) {
            const std::string id = b.value("id", "");
            if (learned.contains(id)) b["params"]["learned"] = learned[id];
        }
        eng.load(pipeline);
    }
    {
        // Same rule as `live`: an unfitted detector or an AI block without a model would output
        // meaningless values for the whole run.
        std::string msg;
        for (const auto& u : eng.unready_blocks()) msg += " [" + u + "]";
        if (!msg.empty()) throw ConfigError("pipeline not ready:" + msg);
    }

    if (seconds > 0) {
        const double period = eng.frame_period_s();
        if (!(period > 0)) throw ConfigError("--seconds needs a pipeline with a frame source");
        max_steps = static_cast<std::uint64_t>(std::ceil(seconds / period - 1e-9));
    }

    std::ofstream trace;
    std::vector<std::pair<std::string, const signallab::sdk::Buffer*>> traced;
    if (!trace_path.empty()) {
        const auto slash = trace_path.find_last_of("/\\");
        if (slash != std::string::npos && slash > 0) make_dir(trace_path.substr(0, slash));
        trace.open(trace_path);
        if (!trace) throw std::runtime_error("cannot write '" + trace_path + "'");
        json head = {{"type", "trace"}, {"pipeline", pipeline.value("name", "")}, {"ports", json::array()}};
        for (std::size_t i = 0; i < eng.size(); ++i) {
            for (std::size_t p = 0; p < eng.output_count(i); ++p) {
                const auto& buf = eng.output(i, p);
                if (buf.shape.type == signallab::sdk::PortType::Frame) continue;
                const std::string ref = eng.block_id(i) + "." + eng.block_info(i).outputs[p].name;
                traced.push_back({ref, &buf});
                json pj = {{"ref", ref}, {"type", signallab::sdk::to_string(buf.shape.type)}, {"size", buf.data.size()},
                           {"rate", buf.shape.rate}};
                if (!buf.shape.names.empty()) pj["names"] = buf.shape.names;
                head["ports"].push_back(pj);
            }
        }
        trace << head.dump() << "\n";
    }

    const auto t0 = std::chrono::steady_clock::now();
    while ((max_steps == 0 || eng.steps() < max_steps) && eng.step()) {
        if (!trace.is_open()) continue;
        json line = {{"step", eng.steps()}, {"v", json::object()}};
        for (const auto& [ref, buf] : traced) {
            if (!buf->valid || buf->step != eng.steps()) continue;
            if (buf->shape.type == signallab::sdk::PortType::Event) {
                line["v"][ref] = json::array({buf->active ? 1.0 : 0.0, buf->data[0]});
            } else {
                line["v"][ref] = buf->data;
            }
        }
        trace << line.dump() << "\n";
    }
    const double wall_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    json blocks = json::array();
    for (std::size_t i = 0; i < eng.size(); ++i) {
        const auto& s = eng.block_stats(i);
        blocks.push_back({{"id", eng.block_id(i)},
                          {"type", eng.block_type(i)},
                          {"runs", s.runs},
                          {"mean_us", s.runs ? s.total_us / static_cast<double>(s.runs) : 0.0},
                          {"max_us", s.max_us}});
    }
    const auto bi = signallab::build_info();
    json summary = {{"status", "ok"},
                    {"pipeline", pipeline.value("name", "")},
                    {"steps", eng.steps()},
                    {"bad_data_steps", eng.bad_data_steps()},
                    {"wall_ms", wall_ms},
                    {"platform", {{"system", bi.target_system}, {"processor", bi.target_processor},
                                  {"compiler", bi.compiler_id + " " + bi.compiler_version},
                                  {"version", bi.version}}},
                    {"blocks", blocks}};
    if (!learned.is_null()) summary["learned"] = learned;
    const std::string summary_path = join(out_dir, "summary.json");
    {
        std::ofstream f(summary_path);
        f << summary.dump(2) << "\n";
        if (!f) throw std::runtime_error("cannot write '" + summary_path + "'");
    }
    std::cout << summary.dump(2) << "\n";
    return kOk;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32) && defined(_DEBUG)
    // Debug builds: failed checks print where they failed instead of opening a dialog.
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
    if (argc < 2) {
        usage();
        return kUsage;
    }
    const std::string cmd = argv[1];
    std::vector<std::string> rest(argv + 2, argv + argc);
    try {
        if (cmd == "--version") {
            std::puts(signallab::build_info().version.c_str());
            return kOk;
        }
        if (cmd == "help" || cmd == "--help" || cmd == "-h") {  // verification F-004
            usage(stdout);
            return kOk;
        }
        if (cmd == "info") {
            std::puts(signallab::to_json(signallab::build_info()).c_str());
            return kOk;
        }
        if (cmd == "smoke") return cmd_smoke();
        if (cmd == "blocks") {
            std::cout << signallab::blocks::builtin_registry().catalog_json().dump(2) << "\n";
            return kOk;
        }
        if (cmd == "validate") {
            if (rest.size() != 1) {
                usage();
                return kUsage;
            }
            return cmd_validate(rest[0]);
        }
        if (cmd == "run") return cmd_run(rest);
        if (cmd == "onnx") return cmd_onnx(rest);
        if (cmd == "stream") return cmd_stream(rest);
        if (cmd == "live") return signallab::runtime::cmd_live(rest);
        std::fprintf(stderr, "Unknown command: %s\n", cmd.c_str());
        usage();
        return kUsage;
    } catch (const std::invalid_argument& e) {
        std::fprintf(stderr, "usage error: %s\n", e.what());
        return kUsage;
    } catch (const ConfigError& e) {
        std::cout << json{{"status", "error"}, {"kind", "config"}, {"message", e.what()}}.dump(2, ' ', false, json::error_handler_t::replace)
                  << "\n";
        std::fprintf(stderr, "pipeline error: %s\n", e.what());
        return kConfig;
    } catch (const std::exception& e) {
        std::cout << json{{"status", "error"}, {"kind", "runtime"}, {"message", e.what()}}.dump(2, ' ', false, json::error_handler_t::replace)
                  << "\n";
        std::fprintf(stderr, "runtime error: %s\n", e.what());
        return kRuntime;
    }
}
