// Network sources: samples streamed to the runtime over UDP (a data logger, a PLC, another
// controller, or `signallab-runtime stream` replaying a recording).
//
// source.udp: a datagram carries consecutive samples of one channel, either as little-endian
// float32 ("float32") or as ASCII numbers separated by commas, spaces or newlines ("text"). The
// block buffers what arrives and outputs one frame per step, waiting for it, so it paces a live
// pipeline like the accelerometer does. A text token that is not a number becomes NaN, which
// the engine's bad-data guard reports (and live --safe-bad-data turns into the safe state).
//
// source.udp_rows: a datagram carries one row of several channels (e.g. the 8 sensors of a
// pump) with a sequence number, little-endian:
//   bytes 0-3   "SLR1"
//   bytes 4-11  sequence number (uint64)
//   bytes 12-13 channel count (uint16), bytes 14-15 zero
//   then one float32 per channel
// One row per step, as named features. A row whose sequence number is not newer than the last
// accepted one (a duplicate or a late row) and a malformed datagram are rejected and counted;
// a jump in the sequence counts the rows lost in between. A NaN inside a valid row is passed
// on, for the bad-data guard; silence longer than the timeout is a sensor timeout.

#include "blocks_internal.hpp"

#include "signallab/io/backend.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace signallab {
namespace blocks {
namespace {

using namespace sdk;

#if defined(_WIN32)
using sock_t = SOCKET;
const sock_t kNoSocket = INVALID_SOCKET;
void close_sock(sock_t s) { closesocket(s); }
void net_init() {
    static const bool ok = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    if (!ok) throw ConfigError("source.udp: WSAStartup failed");
}
#else
using sock_t = int;
const sock_t kNoSocket = -1;
void close_sock(sock_t s) { ::close(s); }
void net_init() {}
#endif

class UdpSource : public Block {
public:
    static BlockInfo info() {
        BlockInfo i;
        i.id = "source.udp";
        i.category = "Source";
        i.title = "UDP stream";
        i.description = "Samples of one channel streamed over UDP (float32 little-endian or text numbers). "
                        "Waits for each frame, so it paces a live pipeline; no data for 'timeout' seconds "
                        "is a sensor timeout (safe state).";
        i.outputs = {{"out", PortType::Frame, "received samples"}};
        i.params = {
            integer("port", "UDP port", 5180, 1, 65535),
            text("bind", "Listen address", "0.0.0.0", "0.0.0.0 = every interface, 127.0.0.1 = this machine only"),
            number("fs", "Sample rate", 0, 0, 1e7, "Hz", "rate of the sender's samples"),
            integer("frame_size", "Frame size", 512, 16, 65536, "samples"),
            choice("format", "Format", {"float32", "text"}, "float32",
                   "float32: little-endian IEEE floats; text: numbers separated by commas, spaces or newlines"),
            number("timeout_s", "Timeout", 2.0, 0.01, 3600, "s", "longest wait for data before a sensor timeout"),
        };
        i.params[2].required = true;
        i.params[2].default_value = nullptr;
        i.self_paced = true;
        return i;
    }

    ~UdpSource() override { close(); }

    void configure(const nlohmann::json& p) override {
        port_ = static_cast<int>(p["port"].get<long long>());
        bind_ = p["bind"];
        fs_ = p["fs"];
        if (!(fs_ > 0)) throw ConfigError("source.udp: 'fs' must be the sender's sample rate (> 0)");
        frame_ = static_cast<std::size_t>(p["frame_size"].get<long long>());
        text_ = p["format"] == "text";
        timeout_ = p["timeout_s"];
        in_addr a{};
        if (inet_pton(AF_INET, bind_.c_str(), &a) != 1) throw ConfigError("source.udp: '" + bind_ + "' is not an IPv4 address");
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        open();
        ring_.assign(std::max<std::size_t>(8 * frame_, 65536), 0.0);
        head_ = count_ = 0;
        Shape s;
        s.type = PortType::Frame;
        s.size = frame_;
        s.rate = fs_;
        return {s};
    }

    void reset() override { head_ = count_ = 0; }

    void process(const Buffer* const*, Buffer* const* out) override {
        using clock = std::chrono::steady_clock;
        const auto deadline = clock::now() + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(timeout_));
        while (count_ < frame_) {
            const double left = std::chrono::duration<double>(deadline - clock::now()).count();
            if (left <= 0 || !wait_readable(left)) {
                throw io::SensorTimeout("source.udp: no data on UDP port " + std::to_string(port_) + " for " +
                                        std::to_string(timeout_).substr(0, 5) + " s");
            }
            receive();
        }
        double* y = out[0]->data.data();
        const std::size_t cap = ring_.size();
        std::size_t tail = (head_ + cap - count_) % cap;
        for (std::size_t i = 0; i < frame_; ++i) {
            y[i] = ring_[tail];
            tail = tail + 1 == cap ? 0 : tail + 1;
        }
        count_ -= frame_;
    }

    std::uint64_t dropped() const { return dropped_; }

private:
    void open() {
        close();
        net_init();
        sock_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock_ == kNoSocket) throw ConfigError("source.udp: cannot create a UDP socket");
        int rcvbuf = 1 << 20;  // ride out a late step without losing datagrams
        setsockopt(sock_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof rcvbuf);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<std::uint16_t>(port_));
        inet_pton(AF_INET, bind_.c_str(), &a.sin_addr);
        if (::bind(sock_, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
            close();
            throw ConfigError("source.udp: cannot listen on " + bind_ + ":" + std::to_string(port_) + " (port in use?)");
        }
    }

    void close() {
        if (sock_ != kNoSocket) close_sock(sock_);
        sock_ = kNoSocket;
    }

    bool wait_readable(double seconds) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(sock_, &set);
        timeval tv;
        tv.tv_sec = static_cast<long>(seconds);
        tv.tv_usec = static_cast<long>((seconds - static_cast<double>(tv.tv_sec)) * 1e6);
        return ::select(static_cast<int>(sock_) + 1, &set, nullptr, nullptr, &tv) > 0;
    }

    void push(double v) {
        const std::size_t cap = ring_.size();
        ring_[head_] = v;
        head_ = head_ + 1 == cap ? 0 : head_ + 1;
        if (count_ == cap) ++dropped_;  // the oldest sample was overwritten
        else ++count_;
    }

    void receive() {
        const int n = static_cast<int>(::recv(sock_, buf_, sizeof buf_ - 1, 0));
        if (n <= 0) return;
        if (!text_) {
            for (int k = 0; k + 4 <= n; k += 4) {
                const auto* b = reinterpret_cast<const unsigned char*>(buf_ + k);
                const std::uint32_t u = static_cast<std::uint32_t>(b[0]) | (static_cast<std::uint32_t>(b[1]) << 8) |
                                        (static_cast<std::uint32_t>(b[2]) << 16) | (static_cast<std::uint32_t>(b[3]) << 24);
                float f;
                std::memcpy(&f, &u, sizeof f);
                push(f);
            }
            return;
        }
        buf_[n] = '\0';
        char* p = buf_;
        const auto sep = [](char c) { return c == ',' || c == ';' || c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
        for (;;) {
            while (*p && sep(*p)) ++p;
            if (!*p) break;
            char* e = p;
            while (*e && !sep(*e)) ++e;
            const char keep = *e;
            *e = '\0';
            char* end = nullptr;
            const double v = std::strtod(p, &end);
            push(end == e ? v : std::nan(""));  // not a number: NaN, for the bad-data guard
            *e = keep;
            p = e;
        }
    }

    int port_ = 5180;
    std::string bind_ = "0.0.0.0";
    double fs_ = 0, timeout_ = 2;
    std::size_t frame_ = 512;
    bool text_ = false;
    sock_t sock_ = kNoSocket;
    char buf_[65536];
    std::vector<double> ring_;
    std::size_t head_ = 0, count_ = 0;
    std::uint64_t dropped_ = 0;
};

// One row of several channels per datagram, with a sequence number (see the top of the file).
class UdpRowsSource : public Block {
public:
    static constexpr std::size_t kHeader = 16;

    static BlockInfo info() {
        BlockInfo i;
        i.id = "source.udp_rows";
        i.category = "Source";
        i.title = "UDP rows";
        i.description = "Rows of several channels streamed over UDP with a sequence number (\"SLR1\" datagrams, e.g. "
                        "from 'signallab-runtime stream --rows'), one row per step as named features. Duplicate, "
                        "late and malformed datagrams are rejected and counted; gaps in the sequence are counted as "
                        "lost rows; no data for 'timeout' seconds is a sensor timeout (safe state). The first row may take "
                        "'start_timeout_s' (start the runtime before the sender).";
        i.outputs = {{"out", PortType::Features, "the channels of the current row"},
                     {"seq", PortType::Scalar, "sequence number of the current row"},
                     {"lost", PortType::Scalar, "rows missing from the sequence so far"},
                     {"rejected", PortType::Scalar, "duplicate, late or malformed datagrams so far"}};
        i.params = {
            integer("port", "UDP port", 5181, 1, 65535),
            text("bind", "Listen address", "0.0.0.0", "0.0.0.0 = every interface, 127.0.0.1 = this machine only"),
            text("channels", "Channels", "", "comma-separated channel names, in the order of the datagram"),
            number("rate", "Row rate", 1.0, 0.001, 100000, "rows/s", "rows the sender sends per second"),
            number("timeout_s", "Timeout", 2.0, 0.01, 3600, "s", "longest wait for a fresh row before a sensor timeout"),
            number("start_timeout_s", "Start-up wait", 0.0, 0.0, 3600, "s",
                   "longest wait for the first row (0 = the timeout)"),
        };
        i.params[2].required = true;
        i.params[2].default_value = nullptr;
        i.self_paced = true;
        return i;
    }

    ~UdpRowsSource() override { close(); }

    void configure(const nlohmann::json& p) override {
        port_ = static_cast<int>(p["port"].get<long long>());
        bind_ = p["bind"];
        rate_ = p["rate"];
        timeout_ = p["timeout_s"];
        start_timeout_ = p["start_timeout_s"];
        names_.clear();
        std::stringstream ss(p["channels"].get<std::string>());
        for (std::string item; std::getline(ss, item, ',');) {
            const auto b = item.find_first_not_of(" \t"), e = item.find_last_not_of(" \t");
            if (b != std::string::npos) names_.push_back(item.substr(b, e - b + 1));
        }
        if (names_.empty()) throw ConfigError("source.udp_rows: name the channels (comma-separated)");
        if (names_.size() > 4096) throw ConfigError("source.udp_rows: at most 4096 channels");
        in_addr a{};
        if (inet_pton(AF_INET, bind_.c_str(), &a) != 1) throw ConfigError("source.udp_rows: '" + bind_ + "' is not an IPv4 address");
    }

    std::vector<Shape> prepare(const std::vector<Shape>&) override {
        open();
        reset();
        Shape s;
        s.type = PortType::Features;
        s.names = names_;
        s.size = names_.size();
        s.step_hz = rate_;
        Shape one;
        one.type = PortType::Scalar;
        one.size = 1;
        one.step_hz = rate_;
        return {s, one, one, one};
    }

    void reset() override {
        have_last_ = false;
        last_seq_ = 0;
        lost_ = rejected_ = 0;
    }

    void process(const Buffer* const*, Buffer* const* out) override {
        using clock = std::chrono::steady_clock;
        const double wait = !have_last_ && start_timeout_ > 0 ? start_timeout_ : timeout_;
        const auto deadline = clock::now() + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(wait));
        const std::size_t n = names_.size();
        const std::size_t want = kHeader + 4 * n;
        for (;;) {
            const double left = std::chrono::duration<double>(deadline - clock::now()).count();
            if (left <= 0 || !wait_readable(left)) {
                throw io::SensorTimeout(std::string("source.udp_rows: no ") + (have_last_ ? "fresh" : "first") +
                                        " row on UDP port " + std::to_string(port_) + " for " +
                                        std::to_string(wait).substr(0, 5) + " s");
            }
            const int got = static_cast<int>(::recv(sock_, buf_, sizeof buf_, 0));
            if (got <= 0) continue;
            const auto* b = reinterpret_cast<const unsigned char*>(buf_);
            if (static_cast<std::size_t>(got) != want || std::memcmp(b, "SLR1", 4) != 0 || u16(b + 12) != n) {
                ++rejected_;  // malformed, or another channel layout
                continue;
            }
            const std::uint64_t seq = u64(b + 4);
            if (have_last_ && seq <= last_seq_) {
                ++rejected_;  // duplicate or late
                continue;
            }
            if (have_last_ && seq > last_seq_ + 1) lost_ += seq - last_seq_ - 1;
            have_last_ = true;
            last_seq_ = seq;
            double* y = out[0]->data.data();
            for (std::size_t c = 0; c < n; ++c) {
                const std::uint32_t u = u32(b + kHeader + 4 * c);
                float f;
                std::memcpy(&f, &u, sizeof f);
                y[c] = f;
            }
            out[1]->data[0] = static_cast<double>(seq);
            out[2]->data[0] = static_cast<double>(lost_);
            out[3]->data[0] = static_cast<double>(rejected_);
            return;
        }
    }

private:
    static std::uint16_t u16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }
    static std::uint32_t u32(const unsigned char* p) {
        return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
               (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
    }
    static std::uint64_t u64(const unsigned char* p) {
        std::uint64_t v = 0;
        for (int k = 7; k >= 0; --k) v = (v << 8) | p[k];
        return v;
    }

    void open() {
        close();
        net_init();
        sock_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock_ == kNoSocket) throw ConfigError("source.udp_rows: cannot create a UDP socket");
        int rcvbuf = 1 << 20;
        setsockopt(sock_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof rcvbuf);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<std::uint16_t>(port_));
        inet_pton(AF_INET, bind_.c_str(), &a.sin_addr);
        if (::bind(sock_, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
            close();
            throw ConfigError("source.udp_rows: cannot listen on " + bind_ + ":" + std::to_string(port_) + " (port in use?)");
        }
    }

    void close() {
        if (sock_ != kNoSocket) close_sock(sock_);
        sock_ = kNoSocket;
    }

    bool wait_readable(double seconds) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(sock_, &set);
        timeval tv;
        tv.tv_sec = static_cast<long>(seconds);
        tv.tv_usec = static_cast<long>((seconds - static_cast<double>(tv.tv_sec)) * 1e6);
        return ::select(static_cast<int>(sock_) + 1, &set, nullptr, nullptr, &tv) > 0;
    }

    int port_ = 5181;
    std::string bind_ = "0.0.0.0";
    double rate_ = 1, timeout_ = 2, start_timeout_ = 0;
    std::vector<std::string> names_;
    sock_t sock_ = kNoSocket;
    char buf_[65536];
    bool have_last_ = false;
    std::uint64_t last_seq_ = 0, lost_ = 0, rejected_ = 0;
};

}  // namespace

void register_network(sdk::Registry& r) {
    r.add(UdpSource::info(), &sdk::create<UdpSource>);
    r.add(UdpRowsSource::info(), &sdk::create<UdpRowsSource>);
}

}  // namespace blocks
}  // namespace signallab
