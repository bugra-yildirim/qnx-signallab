// Robustness of the loaders against damaged input (docs/UPDATE_PACK.md, U02): ONNX models with
// flipped bits, truncated or random bytes; pipelines with damaged JSON; recordings and tables
// with damaged text. Every case must end in a model / pipeline that works or in a clear
// exception, never a crash, a hang or a huge allocation. Deterministic seeds, so a failure is
// reproducible.
#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/ml/onnx.hpp"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace signallab;
using nlohmann::json;

namespace {

std::string fixture_dir() {
    const char* env = std::getenv("SIGNALLAB_FIXTURE_DIR");
    return (env && *env) ? env : SIGNALLAB_DEFAULT_FIXTURE_DIR;
}

std::string tmp_path(const std::string& name) {
    const char* env = std::getenv("SIGNALLAB_TMP_DIR");
    return std::string((env && *env) ? env : SIGNALLAB_TEST_TMP_DIR) + "/" + name;
}

std::string mutate(const std::string& in, std::mt19937& rng) {
    std::string s = in;
    std::uniform_int_distribution<int> kind(0, 4);
    if (s.empty()) return s;
    std::uniform_int_distribution<std::size_t> pos(0, s.size() - 1);
    switch (kind(rng)) {
    case 0:  // flip bits
        for (int i = 0; i < 4; ++i) s[pos(rng)] = static_cast<char>(s[pos(rng)] ^ (1 << (rng() % 8)));
        break;
    case 1:  // truncate
        s.resize(pos(rng));
        break;
    case 2:  // random bytes in a window
        for (std::size_t i = pos(rng), n = 0; i < s.size() && n < 16; ++i, ++n) s[i] = static_cast<char>(rng());
        break;
    case 3:  // insert garbage
        s.insert(pos(rng), std::string(8, static_cast<char>(rng())));
        break;
    default:  // duplicate a slice
        s.insert(pos(rng), s.substr(pos(rng), 32));
        break;
    }
    return s;
}

}  // namespace

TEST_CASE("fuzz: damaged ONNX models are refused or run, never crash") {
    std::ifstream f(fixture_dir() + "/onnx_cases.json");
    REQUIRE(f.good());
    const json doc = json::parse(f);
    std::mt19937 rng(20261122);
    int refused = 0, loaded = 0;
    for (const auto& c : doc["cases"]) {
        const std::string bytes = ml::base64_decode(c["model"].get<std::string>());
        // SIGNALLAB_FUZZ_ROUNDS raises the number of mutations per model for a longer run
        const char* rounds = std::getenv("SIGNALLAB_FUZZ_ROUNDS");
        const int n = rounds ? std::atoi(rounds) : 60;
        for (int k = 0; k < n; ++k) {
            const std::string bad = mutate(bytes, rng);
            // SIGNALLAB_FUZZ_DUMP=dir: each case is written there first, to reproduce a crash
            if (const char* dump = std::getenv("SIGNALLAB_FUZZ_DUMP")) {
                std::ofstream(std::string(dump) + "/last.onnx", std::ios::binary) << bad;
                std::ofstream(std::string(dump) + "/last.txt") << c["name"].get<std::string>() << " " << k << "\n";
            }
            try {
                ml::OnnxModel m = ml::OnnxModel::from_bytes(bad);
                if (const char* dump = std::getenv("SIGNALLAB_FUZZ_DUMP")) std::ofstream(std::string(dump) + "/last.txt", std::ios::app) << "loaded\n";
                std::vector<double> x(m.input_size(), 0.5), y(m.output_size());
                m.evaluate(x.data(), y.data());
                ++loaded;
            } catch (const std::exception&) {
                ++refused;
            }
        }
    }
    // purely random byte strings
    for (int k = 0; k < 300; ++k) {
        std::string junk(static_cast<std::size_t>(rng() % 512), '\0');
        for (auto& ch : junk) ch = static_cast<char>(rng());
        if (const char* dump = std::getenv("SIGNALLAB_FUZZ_DUMP")) {
            std::ofstream(std::string(dump) + "/last.onnx", std::ios::binary) << junk;
            std::ofstream(std::string(dump) + "/last.txt") << "junk " << k << "\n";
        }
        try {
            (void)ml::OnnxModel::from_bytes(junk);
            ++loaded;
        } catch (const std::exception&) {
            ++refused;
        }
    }
    MESSAGE("damaged models: " << refused << " refused, " << loaded << " still valid");
    CHECK(refused > 0);
}

TEST_CASE("fuzz: damaged pipelines are refused with an error, never crash") {
    const json good = {
        {"format", engine::kPipelineFormat},
        {"blocks",
         {{{"id", "src"}, {"type", "source.generator"}, {"params", {{"fs", 1024}, {"frame_size", 256}, {"duration_s", 1.0}}}},
          {{"id", "f"}, {"type", "filter.butterworth"}, {"inputs", {{"in", "src.out"}}}, {"params", {{"kind", "highpass"}, {"cutoff_hz", 10}}}},
          {{"id", "sp"}, {"type", "analysis.spectrum"}, {"inputs", {{"in", "f.out"}}}},
          {{"id", "b"}, {"type", "features.band"}, {"inputs", {{"in", "sp.out"}}}},
          {{"id", "t"}, {"type", "features.time"}, {"inputs", {{"in", "f.out"}}}},
          {{"id", "m"}, {"type", "features.merge"}, {"inputs", {{"a", "b.out"}, {"b", "t.out"}}}},
          {{"id", "z"}, {"type", "detect.mahalanobis"}, {"inputs", {{"in", "m.out"}}}}}}};
    const std::string text = good.dump();
    std::mt19937 rng(7);
    int refused = 0, ran = 0;
    for (int k = 0; k < 1500; ++k) {
        const std::string bad = mutate(text, rng);
        try {
            const json p = json::parse(bad);
            engine::Engine e(blocks::builtin_registry());
            e.load(p);
            e.fit(5);
            for (int s = 0; s < 3 && e.step(); ++s) {
            }
            ++ran;
        } catch (const std::exception&) {
            ++refused;
        }
    }
    MESSAGE("damaged pipelines: " << refused << " refused, " << ran << " ran");
    CHECK(refused > 0);
}

TEST_CASE("fuzz: damaged recordings and tables are refused with an error, never crash") {
    std::ostringstream rec, tab;
    rec << "# fs=1024\nx\n";
    for (int i = 0; i < 1024; ++i) rec << (i % 17) * 0.01 << "\n";
    tab << "unit;a;b\n";
    for (int i = 0; i < 64; ++i) tab << (i % 2) << ";" << i << ";" << i * 0.5 << "\n";
    std::mt19937 rng(11);
    int refused = 0, ran = 0;
    for (int k = 0; k < 600; ++k) {
        const bool table = k % 2 == 1;
        const std::string path = tmp_path(table ? "fuzz_table.csv" : "fuzz_rec.csv");
        {
            std::ofstream o(path, std::ios::binary);
            o << mutate(table ? tab.str() : rec.str(), rng);
        }
        try {
            json p = {{"format", engine::kPipelineFormat},
                      {"blocks", json::array({table ? json{{"id", "s"}, {"type", "source.table"}, {"params", {{"path", path}}}}
                                                    : json{{"id", "s"}, {"type", "source.recording"},
                                                           {"params", {{"path", path}, {"frame_size", 256}}}}})}};
            engine::Engine e(blocks::builtin_registry());
            e.load(p);
            while (e.step()) {
            }
            ++ran;
        } catch (const std::exception&) {
            ++refused;
        }
    }
    MESSAGE("damaged files: " << refused << " refused, " << ran << " ran");
    CHECK(refused + ran == 600);
}
