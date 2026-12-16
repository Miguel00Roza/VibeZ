#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace vibez::net {

#ifdef _WIN32
using SocketHandle = SOCKET;
using SocketLength = int;
inline constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
inline constexpr int kSocketError = SOCKET_ERROR;
#else
using SocketHandle = int;
using SocketLength = socklen_t;
inline constexpr SocketHandle kInvalidSocket = -1;
inline constexpr int kSocketError = -1;
#endif

// Initializes the socket layer. On Windows this wraps WSAStartup/WSACleanup;
// on POSIX it only ignores SIGPIPE so a closed TCP peer cannot kill the
// process while the server is writing to it.
class SocketRuntime {
public:
    SocketRuntime();
    ~SocketRuntime();
    SocketRuntime(const SocketRuntime&) = delete;
    SocketRuntime& operator=(const SocketRuntime&) = delete;

    [[nodiscard]] bool Ok() const noexcept { return ok_; }

private:
    bool ok_{true};
};

void CloseSocket(SocketHandle socket) noexcept;
void ShutdownBoth(SocketHandle socket) noexcept;

[[nodiscard]] int LastSocketError() noexcept;
[[nodiscard]] bool IsWouldBlock(int error) noexcept;
[[nodiscard]] bool IsMessageTooLarge(int error) noexcept;
[[nodiscard]] bool IsConnectionReset(int error) noexcept;
[[nodiscard]] int SendFlags() noexcept;

// Thin wrappers that normalize the Windows (int length, char*) and POSIX
// (size_t length, void*) socket signatures. They return the byte count or
// kSocketError, the same convention as the native calls.
int SendBytes(SocketHandle socket, const void* data, std::size_t size, int flags = 0) noexcept;
int RecvBytes(SocketHandle socket, void* data, std::size_t size, int flags = 0) noexcept;
int SendToBytes(SocketHandle socket, const void* data, std::size_t size, int flags,
                const sockaddr* to, SocketLength toLength) noexcept;
int RecvFromBytes(SocketHandle socket, void* data, std::size_t size, int flags,
                  sockaddr* from, SocketLength* fromLength) noexcept;

// Waits up to timeoutMs for a single socket to become readable. A negative
// timeout waits forever. Returns what select() returns (0 on timeout).
int SelectReadable(SocketHandle socket, int timeoutMs) noexcept;

// select() needs the highest descriptor plus one on POSIX. Windows ignores it,
// but passing the real maximum keeps both implementations consistent.
int SelectReadableSet(fd_set* set, SocketHandle highestSocket, int timeoutMs) noexcept;

// Same as SelectReadableSet but also watches a writable set. Either set may be
// null. Used by the server to resume queued non-blocking writes promptly.
int SelectSets(fd_set* readSet, fd_set* writeSet, SocketHandle highestSocket, int timeoutMs) noexcept;

bool SetRecvTimeout(SocketHandle socket, int milliseconds) noexcept;
bool SetSendTimeout(SocketHandle socket, int milliseconds) noexcept;
// Switches a socket between blocking and non-blocking mode. The server accepts
// peers non-blocking so one slow client can never stall the relay loop.
bool SetNonBlocking(SocketHandle socket, bool enabled = true) noexcept;
bool SetSockOptInt(SocketHandle socket, int level, int option, int value) noexcept;
bool SetReuseAddress(SocketHandle socket) noexcept;

[[nodiscard]] bool ParseIPv4(const std::string& text, in_addr& address) noexcept;

// Dual-stack helpers. A socket bound to [::] with IPV6_V6ONLY disabled accepts
// IPv4 peers as v4-mapped IPv6 addresses, so server code stores every peer as a
// sockaddr_storage and compares hosts through these helpers instead of assuming
// AF_INET.
[[nodiscard]] SocketLength AddressLength(const sockaddr_storage& address) noexcept;
void SetAddressPort(sockaddr_storage& address, std::uint16_t port) noexcept;
// True when both addresses refer to the same host, normalising v4-mapped IPv6.
[[nodiscard]] bool SameHost(const sockaddr_storage& a, const sockaddr_storage& b) noexcept;

// Non-loopback, non-any IPv4 addresses of the machine, sorted and unique.
[[nodiscard]] std::vector<std::string> LocalIpv4Addresses();

// Best-effort public IPv4 detection (used only for startup logs). Returns an
// empty string when the address cannot be determined within timeoutMs.
[[nodiscard]] std::string DetectPublicIpv4(int timeoutMs = 1500) noexcept;

} // namespace vibez::net
