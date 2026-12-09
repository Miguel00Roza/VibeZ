#include "common/net/SocketCompat.hpp"
#include "common/protocol/Protocol.hpp"
#include "server/include/vibez/server/Server.hpp"

#include <array>
#include <chrono>
#include <functional>
#include <iostream>
#include <thread>
#include <vector>

namespace {
using namespace vibez::protocol;
namespace net = vibez::net;

struct Client { net::SocketHandle tcp{net::kInvalidSocket}; net::SocketHandle udp{net::kInvalidSocket}; std::vector<std::uint8_t> stream; std::uint32_t id{}; };

void Close(Client& client) { if (client.tcp != net::kInvalidSocket) net::CloseSocket(client.tcp); if (client.udp != net::kInvalidSocket) net::CloseSocket(client.udp); }
bool SendControl(const net::SocketHandle socket, const ControlMessage& message) { const auto bytes = EncodeControl(message); return !bytes.empty() && net::SendBytes(socket, bytes.data(), bytes.size()) == static_cast<int>(bytes.size()); }
std::uint16_t BoundPort(const net::SocketHandle socket) { sockaddr_in address{}; net::SocketLength size = sizeof(address); return ::getsockname(socket, reinterpret_cast<sockaddr*>(&address), &size) == 0 ? ntohs(address.sin_port) : 0; }

std::uint16_t FindFreePort() {
    const auto socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (socket == net::kInvalidSocket) return 0;
    sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == net::kSocketError) { net::CloseSocket(socket); return 0; }
    const auto port = BoundPort(socket); net::CloseSocket(socket); return port;
}

bool Connect(Client& client, const std::uint16_t port, const std::string& name,
             const std::uint32_t capabilities = 0) {
    client.tcp = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); client.udp = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (client.tcp == net::kInvalidSocket || client.udp == net::kInvalidSocket) { Close(client); return false; }
    sockaddr_in local{}; local.sin_family = AF_INET; local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(client.udp, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == net::kSocketError) { Close(client); return false; }
    sockaddr_in server{}; server.sin_family = AF_INET; server.sin_addr.s_addr = htonl(INADDR_LOOPBACK); server.sin_port = htons(port);
    if (::connect(client.tcp, reinterpret_cast<sockaddr*>(&server), sizeof(server)) == net::kSocketError) { Close(client); return false; }
    Writer hello; if (!hello.String(name, 32)) { Close(client); return false; } hello.U16(BoundPort(client.udp)); hello.String("", 128);
    hello.U32(capabilities);
    if (!SendControl(client.tcp, {ControlType::Hello, 1, hello.Data()})) { Close(client); return false; }
    return true;
}

bool IsViewerHint(const ControlMessage& message, const bool expected) {
    if (message.type != ControlType::ViewerHint) return false;
    Reader reader(message.payload);
    std::uint8_t need{};
    return reader.U8(need) && reader.Remaining() == 0 && (need != 0) == expected;
}

bool ReceiveUntil(Client& client, const std::function<bool(const ControlMessage&)>& predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
        while (const auto message = TryReadControl(client.stream)) if (predicate(*message)) return true;
        fd_set readable; FD_ZERO(&readable); FD_SET(client.tcp, &readable);
        if (net::SelectReadableSet(&readable, client.tcp, 100) <= 0) continue;
        std::array<std::uint8_t, 4096> bytes{}; const int count = net::RecvBytes(client.tcp, bytes.data(), bytes.size());
        if (count <= 0) return false;
        client.stream.insert(client.stream.end(), bytes.begin(), bytes.begin() + count);
    }
    return false;
}

bool IsChannelSnapshotWith(const ControlMessage& message, const std::string& sought) {
    if (message.type != ControlType::ChannelSnapshot) return false;
    Reader reader(message.payload); std::uint32_t count{}; if (!reader.U32(count)) return false;
    for (std::uint32_t i = 0; i < count; ++i) { std::uint32_t id{}; std::string name; if (!reader.U32(id) || !reader.String(name, 64)) return false; if (name == sought) return true; }
    return false;
}

bool IsPresenceInChannel(const ControlMessage& message, const std::uint32_t userId, const std::uint32_t channelId) {
    if (message.type != ControlType::PresenceSnapshot) return false;
    Reader reader(message.payload); std::uint32_t count{}; if (!reader.U32(count)) return false;
    for (std::uint32_t i = 0; i < count; ++i) { std::uint32_t id{}, channel{}; std::uint8_t muted{}, sharing{}; std::uint16_t width{}, height{}; std::string name; if (!reader.U32(id) || !reader.U32(channel) || !reader.U8(muted) || !reader.U8(sharing) || !reader.U16(width) || !reader.U16(height) || !reader.String(name, 32)) return false; if (id == userId && channel == channelId) return true; }
    return false;
}
}

int main() {
    net::SocketRuntime runtime; if (!runtime.Ok()) return 1;
    const auto port = FindFreePort(); if (port == 0) return 1;
    vibez::server::Server server(port); std::thread serverThread([&] { const bool completed = server.Run(); (void)completed; });
    Client alice, bob;
    bool passed = false;
    const auto connectDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < connectDeadline) {
        if (Connect(alice, port, "Alice", kCapabilityH264 | kCapabilityCompanionHint)) { passed = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    passed = passed && Connect(bob, port, "Bob");
    if (passed) passed = ReceiveUntil(alice, [&](const ControlMessage& m) { if (m.type != ControlType::HelloAccepted) return false; Reader r(m.payload); std::uint32_t channel{}; return r.U32(alice.id) && r.U32(channel) && alice.id != 0; });
    if (passed) passed = ReceiveUntil(bob, [&](const ControlMessage& m) { if (m.type != ControlType::HelloAccepted) return false; Reader r(m.payload); std::uint32_t channel{}; return r.U32(bob.id) && r.U32(channel) && bob.id != 0; });
    if (passed) { Writer payload; passed = payload.String("Friends", 64) && SendControl(alice.tcp, {ControlType::CreateChannel, 2, payload.Data()}); }
    if (passed) passed = ReceiveUntil(alice, [](const ControlMessage& m) { return IsChannelSnapshotWith(m, "Friends"); });
    if (passed) { Writer payload; payload.U32(2); passed = SendControl(alice.tcp, {ControlType::JoinChannel, 3, payload.Data()}) && SendControl(bob.tcp, {ControlType::JoinChannel, 4, payload.Data()}); }
    if (passed) passed = ReceiveUntil(alice, [&](const ControlMessage& m) { return IsPresenceInChannel(m, bob.id, 2); });
    if (passed) {
        const auto header = EncodeMediaHeader({MediaType::Audio, alice.id, 1, 99, 3}); std::vector<std::uint8_t> media = header; media.insert(media.end(), {1, 2, 3});
        sockaddr_in serverAddress{}; serverAddress.sin_family = AF_INET; serverAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK); serverAddress.sin_port = htons(port);
        passed = net::SendToBytes(alice.udp, media.data(), media.size(), 0, reinterpret_cast<sockaddr*>(&serverAddress),
                                  static_cast<net::SocketLength>(sizeof(serverAddress))) == static_cast<int>(media.size());
        fd_set readable; FD_ZERO(&readable); FD_SET(bob.udp, &readable);
        if (passed && net::SelectReadableSet(&readable, bob.udp, 3000) > 0) { std::array<std::uint8_t, 128> received{}; const int count = net::RecvBytes(bob.udp, received.data(), received.size()); const auto decoded = count > 0 ? DecodeMediaHeader(std::span<const std::uint8_t>(received.data(), static_cast<std::size_t>(count))) : std::nullopt; passed = decoded && decoded->sessionId == alice.id && decoded->payloadSize == 3; } else passed = false;
    }
    // The server only asks a sharer for the JPEG companion while someone
    // consumes it. Bob is a non-H.264 peer, so Alice (H.264 + hint capability)
    // must be told to send it; once Bob leaves the hint turns back off.
    if (passed) {
        Writer sharing;
        sharing.U8(1);
        sharing.U16(640);
        sharing.U16(480);
        passed = SendControl(alice.tcp, {ControlType::SetSharing, 5, sharing.Data()});
    }
    if (passed) passed = ReceiveUntil(alice, [](const ControlMessage& m) { return IsViewerHint(m, true); });
    if (passed) passed = SendControl(bob.tcp, {ControlType::LeaveChannel, 6, {}});
    if (passed) passed = ReceiveUntil(alice, [](const ControlMessage& m) { return IsViewerHint(m, false); });

    Close(alice); Close(bob); server.RequestStop(); serverThread.join();
    if (!passed) { std::cerr << "Server integration test failed\n"; return 1; }
    std::cout << "Server integration test passed\n";
}
