#include "server/include/vibez/server/Server.hpp"
#include "common/net/OutboundQueue.hpp"
#include "common/net/SocketCompat.hpp"
#include "common/protocol/Protocol.hpp"
#include "server/src/ScreenStream.hpp"
#include "server/src/SystemAudio.hpp"
#include "server/src/WebServer.hpp"

#include <algorithm>
#include <array>
#include <chrono>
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
// Bound the relay work per loop so draining one peer cannot starve reads. A
// non-blocking socket accepts far less than this per call anyway.
constexpr std::size_t kMaxBytesPerSessionDrain = 256 * 1024;
constexpr std::size_t kMaxSendChunkBytes = 64 * 1024;
// Roughly 150 ms of 8 Mbps video. Above this, queued video is dropped instead
// of extending the latency of control and voice to a slow peer.
constexpr std::size_t kSessionHighWaterBytes = 128 * 1024;
constexpr std::size_t kSessionHardLimitBytes = 2 * 1024 * 1024;
constexpr std::size_t kSessionMaxMessages = 8192;
// Periodic diagnostics: a slow peer shows up in the log (queue pressure / video
// drops) before users report freezes.
constexpr std::uint64_t kStatsLogIntervalMs = 5000;

constexpr net::OutboundQueue::Config SessionQueueConfig() {
    return net::OutboundQueue::Config{kSessionHighWaterBytes, kSessionHardLimitBytes, kSessionMaxMessages};
}

std::uint64_t NowMilliseconds() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct Channel { std::uint32_t id; std::string name; };
struct Session {
    net::SocketHandle socket{net::kInvalidSocket};
    // Dual-stack: an IPv4 peer accepted on a [::] listener shows up as a
    // v4-mapped sockaddr_in6, so peers are stored as sockaddr_storage and the
    // length is derived from the family when sending.
    sockaddr_storage tcpAddress{};
    sockaddr_storage udpAddress{};
    std::uint32_t id{};
    std::uint32_t channel{};
    std::string name;
    bool muted{};
    bool sharing{};
    std::uint16_t shareWidth{};
    std::uint16_t shareHeight{};
    bool authenticated{};
    // v4 clients keep working during the transition. Replies are encoded with
    // the version the client used, and v5-only traffic is filtered by
    // capabilities so an old decoder never sees an unknown message.
    std::uint16_t protocolVersion{protocol::kProtocolVersion};
    std::uint32_t capabilities{};
    std::vector<std::uint8_t> received;
    // Outgoing control/audio/video is queued per peer and drained with
    // non-blocking writes. A slow WAN peer therefore never blocks the single
    // relay loop (and, through it, the web viewer).
    net::OutboundQueue outbound{SessionQueueConfig()};
    // Set when the queue hit its hard limit, meaning the peer is gone.
    bool closing{};
    // Last CompanionHint value sent to a sharer (-1 = never sent). Used so the
    // server only pushes the hint when the need actually changes.
    int companionHint{-1};
    // Cumulative drop counters of the last diagnostics log, so only new drops
    // are printed instead of repeating the same number every interval.
    std::size_t loggedDroppedMessages{};
    std::size_t loggedDroppedBytes{};
};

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
    std::uint64_t lastStatsLogMs{};

    // Prints a one-line diagnostic only for peers whose send queue is under
    // pressure or that lost video in the last interval. Runs on the relay loop,
    // so it must stay cheap and quiet.
    void LogNetworkStats(const std::uint64_t nowMs) {
        if (nowMs - lastStatsLogMs < kStatsLogIntervalMs) return;
        lastStatsLogMs = nowMs;
        for (auto& [socket, session] : sessions) {
            const auto dropped = session.outbound.DroppedMessages();
            const auto droppedBytes = session.outbound.DroppedBytes();
            const auto newDrops = dropped >= session.loggedDroppedMessages
                                      ? dropped - session.loggedDroppedMessages : 0;
            const auto newDropBytes = droppedBytes >= session.loggedDroppedBytes
                                          ? droppedBytes - session.loggedDroppedBytes : 0;
            const auto queued = session.outbound.Bytes();
            session.loggedDroppedMessages = dropped;
            session.loggedDroppedBytes = droppedBytes;
            if (!session.authenticated) continue;
            if (newDrops == 0 && queued < kSessionHighWaterBytes) continue;
            std::cerr << "Rede: " << (session.name.empty() ? "pendente" : session.name)
                      << " | fila " << queued / 1024 << " KB em " << session.outbound.MessageCount()
                      << " msgs | video descartado " << newDrops << " (" << newDropBytes / 1024
                      << " KB) nos ultimos 5s\n";
        }
    }

    void CloseSession(const net::SocketHandle socket) {
        const auto it = sessions.find(socket);
        if (it == sessions.end()) return;
        std::cerr << "Client disconnected: " << (it->second.name.empty() ? "pending" : it->second.name) << "\n";
        net::CloseSocket(socket);
        sessions.erase(it);
    }

    // Frames a control message and queues it. Returns false when the peer is
    // beyond its hard limit and must be disconnected.
    bool Send(Session& session, const ControlType type, const std::uint32_t requestId, const std::vector<std::uint8_t>& payload) {
        const auto packet = protocol::EncodeControl({type, requestId, payload, session.protocolVersion});
        if (packet.empty()) return true;
        return Enqueue(session, net::OutboundQueue::Kind::Control, packet);
    }

    bool Enqueue(Session& session, const net::OutboundQueue::Kind kind, std::vector<std::uint8_t> packet) {
        if (session.closing) return false;
        if (packet.empty()) return true;
        if (!session.outbound.Push(kind, std::move(packet))) {
            session.closing = true;
            return false;
        }
        return true;
    }

    // A relayed media datagram travels inside a TcpMedia control message but
    // keeps its video/audio lane so the queue can drop video and protect voice.
    bool SendTcpMedia(Session& session, const net::OutboundQueue::Kind kind, const std::vector<std::uint8_t>& payload) {
        const auto packet = protocol::EncodeControl({ControlType::TcpMedia, 0, payload, session.protocolVersion});
        if (packet.empty()) return true;
        return Enqueue(session, kind, packet);
    }

    // Writes as much of the peer's queue as the kernel accepts, then stops.
    // Non-blocking: a slow peer only builds a queue, never stalls the loop.
    static void DrainOutbound(Session& session) {
        std::size_t written = 0;
        while (written < kMaxBytesPerSessionDrain) {
            const std::uint8_t* data = nullptr;
            std::size_t size = 0;
            if (!session.outbound.Front(data, size)) return;
            const auto chunk = static_cast<int>((std::min)(size, kMaxSendChunkBytes));
            const auto result = net::SendBytes(session.socket, data, static_cast<std::size_t>(chunk), net::SendFlags());
            if (result > 0) {
                session.outbound.Advance(static_cast<std::size_t>(result));
                written += static_cast<std::size_t>(result);
                continue;
            }
            if (result == net::kSocketError && net::IsWouldBlock(net::LastSocketError())) return;
            // A hard error means the peer is gone; the read side will notice.
            session.closing = true;
            return;
        }
    }

    void DrainAllOutbound() {
        for (auto& [socket, session] : sessions) DrainOutbound(session);
    }

    [[nodiscard]] Session* FindPeer(const Session& from, const std::uint32_t id) {
        const auto it = std::find_if(sessions.begin(), sessions.end(), [&](const auto& pair) {
            return pair.second.authenticated && pair.second.id == id && pair.second.channel == from.channel;
        });
        return it == sessions.end() ? nullptr : &it->second;
    }

    [[nodiscard]] static bool Supports(const Session& session, const std::uint32_t capability) {
        return session.protocolVersion >= 5 && (session.capabilities & capability) != 0;
    }

    void SendError(Session& session, const std::uint32_t requestId, const std::string& text) {
        Send(session, ControlType::Error, requestId, ErrorPayload(text));
    }

    void Broadcast(const ControlType type, const std::vector<std::uint8_t>& payload) {
        for (auto& [socket, session] : sessions) {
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

    // True when someone actually consumes the JPEG companion: a connected web
    // viewer (browsers only decode MJPEG) or a peer in the same channel that did
    // not negotiate H.264. H.264-native peers never need it.
    [[nodiscard]] bool NeedsCompanion(const Session& session) const {
        if (!session.sharing) return false;
        if (web && web->Viewers() > 0) return true;
        for (const auto& [socket, peer] : sessions) {
            if (!peer.authenticated || peer.id == session.id || peer.channel != session.channel) continue;
            if (!Supports(peer, protocol::kCapabilityH264)) return true;
        }
        return false;
    }

    // Pushes the companion hint to sharers when the need flips. Clients that do
    // not advertise kCapabilityCompanionHint are skipped so older builds never
    // receive an unknown control type.
    void UpdateCompanionHints() {
        for (auto& [socket, session] : sessions) {
            if (!session.authenticated || !session.sharing) continue;
            if (Supports(session, protocol::kCapabilityCompanionHint)) {
                const int value = NeedsCompanion(session) ? 1 : 0;
                if (session.companionHint != value) {
                    session.companionHint = value;
                    protocol::Writer payload;
                    payload.U8(static_cast<std::uint8_t>(value));
                    Send(session, ControlType::ViewerHint, 0, payload.Data());
                }
            }
            // A browser asked for a keyframe (opening the H.264 route or after a
            // discontinuity). The request is capability-free because it reuses
            // the existing control type, and the sender already handles it.
            if (hub->TakeKeyframeRequest(session.id)) {
                protocol::Writer payload;
                payload.U32(0); // The web viewer is not a participant.
                Send(session, ControlType::RequestKeyframe, 0, payload.Data());
            }
        }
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
        for (auto& [socket, session] : sessions) {
            if (session.authenticated && session.channel == channelId) Send(session, type, 0, payload);
        }
    }

    bool ChannelExists(const std::uint32_t id) const {
        return std::any_of(channels.begin(), channels.end(), [id](const Channel& channel) { return channel.id == id; });
    }

    void HandleHello(Session& session, const ControlMessage& message) {
        protocol::Reader reader(message.payload); std::string name; std::uint16_t udpPort{}; std::string token;
        std::uint32_t capabilities{};
        if (!reader.String(name, 32) || name.empty() || !reader.U16(udpPort) || udpPort == 0 || !reader.String(token, 128)) {
            SendError(session, message.requestId, "Invalid hello payload"); return;
        }
        // v5 appends the capability mask. A v5 client that omits it is treated
        // as having no optional features instead of being rejected.
        if (message.version >= 5 && reader.Remaining() >= 4) {
            if (!reader.U32(capabilities)) { SendError(session, message.requestId, "Invalid hello capabilities"); return; }
        }
        if (reader.Remaining() != 0) { SendError(session, message.requestId, "Invalid hello payload"); return; }

        session.protocolVersion = message.version;
        session.capabilities = capabilities;
        session.name = std::move(name); session.id = nextSessionId++; session.channel = kLobbyChannel; session.authenticated = true;
        session.udpAddress = session.tcpAddress; net::SetAddressPort(session.udpAddress, udpPort);
        protocol::Writer accepted; accepted.U32(session.id); accepted.U32(kLobbyChannel);
        if (session.protocolVersion >= 5) {
            accepted.U32(protocol::kServerCapabilities);
            accepted.U16(protocol::kProtocolVersion);
        }
        Send(session, ControlType::HelloAccepted, message.requestId, accepted.Data());
        std::cerr << "Client connected: " << session.name << " (#" << session.id << ", protocol v"
                  << session.protocolVersion << ")\n";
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
        case ControlType::Ping: {
            std::uint32_t targetId{};
            std::uint64_t nonce{};
            if (!reader.U32(targetId) || !reader.U64(nonce) || reader.Remaining() != 0) {
                SendError(session, message.requestId, "Invalid ping");
                return;
            }
            // Target 0 measures the client <-> server path directly.
            if (targetId == 0) {
                protocol::Writer pong;
                pong.U32(0);
                pong.U64(nonce);
                Send(session, ControlType::Pong, message.requestId, pong.Data());
                return;
            }
            Session* peer = FindPeer(session, targetId);
            if (!peer) return; // Best effort: a vanished peer must not spam errors.
            protocol::Writer ping;
            ping.U32(session.id);
            ping.U64(nonce);
            Send(*peer, ControlType::Ping, 0, ping.Data());
            break;
        }
        case ControlType::Pong: {
            std::uint32_t targetId{};
            std::uint64_t nonce{};
            if (!reader.U32(targetId) || !reader.U64(nonce) || reader.Remaining() != 0) {
                SendError(session, message.requestId, "Invalid pong");
                return;
            }
            Session* peer = FindPeer(session, targetId);
            if (!peer) return;
            protocol::Writer pong;
            pong.U32(session.id);
            pong.U64(nonce);
            Send(*peer, ControlType::Pong, 0, pong.Data());
            break;
        }
        case ControlType::ReceiverReport: {
            std::uint32_t targetId{};
            if (!reader.U32(targetId) || reader.Remaining() == 0) {
                SendError(session, message.requestId, "Invalid receiver report");
                return;
            }
            Session* peer = FindPeer(session, targetId);
            if (!peer || !Supports(*peer, protocol::kCapabilityStats)) return;
            protocol::Writer report;
            report.U32(session.id);
            report.Bytes(std::span<const std::uint8_t>(message.payload.data() + 4, message.payload.size() - 4));
            Send(*peer, ControlType::ReceiverReport, 0, report.Data());
            break;
        }
        case ControlType::Nack: {
            std::uint32_t targetId{};
            if (!reader.U32(targetId) || reader.Remaining() == 0) {
                SendError(session, message.requestId, "Invalid NACK");
                return;
            }
            Session* peer = FindPeer(session, targetId);
            if (!peer || !Supports(*peer, protocol::kCapabilityNack)) return;
            protocol::Writer nack;
            nack.U32(session.id);
            nack.Bytes(std::span<const std::uint8_t>(message.payload.data() + 4, message.payload.size() - 4));
            Send(*peer, ControlType::Nack, 0, nack.Data());
            break;
        }
        case ControlType::TcpMedia: {
            if (!Supports(session, protocol::kCapabilityTcpMedia)) {
                SendError(session, message.requestId, "TCP media not negotiated");
                return;
            }
            if (message.payload.size() < protocol::kMediaHeaderSize ||
                message.payload.size() > protocol::kMaxMediaDatagram) {
                SendError(session, message.requestId, "Invalid TCP media packet");
                return;
            }
            const auto header = protocol::DecodeMediaHeader(message.payload);
            if (!header || header->sessionId != session.id || header->type == protocol::MediaType::Keepalive) {
                SendError(session, message.requestId, "Invalid TCP media packet");
                return;
            }
            if (header->type == protocol::MediaType::Video) {
                if (!session.sharing) return;
                if (web) {
                    hub->PushFragment(*header, std::span<const std::uint8_t>(message.payload).subspan(protocol::kMediaHeaderSize));
                }
                RelayTcpVideo(session, message.payload, header->IsH264(), header->IsJpegCompat());
                return;
            } else {
                const bool systemAudio = (header->flags & protocol::kMediaFlagSystemAudio) != 0;
                if (systemAudio) {
                    if (!session.sharing) return;
                    if (web) audioHub->PushPacket(*header, std::span<const std::uint8_t>(message.payload).subspan(protocol::kMediaHeaderSize));
                } else if (session.muted) {
                    return;
                }
            }
            RelayTcpMedia(session, message.payload);
            break;
        }
        default: SendError(session, message.requestId, "Message not permitted"); break;
        }
    }

    // Video is codec-filtered: H.264 only reaches peers that negotiated it and
    // the JPEG companion only reaches peers that did not, so no client ever
    // receives bytes its decoder cannot handle. The browser hub is fed earlier
    // and never sees H.264.
    void RelayTcpVideo(const Session& source, const std::vector<std::uint8_t>& payload,
                       const bool h264, const bool jpegCompat) {
        if (payload.empty()) return;
        for (auto& [socket, recipient] : sessions) {
            if (!recipient.authenticated || recipient.id == source.id || recipient.channel != source.channel) continue;
            const bool recipientH264 = Supports(recipient, protocol::kCapabilityH264);
            if (h264 && !recipientH264) continue;
            if (jpegCompat && recipientH264) continue;
            if (Supports(recipient, protocol::kCapabilityTcpMedia)) {
                SendTcpMedia(recipient, net::OutboundQueue::Kind::Video, payload);
            } else {
                net::SendToBytes(udpSocket, payload.data(), payload.size(), 0,
                                 reinterpret_cast<const sockaddr*>(&recipient.udpAddress),
                                 net::AddressLength(recipient.udpAddress));
            }
        }
    }

    // Relays an already framed media datagram that arrived over the TCP
    // fallback. Capable recipients keep it on TCP; v4 recipients get the raw
    // datagram over UDP so the relay still works in a mixed-version channel.
    void RelayTcpMedia(const Session& source, const std::vector<std::uint8_t>& payload) {
        if (payload.empty()) return;
        for (auto& [socket, recipient] : sessions) {
            if (!recipient.authenticated || recipient.id == source.id || recipient.channel != source.channel) continue;
            if (Supports(recipient, protocol::kCapabilityTcpMedia)) {
                SendTcpMedia(recipient, net::OutboundQueue::Kind::Audio, payload);
            } else {
                net::SendToBytes(udpSocket, payload.data(), payload.size(), 0,
                                 reinterpret_cast<const sockaddr*>(&recipient.udpAddress),
                                 net::AddressLength(recipient.udpAddress));
            }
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
                             net::AddressLength(recipient.udpAddress));
        }
    }

    void RelayVideoToChannel(const std::uint8_t* data, const std::size_t size, const std::uint32_t channelId,
                             const std::uint32_t sourceId, const bool h264, const bool jpegCompat) {
        for (const auto& [socket, recipient] : sessions) {
            if (!recipient.authenticated || recipient.id == sourceId || recipient.channel != channelId) continue;
            const bool recipientH264 = Supports(recipient, protocol::kCapabilityH264);
            if (h264 && !recipientH264) continue;
            if (jpegCompat && recipientH264) continue;
            net::SendToBytes(udpSocket, data, size, 0,
                             reinterpret_cast<const sockaddr*>(&recipient.udpAddress),
                             net::AddressLength(recipient.udpAddress));
        }
    }

    void RelayMedia() {
        std::array<std::uint8_t, protocol::kMaxMediaDatagram> buffer{};
        struct PendingVideo {
            std::vector<std::uint8_t> packet;
            std::uint32_t channel{};
            std::uint32_t source{};
            bool h264{};
            bool jpegCompat{};
        };
        std::vector<PendingVideo> videos;

        for (std::size_t processed = 0; processed < kMaxDatagramsPerDrain; ++processed) {
            if (net::SelectReadable(udpSocket, 0) <= 0) break;

            sockaddr_storage sender{};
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
            if (!net::SameHost(sender, source->second.tcpAddress)) continue;

            // Always learn the real UDP endpoint (including NAT-mapped ports)
            // so relayed media goes back to where the packet actually came from.
            source->second.udpAddress = sender;

            if (header->type == protocol::MediaType::Keepalive) {
                // Echo the empty datagram back. The client uses the echo to
                // prove the UDP path works end to end and only falls back to
                // the TCP media tunnel when nothing arrives.
                net::SendToBytes(udpSocket, packet.data(), packet.size(), 0,
                                 reinterpret_cast<const sockaddr*>(&source->second.udpAddress),
                                 net::AddressLength(source->second.udpAddress));
                continue;
            }
            if (header->type == protocol::MediaType::Video) {
                if (!source->second.sharing) continue;
                // Feed the browser viewer before relaying: the frames are
                // already here and the hub keeps the latest JPEG plus a small
                // H.264 queue, each exposed through its own route.
                if (web) hub->PushFragment(*header, packet.subspan(protocol::kMediaHeaderSize));
                if (videos.size() < kMaxDatagramsPerDrain) {
                    videos.push_back({std::vector<std::uint8_t>(packet.begin(), packet.end()),
                                      source->second.channel, source->second.id,
                                      header->IsH264(), header->IsJpegCompat()});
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
            RelayVideoToChannel(video.packet.data(), video.packet.size(), video.channel, video.source,
                                video.h264, video.jpegCompat);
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
    // Try a dual-stack IPv6 listener first so clients can reach the server over
    // IPv4 or IPv6 with one port. If the stack has IPv6 disabled, fall back to
    // the historical IPv4-only listener instead of failing to start.
    impl_->tcpListener = ::socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (impl_->tcpListener != net::kInvalidSocket) {
        net::SetSockOptInt(impl_->tcpListener, IPPROTO_IPV6, IPV6_V6ONLY, 0);
        net::SetReuseAddress(impl_->tcpListener);
        sockaddr_in6 address{};
        address.sin6_family = AF_INET6;
        address.sin6_addr = in6addr_any;
        address.sin6_port = htons(port_);
        if (::bind(impl_->tcpListener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == net::kSocketError ||
            ::listen(impl_->tcpListener, SOMAXCONN) == net::kSocketError) {
            net::CloseSocket(impl_->tcpListener);
            impl_->tcpListener = net::kInvalidSocket;
        }
    }
    if (impl_->tcpListener == net::kInvalidSocket) {
        impl_->tcpListener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (impl_->tcpListener == net::kInvalidSocket) {
            std::cerr << "Socket creation failed\n";
            cleanup();
            return false;
        }
        net::SetReuseAddress(impl_->tcpListener);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        address.sin_port = htons(port_);
        if (::bind(impl_->tcpListener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == net::kSocketError ||
            ::listen(impl_->tcpListener, SOMAXCONN) == net::kSocketError) {
            std::cerr << "Cannot bind TCP port " << port_ << " (error " << net::LastSocketError() << ")\n";
            cleanup();
            return false;
        }
    }

    // Match the TCP socket's family when possible so a v4-mapped TCP peer is
    // also a v4-mapped UDP peer. SameHost() normalises either way, but keeping
    // both sockets dual-stack avoids surprising address forms.
    const bool ipv6 = impl_->tcpListener != net::kInvalidSocket &&
                      [](const net::SocketHandle socket) {
                          sockaddr_storage local{};
                          net::SocketLength length = sizeof(local);
                          return ::getsockname(socket, reinterpret_cast<sockaddr*>(&local), &length) == 0 &&
                                 local.ss_family == AF_INET6;
                      }(impl_->tcpListener);
    if (ipv6) {
        impl_->udpSocket = ::socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
        if (impl_->udpSocket != net::kInvalidSocket) {
            net::SetSockOptInt(impl_->udpSocket, IPPROTO_IPV6, IPV6_V6ONLY, 0);
            sockaddr_in6 address{};
            address.sin6_family = AF_INET6;
            address.sin6_addr = in6addr_any;
            address.sin6_port = htons(port_);
            if (::bind(impl_->udpSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == net::kSocketError) {
                net::CloseSocket(impl_->udpSocket);
                impl_->udpSocket = net::kInvalidSocket;
            }
        }
    }
    if (impl_->udpSocket == net::kInvalidSocket) {
        impl_->udpSocket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (impl_->udpSocket == net::kInvalidSocket) {
            std::cerr << "Socket creation failed\n";
            cleanup();
            return false;
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        address.sin_port = htons(port_);
        if (::bind(impl_->udpSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == net::kSocketError) {
            std::cerr << "Cannot bind UDP port " << port_ << " (error " << net::LastSocketError() << ")\n";
            cleanup();
            return false;
        }
    }
    net::SetSockOptInt(impl_->udpSocket, SOL_SOCKET, SO_RCVBUF, kUdpSocketBufferBytes);
    net::SetSockOptInt(impl_->udpSocket, SOL_SOCKET, SO_SNDBUF, kUdpSocketBufferBytes);
    // Non-blocking UDP: a full send buffer drops a datagram instead of stalling
    // the relay loop, which also feeds the web viewer.
    net::SetNonBlocking(impl_->udpSocket);
    std::cout << "VibeZ server ouvindo em 0.0.0.0:" << port_ << " (TCP/UDP)\n";
    const auto addresses = net::LocalIpv4Addresses();
    if (addresses.empty()) {
        std::cout << "Nenhum IPv4 de LAN encontrado. Endereco local: 127.0.0.1:" << port_ << "\n";
    } else {
        std::cout << "Amigos na mesma rede podem conectar em:\n";
        for (const auto& ip : addresses) std::cout << "  " << ip << ':' << port_ << "\n";
    }
    std::cout << "Para amigos fora da rede, encaminhe TCP/UDP " << port_ << " no roteador/firewall.\n";
    const auto publicIp = net::DetectPublicIpv4();
    if (!publicIp.empty()) {
        std::cout << "IP publico (detectado): " << publicIp << ":" << port_ << " (TCP/UDP)\n";
    } else {
        std::cout << "IP publico: nao detectado automaticamente (verifique a saida para a internet/NAT).\n";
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
            std::cout << "\nVisualizador web da tela compartilhada:\n";
            std::cout << "  Bind: " << webConfig_.bindAddress << ":" << webPort << " (TCP)\n";
            if (addresses.empty()) {
                std::cout << "  http://127.0.0.1:" << webPort << "\n";
            } else {
                for (const auto& ip : addresses) std::cout << "  http://" << ip << ':' << webPort << "\n";
            }
            if (!publicIp.empty()) {
                std::cout << "  Publico: http://" << publicIp << ':' << webPort << " (encaminhe TCP " << webPort << ")\n";
            }
            std::cout << "Abra no PC ou celular; libere a porta TCP " << webPort << " no firewall.\n";
        } else {
            std::cerr << "Visualizador web desativado: " << webError << "\n";
            impl_->web.reset();
        }
        std::cout << std::flush;
    }
    while (!stop_.load()) {
        fd_set readable;
        fd_set writable;
        FD_ZERO(&readable);
        FD_ZERO(&writable);
        FD_SET(impl_->tcpListener, &readable);
        FD_SET(impl_->udpSocket, &readable);
        net::SocketHandle highest = (std::max)(impl_->tcpListener, impl_->udpSocket);
        bool anyWritable = false;
        for (auto& [socket, session] : impl_->sessions) {
            FD_SET(socket, &readable);
            highest = (std::max)(highest, socket);
            if (!session.outbound.Empty()) {
                FD_SET(socket, &writable);
                anyWritable = true;
            }
        }
        if (net::SelectSets(&readable, anyWritable ? &writable : nullptr, highest, 200) == net::kSocketError) break;
        if (FD_ISSET(impl_->tcpListener, &readable)) {
            sockaddr_storage remote{};
            net::SocketLength size = sizeof(remote);
            const auto socket = ::accept(impl_->tcpListener, reinterpret_cast<sockaddr*>(&remote), &size);
            if (socket != net::kInvalidSocket) {
                // Non-blocking sends keep one slow peer from stalling the whole
                // relay; TCP_NODELAY avoids Nagle delaying voice and keyframes.
                net::SetNonBlocking(socket);
                net::SetSockOptInt(socket, IPPROTO_TCP, TCP_NODELAY, 1);
                impl_->sessions.emplace(socket, Session{socket, remote});
            }
        }
        if (FD_ISSET(impl_->udpSocket, &readable)) impl_->RelayMedia();
        std::vector<net::SocketHandle> disconnect;
        for (auto& [socket, session] : impl_->sessions) {
            if (!FD_ISSET(socket, &readable)) continue;
            bool keep = true;
            for (int attempt = 0; attempt < 32 && keep; ++attempt) {
                std::array<std::uint8_t, 4096> input{};
                const int received = net::RecvBytes(socket, input.data(), input.size(), 0);
                if (received > 0) {
                    session.received.insert(session.received.end(), input.begin(), input.begin() + received);
                    while (true) { const auto message = protocol::TryReadControl(session.received); if (!message) break; impl_->HandleMessage(session, *message); }
                    continue;
                }
                if (received == net::kSocketError && net::IsWouldBlock(net::LastSocketError())) break;
                keep = false;
            }
            if (!keep) disconnect.push_back(socket);
        }
        // Re-evaluate who needs the JPEG companion (web viewer / legacy peer)
        // before flushing, so a newly opened browser starts receiving frames
        // on the next capture tick instead of waiting for a presence change.
        impl_->UpdateCompanionHints();
        // Flush queued replies/media. Draining every session each iteration
        // also covers data enqueued while handling the reads above.
        impl_->DrainAllOutbound();
        impl_->LogNetworkStats(NowMilliseconds());
        for (auto& [socket, session] : impl_->sessions) {
            if (session.closing) disconnect.push_back(socket);
        }
        std::sort(disconnect.begin(), disconnect.end());
        disconnect.erase(std::unique(disconnect.begin(), disconnect.end()), disconnect.end());
        const bool hadDisconnect = !disconnect.empty();
        for (const auto socket : disconnect) impl_->CloseSession(socket);
        if (hadDisconnect) impl_->BroadcastPresence();
    }
    cleanup();
    return true;
}
} // namespace vibez::server
