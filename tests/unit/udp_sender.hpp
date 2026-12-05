#pragma once

// A UDP sender for the source.udp tests (loopback only).

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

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
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace signallab_test {

// The tests listen on fixed ports 31871-31880: below the dynamic port ranges of Windows
// (49152-65535, where Windows may reserve whole blocks at any time) and Linux (32768-60999).
// Ports in 518xx failed when Windows had reserved 51850-51949.
class UdpSender {
public:
    explicit UdpSender(int port) {
#if defined(_WIN32)
        WSADATA d;
        WSAStartup(MAKEWORD(2, 2), &d);
#endif
        s_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<std::uint16_t>(port));
        inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        if (::connect(s_, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) throw std::runtime_error("connect");
    }
    ~UdpSender() {
#if defined(_WIN32)
        closesocket(s_);
#else
        ::close(s_);
#endif
    }
    UdpSender(const UdpSender&) = delete;
    UdpSender& operator=(const UdpSender&) = delete;

    bool send(const void* data, std::size_t n) { return ::send(s_, static_cast<const char*>(data), static_cast<int>(n), 0) == static_cast<int>(n); }
    bool send(const std::string& text) { return send(text.data(), text.size()); }

private:
#if defined(_WIN32)
    SOCKET s_;
#else
    int s_;
#endif
};

}  // namespace signallab_test
