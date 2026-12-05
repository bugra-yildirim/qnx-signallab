// source.udp (docs/UPDATE_PACK.md, U27): samples over UDP, bad data, timeouts.
// source.udp_rows: rows of several channels with sequence numbers.
#include "udp_sender.hpp"

#include "signallab/blocks/builtin.hpp"
#include "signallab/engine/engine.hpp"
#include "signallab/io/backend.hpp"
#include "signallab/sdk/registry.hpp"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace signallab;
using nlohmann::json;

namespace {

json udp_pipeline(int port, const std::string& format, int frame, double timeout = 2.0) {
    return {{"format", engine::kPipelineFormat},
            {"blocks", json::array({{{"id", "udp"},
                                     {"type", "source.udp"},
                                     {"params", {{"port", port}, {"bind", "127.0.0.1"}, {"fs", 1000}, {"frame_size", frame},
                                                 {"format", format}, {"timeout_s", timeout}}}},
                                    {{"id", "tf"}, {"type", "features.time"}, {"inputs", {{"in", "udp.out"}}}}})}};
}

}  // namespace

TEST_CASE("source.udp: float32 datagrams of any size become consecutive frames") {
    engine::Engine e(blocks::builtin_registry());
    e.load(udp_pipeline(31871, "float32", 256));
    CHECK(e.self_paced());
    CHECK(e.frame_period_s() == doctest::Approx(0.256));
    signallab_test::UdpSender tx(31871);
    // 1000 samples in datagrams of 100, not aligned with the frames
    for (int d = 0; d < 10; ++d) {
        float v[100];
        for (int i = 0; i < 100; ++i) v[i] = static_cast<float>(d * 100 + i);
        REQUIRE(tx.send(v, sizeof v));
    }
    for (int k = 0; k < 3; ++k) {
        REQUIRE(e.step());
        const auto& y = e.output(0, 0).data;
        REQUIRE(y.size() == 256);
        bool exact = true;
        for (int i = 0; i < 256; ++i) exact = exact && y[i] == k * 256 + i;
        CHECK(exact);
        CHECK_FALSE(e.last_step_bad());
    }
    // 232 samples left, fewer than a frame: the next step waits, then times out
}

TEST_CASE("source.udp: text numbers; a token that is not a number is bad data") {
    engine::Engine e(blocks::builtin_registry());
    e.load(udp_pipeline(31872, "text", 16));
    signallab_test::UdpSender tx(31872);
    REQUIRE(tx.send("1, 2 3;4\n5,6,7,8,9,10,11,12,13,14,15,16\n"));
    REQUIRE(e.step());
    CHECK(e.output(0, 0).data[3] == 4);
    CHECK(e.output(0, 0).data[15] == 16);
    CHECK_FALSE(e.last_step_bad());
    REQUIRE(tx.send("1,2,3,4,5,6,7,oops,9,10,11,12,13,14,15,16"));
    REQUIRE(e.step());
    CHECK(std::isnan(e.output(0, 0).data[7]));
    CHECK(e.last_step_bad());
    CHECK(e.bad_data_block() == "udp");
}

TEST_CASE("source.udp: no data is a sensor timeout; bad settings are refused") {
    engine::Engine e(blocks::builtin_registry());
    e.load(udp_pipeline(31873, "float32", 64, 0.05));
    CHECK_THROWS_AS(e.step(), io::SensorTimeout);

    // the port is taken by the first engine
    engine::Engine e2(blocks::builtin_registry());
    CHECK_THROWS_AS(e2.load(udp_pipeline(31873, "float32", 64)), sdk::ConfigError);

    json p = udp_pipeline(31874, "float32", 64);
    p["blocks"][0]["params"].erase("fs");
    CHECK_THROWS_AS(e2.load(p), sdk::ConfigError);
    p = udp_pipeline(31874, "float32", 64);
    p["blocks"][0]["params"]["bind"] = "localhost";
    CHECK_THROWS_AS(e2.load(p), sdk::ConfigError);
}

namespace {

// One "SLR1" row datagram: magic, sequence number, channel count, float32 values (little-endian).
std::vector<unsigned char> row_datagram(std::uint64_t seq, const std::vector<float>& v) {
    std::vector<unsigned char> d(16 + 4 * v.size(), 0);
    d[0] = 'S';
    d[1] = 'L';
    d[2] = 'R';
    d[3] = '1';
    for (int b = 0; b < 8; ++b) d[4 + b] = static_cast<unsigned char>((seq >> (8 * b)) & 0xff);
    d[12] = static_cast<unsigned char>(v.size() & 0xff);
    d[13] = static_cast<unsigned char>((v.size() >> 8) & 0xff);
    for (std::size_t c = 0; c < v.size(); ++c) {
        std::uint32_t u;
        std::memcpy(&u, &v[c], sizeof u);
        for (int b = 0; b < 4; ++b) d[16 + 4 * c + b] = static_cast<unsigned char>((u >> (8 * b)) & 0xff);
    }
    return d;
}

json rows_pipeline(int port, double timeout = 2.0) {
    return {{"format", engine::kPipelineFormat},
            {"blocks", json::array({{{"id", "pump"},
                                     {"type", "source.udp_rows"},
                                     {"params", {{"port", port}, {"bind", "127.0.0.1"}, {"channels", "p1, p2, current"},
                                                 {"rate", 10.0}, {"timeout_s", timeout}}}}})}};
}

}  // namespace

TEST_CASE("source.udp_rows: rows with sequence numbers; duplicates, late rows and gaps") {
    engine::Engine e(blocks::builtin_registry());
    e.load(rows_pipeline(31875));
    CHECK(e.self_paced());
    CHECK(e.frame_period_s() == doctest::Approx(0.1));
    CHECK(e.output(0, 0).shape.names == std::vector<std::string>{"p1", "p2", "current"});
    signallab_test::UdpSender tx(31875);
    auto send = [&](std::uint64_t seq, std::vector<float> v) {
        const auto d = row_datagram(seq, v);
        REQUIRE(tx.send(d.data(), d.size()));
    };
    send(1, {1.5f, 2.5f, 3.5f});
    send(1, {9, 9, 9});              // duplicate: rejected
    send(2, {4, 5, 6});
    send(5, {7, 8, 9});              // rows 3 and 4 never arrive
    send(4, {0, 0, 0});              // late: rejected
    const std::vector<unsigned char> junk = {'n', 'o', 'p', 'e'};
    REQUIRE(tx.send(junk.data(), junk.size()));  // malformed: rejected
    send(6, {1, 2, 3, 4});           // another channel layout: rejected
    send(6, {10, 11, 12});

    auto row = [&] { return e.output(0, 0).data; };
    REQUIRE(e.step());
    CHECK(row() == std::vector<double>{1.5, 2.5, 3.5});
    CHECK(e.find_output("pump.seq")->data[0] == 1);
    REQUIRE(e.step());
    CHECK(row() == std::vector<double>{4, 5, 6});
    REQUIRE(e.step());
    CHECK(row() == std::vector<double>{7, 8, 9});
    CHECK(e.find_output("pump.lost")->data[0] == 2);
    REQUIRE(e.step());
    CHECK(row() == std::vector<double>{10, 11, 12});
    CHECK(e.find_output("pump.seq")->data[0] == 6);
    CHECK(e.find_output("pump.rejected")->data[0] == 4);
    CHECK_FALSE(e.last_step_bad());
}

TEST_CASE("source.udp_rows: a NaN in a row is bad data; silence is a sensor timeout") {
    engine::Engine e(blocks::builtin_registry());
    e.load(rows_pipeline(31876, 0.05));
    signallab_test::UdpSender tx(31876);
    const auto d = row_datagram(1, {1.0f, std::nanf(""), 3.0f});
    REQUIRE(tx.send(d.data(), d.size()));
    REQUIRE(e.step());
    CHECK(e.last_step_bad());
    CHECK(e.bad_data_block() == "pump");
    // a duplicate does not count as fresh data either
    REQUIRE(tx.send(d.data(), d.size()));
    CHECK_THROWS_AS(e.step(), io::SensorTimeout);

    json p = rows_pipeline(31877);
    p["blocks"][0]["params"]["channels"] = " , ";
    engine::Engine e2(blocks::builtin_registry());
    CHECK_THROWS_AS(e2.load(p), sdk::ConfigError);
}

TEST_CASE("source.udp_rows: the first row may take the start-up wait, later rows only the timeout") {
    json p = rows_pipeline(31878, 0.05);
    p["blocks"][0]["params"]["start_timeout_s"] = 2.0;
    engine::Engine e(blocks::builtin_registry());
    e.load(p);
    signallab_test::UdpSender tx(31878);
    const auto d = row_datagram(1, {1, 2, 3});
    std::thread late([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));  // 6x the timeout
        tx.send(d.data(), d.size());
    });
    const bool got = e.step();
    late.join();
    REQUIRE(got);
    CHECK(e.find_output("pump.seq")->data[0] == 1);
    const auto t0 = std::chrono::steady_clock::now();
    CHECK_THROWS_AS(e.step(), io::SensorTimeout);
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 1.0);
}
