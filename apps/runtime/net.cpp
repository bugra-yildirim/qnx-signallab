#include "net.hpp"

#include <cerrno>
#include <stdexcept>
#include <string>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace signallab {
namespace net {

#if defined(_WIN32)
const socket_t kInvalid = static_cast<socket_t>(INVALID_SOCKET);
#else
const socket_t kInvalid = -1;
#endif

void startup() {
#if defined(_WIN32)
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
#endif
}

socket_t listen_tcp(int port, const std::string& bind) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<unsigned short>(port));
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (!bind.empty() && inet_pton(AF_INET, bind.c_str(), &a.sin_addr) != 1) {
        throw std::invalid_argument("--bind: '" + bind + "' is not an IPv4 address");
    }
    const auto s = static_cast<socket_t>(::socket(AF_INET, SOCK_STREAM, 0));
    if (s == kInvalid) throw std::runtime_error("socket() failed");
    int yes = 1;
    ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof yes);
    if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(s, 4) != 0) {
        close_socket(s);
        throw std::runtime_error("cannot listen on TCP port " + std::to_string(port) + (bind.empty() ? "" : " at " + bind));
    }
    return s;
}

bool is_ipv4(const std::string& text) {
    in_addr a{};
    return inet_pton(AF_INET, text.c_str(), &a) == 1;
}

int wait_readable(socket_t a, socket_t b, int timeout_ms, bool* a_ready, bool* b_ready) {
    fd_set rd;
    FD_ZERO(&rd);
    socket_t top = 0;
    if (a != kInvalid) {
        FD_SET(a, &rd);
        top = a;
    }
    if (b != kInvalid) {
        FD_SET(b, &rd);
        if (b > top) top = b;
    }
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    int n = ::select(static_cast<int>(top + 1), &rd, nullptr, nullptr, &tv);
#if !defined(_WIN32)
    if (n < 0 && errno == EINTR) n = 0;  // a signal is not an error: the caller just looks again
#endif
    *a_ready = n > 0 && a != kInvalid && FD_ISSET(a, &rd);
    *b_ready = n > 0 && b != kInvalid && FD_ISSET(b, &rd);
    return n;
}

int recv_some(socket_t s, std::string& buffer) {
    char chunk[4096];
#if defined(_WIN32)
    const int k = ::recv(s, chunk, sizeof chunk, 0);
#else
    const auto k = static_cast<int>(::recv(s, chunk, sizeof chunk, 0));
#endif
    if (k > 0) buffer.append(chunk, static_cast<std::size_t>(k));
    return k;
}

socket_t open_udp(const std::string& host, int port) {
    const auto s = static_cast<socket_t>(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (s == kInvalid) throw std::runtime_error("socket() failed");
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<unsigned short>(port));
    if (inet_pton(AF_INET, host.c_str(), &a.sin_addr) != 1) {
        close_socket(s);
        throw std::invalid_argument("'" + host + "' is not an IPv4 address");
    }
    if (::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        close_socket(s);
        throw std::runtime_error("cannot reach " + host + ":" + std::to_string(port));
    }
    return s;
}

bool send_datagram(socket_t s, const void* data, std::size_t n) {
    return ::send(s, static_cast<const char*>(data), static_cast<int>(n), 0) == static_cast<int>(n);
}

socket_t accept_client(socket_t listener) {
    const auto c = static_cast<socket_t>(::accept(listener, nullptr, nullptr));
    if (c == kInvalid) return kInvalid;
    int yes = 1;
    ::setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
    return c;
}

bool send_all(socket_t s, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
#if defined(_WIN32)
        const int k = ::send(s, data.data() + sent, static_cast<int>(data.size() - sent), 0);
#else
        const auto k = ::send(s, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
#endif
        if (k <= 0) return false;
        sent += static_cast<std::size_t>(k);
    }
    return true;
}

void close_socket(socket_t s) {
    if (s == kInvalid) return;
#if defined(_WIN32)
    ::closesocket(s);
#else
    ::close(s);
#endif
}

void shutdown_socket(socket_t s) {
    if (s == kInvalid) return;
#if defined(_WIN32)
    ::shutdown(s, SD_BOTH);
#else
    ::shutdown(s, SHUT_RDWR);
#endif
}

}  // namespace net
}  // namespace signallab
