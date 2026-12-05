#pragma once

// Minimal blocking TCP for the runtime's control/telemetry port (one client at a time).
// POSIX sockets on QNX, Winsock on Windows.

#include <cstddef>
#include <cstdint>
#include <string>

namespace signallab {
namespace net {

#if defined(_WIN32)
using socket_t = std::uintptr_t;
#else
using socket_t = int;
#endif
extern const socket_t kInvalid;

void startup();                                 // WSAStartup on Windows
socket_t accept_client(socket_t listener);      // kInvalid when the listener was closed
bool send_all(socket_t s, const std::string& data);
// The longest command line a client may send; a longer one is refused and skipped.
constexpr std::size_t kMaxLine = 1u << 20;
// The address to listen on: "" or "0.0.0.0" every interface, "127.0.0.1" this machine only, or one
// interface's IPv4 address. Throws on failure.
socket_t listen_tcp(int port, const std::string& bind);
// Whether text is a dotted IPv4 address (checked with the other options, before any work starts).
bool is_ipv4(const std::string& text);
// Waits until a or b (either may be kInvalid) can be read, or the timeout passes. Returns select()'s count.
int wait_readable(socket_t a, socket_t b, int timeout_ms, bool* a_ready, bool* b_ready);
// One recv() appended to buffer; the byte count, 0 on disconnect, < 0 on error.
int recv_some(socket_t s, std::string& buffer);
void close_socket(socket_t s);
// UDP: a socket connected to host:port (IPv4 address), for send_datagram(). Throws on failure.
socket_t open_udp(const std::string& host, int port);
bool send_datagram(socket_t s, const void* data, std::size_t n);
void shutdown_socket(socket_t s);               // unblocks a blocked accept/recv

}  // namespace net
}  // namespace signallab
