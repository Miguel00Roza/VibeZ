#include "common/net/SocketCompat.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstring>

#ifndef _WIN32
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#endif

namespace vibez::net {

SocketRuntime::SocketRuntime() {
#ifdef _WIN32
    WSADATA data{};
    ok_ = WSAStartup(MAKEWORD(2, 2), &data) == 0;
#else
    // A browser can disappear while the web viewer is writing a frame. Without
    // this, the next write would raise SIGPIPE and terminate the whole server.
    std::signal(SIGPIPE, SIG_IGN);
#endif
}

SocketRuntime::~SocketRuntime() {
#ifdef _WIN32
    if (ok_) WSACleanup();
#endif
}

void CloseSocket(const SocketHandle socket) noexcept {
#ifdef _WIN32
    closesocket(socket);
#else
    ::close(socket);
#endif
}

void ShutdownBoth(const SocketHandle socket) noexcept {
#ifdef _WIN32
    ::shutdown(socket, SD_BOTH);
#else
    ::shutdown(socket, SHUT_RDWR);
#endif
}

int LastSocketError() noexcept {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

bool IsWouldBlock(const int error) noexcept {
#ifdef _WIN32
    return error == WSAEWOULDBLOCK;
#else
    return error == EAGAIN || error == EWOULDBLOCK;
#endif
}

bool IsMessageTooLarge(const int error) noexcept {
#ifdef _WIN32
    return error == WSAEMSGSIZE;
#else
    return error == EMSGSIZE;
#endif
}

bool IsConnectionReset(const int error) noexcept {
#ifdef _WIN32
    return error == WSAECONNRESET || error == WSAECONNABORTED || error == WSAENOTCONN;
#else
    return error == ECONNRESET || error == ECONNABORTED || error == ENOTCONN || error == EPIPE;
#endif
}

int SendFlags() noexcept {
#ifdef _WIN32
    return 0;
#else
    return MSG_NOSIGNAL;
#endif
}

int SendBytes(const SocketHandle socket, const void* data, const std::size_t size, const int flags) noexcept {
#ifdef _WIN32
    return ::send(socket, static_cast<const char*>(data), static_cast<int>(size), flags);
#else
    const auto result = ::send(socket, data, size, flags);
    return result < 0 ? kSocketError : static_cast<int>(result);
#endif
}

int RecvBytes(const SocketHandle socket, void* data, const std::size_t size, const int flags) noexcept {
#ifdef _WIN32
    return ::recv(socket, static_cast<char*>(data), static_cast<int>(size), flags);
#else
    const auto result = ::recv(socket, data, size, flags);
    return result < 0 ? kSocketError : static_cast<int>(result);
#endif
}

int SendToBytes(const SocketHandle socket, const void* data, const std::size_t size, const int flags,
                const sockaddr* to, const SocketLength toLength) noexcept {
#ifdef _WIN32
    return ::sendto(socket, static_cast<const char*>(data), static_cast<int>(size), flags, to, toLength);
#else
    const auto result = ::sendto(socket, data, size, flags, to, toLength);
    return result < 0 ? kSocketError : static_cast<int>(result);
#endif
}

int RecvFromBytes(const SocketHandle socket, void* data, const std::size_t size, const int flags,
                  sockaddr* from, SocketLength* fromLength) noexcept {
#ifdef _WIN32
    return ::recvfrom(socket, static_cast<char*>(data), static_cast<int>(size), flags, from, fromLength);
#else
    const auto result = ::recvfrom(socket, data, size, flags, from, fromLength);
    return result < 0 ? kSocketError : static_cast<int>(result);
#endif
}

int SelectReadable(const SocketHandle socket, const int timeoutMs) noexcept {
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(socket, &readable);
    return SelectReadableSet(&readable, socket, timeoutMs);
}

int SelectReadableSet(fd_set* set, const SocketHandle highestSocket, const int timeoutMs) noexcept {
    return SelectSets(set, nullptr, highestSocket, timeoutMs);
}

int SelectSets(fd_set* readSet, fd_set* writeSet, const SocketHandle highestSocket, const int timeoutMs) noexcept {
    timeval timeout{};
    timeval* timeoutPointer = nullptr;
    if (timeoutMs >= 0) {
        timeout.tv_sec = timeoutMs / 1000;
        timeout.tv_usec = (timeoutMs % 1000) * 1000;
        timeoutPointer = &timeout;
    }
#ifdef _WIN32
    (void)highestSocket;
    return ::select(0, readSet, writeSet, nullptr, timeoutPointer);
#else
    const int highest = highestSocket == kInvalidSocket ? 0 : static_cast<int>(highestSocket) + 1;
    return ::select(highest, readSet, writeSet, nullptr, timeoutPointer);
#endif
}

bool SetRecvTimeout(const SocketHandle socket, const int milliseconds) noexcept {
#ifdef _WIN32
    const DWORD timeout = static_cast<DWORD>(milliseconds);
    return ::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,
                        reinterpret_cast<const char*>(&timeout), sizeof(timeout)) != SOCKET_ERROR;
#else
    const timeval timeout{milliseconds / 1000, (milliseconds % 1000) * 1000};
    return ::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0;
#endif
}

bool SetSendTimeout(const SocketHandle socket, const int milliseconds) noexcept {
#ifdef _WIN32
    const DWORD timeout = static_cast<DWORD>(milliseconds);
    return ::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO,
                        reinterpret_cast<const char*>(&timeout), sizeof(timeout)) != SOCKET_ERROR;
#else
    const timeval timeout{milliseconds / 1000, (milliseconds % 1000) * 1000};
    return ::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0;
#endif
}

bool SetNonBlocking(const SocketHandle socket, const bool enabled) noexcept {
#ifdef _WIN32
    u_long mode = enabled ? 1UL : 0UL;
    return ::ioctlsocket(socket, FIONBIO, &mode) != SOCKET_ERROR;
#else
    int flags = ::fcntl(socket, F_GETFL, 0);
    if (flags < 0) return false;
    flags = enabled ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
    return ::fcntl(socket, F_SETFL, flags) == 0;
#endif
}

bool SetSockOptInt(const SocketHandle socket, const int level, const int option, const int value) noexcept {
    return ::setsockopt(socket, level, option,
                        reinterpret_cast<const char*>(&value), sizeof(value)) != kSocketError;
}

bool SetReuseAddress(const SocketHandle socket) noexcept {
#ifdef _WIN32
    const BOOL reuse = TRUE;
    return ::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR,
                        reinterpret_cast<const char*>(&reuse), sizeof(reuse)) != SOCKET_ERROR;
#else
    const int reuse = 1;
    return ::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0;
#endif
}

bool ParseIPv4(const std::string& text, in_addr& address) noexcept {
#ifdef _WIN32
    return ::InetPtonA(AF_INET, text.c_str(), &address) == 1;
#else
    return ::inet_pton(AF_INET, text.c_str(), &address) == 1;
#endif
}

SocketLength AddressLength(const sockaddr_storage& address) noexcept {
    if (address.ss_family == AF_INET6) return static_cast<SocketLength>(sizeof(sockaddr_in6));
    if (address.ss_family == AF_INET) return static_cast<SocketLength>(sizeof(sockaddr_in));
    return static_cast<SocketLength>(sizeof(sockaddr_storage));
}

void SetAddressPort(sockaddr_storage& address, const std::uint16_t port) noexcept {
    if (address.ss_family == AF_INET6) {
        reinterpret_cast<sockaddr_in6&>(address).sin6_port = htons(port);
    } else if (address.ss_family == AF_INET) {
        reinterpret_cast<sockaddr_in&>(address).sin_port = htons(port);
    }
}

bool SameHost(const sockaddr_storage& a, const sockaddr_storage& b) noexcept {
    const auto hostV4 = [](const sockaddr_storage& source, in_addr& out) -> bool {
        if (source.ss_family == AF_INET) {
            out = reinterpret_cast<const sockaddr_in&>(source).sin_addr;
            return true;
        }
        if (source.ss_family == AF_INET6) {
            const auto& address = reinterpret_cast<const sockaddr_in6&>(source);
            if (IN6_IS_ADDR_V4MAPPED(&address.sin6_addr)) {
                std::memcpy(&out, address.sin6_addr.s6_addr + 12, sizeof(out));
                return true;
            }
        }
        return false;
    };

    in_addr aV4{};
    in_addr bV4{};
    if (hostV4(a, aV4) && hostV4(b, bV4)) return aV4.s_addr == bV4.s_addr;
    if (a.ss_family == AF_INET6 && b.ss_family == AF_INET6) {
        const auto& a6 = reinterpret_cast<const sockaddr_in6&>(a);
        const auto& b6 = reinterpret_cast<const sockaddr_in6&>(b);
        return std::memcmp(&a6.sin6_addr, &b6.sin6_addr, sizeof(a6.sin6_addr)) == 0;
    }
    return false;
}

std::vector<std::string> LocalIpv4Addresses() {
    std::vector<std::string> addresses;

#ifdef _WIN32
    ULONG bufferSize{};
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, nullptr, &bufferSize) != ERROR_BUFFER_OVERFLOW) {
        return addresses;
    }

    std::vector<unsigned char> buffer(bufferSize);
    auto* adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, adapters, &bufferSize) != NO_ERROR) {
        return addresses;
    }

    for (auto* adapter = adapters; adapter != nullptr; adapter = adapter->Next) {
        for (auto* unicast = adapter->FirstUnicastAddress; unicast != nullptr; unicast = unicast->Next) {
            const auto* address = reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
            if (address == nullptr || address->sin_family != AF_INET ||
                address->sin_addr.s_addr == htonl(INADDR_ANY) ||
                address->sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
                continue;
            }
            char text[INET_ADDRSTRLEN]{};
            if (InetNtopA(AF_INET, &address->sin_addr, text, static_cast<DWORD>(sizeof(text))) != nullptr) {
                addresses.emplace_back(text);
            }
        }
    }
#else
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) return addresses;

    for (auto* entry = list; entry != nullptr; entry = entry->ifa_next) {
        if (entry->ifa_addr == nullptr || entry->ifa_addr->sa_family != AF_INET) continue;
        if ((entry->ifa_flags & IFF_UP) == 0 || (entry->ifa_flags & IFF_LOOPBACK) != 0) continue;

        const auto* address = reinterpret_cast<const sockaddr_in*>(entry->ifa_addr);
        if (address->sin_addr.s_addr == htonl(INADDR_ANY) ||
            address->sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
            continue;
        }

        char text[INET_ADDRSTRLEN]{};
        if (::inet_ntop(AF_INET, &address->sin_addr, text, sizeof(text)) != nullptr) {
            addresses.emplace_back(text);
        }
    }
    ::freeifaddrs(list);
#endif

    std::sort(addresses.begin(), addresses.end());
    addresses.erase(std::unique(addresses.begin(), addresses.end()), addresses.end());
    return addresses;
}

std::string DetectPublicIpv4(const int timeoutMs) noexcept {
    // Best-effort only: used for a friendly startup log. No TLS dependency.
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* result = nullptr;
    if (::getaddrinfo("api.ipify.org", "80", &hints, &result) != 0 || result == nullptr) {
        return {};
    }

    std::string ip;
    for (auto* entry = result; entry != nullptr && ip.empty(); entry = entry->ai_next) {
        const auto socket = ::socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
        if (socket == kInvalidSocket) continue;

        SetRecvTimeout(socket, timeoutMs);
        SetSendTimeout(socket, timeoutMs);

        bool connected = ::connect(socket, entry->ai_addr, static_cast<SocketLength>(entry->ai_addrlen)) == 0;
#ifdef _WIN32
        if (!connected && LastSocketError() == WSAEWOULDBLOCK) connected = false;
#endif
        if (!connected) {
            CloseSocket(socket);
            continue;
        }

        static constexpr char request[] =
            "GET / HTTP/1.0\r\nHost: api.ipify.org\r\nUser-Agent: VibeZServer\r\nAccept: text/plain\r\n\r\n";
        const auto sent = SendBytes(socket, request, sizeof(request) - 1, SendFlags());
        if (sent <= 0) {
            CloseSocket(socket);
            continue;
        }

        std::string response;
        char buffer[512];
        for (int reads = 0; reads < 8; ++reads) {
            const int received = RecvBytes(socket, buffer, sizeof(buffer), 0);
            if (received <= 0) break;
            response.append(buffer, static_cast<std::size_t>(received));
            if (response.size() > 4096) break;
        }
        CloseSocket(socket);

        const auto headerEnd = response.find("\r\n\r\n");
        if (headerEnd == std::string::npos) continue;
        std::string body = response.substr(headerEnd + 4);
        // Trim whitespace/newlines.
        while (!body.empty() && (body.back() == '\r' || body.back() == '\n' || body.back() == ' ' || body.back() == '\t')) {
            body.pop_back();
        }
        std::size_t begin = 0;
        while (begin < body.size() && (body[begin] == '\r' || body[begin] == '\n' || body[begin] == ' ' || body[begin] == '\t')) {
            ++begin;
        }
        body = body.substr(begin);
        // Validate a plain IPv4 string to avoid logging garbage.
        in_addr parsed{};
        if (!body.empty() && ParseIPv4(body, parsed)) {
            ip = body;
        }
    }

    ::freeaddrinfo(result);
    return ip;
}

} // namespace vibez::net
