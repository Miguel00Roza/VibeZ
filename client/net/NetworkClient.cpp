#include "client/net/NetworkClient.hpp"

#include "client/net/EventQueue.hpp"
#include "common/ReconnectPolicy.hpp"
#include "common/net/OutboundQueue.hpp"
#include "common/net/QualityStats.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

namespace vibez::client {
namespace {
using protocol::ControlMessage;
using protocol::ControlType;
using protocol::MediaType;

constexpr int kConnectTimeoutSeconds = 3;
constexpr int kInitialBackoffMs = 500;
constexpr int kMaxBackoffMs = 5000;
constexpr std::size_t kMaxPresenceUsers = 4096;
constexpr std::size_t kMaxChannels = 1024;
constexpr int kUdpSocketBufferBytes = 4 * 1024 * 1024;
constexpr std::size_t kMaxDatagramsPerDrain = 256;
constexpr auto kKeepaliveInterval = std::chrono::seconds(5);
constexpr auto kReportInterval = std::chrono::seconds(1);
constexpr auto kPingInterval = std::chrono::seconds(2);
constexpr auto kNackInterval = std::chrono::milliseconds(30);
constexpr auto kUdpProbeTimeout = std::chrono::milliseconds(4000);
constexpr auto kUdpEchoTimeout = std::chrono::milliseconds(6000);
constexpr std::size_t kMaxTxVideoPackets = 512;
constexpr std::uint64_t kTxVideoWindowMs = 2000;
constexpr std::size_t kMaxNackPerPeer = 256;
constexpr std::size_t kMaxNackPerMessage = 64;
// Bound the work done per loop iteration so a large burst cannot starve the
// receive side. A non-blocking socket accepts far less than this anyway.
constexpr std::size_t kMaxBytesPerOutboundDrain = 256 * 1024;
constexpr std::size_t kMaxOutboundChunkBytes = 64 * 1024;
// A burst of missing fragments means the picture will stay broken until a fresh
// intra frame arrives, so ask the sender for one (rate-limited per peer).
constexpr std::size_t kSmartKeyframeThreshold = 8;
constexpr std::uint64_t kKeyframeRequestCooldownMs = 700;

std::uint64_t NowMilliseconds() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

NetworkEvent MakeStateEvent(const ConnectionState value, const std::uint32_t attempt = 0) {
    NetworkEvent event;
    event.type = NetworkEvent::Type::StateChanged;
    event.state = value;
    event.attempt = attempt;
    return event;
}

net::OutboundQueue::Config OutboundQueueConfig() {
    net::OutboundQueue::Config config;
    // The TCP tunnel carries fragmented H.264. Dropping individual fragments
    // would corrupt a frame, so the byte budget leaves room for a maximum-size
    // keyframe and relies on the existing frame-rate pacer and the encode-side
    // queue to shed whole frames. Control/audio jump ahead of queued video, so
    // a large video budget never delays voice.
    config.highWaterBytes = protocol::kMaxVideoFrameBytes + 512 * 1024;
    config.hardLimitBytes = 2 * protocol::kMaxVideoFrameBytes;
    config.maxMessages = 16384;
    return config;
}

int AddressLength(const sockaddr_storage& address) {
    if (address.ss_family == AF_INET) return static_cast<int>(sizeof(sockaddr_in));
    if (address.ss_family == AF_INET6) return static_cast<int>(sizeof(sockaddr_in6));
    return static_cast<int>(sizeof(sockaddr_storage));
}

bool ResolveServer(const std::string& host, const std::uint16_t port,
                   std::vector<sockaddr_storage>& addresses) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* result = nullptr;
    const auto portText = std::to_string(port);
    if (getaddrinfo(host.c_str(), portText.c_str(), &hints, &result) != 0) return false;
    for (const auto* entry = result; entry != nullptr; entry = entry->ai_next) {
        if (entry->ai_addr == nullptr ||
            (entry->ai_family != AF_INET && entry->ai_family != AF_INET6)) {
            continue;
        }
        sockaddr_storage address{};
        std::memcpy(&address, entry->ai_addr, entry->ai_addrlen);
        addresses.push_back(address);
    }
    freeaddrinfo(result);
    return !addresses.empty();
}

std::string SocketErrorText(const char* operation) {
    return std::string(operation) + " failed (Winsock error " + std::to_string(WSAGetLastError()) + ")";
}
} // namespace

struct NetworkClient::Impl {
    struct PeerState {
        std::uint32_t lastVideoSequence{};
        bool hasVideoSequence{};
        double rttMs{-1.0};
        double lossFraction{};
        double jitterMs{};
        double bitrateBps{};
        bool hasVideo{};
        bool hasAudio{};
        std::uint64_t lastKeyframeRequestMs{};
        net::ReceiveQuality video;
        net::ReceiveQuality audio;
    };

    struct TxPacket {
        std::uint32_t sequence{};
        std::uint64_t storedMs{};
        std::vector<std::uint8_t> bytes;
    };

    struct PingEntry {
        std::uint32_t target{};
        std::uint64_t sentMs{};
    };

    NetworkConfig config;
    std::thread thread;
    std::atomic_bool running{};
    std::atomic_bool stopping{};
    std::atomic_bool wsaStarted{};
    std::atomic<ConnectionState> state{ConnectionState::Disconnected};
    std::atomic<std::uint32_t> sessionId{};
    std::atomic<std::uint32_t> nextRequestId{1};
    std::atomic<std::uint16_t> negotiatedVersion{protocol::kProtocolVersion};
    std::atomic<std::uint32_t> serverCapabilities{};
    std::atomic_bool forceTcpMedia{};
    std::atomic_bool useTcpMedia{};
    std::atomic_bool udpVerified{};
    // Until the server tells us otherwise, assume the JPEG companion is wanted
    // (an old server never sends the hint). A v5 server flips this off as soon
    // as it knows nobody needs the companion, saving upload bandwidth.
    std::atomic_bool companionNeeded{true};
    std::atomic<std::uint64_t> lastUdpEchoMs{};

    mutable std::mutex socketMutex;
    SOCKET tcpSocket{INVALID_SOCKET};
    SOCKET udpSocket{INVALID_SOCKET};
    sockaddr_storage serverAddress{};
    int serverAddressLength{};

    EventQueue<NetworkEvent> events{512};

    mutable std::mutex sinkMutex;
    MediaSink audioSink;
    MediaSink videoSink;

    mutable std::mutex peersMutex;
    std::unordered_map<std::uint32_t, PeerState> peers;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> pendingNack;
    std::vector<std::uint32_t> pendingKeyframe;

    std::mutex txMutex;
    std::deque<TxPacket> txVideoBuffer;

    // TCP writes are queued instead of performed on the caller's thread. A slow
    // peer can therefore never block the audio thread, the encode worker or the
    // receive loop; the network thread drains the queue with non-blocking sends.
    // Lock order: socketMutex before outboundMutex.
    mutable std::mutex outboundMutex;
    net::OutboundQueue outbound{OutboundQueueConfig()};

    std::mutex pingMutex;
    std::unordered_map<std::uint64_t, PingEntry> pendingPings;
    std::atomic<std::uint64_t> nextPingNonce{1};
    std::atomic<double> serverRttMs{-1.0};
    std::atomic<double> outboundLoss{};
    std::atomic<double> outboundRttMs{-1.0};
    std::atomic<std::uint64_t> bytesSent{};
    std::atomic<std::uint64_t> bytesReceived{};
    std::atomic<std::uint64_t> nacksSent{};
    std::atomic<std::uint64_t> retransmits{};
    std::atomic<std::uint64_t> keyframeRequests{};

    ~Impl() { Stop(); }

    [[nodiscard]] bool TcpMediaActive() const {
        return forceTcpMedia.load() || useTcpMedia.load();
    }

    void EmitState(const ConnectionState value, const std::uint32_t attempt = 0) {
        state.store(value);
        events.Push(MakeStateEvent(value, attempt));
    }

    void EmitError(const std::string& text, const std::uint32_t requestId = 0) {
        NetworkEvent event;
        event.type = NetworkEvent::Type::Error;
        event.requestId = requestId;
        event.text = text;
        events.Push(std::move(event));
    }

    void EmitTransport() {
        NetworkEvent event;
        event.type = NetworkEvent::Type::TransportChanged;
        event.text = TcpMediaActive() ? "tcp" : "udp";
        events.Push(std::move(event));
    }

    void SleepWhileRunning(const int milliseconds) {
        for (int waited = 0; waited < milliseconds && !stopping.load(); waited += 50) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    void CloseSockets() {
        std::lock_guard lock(socketMutex);
        if (tcpSocket != INVALID_SOCKET) {
            closesocket(tcpSocket);
            tcpSocket = INVALID_SOCKET;
        }
        if (udpSocket != INVALID_SOCKET) {
            closesocket(udpSocket);
            udpSocket = INVALID_SOCKET;
        }
    }

    // Enqueues a fully framed message for the network thread. Never blocks: the
    // socket is non-blocking and the bounded queue drops video under pressure.
    bool EnqueueTcp(const net::OutboundQueue::Kind kind, std::vector<std::uint8_t> bytes) {
        if (bytes.empty()) return false;
        std::lock_guard socketLock(socketMutex);
        if (tcpSocket == INVALID_SOCKET) return false;
        std::lock_guard lock(outboundMutex);
        return outbound.Push(kind, std::move(bytes));
    }

    [[nodiscard]] bool HasOutbound() const {
        std::lock_guard lock(outboundMutex);
        return !outbound.Empty();
    }

    // Drains queued TCP messages without ever blocking. Both locks are held for
    // the duration so the front buffer cannot be reallocated while send() reads
    // it, but send() on a non-blocking socket returns immediately.
    void DrainOutbound() {
        std::lock_guard socketLock(socketMutex);
        if (tcpSocket == INVALID_SOCKET) return;
        std::lock_guard lock(outboundMutex);
        std::size_t written = 0;
        while (written < kMaxBytesPerOutboundDrain) {
            const std::uint8_t* data = nullptr;
            std::size_t size = 0;
            if (!outbound.Front(data, size)) return;
            const auto chunk = static_cast<int>((std::min)(size, kMaxOutboundChunkBytes));
            const int result = send(tcpSocket, reinterpret_cast<const char*>(data), chunk, 0);
            if (result > 0) {
                outbound.Advance(static_cast<std::size_t>(result));
                written += static_cast<std::size_t>(result);
                continue;
            }
            // WSAEWOULDBLOCK (or a zero-byte write) means the kernel buffer is
            // full; the select() write set will tell us when to resume.
            if (result == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK) {
                // A hard error means the connection is gone. Leave the queue
                // intact so ResetSessionState() can clear it and Run() can
                // reconnect.
            }
            return;
        }
    }

    bool SendUdp(const std::vector<std::uint8_t>& bytes) {
        if (bytes.empty()) return false;
        std::lock_guard lock(socketMutex);
        if (udpSocket == INVALID_SOCKET || serverAddressLength == 0) return false;
        return sendto(udpSocket, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0,
                      reinterpret_cast<const sockaddr*>(&serverAddress), serverAddressLength) == static_cast<int>(bytes.size());
    }

    // Sends a fully framed media datagram either as UDP or inside the TCP media
    // tunnel. The tunnel is a control message so it reuses the length-prefixed
    // framing and the authenticated control connection.
    bool SendMediaPacket(const std::vector<std::uint8_t>& bytes, const bool video) {
        if (bytes.empty()) return false;
        if (TcpMediaActive()) {
            ControlMessage message{ControlType::TcpMedia, 0, bytes, negotiatedVersion.load()};
            const auto framed = protocol::EncodeControl(message);
            if (framed.empty()) return false;
            if (!EnqueueTcp(video ? net::OutboundQueue::Kind::Video : net::OutboundQueue::Kind::Audio, framed)) return false;
        } else {
            if (!SendUdp(bytes)) return false;
        }
        bytesSent.fetch_add(bytes.size());
        return true;
    }

    bool SendControlInternal(const ControlType type, const std::span<const std::uint8_t> payload) {
        if (payload.size() > protocol::kMaxControlPayload) return false;
        const auto requestId = nextRequestId.fetch_add(1);
        const ControlMessage message{type, requestId, std::vector<std::uint8_t>(payload.begin(), payload.end())};
        const auto framed = protocol::EncodeControl(message);
        return !framed.empty() && EnqueueTcp(net::OutboundQueue::Kind::Control, framed);
    }

    bool SendControlWorker(const ControlType type, const std::span<const std::uint8_t> payload) {
        return SendControlInternal(type, payload);
    }

    // Sends an empty media datagram so NAT devices keep the UDP mapping open
    // and the server keeps learning this client's real UDP endpoint. The
    // server echoes it back; a missing echo is the signal to use TCP media.
    bool SendKeepaliveInternal() {
        if (!running.load()) return false;
        const auto ownId = sessionId.load();
        if (ownId == 0) return false;
        const auto now = NowMilliseconds();
        const protocol::MediaHeader header{MediaType::Keepalive, ownId, 0, now, 0};
        const auto bytes = protocol::EncodeMediaHeader(header);
        return !bytes.empty() && SendUdp(bytes);
    }

    bool ConnectCandidate(const sockaddr_storage& address, std::string& error) {
        const SOCKET tcp = socket(address.ss_family, SOCK_STREAM, IPPROTO_TCP);
        if (tcp == INVALID_SOCKET) {
            error = SocketErrorText("socket(TCP)");
            return false;
        }
        u_long nonBlocking = 1;
        if (ioctlsocket(tcp, FIONBIO, &nonBlocking) == SOCKET_ERROR) {
            error = SocketErrorText("ioctlsocket");
            closesocket(tcp);
            return false;
        }
        int noDelay = 1;
        setsockopt(tcp, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));

        bool connected = connect(tcp, reinterpret_cast<const sockaddr*>(&address), AddressLength(address)) != SOCKET_ERROR;
        if (!connected) {
            const int connectError = WSAGetLastError();
            if (connectError != WSAEWOULDBLOCK && connectError != WSAEINPROGRESS) {
                error = SocketErrorText("connect");
                closesocket(tcp);
                return false;
            }
            fd_set writable;
            fd_set failed;
            FD_ZERO(&writable);
            FD_ZERO(&failed);
            FD_SET(tcp, &writable);
            FD_SET(tcp, &failed);
            timeval timeout{kConnectTimeoutSeconds, 0};
            const int selected = select(0, nullptr, &writable, &failed, &timeout);
            if (selected <= 0 || FD_ISSET(tcp, &failed)) {
                error = "Timed out while connecting to the server";
                closesocket(tcp);
                return false;
            }
            int socketError = 0;
            int errorSize = sizeof(socketError);
            if (getsockopt(tcp, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&socketError), &errorSize) == SOCKET_ERROR ||
                socketError != 0) {
                error = "Could not connect to the server";
                closesocket(tcp);
                return false;
            }
        }

        std::lock_guard lock(socketMutex);
        tcpSocket = tcp;
        serverAddress = address;
        serverAddressLength = AddressLength(address);
        return true;
    }

    bool BindUdp(const int family, std::uint16_t& localPort) {
        const SOCKET udp = socket(family, SOCK_DGRAM, IPPROTO_UDP);
        if (udp == INVALID_SOCKET) return false;
        sockaddr_storage local{};
        if (family == AF_INET6) {
            auto* address = reinterpret_cast<sockaddr_in6*>(&local);
            address->sin6_family = AF_INET6;
            address->sin6_addr = in6addr_any;
        } else {
            auto* address = reinterpret_cast<sockaddr_in*>(&local);
            address->sin_family = AF_INET;
            address->sin_addr.s_addr = htonl(INADDR_ANY);
        }
        const int length = family == AF_INET6 ? static_cast<int>(sizeof(sockaddr_in6)) : static_cast<int>(sizeof(sockaddr_in));
        if (bind(udp, reinterpret_cast<const sockaddr*>(&local), length) == SOCKET_ERROR) {
            closesocket(udp);
            return false;
        }
        int udpBuffer = kUdpSocketBufferBytes;
        setsockopt(udp, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&udpBuffer), sizeof(udpBuffer));
        setsockopt(udp, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&udpBuffer), sizeof(udpBuffer));

        int size = length;
        if (getsockname(udp, reinterpret_cast<sockaddr*>(&local), &size) == SOCKET_ERROR) {
            closesocket(udp);
            return false;
        }
        localPort = family == AF_INET6 ? ntohs(reinterpret_cast<sockaddr_in6*>(&local)->sin6_port)
                                       : ntohs(reinterpret_cast<sockaddr_in*>(&local)->sin_port);
        std::lock_guard lock(socketMutex);
        udpSocket = udp;
        return true;
    }

    bool CreateSockets() {
        std::vector<sockaddr_storage> addresses;
        if (!ResolveServer(config.host, config.port, addresses)) {
            if (!config.autoReconnect) EmitError("Could not resolve server address");
            return false;
        }

        bool connected = false;
        std::string lastError;
        for (const auto& address : addresses) {
            if (ConnectCandidate(address, lastError)) {
                connected = true;
                break;
            }
        }
        if (!connected) {
            if (!config.autoReconnect) EmitError(lastError);
            return false;
        }

        std::uint16_t udpPort{};
        if (!BindUdp(serverAddress.ss_family, udpPort)) {
            CloseSockets();
            if (!config.autoReconnect) EmitError(SocketErrorText("bind(UDP)"));
            return false;
        }

        protocol::Writer hello;
        if (!hello.String(config.nickname, 32)) {
            CloseSockets();
            if (!config.autoReconnect) EmitError("Nickname is invalid");
            return false;
        }
        hello.U16(udpPort);
        if (!hello.String(config.token, 128)) {
            CloseSockets();
            if (!config.autoReconnect) EmitError("Token is invalid");
            return false;
        }
        hello.U32(protocol::kClientCapabilities);
        if (!SendControlInternal(ControlType::Hello, hello.Data())) {
            CloseSockets();
            if (!config.autoReconnect) EmitError("Could not send Hello");
            return false;
        }
        return true;
    }

    void HandleHelloAccepted(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        NetworkEvent event;
        event.type = NetworkEvent::Type::HelloAccepted;
        event.requestId = message.requestId;
        if (!reader.U32(event.sessionId) || !reader.U32(event.channelId) || event.sessionId == 0) {
            EmitError("Malformed HelloAccepted message", message.requestId);
            return;
        }
        std::uint32_t capabilities{};
        std::uint16_t serverVersion = message.version;
        if (reader.Remaining() >= 6) {
            if (!reader.U32(capabilities) || !reader.U16(serverVersion)) {
                EmitError("Malformed HelloAccepted capabilities", message.requestId);
                return;
            }
        }
        negotiatedVersion.store(serverVersion >= protocol::kMinProtocolVersion ? serverVersion : message.version);
        serverCapabilities.store(capabilities);
        sessionId.store(event.sessionId);
        events.Push(std::move(event));
    }

    void HandleError(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        std::string text;
        if (!reader.String(text, 200)) text = "Unreadable server error";
        EmitError(text, message.requestId);
    }

    void HandleChannels(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        std::uint32_t count{};
        if (!reader.U32(count) || count > kMaxChannels) {
            EmitError("Malformed channel snapshot", message.requestId);
            return;
        }
        NetworkEvent event;
        event.type = NetworkEvent::Type::ChannelsUpdated;
        event.requestId = message.requestId;
        event.channels.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            ChannelInfo channel;
            if (!reader.U32(channel.id) || !reader.String(channel.name, 64)) {
                EmitError("Malformed channel entry", message.requestId);
                return;
            }
            event.channels.push_back(std::move(channel));
        }
        events.Push(std::move(event));
    }

    void HandlePresence(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        std::uint32_t count{};
        if (!reader.U32(count) || count > kMaxPresenceUsers) {
            EmitError("Malformed presence snapshot", message.requestId);
            return;
        }
        NetworkEvent event;
        event.type = NetworkEvent::Type::PresenceUpdated;
        event.requestId = message.requestId;
        event.users.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            UserInfo user;
            std::uint8_t muted{};
            std::uint8_t sharing{};
            if (!reader.U32(user.id) || !reader.U32(user.channel) || !reader.U8(muted) || !reader.U8(sharing) ||
                !reader.U16(user.shareWidth) || !reader.U16(user.shareHeight) || !reader.String(user.name, 32)) {
                EmitError("Malformed presence entry", message.requestId);
                return;
            }
            user.muted = muted != 0;
            user.sharing = sharing != 0;
            event.users.push_back(std::move(user));
        }

        const auto ownId = sessionId.load();
        std::lock_guard lock(peersMutex);
        std::unordered_map<std::uint32_t, PeerState> updated;
        for (const auto& user : event.users) {
            if (user.id == ownId || user.id == 0) continue;
            auto it = peers.find(user.id);
            updated.emplace(user.id, it == peers.end() ? PeerState{} : std::move(it->second));
        }
        peers = std::move(updated);
        for (auto it = pendingNack.begin(); it != pendingNack.end();) {
            if (peers.find(it->first) == peers.end()) it = pendingNack.erase(it);
            else ++it;
        }
        pendingKeyframe.erase(std::remove_if(pendingKeyframe.begin(), pendingKeyframe.end(),
                                             [this](const std::uint32_t id) { return peers.find(id) == peers.end(); }),
                              pendingKeyframe.end());
        events.Push(std::move(event));
    }

    void HandleKeyframeRequest(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        NetworkEvent event;
        event.type = NetworkEvent::Type::KeyframeRequest;
        event.requestId = message.requestId;
        if (!reader.U32(event.sessionId)) {
            EmitError("Malformed keyframe request", message.requestId);
            return;
        }
        events.Push(std::move(event));
    }

    void HandleChatMessage(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        NetworkEvent event;
        event.type = NetworkEvent::Type::ChatMessage;
        event.requestId = message.requestId;
        if (!reader.U32(event.sessionId) || !reader.String(event.senderName, 32) ||
            !reader.String(event.text, 1000) || reader.Remaining() != 0) {
            EmitError("Malformed chat message", message.requestId);
            return;
        }
        events.Push(std::move(event));
    }

    void HandleTyping(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        NetworkEvent event;
        event.type = NetworkEvent::Type::Typing;
        event.requestId = message.requestId;
        if (!reader.U32(event.sessionId) || !reader.String(event.senderName, 32) ||
            reader.Remaining() != 0) {
            return;
        }
        events.Push(std::move(event));
    }

    void HandlePing(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        std::uint32_t proberId{};
        std::uint64_t nonce{};
        if (!reader.U32(proberId) || !reader.U64(nonce) || reader.Remaining() != 0) return;
        protocol::Writer pong;
        pong.U32(proberId);
        pong.U64(nonce);
        SendControlInternal(ControlType::Pong, pong.Data());
    }

    void HandlePong(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        std::uint32_t responderId{};
        std::uint64_t nonce{};
        if (!reader.U32(responderId) || !reader.U64(nonce) || reader.Remaining() != 0) return;

        std::uint64_t sentMs{};
        {
            std::lock_guard lock(pingMutex);
            const auto it = pendingPings.find(nonce);
            if (it == pendingPings.end()) return;
            sentMs = it->second.sentMs;
            pendingPings.erase(it);
        }
        const double rtt = static_cast<double>(NowMilliseconds() - sentMs);
        if (responderId == 0) {
            serverRttMs.store(rtt);
            return;
        }
        std::lock_guard lock(peersMutex);
        const auto it = peers.find(responderId);
        if (it != peers.end()) it->second.rttMs = rtt;
    }

    void HandleReceiverReport(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        std::uint32_t reporterId{};
        std::uint8_t stream{};
        std::uint32_t highest{}, received{}, lost{};
        std::uint16_t jitterMs{}, rttMs{};
        std::uint32_t bitrateBps{};
        if (!reader.U32(reporterId) || !reader.U8(stream) || !reader.U32(highest) || !reader.U32(received) ||
            !reader.U32(lost) || !reader.U16(jitterMs) || !reader.U16(rttMs) || !reader.U32(bitrateBps) ||
            reader.Remaining() != 0) {
            return;
        }
        (void)reporterId;
        (void)stream;
        (void)highest;
        (void)bitrateBps;
        const auto total = static_cast<std::uint64_t>(received) + lost;
        const double loss = total == 0 ? 0.0 : static_cast<double>(lost) / static_cast<double>(total);
        // Several viewers may report; keep the worst recent value and let it
        // decay so a single old report cannot pin the bitrate down forever.
        const double previous = outboundLoss.load();
        outboundLoss.store((std::max)(loss, previous * 0.7));
        outboundRttMs.store(static_cast<double>(rttMs));
    }

    void HandleNack(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        std::uint32_t reporterId{};
        std::uint8_t stream{};
        std::uint8_t count{};
        if (!reader.U32(reporterId) || !reader.U8(stream) || !reader.U8(count) || count == 0 ||
            count > kMaxNackPerMessage) {
            return;
        }
        std::vector<std::uint32_t> sequences(count);
        for (auto& sequence : sequences) {
            if (!reader.U32(sequence)) return;
        }
        if (reader.Remaining() != 0) return;
        (void)reporterId;
        if (stream != static_cast<std::uint8_t>(MediaType::Video)) return;

        std::vector<std::vector<std::uint8_t>> copies;
        {
            std::lock_guard lock(txMutex);
            for (const auto sequence : sequences) {
                const auto it = std::find_if(txVideoBuffer.begin(), txVideoBuffer.end(),
                                             [sequence](const TxPacket& packet) { return packet.sequence == sequence; });
                if (it != txVideoBuffer.end()) copies.push_back(it->bytes);
            }
        }
        for (const auto& copy : copies) {
            if (SendMediaPacket(copy, true)) retransmits.fetch_add(1);
        }
    }

    void HandleTcpMedia(const ControlMessage& message) {
        if (message.payload.size() < protocol::kMediaHeaderSize ||
            message.payload.size() > protocol::kMaxMediaDatagram) {
            return;
        }
        const auto header = protocol::DecodeMediaHeader(message.payload);
        if (!header || header->type == MediaType::Keepalive) return;
        DispatchMedia(*header, std::span<const std::uint8_t>(message.payload).subspan(protocol::kMediaHeaderSize),
                      NowMilliseconds());
    }

    void HandleControl(const ControlMessage& message) {
        switch (message.type) {
        case ControlType::HelloAccepted: HandleHelloAccepted(message); break;
        case ControlType::Error: HandleError(message); break;
        case ControlType::ChannelSnapshot: HandleChannels(message); break;
        case ControlType::PresenceSnapshot: HandlePresence(message); break;
        case ControlType::RequestKeyframe: HandleKeyframeRequest(message); break;
        case ControlType::ChatMessage: HandleChatMessage(message); break;
        case ControlType::Typing: HandleTyping(message); break;
        case ControlType::Ping: HandlePing(message); break;
        case ControlType::Pong: HandlePong(message); break;
        case ControlType::ReceiverReport: HandleReceiverReport(message); break;
        case ControlType::Nack: HandleNack(message); break;
        case ControlType::TcpMedia: HandleTcpMedia(message); break;
        case ControlType::ViewerHint: HandleViewerHint(message); break;
        default: break;
        }
    }

    void HandleViewerHint(const ControlMessage& message) {
        protocol::Reader reader(message.payload);
        std::uint8_t needed{};
        if (!reader.U8(needed) || needed > 1 || reader.Remaining() != 0) return;
        companionNeeded.store(needed != 0);
    }

    void UpdateReceiveStats(const protocol::MediaHeader& header, const std::size_t payloadBytes,
                            const std::uint64_t arrivalMs) {
        const auto ownId = sessionId.load();
        if (header.sessionId == 0 || header.sessionId == ownId) return;

        std::lock_guard lock(peersMutex);
        auto& peer = peers[header.sessionId];
        if (header.type == MediaType::Video) {
            peer.hasVideo = true;
            if (peer.hasVideoSequence) {
                const auto diff = static_cast<std::int32_t>(header.sequence - peer.lastVideoSequence);
                if (diff > 1 && diff <= 128) {
                    auto& missing = pendingNack[header.sessionId];
                    for (std::int32_t offset = 1; offset < diff; ++offset) {
                        missing.push_back(peer.lastVideoSequence + static_cast<std::uint32_t>(offset));
                    }
                    if (missing.size() > kMaxNackPerPeer) {
                        missing.erase(missing.begin(), missing.begin() + static_cast<std::ptrdiff_t>(missing.size() - kMaxNackPerPeer));
                    }
                    // Too much loss for NACK to repair cheaply: request a fresh
                    // intra frame so the picture recovers instead of smearing.
                    if (static_cast<std::size_t>(diff - 1) >= kSmartKeyframeThreshold &&
                        arrivalMs - peer.lastKeyframeRequestMs >= kKeyframeRequestCooldownMs) {
                        peer.lastKeyframeRequestMs = arrivalMs;
                        pendingKeyframe.push_back(header.sessionId);
                    }
                }
                if (diff > 0) peer.lastVideoSequence = header.sequence;
            } else {
                peer.hasVideoSequence = true;
                peer.lastVideoSequence = header.sequence;
            }
            peer.video.OnPacket(header.sequence, header.timestamp, arrivalMs, payloadBytes);
        } else {
            peer.hasAudio = true;
            peer.audio.OnPacket(header.sequence, header.timestamp, arrivalMs, payloadBytes);
        }
    }

    void DispatchMedia(const protocol::MediaHeader& header, const std::span<const std::uint8_t> payload,
                       const std::uint64_t arrivalMs) {
        if (header.type == MediaType::Keepalive) {
            udpVerified.store(true);
            lastUdpEchoMs.store(arrivalMs);
            return;
        }
        bytesReceived.fetch_add(payload.size());
        UpdateReceiveStats(header, payload.size(), arrivalMs);

        MediaPacket packet;
        packet.type = header.type;
        packet.sessionId = header.sessionId;
        packet.sequence = header.sequence;
        packet.timestamp = header.timestamp;
        packet.flags = header.flags;
        packet.frameId = header.frameId;
        packet.fragmentIndex = header.fragmentIndex;
        packet.fragmentCount = header.fragmentCount;
        packet.payload.assign(payload.begin(), payload.end());

        MediaSink sink;
        {
            std::lock_guard lock(sinkMutex);
            sink = packet.type == MediaType::Audio ? audioSink : videoSink;
        }
        if (sink) sink(packet);
    }

    void HandleMedia(const SOCKET udp) {
        std::array<std::uint8_t, protocol::kMaxMediaDatagram> buffer{};
        for (std::size_t processed = 0; processed < kMaxDatagramsPerDrain; ++processed) {
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(udp, &readable);
            timeval timeout{0, 0};
            if (select(0, &readable, nullptr, nullptr, &timeout) <= 0) return;

            sockaddr_storage sender{};
            int senderSize = sizeof(sender);
            const int received = recvfrom(udp, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0,
                                          reinterpret_cast<sockaddr*>(&sender), &senderSize);
            if (received == SOCKET_ERROR) {
                if (WSAGetLastError() == WSAEMSGSIZE) continue;
                return;
            }
            if (received == 0) return;
            const auto header = protocol::DecodeMediaHeader(
                std::span<const std::uint8_t>(buffer.data(), static_cast<std::size_t>(received)));
            if (!header) continue;
            DispatchMedia(*header,
                          std::span<const std::uint8_t>(buffer.data() + protocol::kMediaHeaderSize,
                                                        static_cast<std::size_t>(received) - protocol::kMediaHeaderSize),
                          NowMilliseconds());
        }
    }

    void StoreTxVideoPacket(const std::uint32_t sequence, const std::vector<std::uint8_t>& bytes) {
        const auto now = NowMilliseconds();
        std::lock_guard lock(txMutex);
        txVideoBuffer.push_back({sequence, now, bytes});
        while (!txVideoBuffer.empty() &&
               (txVideoBuffer.size() > kMaxTxVideoPackets || now - txVideoBuffer.front().storedMs > kTxVideoWindowMs)) {
            txVideoBuffer.pop_front();
        }
    }

    void FlushNacks() {
        if (negotiatedVersion.load() < 5 || TcpMediaActive()) return;
        std::vector<std::pair<std::uint32_t, std::vector<std::uint32_t>>> batches;
        {
            std::lock_guard lock(peersMutex);
            for (auto& [target, sequences] : pendingNack) {
                if (sequences.empty()) continue;
                batches.emplace_back(target, std::move(sequences));
                sequences.clear();
            }
        }
        for (auto& [target, sequences] : batches) {
            std::size_t offset = 0;
            while (offset < sequences.size()) {
                const auto count = (std::min)(kMaxNackPerMessage, sequences.size() - offset);
                protocol::Writer writer;
                writer.U32(target);
                writer.U8(static_cast<std::uint8_t>(MediaType::Video));
                writer.U8(static_cast<std::uint8_t>(count));
                for (std::size_t i = 0; i < count; ++i) writer.U32(sequences[offset + i]);
                if (SendControlWorker(ControlType::Nack, writer.Data())) nacksSent.fetch_add(1);
                offset += count;
            }
        }
    }

    void FlushKeyframeRequests() {
        std::vector<std::uint32_t> targets;
        {
            std::lock_guard lock(peersMutex);
            targets.swap(pendingKeyframe);
        }
        std::sort(targets.begin(), targets.end());
        targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
        for (const auto target : targets) {
            protocol::Writer writer;
            writer.U32(target);
            SendControlWorker(ControlType::RequestKeyframe, writer.Data());
        }
    }

    struct PendingReport {
        std::uint32_t target{};
        std::uint8_t stream{};
        std::uint32_t highest{};
        std::uint32_t received{};
        std::uint32_t lost{};
        std::uint16_t jitterMs{};
        std::uint16_t rttMs{};
        std::uint32_t bitrateBps{};
    };

    void SendReceiverReports(const std::uint64_t nowMs) {
        if (negotiatedVersion.load() < 5 || (serverCapabilities.load() & protocol::kCapabilityStats) == 0) return;
        std::vector<PendingReport> reports;
        {
            std::lock_guard lock(peersMutex);
            for (auto& [id, peer] : peers) {
                if (peer.video.Started()) {
                    const auto sample = peer.video.Sample(nowMs);
                    peer.lossFraction = sample.lossFraction;
                    peer.jitterMs = sample.jitterMs;
                    peer.bitrateBps = sample.bitrateBps;
                    peer.hasVideo = true;
                    reports.push_back({id, static_cast<std::uint8_t>(MediaType::Video), sample.highestSequence,
                                       static_cast<std::uint32_t>((std::min)(sample.received, static_cast<std::uint64_t>(UINT32_MAX))),
                                       static_cast<std::uint32_t>((std::min)(sample.lost, static_cast<std::uint64_t>(UINT32_MAX))),
                                       static_cast<std::uint16_t>((std::min)(sample.jitterMs, 60000.0)),
                                       static_cast<std::uint16_t>((std::max)(0.0, (std::min)(peer.rttMs, 60000.0))),
                                       static_cast<std::uint32_t>((std::min)(sample.bitrateBps, 4.0e9))});
                }
                if (peer.audio.Started()) {
                    const auto sample = peer.audio.Sample(nowMs);
                    if (!peer.hasVideo) {
                        peer.lossFraction = sample.lossFraction;
                        peer.jitterMs = sample.jitterMs;
                        peer.bitrateBps = sample.bitrateBps;
                    }
                    peer.hasAudio = true;
                    reports.push_back({id, static_cast<std::uint8_t>(MediaType::Audio), sample.highestSequence,
                                       static_cast<std::uint32_t>((std::min)(sample.received, static_cast<std::uint64_t>(UINT32_MAX))),
                                       static_cast<std::uint32_t>((std::min)(sample.lost, static_cast<std::uint64_t>(UINT32_MAX))),
                                       static_cast<std::uint16_t>((std::min)(sample.jitterMs, 60000.0)),
                                       static_cast<std::uint16_t>((std::max)(0.0, (std::min)(peer.rttMs, 60000.0))),
                                       static_cast<std::uint32_t>((std::min)(sample.bitrateBps, 4.0e9))});
                }
            }
        }
        for (const auto& report : reports) {
            protocol::Writer writer;
            writer.U32(report.target);
            writer.U8(report.stream);
            writer.U32(report.highest);
            writer.U32(report.received);
            writer.U32(report.lost);
            writer.U16(report.jitterMs);
            writer.U16(report.rttMs);
            writer.U32(report.bitrateBps);
            SendControlWorker(ControlType::ReceiverReport, writer.Data());
        }
    }

    void SendPings() {
        if (sessionId.load() == 0 || negotiatedVersion.load() < 5) return;
        std::vector<std::uint32_t> targets;
        targets.push_back(0); // server RTT
        {
            std::lock_guard lock(peersMutex);
            for (const auto& [id, peer] : peers) {
                (void)peer;
                targets.push_back(id);
            }
        }
        const auto now = NowMilliseconds();
        {
            std::lock_guard lock(pingMutex);
            for (auto it = pendingPings.begin(); it != pendingPings.end();) {
                if (now - it->second.sentMs > 10000) it = pendingPings.erase(it);
                else ++it;
            }
        }
        for (const auto target : targets) {
            const auto nonce = nextPingNonce.fetch_add(1);
            {
                std::lock_guard lock(pingMutex);
                pendingPings[nonce] = PingEntry{target, now};
            }
            protocol::Writer writer;
            writer.U32(target);
            writer.U64(nonce);
            SendControlWorker(ControlType::Ping, writer.Data());
        }
    }

    void EvaluateTransport(const std::uint64_t connectedSinceMs) {
        if (forceTcpMedia.load()) return;
        const auto now = NowMilliseconds();
        const auto negotiated = negotiatedVersion.load();
        const auto capabilities = serverCapabilities.load();
        if (negotiated < 5 || (capabilities & protocol::kCapabilityTcpMedia) == 0) return;

        const auto lastEcho = lastUdpEchoMs.load();
        if (!useTcpMedia.load()) {
            if (lastEcho == 0) {
                if (now - connectedSinceMs >= static_cast<std::uint64_t>(kUdpProbeTimeout.count())) {
                    useTcpMedia.store(true);
                    EmitTransport();
                }
            } else if (now - lastEcho >= static_cast<std::uint64_t>(kUdpEchoTimeout.count())) {
                useTcpMedia.store(true);
                EmitTransport();
            }
        } else if (lastEcho != 0 && now - lastEcho < 2000) {
            // UDP recovered: prefer it again.
            useTcpMedia.store(false);
            EmitTransport();
        }
    }

    // Returns false when the connection ended unexpectedly (so Run can emit a
    // diagnostic); stopping is handled without an error.
    bool ReceiveLoop() {
        std::vector<std::uint8_t> stream;
        const auto connectedSince = NowMilliseconds();
        auto nextKeepalive = std::chrono::steady_clock::now();
        auto nextReports = std::chrono::steady_clock::now() + kReportInterval;
        auto nextPings = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        auto nextNack = std::chrono::steady_clock::now();
        while (!stopping.load()) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= nextKeepalive) {
                nextKeepalive = SendKeepaliveInternal()
                    ? now + kKeepaliveInterval
                    : now + std::chrono::milliseconds(500);
            }
            if (now >= nextReports) {
                SendReceiverReports(NowMilliseconds());
                nextReports = now + kReportInterval;
            }
            if (now >= nextPings) {
                SendPings();
                nextPings = now + kPingInterval;
            }
            if (now >= nextNack) {
                FlushNacks();
                FlushKeyframeRequests();
                nextNack = now + kNackInterval;
            }
            EvaluateTransport(connectedSince);

            SOCKET tcp = INVALID_SOCKET;
            SOCKET udp = INVALID_SOCKET;
            {
                std::lock_guard lock(socketMutex);
                tcp = tcpSocket;
                udp = udpSocket;
            }
            if (tcp == INVALID_SOCKET || udp == INVALID_SOCKET) return false;

            DrainOutbound();

            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(tcp, &readable);
            FD_SET(udp, &readable);
            fd_set writable;
            FD_ZERO(&writable);
            const bool wantsWrite = HasOutbound();
            if (wantsWrite) FD_SET(tcp, &writable);
            // With TCP media active voice shares the tunnel, so keep the poll
            // interval short; a 100 ms sleep would become audible latency.
            const bool tcpActive = TcpMediaActive();
            timeval timeout{0, tcpActive || wantsWrite ? 5000 : 100000};
            const int selected = select(0, &readable, wantsWrite ? &writable : nullptr, nullptr, &timeout);
            if (selected == SOCKET_ERROR) return false;
            if (selected == 0) continue;

            if (FD_ISSET(udp, &readable)) HandleMedia(udp);
            if (wantsWrite && FD_ISSET(tcp, &writable)) DrainOutbound();
            if (FD_ISSET(tcp, &readable)) {
                std::array<std::uint8_t, 8192> input{};
                const int received = recv(tcp, reinterpret_cast<char*>(input.data()), static_cast<int>(input.size()), 0);
                if (received <= 0) return false;
                stream.insert(stream.end(), input.begin(), input.begin() + received);
                while (const auto message = protocol::TryReadControl(stream)) HandleControl(*message);
            }
        }
        return false;
    }

    void ResetSessionState() {
        sessionId.store(0);
        negotiatedVersion.store(protocol::kProtocolVersion);
        serverCapabilities.store(0);
        useTcpMedia.store(false);
        udpVerified.store(false);
        companionNeeded.store(true);
        lastUdpEchoMs.store(0);
        serverRttMs.store(-1.0);
        outboundLoss.store(0.0);
        outboundRttMs.store(-1.0);
        {
            std::lock_guard lock(peersMutex);
            peers.clear();
            pendingNack.clear();
            pendingKeyframe.clear();
        }
        {
            std::lock_guard lock(txMutex);
            txVideoBuffer.clear();
        }
        {
            std::lock_guard lock(outboundMutex);
            outbound.Clear();
        }
        {
            std::lock_guard lock(pingMutex);
            pendingPings.clear();
        }
    }

    void Run() {
        ReconnectPolicy policy(kInitialBackoffMs, kMaxBackoffMs);
        while (!stopping.load()) {
            if (!CreateSockets()) {
                if (!config.autoReconnect) {
                    EmitState(ConnectionState::Disconnected);
                    break;
                }
                const int delay = policy.NextDelayMs();
                EmitState(ConnectionState::Reconnecting, static_cast<std::uint32_t>(policy.attempts()));
                SleepWhileRunning(delay);
                continue;
            }
            policy.Reset();
            EmitState(ConnectionState::Connected);
            const bool disconnectedUnexpectedly = ReceiveLoop();
            CloseSockets();
            ResetSessionState();
            if (stopping.load()) break;
            if (disconnectedUnexpectedly) EmitError("Connection to the server was lost");
            if (!config.autoReconnect) {
                EmitState(ConnectionState::Disconnected);
                break;
            }
            const int delay = policy.NextDelayMs();
            EmitState(ConnectionState::Reconnecting, static_cast<std::uint32_t>(policy.attempts()));
            SleepWhileRunning(delay);
        }
        CloseSockets();
        ResetSessionState();
        running.store(false);
    }

    bool Start(const NetworkConfig& cfg, std::string& error) {
        if (running.load()) {
            error = "Network client is already running";
            return false;
        }
        if (cfg.host.empty()) {
            error = "Server host must not be empty";
            return false;
        }
        if (cfg.port == 0) {
            error = "Server port must not be zero";
            return false;
        }
        if (cfg.nickname.empty() || cfg.nickname.size() > 32) {
            error = "Nickname must contain 1 to 32 bytes";
            return false;
        }
        if (cfg.token.size() > 128) {
            error = "Token must contain at most 128 bytes";
            return false;
        }
        if (thread.joinable()) thread.join();

        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
            error = "WSAStartup failed";
            return false;
        }
        wsaStarted.store(true);
        config = cfg;
        forceTcpMedia.store(cfg.forceTcpMedia);
        stopping.store(false);
        ResetSessionState();
        nextRequestId.store(1);
        events.Clear();
        EmitState(ConnectionState::Connecting);
        running.store(true);
        thread = std::thread([this] { Run(); });
        error.clear();
        return true;
    }

    void Stop() {
        running.store(false);
        stopping.store(true);
        if (thread.joinable()) thread.join();
        CloseSockets();
        ResetSessionState();
        stopping.store(false);
        if (wsaStarted.exchange(false)) WSACleanup();
        if (state.exchange(ConnectionState::Disconnected) != ConnectionState::Disconnected) {
            events.Push(MakeStateEvent(ConnectionState::Disconnected));
        }
    }
};

NetworkClient::NetworkClient() : impl_(std::make_unique<Impl>()) {}
NetworkClient::~NetworkClient() = default;

bool NetworkClient::Start(const NetworkConfig& config, std::string& error) { return impl_->Start(config, error); }
void NetworkClient::Stop() { impl_->Stop(); }
bool NetworkClient::IsRunning() const noexcept { return impl_->running.load(); }
ConnectionState NetworkClient::State() const noexcept { return impl_->state.load(); }
std::uint32_t NetworkClient::SessionId() const noexcept { return impl_->sessionId.load(); }

bool NetworkClient::SendControl(const ControlType type, const std::span<const std::uint8_t> payload) {
    return impl_->SendControlInternal(type, payload);
}

bool NetworkClient::SendAudio(const std::uint32_t sequence, const std::uint64_t timestamp, const std::span<const std::uint8_t> payload,
                              const bool systemAudio) {
    if (!impl_->running.load() || payload.empty() || payload.size() > protocol::kMaxMediaPayload) return false;
    const auto ownId = impl_->sessionId.load();
    if (ownId == 0) return false;
    const auto flags = static_cast<std::uint8_t>(systemAudio ? protocol::kMediaFlagSystemAudio : 0);
    const protocol::MediaHeader header{MediaType::Audio, ownId, sequence, timestamp, static_cast<std::uint16_t>(payload.size()), flags};
    const auto headerBytes = protocol::EncodeMediaHeader(header);
    if (headerBytes.empty()) return false;
    std::vector<std::uint8_t> packet = headerBytes;
    packet.insert(packet.end(), payload.begin(), payload.end());
    return impl_->SendMediaPacket(packet, false);
}

bool NetworkClient::SendKeepalive() { return impl_->SendKeepaliveInternal(); }

bool NetworkClient::SendVideo(const std::uint32_t sequence, const std::uint64_t timestamp, const std::uint8_t flags,
                              const std::uint32_t frameId, const std::uint16_t fragmentIndex,
                              const std::uint16_t fragmentCount, const std::span<const std::uint8_t> payload) {
    if (!impl_->running.load() || payload.size() > protocol::kMaxMediaPayload) return false;
    const auto ownId = impl_->sessionId.load();
    if (ownId == 0) return false;
    const protocol::MediaHeader header{MediaType::Video, ownId, sequence, timestamp,
                                       static_cast<std::uint16_t>(payload.size()), flags, frameId,
                                       fragmentIndex, fragmentCount};
    const auto headerBytes = protocol::EncodeMediaHeader(header);
    if (headerBytes.empty()) return false;
    std::vector<std::uint8_t> packet = headerBytes;
    packet.insert(packet.end(), payload.begin(), payload.end());
    impl_->StoreTxVideoPacket(sequence, packet);
    return impl_->SendMediaPacket(packet, true);
}

bool NetworkClient::RequestKeyframe(const std::uint32_t targetSessionId) {
    protocol::Writer writer;
    writer.U32(targetSessionId);
    const bool sent = SendControl(ControlType::RequestKeyframe, writer.Data());
    if (sent) impl_->keyframeRequests.fetch_add(1);
    return sent;
}

bool NetworkClient::SendChat(const std::string_view text) {
    if (text.empty() || text.size() > 1000) return false;
    protocol::Writer writer;
    if (!writer.String(std::string(text), 1000)) return false;
    return SendControl(ControlType::ChatMessage, writer.Data());
}

bool NetworkClient::SendTyping() {
    return SendControl(ControlType::Typing, {});
}

void NetworkClient::SetAudioSink(MediaSink sink) {
    std::lock_guard lock(impl_->sinkMutex);
    impl_->audioSink = std::move(sink);
}

void NetworkClient::SetVideoSink(MediaSink sink) {
    std::lock_guard lock(impl_->sinkMutex);
    impl_->videoSink = std::move(sink);
}

void NetworkClient::SetForceTcpMedia(const bool force) {
    const bool previous = impl_->TcpMediaActive();
    impl_->forceTcpMedia.store(force);
    if (force) impl_->useTcpMedia.store(false);
    if (previous != impl_->TcpMediaActive()) impl_->EmitTransport();
}

bool NetworkClient::ForceTcpMedia() const noexcept { return impl_->forceTcpMedia.load(); }
bool NetworkClient::TcpMediaActive() const noexcept { return impl_->TcpMediaActive(); }

bool NetworkClient::ServerSupportsH264() const noexcept {
    return impl_->negotiatedVersion.load() >= 5 &&
           (impl_->serverCapabilities.load() & protocol::kCapabilityH264) != 0;
}

bool NetworkClient::CompanionNeeded() const noexcept { return impl_->companionNeeded.load(); }

std::uint16_t NetworkClient::NegotiatedVersion() const noexcept { return impl_->negotiatedVersion.load(); }

NetworkSummary NetworkClient::Snapshot() const {
    NetworkSummary summary;
    summary.running = impl_->running.load();
    summary.udpVerified = impl_->udpVerified.load();
    summary.tcpMedia = impl_->TcpMediaActive();
    summary.protocolVersion = impl_->negotiatedVersion.load();
    summary.serverRttMs = impl_->serverRttMs.load();
    summary.outboundLoss = impl_->outboundLoss.load();
    summary.bytesSent = impl_->bytesSent.load();
    summary.bytesReceived = impl_->bytesReceived.load();
    summary.nacksSent = impl_->nacksSent.load();
    summary.retransmits = impl_->retransmits.load();
    summary.keyframeRequests = impl_->keyframeRequests.load();
    {
        std::lock_guard lock(impl_->outboundMutex);
        summary.outboundQueueBytes = impl_->outbound.Bytes();
        summary.outboundQueueMessages = impl_->outbound.MessageCount();
        summary.outboundDroppedMessages = impl_->outbound.DroppedMessages();
        summary.outboundDroppedBytes = impl_->outbound.DroppedBytes();
    }
    std::lock_guard lock(impl_->peersMutex);
    summary.peers.reserve(impl_->peers.size());
    for (const auto& [id, peer] : impl_->peers) {
        summary.peers.push_back({id, peer.rttMs, peer.lossFraction, peer.jitterMs, peer.bitrateBps,
                                 peer.hasVideo, peer.hasAudio});
    }
    return summary;
}

std::optional<NetworkEvent> NetworkClient::TryPopEvent() { return impl_->events.TryPop(); }
std::vector<NetworkEvent> NetworkClient::PopEvents() { return impl_->events.PopAll(); }

} // namespace vibez::client
