#include "server/include/vibez/server/Server.hpp"
#include "common/net/SocketCompat.hpp"
#include "common/protocol/Protocol.hpp"
#include "server/src/ScreenStream.hpp"
#include "server/src/SystemAudio.hpp"
#include "server/src/WebServer.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibez::server {
namespace {
using vibez::protocol::ControlMessage;
using vibez::protocol::ControlType;

constexpr std::uint32_t kLobbyChannel = 1;
constexpr std::size_t kMaxChannels = 32;
constexpr int kUdpSocketBufferBytes = 4 * 1024 * 1024;
constexpr std::size_t kMaxDatagramsPerDrain = 512;

struct Channel { std::uint32_t id; std::string name; };
struct Session {
    net::SocketHandle socket{net::kInvalidSocket};
    sockaddr_in tcpAddress{};
    sockaddr_in udpAddress{};
    std::uint32_t id{};
    std::uint32_t channel{};
    std::string name;
    bool muted{};
    bool sharing{};
    std::uint16_t shareWidth{};
    std::uint16_t shareHeight{};
    bool authenticated{};
    std::vector<std::uint8_t> received;
};

bool SendAll(const net::SocketHandle socket, const std::vector<std::uint8_t>& bytes) {
    std::size_t sent{};
    while (sent < bytes.size()) {
        const auto result = net::SendBytes(socket, bytes.data() + sent, bytes.size() - sent, net::SendFlags());
        if (result <= 0) return false;
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

std::vector<std::uint8_t> ErrorPayload(const std::string& text) {
    protocol::Writer writer;
    writer.String(text, 200);
    return writer.Data();
}
} // namespace

struct Server::Impl {
    net::SocketHandle tcpListener{net::kInvalidSocket};
    net::SocketHandle udpSocket{net::kInvalidSocket};
    std::unordered_map<net::SocketHandle, Session> sessions;
    std::vector<Channel> channels{{kLobbyChannel, "Lobby"}};
    std::uint32_t nextSessionId{1};
    std::uint32_t nextChannelId{2};
    std::shared_ptr<ScreenStreamHub> hub{std::make_shared<ScreenStreamHub>()};
    std::shared_ptr<SystemAudioHub> audioHub{std::make_shared<SystemAudioHub>()};
    std::unique_ptr<WebServer> web;

    void CloseSession(const net::SocketHandle socket) {
        const auto it = sessions.find(socket);
        if (it == sessions.end()) return;
        std::cerr << "Client disconnected: " << (it->second.name.empty() ? "pending" : it->second.name) << "\n";
        net::CloseSocket(socket);
        sessions.erase(it);
    }

    void Send(const Session& session, const ControlType type, const std::uint32_t requestId, const std::vector<std::uint8_t>& payload) {
        const auto packet = protocol::EncodeControl({type, requestId, payload});
        if (!packet.empty()) SendAll(session.socket, packet);
    }

    void SendError(const Session& session, const std::uint32_t requestId, const std::string& text) {
        Send(session, ControlType::Error, requestId, ErrorPayload(text));
    }

    void Broadcast(const ControlType type, const std::vector<std::uint8_t>& payload) {
        for (const auto& [socket, session] : sessions) {
            if (session.authenticated) Send(session, type, 0, payload);
        }
    }

    void BroadcastChannels() {
        protocol::Writer writer;
        writer.U32(static_cast<std::uint32_t>(channels.size()));
        for (const auto& channel : channels) { writer.U32(channel.id); writer.String(channel.name, 64); }
        Broadcast(ControlType::ChannelSnapshot, writer.Data());
    }

    void BroadcastPresence() {
        protocol::Writer writer;
        const auto count = std::count_if(sessions.begin(), sessions.end(), [](const auto& pair) { return pair.second.authenticated; });
        writer.U32(static_cast<std::uint32_t>(count));
        for (const auto& [socket, session] : sessions) {
            if (!session.authenticated) continue;
            writer.U32(session.id);
            writer.U32(session.channel);
            writer.U8(session.muted ? 1 : 0);
            writer.U8(session.sharing ? 1 : 0);
            writer.U16(session.shareWidth);
            writer.U16(session.shareHeight);
            writer.String(session.name, 32);
        }
        Broadcast(ControlType::PresenceSnapshot, writer.Data());
        SyncStreamSessions();
    }

    [[nodiscard]] std::string ChannelName(const std::uint32_t id) const {
        const auto it = std::find_if(channels.begin(), channels.end(), [id](const Channel& channel) { return channel.id == id; });
        return it == channels.end() ? "Canal " + std::to_string(id) : it->name;
    }

    // Mirrors the participant list into the frame hub so the web viewer knows
    // who is sharing, their display name and channel, and forgets everyone who
    // left or stopped sharing.
    void SyncStreamSessions() {
        std::vector<SessionInfo> list;
        list.reserve(sessions.size());
        for (const auto& [socket, session] : sessions) {
            if (!session.authenticated) continue;
            list.push_back({session.id, session.name, session.channel, ChannelName(session.channel),
                            session.sharing, session.shareWidth, session.shareHeight});
        }
        hub->SyncSessions(list);
        audioHub->SyncSessions(list);
    }

    void BroadcastChannel(const std::uint32_t channelId, const ControlType type,
                          const std::vector<std::uint8_t>& payload) {
        for (const auto& [socket, session] : sessions) {
            if (session.authenticated && session.channel == channelId) Send(session, type, 0, payload);
        }
    }

    bool ChannelExists(const std::uint32_t id) const {
        return std::any_of(channels.begin(), channels.end(), [id](const Channel& channel) { return channel.id == id; });
    }

    void HandleHello(Session& session, const ControlMessage& message) {
        protocol::Reader reader(message.payload); std::string name; std::uint16_t udpPort{}; std::string token;
        if (!reader.String(name, 32) || name.empty() || !reader.U16(udpPort) || udpPort == 0 || !reader.String(token, 128) || reader.Remaining() != 0) {
            SendError(session, message.requestId, "Invalid hello payload"); return;
        }
        session.name = std::move(name); session.id = nextSessionId++; session.channel = kLobbyChannel; session.authenticated = true;
        session.udpAddress = session.tcpAddress; session.udpAddress.sin_port = htons(udpPort);
        protocol::Writer accepted; accepted.U32(session.id); accepted.U32(kLobbyChannel);
        Send(session, ControlType::HelloAccepted, message.requestId, accepted.Data());
        std::cerr << "Client connected: " << session.name << " (#" << session.id << ")\n";
        BroadcastChannels(); BroadcastPresence();
    }

    void HandleAuthenticated(Session& session, const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        switch (message.type) {
        case ControlType::CreateChannel: {
            std::string name;
            if (!reader.String(name, 64) || name.empty() || reader.Remaining() != 0) { SendError(session, message.requestId, "Invalid channel name"); return; }
            if (channels.size() >= kMaxChannels) { SendError(session, message.requestId, "Channel limit reached"); return; }
            channels.push_back({nextChannelId++, std::move(name)}); BroadcastChannels(); break;
        }
        case ControlType::RemoveChannel: {
            std::uint32_t id{};
            if (!reader.U32(id) || reader.Remaining() != 0 || id == kLobbyChannel) { SendError(session, message.requestId, "Invalid channel"); return; }
            const auto it = std::find_if(channels.begin(), channels.end(), [id](const Channel& c) { return c.id == id; });
            if (it == channels.end()) { SendError(session, message.requestId, "Channel not found"); return; }
            channels.erase(it);
            for (auto& [socket, user] : sessions) if (user.channel == id) { user.channel = kLobbyChannel; user.sharing = false; }
            BroadcastChannels(); BroadcastPresence(); break;
        }
        case ControlType::JoinChannel: {
            std::uint32_t id{};
            if (!reader.U32(id) || reader.Remaining() != 0 || !ChannelExists(id)) { SendError(session, message.requestId, "Channel not found"); return; }
            if (session.channel != id) session.sharing = false;
            session.channel = id; BroadcastPresence(); break;
        }
        case ControlType::LeaveChannel:
            if (reader.Remaining() != 0) { SendError(session, message.requestId, "Invalid leave payload"); return; }
            session.channel = kLobbyChannel; session.sharing = false; BroadcastPresence(); break;
        case ControlType::SetMuted: {
            std::uint8_t muted{};
            if (!reader.U8(muted) || muted > 1 || reader.Remaining() != 0) { SendError(session, message.requestId, "Invalid mute payload"); return; }
            session.muted = muted != 0; BroadcastPresence(); break;
        }
        case ControlType::SetSharing: {
            std::uint8_t sharing{}; std::uint16_t width{}, height{};
            if (!reader.U8(sharing) || sharing > 1 || !reader.U16(width) || !reader.U16(height) || reader.Remaining() != 0) {
                SendError(session, message.requestId, "Invalid sharing payload"); return;
            }
            if (sharing && (width == 0 || height == 0)) { SendError(session, message.requestId, "Invalid sharing size"); return; }
            session.sharing = sharing != 0;
            session.shareWidth = session.sharing ? width : 0;
            session.shareHeight = session.sharing ? height : 0;
            BroadcastPresence(); break;
        }
        case ControlType::RequestKeyframe: {
            std::uint32_t targetId{};
            if (!reader.U32(targetId) || reader.Remaining() != 0) { SendError(session, message.requestId, "Invalid keyframe request"); return; }
            const auto target = std::find_if(sessions.begin(), sessions.end(), [&](const auto& pair) {
                return pair.second.authenticated && pair.second.id == targetId && pair.second.channel == session.channel;
            });
            if (target == sessions.end() || !target->second.sharing) { SendError(session, message.requestId, "Sharing session not found"); return; }
            protocol::Writer payload; payload.U32(session.id);
            Send(target->second, ControlType::RequestKeyframe, message.requestId, payload.Data());
            break;
        }
        case ControlType::ChatMessage: {
            std::string text;
            if (!reader.String(text, 1000) || text.empty() || reader.Remaining() != 0) {
                SendError(session, message.requestId, "Invalid chat message");
                return;
            }
            protocol::Writer payload;
            payload.U32(session.id);
            payload.String(session.name, 32);
            payload.String(text, 1000);
            BroadcastChannel(session.channel, ControlType::ChatMessage, payload.Data());
            break;
        }
        case ControlType::Typing: {
            // Fire-and-forget and deliberately silent: a typing tick is not
            // worth an error round-trip, and an old client simply ignores it.
            if (reader.Remaining() != 0 || session.channel == 0) return;
            protocol::Writer payload;
            payload.U32(session.id);
            payload.String(session.name, 32);
            BroadcastChannel(session.channel, ControlType::Typing, payload.Data());
            break;
        }
        default: SendError(session, message.requestId, "Message not permitted"); break;
        }
    }

    void HandleMessage(Session& session, const ControlMessage& message) {
        if (!session.authenticated) {
            if (message.type == ControlType::Hello) HandleHello(session, message);
            else SendError(session, message.requestId, "Send Hello first");
            return;
        }
        HandleAuthenticated(session, message);
    }

    void RelayToChannel(const std::uint8_t* data, const std::size_t size, const std::uint32_t channelId,
                        const std::uint32_t sourceId) {
        for (const auto& [socket, recipient] : sessions) {
            if (!recipient.authenticated || recipient.id == sourceId || recipient.channel != channelId) continue;
            net::SendToBytes(udpSocket, data, size, 0,
                             reinterpret_cast<const sockaddr*>(&recipient.udpAddress),
                             static_cast<net::SocketLength>(sizeof(recipient.udpAddress)));
        }
    }

    void RelayMedia() {
        std::array<std::uint8_t, protocol::kMaxMediaDatagram> buffer{};
        struct PendingVideo {
            std::vector<std::uint8_t> packet;
            std::uint32_t channel{};
            std::uint32_t source{};
        };
        std::vector<PendingVideo> videos;

        for (std::size_t processed = 0; processed < kMaxDatagramsPerDrain; ++processed) {
            if (net::SelectReadable(udpSocket, 0) <= 0) break;

            sockaddr_in sender{};
            net::SocketLength senderSize = sizeof(sender);
            const int received = net::RecvFromBytes(udpSocket, buffer.data(), buffer.size(), 0,
                                                    reinterpret_cast<sockaddr*>(&sender), &senderSize);
            if (received == net::kSocketError) {
                // Winsock discards a datagram that does not fit the buffer.
                // Keep draining instead of stalling the whole relay loop.
                if (net::IsMessageTooLarge(net::LastSocketError())) continue;
                break;
            }
            if (received == 0) break;
            const auto packet = std::span<const std::uint8_t>(buffer.data(), static_cast<std::size_t>(received));
            const auto header = protocol::DecodeMediaHeader(packet);
            if (!header) continue;
            const auto source = std::find_if(sessions.begin(), sessions.end(), [&](const auto& pair) {
                return pair.second.authenticated && pair.second.id == header->sessionId;
            });
            if (source == sessions.end()) continue;
            // The UDP sender must come from the same host as the TCP session.
            // NAT changes the port but not the public address, so this keeps
            // relayed media authenticated without trusting the advertised port.
            if (sender.sin_addr.s_addr != source->second.tcpAddress.sin_addr.s_addr) continue;

            // Always learn the real UDP endpoint (including NAT-mapped ports)
            // so relayed media goes back to where the packet actually came from.
            source->second.udpAddress = sender;

            if (header->type == protocol::MediaType::Keepalive) continue;
            if (header->type == protocol::MediaType::Video) {
                if (!source->second.sharing) continue;
                // Feed the browser viewer before relaying: the frames are
                // already here and the hub only keeps the latest one.
                if (web) hub->PushFragment(*header, packet.subspan(protocol::kMediaHeaderSize));
                if (videos.size() < kMaxDatagramsPerDrain) {
                    videos.push_back({std::vector<std::uint8_t>(packet.begin(), packet.end()),
                                      source->second.channel, source->second.id});
                }
                continue;
            }

            const bool systemAudio = (header->flags & protocol::kMediaFlagSystemAudio) != 0;
            if (systemAudio) {
                if (!source->second.sharing) continue;
                // Decode once in the hub so every browser listener shares the
                // same PCM buffer and packet-loss handling.
                if (web) audioHub->PushPacket(*header, packet.subspan(protocol::kMediaHeaderSize));
            } else if (source->second.muted) {
                continue;
            }
            // Relay audio immediately so a video burst never starves the voice.
            RelayToChannel(packet.data(), packet.size(), source->second.channel, source->second.id);
        }

        for (const auto& video : videos) {
            RelayToChannel(video.packet.data(), video.packet.size(), video.channel, video.source);
        }
    }
};

Server::Server(const std::uint16_t port) : port_(port), impl_(std::make_unique<Impl>()) {}
Server::~Server() { RequestStop(); }
void Server::RequestStop() noexcept { stop_.store(true); }

void Server::SetWebConfig(const WebConfig& config) {
    webConfig_ = config;
    webEnabled_ = true;
}

std::uint16_t Server::WebPort() const noexcept { return webPort_.load(); }

bool Server::Run() {
    net::SocketRuntime socketRuntime;
    if (!socketRuntime.Ok()) { std::cerr << "Network initialization failed\n"; return false; }
    const auto cleanup = [this] {
        // The viewer threads read frames from the hub, so stop them before the
        // sockets (and then the socket runtime) are torn down.
        if (impl_->web) { impl_->web->Stop(); impl_->web.reset(); }
        impl_->hub->Clear();
        impl_->audioHub->Clear();
        webPort_.store(0);
        for (const auto& [socket, session] : impl_->sessions) net::CloseSocket(socket);
        impl_->sessions.clear();
        if (impl_->tcpListener != net::kInvalidSocket) net::CloseSocket(impl_->tcpListener);
        if (impl_->udpSocket != net::kInvalidSocket) net::CloseSocket(impl_->udpSocket);
    };
    impl_->tcpListener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    impl_->udpSocket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (impl_->tcpListener == net::kInvalidSocket || impl_->udpSocket == net::kInvalidSocket) { std::cerr << "Socket creation failed\n"; cleanup(); return false; }
    net::SetSockOptInt(impl_->udpSocket, SOL_SOCKET, SO_RCVBUF, kUdpSocketBufferBytes);
    net::SetSockOptInt(impl_->udpSocket, SOL_SOCKET, SO_SNDBUF, kUdpSocketBufferBytes);
    net::SetReuseAddress(impl_->tcpListener);
    sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_ANY); address.sin_port = htons(port_);
    if (::bind(impl_->tcpListener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == net::kSocketError ||
        ::listen(impl_->tcpListener, SOMAXCONN) == net::kSocketError ||
        ::bind(impl_->udpSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == net::kSocketError) {
        std::cerr << "Cannot bind TCP/UDP port " << port_ << " (error " << net::LastSocketError() << ")\n";
        cleanup();
        return false;
    }
    std::cout << "VibeZ server listening on TCP/UDP " << port_ << "\n";
    const auto addresses = net::LocalIpv4Addresses();
    if (addresses.empty()) {
        std::cout << "No LAN IPv4 address found. Local-only address: 127.0.0.1:" << port_ << "\n";
    } else {
        std::cout << "Friends on the same network should connect to:\n";
        for (const auto& ip : addresses) std::cout << "  " << ip << ':' << port_ << "\n";
        std::cout << "For friends outside your network, use your public IP and forward TCP/UDP port " << port_ << ".\n";
    }
    std::cout << std::flush;
    if (webEnabled_) {
        impl_->web = std::make_unique<WebServer>(impl_->hub, impl_->audioHub);
        WebServerConfig config;
        config.port = webConfig_.port;
        config.bindAddress = webConfig_.bindAddress;
        config.maxViewers = webConfig_.maxViewers;
        std::string webError;
        if (impl_->web->Start(config, webError)) {
            const auto webPort = impl_->web->Port();
            webPort_.store(webPort);
            std::cout << "\nWeb viewer for the shared screen:\n";
            if (addresses.empty()) {
                std::cout << "  http://127.0.0.1:" << webPort << "\n";
            } else {
                for (const auto& ip : addresses) std::cout << "  http://" << ip << ':' << webPort << "\n";
            }
            std::cout << "Open it on a PC or phone; allow TCP " << webPort << " through the firewall.\n";
        } else {
            std::cerr << "Web viewer disabled: " << webError << "\n";
            impl_->web.reset();
        }
        std::cout << std::flush;
    }
    while (!stop_.load()) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(impl_->tcpListener, &readable);
        FD_SET(impl_->udpSocket, &readable);
        net::SocketHandle highest = (std::max)(impl_->tcpListener, impl_->udpSocket);
        for (const auto& [socket, session] : impl_->sessions) {
            FD_SET(socket, &readable);
            highest = (std::max)(highest, socket);
        }
        if (net::SelectReadableSet(&readable, highest, 200) == net::kSocketError) break;
        if (FD_ISSET(impl_->tcpListener, &readable)) {
            sockaddr_in remote{};
            net::SocketLength size = sizeof(remote);
            const auto socket = ::accept(impl_->tcpListener, reinterpret_cast<sockaddr*>(&remote), &size);
            if (socket != net::kInvalidSocket) impl_->sessions.emplace(socket, Session{socket, remote});
        }
        if (FD_ISSET(impl_->udpSocket, &readable)) impl_->RelayMedia();
        std::vector<net::SocketHandle> disconnect;
        for (auto& [socket, session] : impl_->sessions) {
            if (!FD_ISSET(socket, &readable)) continue;
            std::array<std::uint8_t, 4096> input{};
            const int received = net::RecvBytes(socket, input.data(), input.size(), 0);
            if (received <= 0) { disconnect.push_back(socket); continue; }
            session.received.insert(session.received.end(), input.begin(), input.begin() + received);
            while (true) { const auto message = protocol::TryReadControl(session.received); if (!message) break; impl_->HandleMessage(session, *message); }
        }
        const bool hadDisconnect = !disconnect.empty();
        for (const auto socket : disconnect) impl_->CloseSession(socket);
        if (hadDisconnect) impl_->BroadcastPresence();
    }
    cleanup();
    return true;
}
} // namespace vibez::server
