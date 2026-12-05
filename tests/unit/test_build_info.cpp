#include "signallab/build_info.hpp"

#include <doctest/doctest.h>

#include <cmath>

TEST_CASE("build info describes the binary") {
    const auto info = signallab::build_info();
    CHECK_FALSE(info.version.empty());
    CHECK_FALSE(info.target_system.empty());
    CHECK(info.cxx_standard >= 201703L);
    CHECK(info.pointer_bits == 64);

    const auto json = signallab::to_json(info);
    CHECK(json.front() == '{');
    CHECK(json.back() == '}');
}

TEST_CASE("smoke checksum is finite and near its analytic value") {
    // sum(w * sin^2) over a periodic Hann window is close to n * 0.5 * 0.5 = 256.
    const double c = signallab::smoke_checksum();
    CHECK(std::isfinite(c));
    CHECK(std::fabs(c - 256.0) < 1.0);
}
