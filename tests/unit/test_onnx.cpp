// ONNX models run by SignalLab's interpreter (docs/adr/008-onnx.md): every case of
// tests/fixtures/onnx_cases.json (python/tools/make_onnx_fixtures.py: PyTorch, scikit-learn,
// hand-built graphs) must reproduce ONNX Runtime's outputs, on Windows and QNX.

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/ml/onnx.hpp"
#include "signallab/sdk/types.hpp"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <string>

using nlohmann::json;
using namespace signallab;

namespace {

json load_onnx_cases() {
    const char* env = std::getenv("SIGNALLAB_FIXTURE_DIR");
    const std::string dir = (env && *env) ? env : SIGNALLAB_DEFAULT_FIXTURE_DIR;
    std::ifstream in(dir + "/onnx_cases.json");
    REQUIRE_MESSAGE(in.good(), "fixture not found in " << dir);
    return json::parse(in);
}

}  // namespace

TEST_CASE("onnx: every model in the fixture reproduces ONNX Runtime") {
    const json doc = load_onnx_cases();
    REQUIRE(doc["cases"].size() >= 20);
    for (const auto& c : doc["cases"]) {
        const std::string name = c["name"];
        CAPTURE(name);
        ml::OnnxModel m = ml::OnnxModel::from_bytes(ml::base64_decode(c["model"].get<std::string>()));
        const auto X = c["inputs"].get<std::vector<std::vector<double>>>();
        const auto E = c["outputs"].get<std::vector<std::vector<double>>>();
        REQUIRE(m.input_size() == X[0].size());
        REQUIRE(m.output_size() == E[0].size());
        std::vector<double> y(m.output_size());
        for (std::size_t r = 0; r < X.size(); ++r) {
            m.evaluate(X[r].data(), y.data());
            double scale = 1;
            for (double e : E[r]) scale = std::max(scale, std::fabs(e));
            double worst = 0;
            for (std::size_t j = 0; j < y.size(); ++j) worst = std::max(worst, std::fabs(y[j] - E[r][j]));
            CAPTURE(r);
            CHECK(worst <= 1e-4 * scale);
        }
        // evaluating again gives the same result (no state left behind)
        std::vector<double> again(m.output_size());
        m.evaluate(X[0].data(), y.data());
        m.evaluate(X[0].data(), again.data());
        CHECK(y == again);
    }
}

TEST_CASE("onnx: base64 round trip") {
    const std::string bytes("\x00\x01\x02\xff\xfe signallab", 15);
    CHECK(ml::base64_decode(ml::base64_encode(bytes)) == bytes);
    CHECK(ml::base64_encode("ab") == "YWI=");
    CHECK(ml::base64_decode("YWJj") == "abc");
    CHECK_THROWS_AS(ml::base64_decode("a$b"), sdk::ConfigError);
}

TEST_CASE("onnx: unreadable and unsupported models are refused with a reason") {
    CHECK_THROWS_AS(ml::OnnxModel::from_bytes("not a model"), sdk::ConfigError);
    CHECK_THROWS_AS(ml::OnnxModel::from_bytes(std::string()), sdk::ConfigError);
}

TEST_CASE("onnx: the ml.onnx block runs a model in a pipeline") {
    const json doc = load_onnx_cases();
    json modelCase;
    for (const auto& c : doc["cases"]) if (c["name"] == "torch_cnn1d") modelCase = c;
    REQUIRE(!modelCase.is_null());
    // a generated 64-sample frame -> the 1-D CNN; its first output through a 3-frame window
    const json pipeline = {
        {"format", engine::kPipelineFormat},
        {"blocks",
         {{{"id", "gen"}, {"type", "source.generator"},
           {"params", {{"fs", 640.0}, {"frame_size", 64}, {"tone_freqs_hz", {50.0}}, {"tone_amps", {1.0}}, {"seed", 3}}}},
          {{"id", "cnn"}, {"type", "ml.onnx"}, {"inputs", {{"in", "gen.out"}}},
           {"params", {{"onnx", {{"name", "cnn.onnx"}, {"data", modelCase["model"]}}}}}},
          {{"id", "win"}, {"type", "features.window"}, {"inputs", {{"in", "cnn.value"}}}, {"params", {{"length", 3}}}}}}};
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline);
    REQUIRE(e.find_output("cnn.out")->data.size() == 2);
    for (int k = 0; k < 4; ++k) REQUIRE(e.step());
    // the block's outputs equal the model evaluated on the same frame
    ml::OnnxModel m = ml::OnnxModel::from_bytes(ml::base64_decode(modelCase["model"].get<std::string>()));
    std::vector<double> y(2);
    m.evaluate(e.find_output("gen.out")->data.data(), y.data());
    CHECK(e.find_output("cnn.out")->data == y);
    CHECK(e.find_output("cnn.value")->data[0] == y[0]);
    CHECK(e.find_output("win.out")->data.size() == 3);
    CHECK(e.find_output("win.out")->data[2] == y[0]);
}

TEST_CASE("onnx: a model whose input size does not match is refused") {
    const json doc = load_onnx_cases();
    json modelCase;
    for (const auto& c : doc["cases"]) if (c["name"] == "torch_cnn1d") modelCase = c;
    const json pipeline = {
        {"format", engine::kPipelineFormat},
        {"blocks",
         {{{"id", "gen"}, {"type", "source.generator"}, {"params", {{"fs", 640.0}, {"frame_size", 32}}}},
          {{"id", "cnn"}, {"type", "ml.onnx"}, {"inputs", {{"in", "gen.out"}}},
           {"params", {{"onnx", {{"name", "cnn.onnx"}, {"data", modelCase["model"]}}}}}}}}};
    engine::Engine e(blocks::builtin_registry());
    CHECK_THROWS_WITH_AS(e.load(pipeline), doctest::Contains("expects 64 values"), sdk::ConfigError);
}

TEST_CASE("control charts: EWMA and CUSUM learn the baseline and stay quiet on healthy data") {
    // scalar input: a constant with a step
    const json pipeline = {
        {"format", engine::kPipelineFormat},
        {"blocks",
         {{{"id", "gen"}, {"type", "source.generator"},
           {"params", {{"fs", 100.0}, {"frame_size", 16}, {"tone_freqs_hz", {10.0}}, {"tone_amps", {1.0}}, {"noise_std", 0.2}, {"seed", 5}}}},
          {{"id", "t"}, {"type", "features.time"}, {"inputs", {{"in", "gen.out"}}}},
          {{"id", "ewma"}, {"type", "detect.ewma"}, {"inputs", {{"in", "t.out"}}}, {"params", {{"feature", "rms"}}}},
          {{"id", "cusum"}, {"type", "detect.cusum"}, {"inputs", {{"in", "t.out"}}}, {"params", {{"feature", "rms"}}}}}}};
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline);
    const json learned = e.fit(200);
    REQUIRE(learned.contains("ewma"));
    REQUIRE(learned.contains("cusum"));
    json p2 = pipeline;
    p2["blocks"][2]["params"]["learned"] = learned["ewma"];
    p2["blocks"][3]["params"]["learned"] = learned["cusum"];
    e.load(p2);
    int alarms = 0;
    for (int k = 0; k < 200; ++k) {
        REQUIRE(e.step());
        alarms += e.find_output("ewma.alarm")->active ? 1 : 0;
    }
    CHECK(alarms < 10);  // a few false alarms at most on healthy data
    // a learned baseline for another value is refused
    json bad = p2;
    bad["blocks"][2]["params"]["learned"]["name"] = "peak";
    CHECK_THROWS_AS(e.load(bad), sdk::ConfigError);
}

namespace {

std::string scratch(const char* name) {
    const char* env = std::getenv("SIGNALLAB_TMP_DIR");
    return std::string((env && *env) ? env : SIGNALLAB_TEST_TMP_DIR) + "/" + name;
}

}  // namespace

TEST_CASE("source.table plays the rows of one group as features; source.rows plays lines as frames") {
    const std::string table = scratch("table.csv");
    {
        std::ofstream f(table);
        f << "# a comment\nunit;cycle;a;b;label\n1;1;10;20;0\n2;1;11;21;0\n1;2;12;22;1\n2;2;13;23;1\n1;3;14;24;1\n";
    }
    engine::Engine e(blocks::builtin_registry());
    e.load({{"format", engine::kPipelineFormat},
            {"blocks", {{{"id", "t"}, {"type", "source.table"},
                         {"params", {{"path", table}, {"exclude", "label, cycle"}, {"group_column", "unit"}, {"group", "1"}}}}}}});
    CHECK(e.find_output("t.out")->shape.names == std::vector<std::string>{"a", "b"});
    CHECK(e.frame_period_s() == doctest::Approx(1.0));
    std::vector<double> a, rows;
    while (e.step()) {
        a.push_back(e.find_output("t.out")->data[0]);
        rows.push_back(e.find_output("t.row")->data[0]);
    }
    CHECK(a == std::vector<double>{10, 12, 14});
    CHECK(rows == std::vector<double>{0, 2, 4});

    const std::string lines = scratch("rows.txt");
    {
        std::ofstream f(lines);
        f << "1\t2\t3\t4\n5\t6\t7\t8\n";
    }
    engine::Engine r(blocks::builtin_registry());
    r.load({{"format", engine::kPipelineFormat},
            {"blocks", {{{"id", "s"}, {"type", "source.rows"}, {"params", {{"path", lines}, {"fs", 4.0}, {"frame_interval_s", 60.0}}}}}}});
    CHECK(r.frame_period_s() == doctest::Approx(60.0));
    REQUIRE(r.step());
    CHECK(r.find_output("s.out")->data == std::vector<double>{1, 2, 3, 4});
    REQUIRE(r.step());
    CHECK(r.find_output("s.out")->data == std::vector<double>{5, 6, 7, 8});
    CHECK_FALSE(r.step());
}

TEST_CASE("detect.limit clears after off_frames, or with latch stays raised until reset (acknowledge)") {
    const std::string table = scratch("latch.csv");
    {
        std::ofstream f(table);
        f << "a\n";
        for (double v : {1.0, 5.0, 5.0, 1.0, 1.0, 1.0, 1.0}) f << v << "\n";
    }
    auto run = [&](bool latch) {
        engine::Engine e(blocks::builtin_registry());
        e.load({{"format", engine::kPipelineFormat},
                {"blocks",
                 {{{"id", "t"}, {"type", "source.table"}, {"params", {{"path", table}}}},
                  {{"id", "lim"}, {"type", "detect.limit"}, {"inputs", {{"in", "t.out"}}},
                   {"params", {{"on_frames", 2}, {"off_frames", 2}, {"latch", latch}, {"learned", {{"limit", 2.0}}}}}}}}});
        std::vector<int> a;
        while (e.step()) {
            a.push_back(e.find_output("lim.alarm")->active ? 1 : 0);
            if (a.size() == 6) e.reset_block("lim");  // the operator acknowledges after step 6
        }
        return a;
    };
    CHECK(run(false) == std::vector<int>{0, 0, 1, 1, 0, 0, 0});
    CHECK(run(true) == std::vector<int>{0, 0, 1, 1, 1, 1, 0});
}

TEST_CASE("fitting in stages: a learned limit behind a learning Mahalanobis detector") {
    const json pipeline = {
        {"format", engine::kPipelineFormat},
        {"blocks",
         {{{"id", "gen"}, {"type", "source.generator"},
           {"params", {{"fs", 100.0}, {"frame_size", 16}, {"tone_freqs_hz", {10.0}}, {"tone_amps", {1.0}}, {"noise_std", 0.2}, {"seed", 5}}}},
          {{"id", "t"}, {"type", "features.time"}, {"inputs", {{"in", "gen.out"}}}},
          {{"id", "m"}, {"type", "detect.mahalanobis"}, {"inputs", {{"in", "t.out"}}}, {"params", {{"features", "rms, std"}}}},
          {{"id", "lim"}, {"type", "detect.limit"}, {"inputs", {{"in", "m.score"}}}, {"params", {{"quantile", 0.99}, {"factor", 1.0}}}},
          {{"id", "cu"}, {"type", "detect.cusum"}, {"inputs", {{"in", "m.score"}}}}}}};
    engine::Engine e(blocks::builtin_registry());
    e.load(pipeline);
    const json learned = e.fit(300);
    REQUIRE(learned.contains("m"));
    REQUIRE(learned.contains("lim"));
    REQUIRE(learned.contains("cu"));
    // the limit is the 99 % quantile of the scores the learned detector gives on the same 300 steps
    json p2 = pipeline;
    p2["blocks"][2]["params"]["learned"] = learned["m"];
    e.load(p2);
    std::vector<double> s;
    for (int k = 0; k < 300 && e.step(); ++k) s.push_back(e.find_output("m.score")->data[0]);
    std::sort(s.begin(), s.end());
    const double pos = 0.99 * static_cast<double>(s.size() - 1);
    const auto lo = static_cast<std::size_t>(pos);
    const double q = s[lo] + (pos - static_cast<double>(lo)) * (s[lo + 1] - s[lo]);
    CHECK(learned["lim"]["limit"].get<double>() == doctest::Approx(q).epsilon(1e-12));
}

TEST_CASE("learned baselines are exact for any offset (Welford; docs/ALGORITHM_ANALYSIS.md)") {
    // A value of 1e8 +- 1e-3: the textbook formula Sum x^2 - n mean^2 loses every digit here.
    const std::string table = scratch("offset.csv");
    std::vector<double> v;
    {
        std::ofstream f(table);
        f << "a\n";
        f.precision(17);
        for (int i = 0; i < 300; ++i) {
            const double x = 1e8 + 1e-3 * std::sin(0.7 * i) * (1.0 + 0.3 * std::cos(0.13 * i));
            v.push_back(x);
            f << x << "\n";
        }
    }
    double m = 0;
    for (int i = 0; i < 200; ++i) m += (v[static_cast<std::size_t>(i)] - 1e8);
    m = m / 200 + 1e8;
    double ss = 0;
    for (int i = 0; i < 200; ++i) ss += (v[static_cast<std::size_t>(i)] - m) * (v[static_cast<std::size_t>(i)] - m);
    const double sd = std::sqrt(ss / 199);
    engine::Engine e(blocks::builtin_registry());
    e.load({{"format", engine::kPipelineFormat},
            {"blocks",
             {{{"id", "t"}, {"type", "source.table"}, {"params", {{"path", table}}}},
              {{"id", "z"}, {"type", "detect.zscore"}, {"inputs", {{"in", "t.out"}}}},
              {{"id", "ewma"}, {"type", "detect.ewma"}, {"inputs", {{"in", "t.out"}}}},
              {{"id", "cusum"}, {"type", "detect.cusum"}, {"inputs", {{"in", "t.out"}}}},
              {{"id", "rul"}, {"type", "prognosis.rul"}, {"inputs", {{"in", "t.out"}}}, {"params", {{"failure_threshold", 2e8}}}}}}});
    const json learned = e.fit(200);
    CHECK(learned["z"]["std"][0].get<double>() == doctest::Approx(sd).epsilon(1e-6));
    CHECK(learned["z"]["mean"][0].get<double>() == doctest::Approx(m).epsilon(1e-15));
    CHECK(learned["ewma"]["std"].get<double>() == doctest::Approx(sd).epsilon(1e-6));
    CHECK(learned["cusum"]["std"].get<double>() == doctest::Approx(sd).epsilon(1e-6));
    CHECK(learned["rul"]["std"].get<double>() == doctest::Approx(sd).epsilon(1e-6));
}
