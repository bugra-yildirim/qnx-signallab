// Models trained in Python, run by the C++ engine: every case of tests/fixtures/ml_cases.json
// (python/tools/make_ml_fixtures.py) must reproduce scikit-learn's own outputs, on Windows and
// QNX. Fixture directory: $SIGNALLAB_FIXTURE_DIR, else the source tree's tests/fixtures.

#include "signallab/blocks/builtin.hpp"
#include "signallab/ml/model.hpp"
#include "signallab/sdk/params.hpp"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <string>

using nlohmann::json;
using namespace signallab;

namespace {

json load_cases() {
    const char* env = std::getenv("SIGNALLAB_FIXTURE_DIR");
    const std::string dir = (env && *env) ? env : SIGNALLAB_DEFAULT_FIXTURE_DIR;
    std::ifstream in(dir + "/ml_cases.json");
    REQUIRE_MESSAGE(in.good(), "fixture not found in " << dir);
    return json::parse(in);
}

json simple_model() {
    return {{"format", "signallab.model/1"},
            {"task", "anomaly"},
            {"features", {"b", "a"}},
            {"outputs", {"score"}},
            {"steps", {{{"kind", "scale"}, {"offset", {1.0, 2.0}}, {"scale", {2.0, 0.5}}},
                       {{"kind", "affine"}, {"weights", {{1.0, 1.0}}}, {"bias", {0.25}}}}}};
}

}  // namespace

TEST_CASE("ml: every scikit-learn model in the fixture is reproduced by the C++ engine") {
    const json doc = load_cases();
    REQUIRE(doc["cases"].size() >= 10);
    for (const auto& c : doc["cases"]) {
        const std::string name = c["name"];
        CAPTURE(name);
        ml::Model m = ml::Model::from_json(c["model"]);
        const auto X = c["X"].get<std::vector<std::vector<double>>>();
        const auto E = c["expected"].get<std::vector<std::vector<double>>>();
        REQUIRE(X.size() == E.size());
        REQUIRE(m.output_size() == E[0].size());
        std::vector<double> y(m.output_size());
        double worst = 0;
        for (std::size_t r = 0; r < X.size(); ++r) {
            m.evaluate(X[r].data(), y.data());
            for (std::size_t j = 0; j < y.size(); ++j) {
                const double tol = 1e-9 * std::max(1.0, std::fabs(E[r][j]));
                worst = std::max(worst, std::fabs(y[j] - E[r][j]) / tol);
                CHECK(std::fabs(y[j] - E[r][j]) <= tol);
            }
        }
        MESSAGE(name << ": worst error " << worst << " of the tolerance");
    }
}

TEST_CASE("ml: invalid models are refused with a reason") {
    json m = simple_model();
    CHECK_NOTHROW(ml::Model::from_json(m));
    json bad = m;
    bad["format"] = "other";
    CHECK_THROWS_AS(ml::Model::from_json(bad), sdk::ConfigError);
    bad = m;
    bad["steps"][0]["kind"] = "mystery";
    CHECK_THROWS_WITH_AS(ml::Model::from_json(bad), doctest::Contains("unknown step kind"), sdk::ConfigError);
    bad = m;
    bad["steps"][0]["offset"] = {1.0};
    CHECK_THROWS_AS(ml::Model::from_json(bad), sdk::ConfigError);
    bad = m;
    bad["task"] = "classify";  // a classifier needs one output per class
    CHECK_THROWS_AS(ml::Model::from_json(bad), sdk::ConfigError);
    bad = m;
    bad["steps"] = {{{"kind", "trees"}, {"outputs", 1}, {"trees", {{{"feature", {5, -2, -2}}, {"threshold", {0.0, 0.0, 0.0}},
                                                                     {"left", {1, -1, -1}}, {"right", {2, -1, -1}},
                                                                     {"value", {{0.0}, {1.0}, {2.0}}}}}}}};
    CHECK_THROWS_WITH_AS(ml::Model::from_json(bad), doctest::Contains("feature index"), sdk::ConfigError);
}

TEST_CASE("ml.model block: selects the model's features by name and reports the value") {
    const auto& reg = blocks::builtin_registry();
    REQUIRE(reg.has("ml.model"));
    auto b = reg.create("ml.model");
    json params = sdk::resolve_params("m", reg.info("ml.model").params,
                                      {{"learned", simple_model()}, {"python", {{"name", "x.slblock.py"}}}});
    b->configure(params);
    sdk::Shape in;
    in.type = sdk::PortType::Features;
    in.size = 3;
    in.names = {"a", "c", "b"};
    const auto shapes = b->prepare({in});
    REQUIRE(shapes.size() == 2);
    CHECK(shapes[0].names == std::vector<std::string>{"score"});
    std::string why;
    CHECK(b->ready(&why));
    sdk::Buffer bi, bo, bv;
    bi.allocate(in);
    bo.allocate(shapes[0]);
    bv.allocate(shapes[1]);
    bi.data = {4.0, 99.0, 3.0};  // a = 4, b = 3
    const sdk::Buffer* ins[] = {&bi};
    sdk::Buffer* outs[] = {&bo, &bv};
    b->process(ins, outs);
    // features (b, a): (3-1)*2 + (4-2)*0.5 + 0.25 = 5.25
    CHECK(bv.data[0] == doctest::Approx(5.25));
    CHECK(bo.data[0] == doctest::Approx(5.25));

    sdk::Shape wrong = in;
    wrong.names = {"a", "c"};
    CHECK_THROWS_WITH_AS(b->prepare({wrong}), doctest::Contains("no feature 'b'"), sdk::ConfigError);

    auto untrained = reg.create("ml.model");
    untrained->configure(sdk::resolve_params("m", reg.info("ml.model").params, json::object()));
    untrained->prepare({in});
    CHECK_FALSE(untrained->ready(&why));
    CHECK(why.find("train") != std::string::npos);
}
