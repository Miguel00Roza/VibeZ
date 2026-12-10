#include "server/src/WebServer.hpp"

#include "common/net/SocketCompat.hpp"
#include "server/src/WebPage.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

namespace vibez::server {
namespace {

constexpr std::size_t kMaxRequestBytes = 8 * 1024;
constexpr std::size_t kMaxTargetLength = 2048;
constexpr int kIoTimeoutMs = 5000;
constexpr auto kFrameWait = std::chrono::milliseconds(500);
constexpr std::string_view kBoundary = "vibezframe";
constexpr std::size_t kDefaultMaxViewers = 16;

struct Request {
    std::string method;
    std::string target;
    bool head{};
};

enum class ReadResult { Ok, Malformed, Closed };

void ConfigureSocket(const net::SocketHandle socket) {
    net::SetRecvTimeout(socket, kIoTimeoutMs);
    net::SetSendTimeout(socket, kIoTimeoutMs);
    net::SetSockOptInt(socket, IPPROTO_TCP, TCP_NODELAY, 1);
}

bool SendAll(const net::SocketHandle socket, const void* data, const std::size_t size) {
    const auto* bytes = static_cast<const char*>(data);
    std::size_t sent{};
    while (sent < size) {
        const int result = net::SendBytes(socket, bytes + sent, size - sent, net::SendFlags());
        if (result <= 0) return false;
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

bool SendText(const net::SocketHandle socket, const std::string_view text) {
    return SendAll(socket, text.data(), text.size());
}

std::string StatusLine(const int code) {
    switch (code) {
    case 200: return "200 OK";
    case 204: return "204 No Content";
    case 400: return "400 Bad Request";
    case 404: return "404 Not Found";
    case 405: return "405 Method Not Allowed";
    case 503: return "503 Service Unavailable";
    default: return "500 Internal Server Error";
    }
}

std::string Response(const int code, const std::string_view contentType, const std::size_t length,
                     const std::string_view extraHeaders = {}) {
    std::string header = "HTTP/1.1 " + StatusLine(code) + "\r\n";
    if (!contentType.empty()) {
        header += "Content-Type: ";
        header.append(contentType);
        header += "\r\n";
    }
    header += "Content-Length: " + std::to_string(length) + "\r\n";
    header += "Cache-Control: no-store, no-cache, must-revalidate\r\n";
    header += "Pragma: no-cache\r\n";
    header += "Connection: close\r\n";
    header += "X-Content-Type-Options: nosniff\r\n";
    header.append(extraHeaders);
    header += "\r\n";
    return header;
}

std::string StreamHeaders() {
    std::string header = "HTTP/1.1 200 OK\r\n";
    header += "Content-Type: multipart/x-mixed-replace; boundary=";
    header.append(kBoundary);
    header += "\r\n";
    header += "Cache-Control: no-store, no-cache, must-revalidate\r\n";
    header += "Pragma: no-cache\r\n";
    header += "Connection: close\r\n";
    header += "X-Accel-Buffering: no\r\n";
    header += "X-Content-Type-Options: nosniff\r\n";
    header += "\r\n";
    return header;
}

// Raw little-endian PCM16, 48 kHz, mono. The browser guards against drift with
// a scheduled buffer; the server only forwards what the sharer encoded.
std::string PcmHeaders() {
    std::string header = "HTTP/1.1 200 OK\r\n";
    header += "Content-Type: audio/L16;rate=48000;channels=1\r\n";
    header += "Cache-Control: no-store, no-cache, must-revalidate\r\n";
    header += "Pragma: no-cache\r\n";
    header += "Connection: close\r\n";
    header += "X-Content-Type-Options: nosniff\r\n";
    header += "\r\n";
    return header;
}

bool IsMethodToken(const std::string_view method) {
    return !method.empty() && method.size() <= 16 &&
           std::all_of(method.begin(), method.end(), [](const char character) { return character >= 'A' && character <= 'Z'; });
}

ReadResult ReadRequest(const net::SocketHandle socket, Request& request) {
    std::string buffer;
    buffer.reserve(1024);
    std::array<char, 1024> chunk{};
    while (true) {
        const int received = net::RecvBytes(socket, chunk.data(), chunk.size(), 0);
        if (received <= 0) return ReadResult::Closed;
        buffer.append(chunk.data(), static_cast<std::size_t>(received));
        const auto headerEnd = buffer.find("\r\n\r\n");
        if (headerEnd != std::string::npos) {
            const auto lineEnd = buffer.find("\r\n");
            if (lineEnd == std::string::npos || lineEnd == 0) return ReadResult::Malformed;
            const std::string_view line(buffer.data(), lineEnd);
            const auto firstSpace = line.find(' ');
            const auto secondSpace = firstSpace == std::string_view::npos
                                         ? std::string_view::npos
                                         : line.find(' ', firstSpace + 1);
            if (firstSpace == std::string_view::npos || secondSpace == std::string_view::npos) return ReadResult::Malformed;
            const auto method = line.substr(0, firstSpace);
            const auto target = line.substr(firstSpace + 1, secondSpace - firstSpace - 1);
            const auto version = line.substr(secondSpace + 1);
            if (!IsMethodToken(method)) return ReadResult::Malformed;
            if (version != "HTTP/1.1" && version != "HTTP/1.0") return ReadResult::Malformed;
            // Absolute-form targets are not needed and would only widen the
            // parsing surface of this small server.
            if (target.empty() || target.size() > kMaxTargetLength || target.front() != '/') return ReadResult::Malformed;
            request.method.assign(method);
            request.target.assign(target);
            request.head = method == "HEAD";
            return ReadResult::Ok;
        }
        if (buffer.size() > kMaxRequestBytes) return ReadResult::Malformed;
    }
}

std::optional<std::uint32_t> QuerySession(const std::string_view query) {
    const auto position = query.find("session=");
    if (position == std::string_view::npos) return std::nullopt;
    auto value = query.substr(position + 8);
    if (const auto end = value.find('&'); end != std::string_view::npos) value = value.substr(0, end);
    if (value.empty()) return std::nullopt;
    std::uint32_t session{};
    const auto [pointer, error] = std::from_chars(value.data(), value.data() + value.size(), session);
    if (error != std::errc{} || pointer != value.data() + value.size()) return std::nullopt;
    return session;
}

std::string JsonEscape(const std::string_view text) {
    std::string result;
    result.reserve(text.size() + 8);
    for (const unsigned char character : text) {
        switch (character) {
        case '"': result += "\\\""; break;
        case '\\': result += "\\\\"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        default:
            if (character < 0x20) {
                char buffer[8]{};
                std::snprintf(buffer, sizeof(buffer), "\\u%04X", character);
                result += buffer;
            } else {
                result += static_cast<char>(character);
            }
        }
    }
    return result;
}

std::string Base64Encode(const std::span<const std::uint8_t> data) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    result.reserve((data.size() + 2) / 3 * 4);
    std::size_t index = 0;
    while (index + 3 <= data.size()) {
        const auto value = (static_cast<std::uint32_t>(data[index]) << 16) |
                           (static_cast<std::uint32_t>(data[index + 1]) << 8) |
                           static_cast<std::uint32_t>(data[index + 2]);
        result.push_back(kAlphabet[(value >> 18) & 0x3F]);
        result.push_back(kAlphabet[(value >> 12) & 0x3F]);
        result.push_back(kAlphabet[(value >> 6) & 0x3F]);
        result.push_back(kAlphabet[value & 0x3F]);
        index += 3;
    }
    const auto remaining = data.size() - index;
    if (remaining == 1) {
        const auto value = static_cast<std::uint32_t>(data[index]) << 16;
        result.push_back(kAlphabet[(value >> 18) & 0x3F]);
        result.push_back(kAlphabet[(value >> 12) & 0x3F]);
        result += "==";
    } else if (remaining == 2) {
        const auto value = (static_cast<std::uint32_t>(data[index]) << 16) |
                           (static_cast<std::uint32_t>(data[index + 1]) << 8);
        result.push_back(kAlphabet[(value >> 18) & 0x3F]);
        result.push_back(kAlphabet[(value >> 12) & 0x3F]);
        result.push_back(kAlphabet[(value >> 6) & 0x3F]);
        result.push_back('=');
    }
    return result;
}

// H.264 route: no transfer framing beyond the connection itself. Each access
// unit is `flags(1) length(4 BE) timestampUs(8 BE) payload`, so a browser can
// parse the stream without a demuxer. `flags` bit 0 marks a keyframe.
std::string H264Headers() {
    std::string header = "HTTP/1.1 200 OK\r\n";
    header += "Content-Type: application/octet-stream\r\n";
    header += "Cache-Control: no-store, no-cache, must-revalidate\r\n";
    header += "Pragma: no-cache\r\n";
    header += "Connection: close\r\n";
    header += "X-Content-Type-Options: nosniff\r\n";
    header += "\r\n";
    return header;
}

void AppendBe32(std::array<std::uint8_t, 13>& buffer, const std::size_t offset, const std::uint32_t value) {
    buffer[offset] = static_cast<std::uint8_t>(value >> 24);
    buffer[offset + 1] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    buffer[offset + 2] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    buffer[offset + 3] = static_cast<std::uint8_t>(value & 0xFF);
}

void AppendBe64(std::array<std::uint8_t, 13>& buffer, const std::size_t offset, const std::uint64_t value) {
    for (int index = 0; index < 8; ++index) {
        buffer[offset + index] = static_cast<std::uint8_t>((value >> ((7 - index) * 8)) & 0xFF);
    }
}

std::string StreamsJson(const std::vector<StreamInfo>& streams, const std::size_t viewers,
                        const std::size_t listeners, const SystemAudioHub& audio) {
    std::string json = "{\"viewers\":" + std::to_string(viewers) + ",\"listeners\":" + std::to_string(listeners) +
                       ",\"streams\":[";
    bool first = true;
    for (const auto& stream : streams) {
        if (!first) json += ',';
        first = false;
        char fps[32]{};
        std::snprintf(fps, sizeof(fps), "%.1f", stream.fps);
        json += "{\"id\":" + std::to_string(stream.id);
        json += ",\"name\":\"" + JsonEscape(stream.name) + "\"";
        json += ",\"channelId\":" + std::to_string(stream.channelId);
        json += ",\"channel\":\"" + JsonEscape(stream.channel) + "\"";
        json += ",\"width\":" + std::to_string(stream.width);
        json += ",\"height\":" + std::to_string(stream.height);
        json += ",\"fps\":" + std::string(fps);
        json += ",\"h264\":";
        json += stream.h264 ? "true" : "false";
        json += ",\"audio\":";
        json += audio.HasRecentAudio(stream.id) ? "true" : "false";
        json += "}";
    }
    json += "]}";
    return json;
}

bool PeerClosed(const net::SocketHandle socket) {
    if (net::SelectReadable(socket, 0) <= 0) return false;
    char byte{};
    const int received = net::RecvBytes(socket, &byte, 1, MSG_PEEK);
    if (received == 0) return true;
    if (received < 0) return net::IsConnectionReset(net::LastSocketError());
    return false;
}

} // namespace

struct WebServer::Impl {
    std::shared_ptr<ScreenStreamHub> hub;
    std::shared_ptr<SystemAudioHub> audio;
    std::atomic<net::SocketHandle> listener{net::kInvalidSocket};
    std::atomic<std::uint16_t> port{0};
    std::atomic_bool stopping{false};
    std::atomic<int> viewers{0};
    std::atomic<int> listeners{0};
    std::atomic<int> activeConnections{0};
    std::size_t maxViewers{kDefaultMaxViewers};
    std::thread acceptThread;
    std::mutex connectionsMutex;
    std::condition_variable idle;
    std::unordered_set<net::SocketHandle> connections;

    void AcceptLoop(const std::shared_ptr<Impl>& self) {
        while (!stopping.load()) {
            const auto server = listener.load();
            if (server == net::kInvalidSocket) break;
            if (net::SelectReadable(server, 200) <= 0) continue;

            sockaddr_in remote{};
            net::SocketLength size = sizeof(remote);
            const auto client = ::accept(server, reinterpret_cast<sockaddr*>(&remote), &size);
            if (client == net::kInvalidSocket) continue;
            {
                std::lock_guard lock(connectionsMutex);
                connections.insert(client);
            }
            activeConnections.fetch_add(1);
            std::thread([self, client] { self->HandleConnection(self, client); }).detach();
        }
    }

    void Finish(const net::SocketHandle socket) {
        net::CloseSocket(socket);
        {
            std::lock_guard lock(connectionsMutex);
            connections.erase(socket);
        }
        activeConnections.fetch_sub(1);
        idle.notify_all();
    }

    void HandleConnection(const std::shared_ptr<Impl>& self, const net::SocketHandle socket) {
        ConfigureSocket(socket);
        Request request;
        const auto result = ReadRequest(socket, request);
        if (result == ReadResult::Ok) {
            Route(socket, request);
        } else if (result == ReadResult::Malformed) {
            const std::string body = "Bad request.";
            SendText(socket, Response(400, "text/plain; charset=utf-8", body.size()));
            SendText(socket, body);
        }
        self->Finish(socket);
    }

    void Route(const net::SocketHandle socket, const Request& request) {
        if (request.method != "GET" && request.method != "HEAD") {
            const std::string body = "Method not allowed.";
            SendText(socket, Response(405, "text/plain; charset=utf-8", body.size(), "Allow: GET, HEAD\r\n"));
            if (!request.head) SendText(socket, body);
            return;
        }

        const auto queryPosition = request.target.find('?');
        const std::string_view target(request.target);
        const std::string_view path = target.substr(0, queryPosition);
        const std::string_view query = queryPosition == std::string::npos
                                           ? std::string_view{}
                                           : target.substr(queryPosition + 1);
        const std::uint32_t session = QuerySession(query).value_or(0);

        if (path == "/" || path == "/index.html") {
            SendText(socket, Response(200, "text/html; charset=utf-8", kWebPageHtml.size()));
            if (!request.head) SendText(socket, kWebPageHtml);
            return;
        }
        if (path == "/api/streams") {
            const auto json = StreamsJson(hub->Streams(), static_cast<std::size_t>(viewers.load()),
                                          static_cast<std::size_t>(listeners.load()), *audio);
            SendText(socket, Response(200, "application/json; charset=utf-8", json.size()));
            if (!request.head) SendText(socket, json);
            return;
        }
        if (path == "/api/h264") {
            const auto format = hub->H264FormatFor(session);
            if (!format) {
                // Nobody produced a keyframe yet. Nudge the sender; the page
                // retries briefly and then falls back to MJPEG.
                hub->RequestKeyframe(session);
                const std::string body = "H.264 is not available yet.";
                SendText(socket, Response(503, "text/plain; charset=utf-8", body.size()));
                if (!request.head) SendText(socket, body);
                return;
            }
            std::string json = "{\"available\":true,\"sessionId\":" + std::to_string(format->sessionId);
            json += ",\"codec\":\"" + JsonEscape(format->codec) + "\"";
            json += ",\"width\":" + std::to_string(format->width);
            json += ",\"height\":" + std::to_string(format->height);
            char fps[32]{};
            std::snprintf(fps, sizeof(fps), "%.1f", format->fps);
            json += ",\"fps\":" + std::string(fps);
            json += ",\"description\":\"" +
                    Base64Encode(std::span<const std::uint8_t>(format->avcC.data(), format->avcC.size())) + "\"}";
            SendText(socket, Response(200, "application/json; charset=utf-8", json.size()));
            if (!request.head) SendText(socket, json);
            return;
        }
        if (path == "/snapshot.jpg") {
            const auto frame = hub->LatestFrame(session);
            if (!frame || !frame->jpeg || frame->jpeg->empty()) {
                const std::string body = "No screen is being shared right now.";
                SendText(socket, Response(503, "text/plain; charset=utf-8", body.size()));
                if (!request.head) SendText(socket, body);
                return;
            }
            SendText(socket, Response(200, "image/jpeg", frame->jpeg->size()));
            if (!request.head) SendAll(socket, frame->jpeg->data(), frame->jpeg->size());
            return;
        }
        if (path == "/stream.mjpeg") {
            SendStream(socket, session, request.head);
            return;
        }
        if (path == "/stream.h264") {
            SendH264Stream(socket, session, request.head);
            return;
        }
        if (path == "/audio.pcm") {
            SendAudio(socket, session, request.head);
            return;
        }
        if (path == "/favicon.ico") {
            SendText(socket, Response(204, {}, 0));
            return;
        }

        const std::string body = "<!doctype html><meta charset=\"utf-8\"><title>VibeZ</title>"
                                 "<p>Not found. Open <a href=\"/\">the viewer</a>.</p>";
        SendText(socket, Response(404, "text/html; charset=utf-8", body.size()));
        if (!request.head) SendText(socket, body);
    }

    void SendStream(const net::SocketHandle socket, const std::uint32_t session, const bool head) {
        int current = viewers.load();
        while (current < static_cast<int>(maxViewers) &&
               !viewers.compare_exchange_weak(current, current + 1)) {
        }
        if (current >= static_cast<int>(maxViewers)) {
            const std::string body = "Too many viewers. Try again in a moment.";
            SendText(socket, Response(503, "text/plain; charset=utf-8", body.size()));
            if (!head) SendText(socket, body);
            return;
        }

        SendText(socket, StreamHeaders());
        if (head) {
            viewers.fetch_sub(1);
            return;
        }
        struct ViewerGuard {
            std::atomic<int>& viewers;
            ~ViewerGuard() { viewers.fetch_sub(1); }
        } guard{viewers};

        if (!SendText(socket, "--" + std::string(kBoundary) + "\r\n")) return;

        std::uint64_t lastGeneration = 0;
        while (!stopping.load()) {
            const auto frame = hub->WaitForFrame(session, lastGeneration, kFrameWait);
            if (stopping.load()) break;
            if (!frame) {
                // No frame within the timeout: drop the connection when the
                // browser went away, otherwise keep waiting for a stream.
                if (PeerClosed(socket)) break;
                continue;
            }
            lastGeneration = frame->generation;
            if (!frame->jpeg || frame->jpeg->empty()) continue;
            const auto partHeader = "Content-Type: image/jpeg\r\nContent-Length: " +
                                    std::to_string(frame->jpeg->size()) + "\r\n\r\n";
            if (!SendText(socket, partHeader)) break;
            if (!SendAll(socket, frame->jpeg->data(), frame->jpeg->size())) break;
            if (!SendText(socket, "\r\n--" + std::string(kBoundary) + "\r\n")) break;
        }
    }

    // Browser H.264 route. It starts on an IDR request and skips deltas until a
    // keyframe arrives, then drops a corrupt chain instead of sending frames a
    // decoder cannot reference after a loss.
    void SendH264Stream(const net::SocketHandle socket, const std::uint32_t session, const bool head) {
        int current = viewers.load();
        while (current < static_cast<int>(maxViewers) &&
               !viewers.compare_exchange_weak(current, current + 1)) {
        }
        if (current >= static_cast<int>(maxViewers)) {
            const std::string body = "Too many viewers. Try again in a moment.";
            SendText(socket, Response(503, "text/plain; charset=utf-8", body.size()));
            if (!head) SendText(socket, body);
            return;
        }

        const auto format = hub->H264FormatFor(session);
        if (!format) {
            viewers.fetch_sub(1);
            hub->RequestKeyframe(session);
            const std::string body = "H.264 is not available yet.";
            SendText(socket, Response(503, "text/plain; charset=utf-8", body.size()));
            if (!head) SendText(socket, body);
            return;
        }
        hub->RequestKeyframe(format->sessionId);

        SendText(socket, H264Headers());
        if (head) {
            viewers.fetch_sub(1);
            return;
        }
        struct ViewerGuard {
            std::atomic<int>& viewers;
            ~ViewerGuard() { viewers.fetch_sub(1); }
        } guard{viewers};

        std::uint64_t lastGeneration = 0;
        std::uint64_t lastSequence = 0;
        bool haveKeyframe = false;
        while (!stopping.load()) {
            const auto frame = hub->WaitForH264Frame(format->sessionId, lastGeneration, kFrameWait);
            if (stopping.load()) break;
            if (!frame) {
                if (!haveKeyframe) hub->RequestKeyframe(format->sessionId);
                if (PeerClosed(socket)) break;
                continue;
            }
            lastGeneration = frame->generation;
            if (!frame->sample || frame->sample->empty()) continue;

            // A jump in the per-session sequence means this viewer's own
            // backpressure made the hub skip frames; `discontinuity` means the
            // relay itself lost or dropped part of the chain. Either way, a
            // delta frame can no longer be decoded.
            const bool skipped = lastSequence != 0 && frame->sequence != lastSequence + 1;
            if ((frame->discontinuity || skipped) && !frame->keyframe) {
                haveKeyframe = false;
                hub->RequestKeyframe(format->sessionId);
                continue;
            }
            if (frame->keyframe) {
                haveKeyframe = true;
            } else if (!haveKeyframe) {
                hub->RequestKeyframe(format->sessionId);
                continue;
            }

            if (frame->sample->size() > 0xFFFFFFFFu) {
                haveKeyframe = false;
                continue;
            }
            std::array<std::uint8_t, 13> header{};
            header[0] = frame->keyframe ? 1 : 0;
            AppendBe32(header, 1, static_cast<std::uint32_t>(frame->sample->size()));
            AppendBe64(header, 5, frame->timestampMs * 1000);
            if (!SendAll(socket, header.data(), header.size())) break;
            if (!SendAll(socket, frame->sample->data(), frame->sample->size())) break;
            lastSequence = frame->sequence;
        }
    }

    // Streams the shared-computer sound as raw PCM16. Audio connections do not
    // touch video frames, so a browser can listen even while the screen is
    // paused.
    void SendAudio(const net::SocketHandle socket, const std::uint32_t session, const bool head) {
        int current = listeners.load();
        while (current < static_cast<int>(maxViewers) &&
               !listeners.compare_exchange_weak(current, current + 1)) {
        }
        if (current >= static_cast<int>(maxViewers)) {
            const std::string body = "Too many listeners. Try again in a moment.";
            SendText(socket, Response(503, "text/plain; charset=utf-8", body.size()));
            if (!head) SendText(socket, body);
            return;
        }
        if (audio->Resolve(session) == 0) {
            listeners.fetch_sub(1);
            const std::string body = "No shared audio is available right now.";
            SendText(socket, Response(503, "text/plain; charset=utf-8", body.size()));
            if (!head) SendText(socket, body);
            return;
        }

        SendText(socket, PcmHeaders());
        if (head) {
            listeners.fetch_sub(1);
            return;
        }
        struct ListenerGuard {
            std::atomic<int>& listeners;
            ~ListenerGuard() { listeners.fetch_sub(1); }
        } guard{listeners};

        std::uint64_t cursor = SystemAudioHub::kLiveCursor;
        std::vector<std::int16_t> samples;
        while (!stopping.load()) {
            samples.clear();
            if (!audio->Read(session, cursor, samples, 4800, kFrameWait)) {
                if (stopping.load()) break;
                // The share ended or nobody is sharing yet: let the page
                // reconnect and show its waiting state.
                if (audio->Resolve(session) == 0) break;
                if (PeerClosed(socket)) break;
                continue;
            }
            if (samples.empty()) continue;
            if (!SendAll(socket, samples.data(), samples.size() * sizeof(std::int16_t))) break;
        }
    }
};

WebServer::WebServer(std::shared_ptr<ScreenStreamHub> hub, std::shared_ptr<SystemAudioHub> audio)
    : impl_(std::make_shared<Impl>()) {
    impl_->hub = std::move(hub);
    impl_->audio = std::move(audio);
}

WebServer::~WebServer() { Stop(); }

bool WebServer::Start(const WebServerConfig& config, std::string& error) {
    if (!impl_ || !impl_->hub || !impl_->audio) {
        error = "The web server has no media hub";
        return false;
    }
    impl_->maxViewers = config.maxViewers == 0 ? kDefaultMaxViewers : config.maxViewers;
    impl_->stopping.store(false);

    const auto listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == net::kInvalidSocket) {
        error = "Cannot create the web socket (error " + std::to_string(net::LastSocketError()) + ")";
        return false;
    }
    net::SetReuseAddress(listener);

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(config.port);
    if (!net::ParseIPv4(config.bindAddress, address.sin_addr)) {
        address.sin_addr.s_addr = htonl(INADDR_ANY);
    }
    if (::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == net::kSocketError ||
        ::listen(listener, SOMAXCONN) == net::kSocketError) {
        const auto code = net::LastSocketError();
        net::CloseSocket(listener);
        error = "Cannot bind the web server to " + config.bindAddress + ":" + std::to_string(config.port) +
                " (error " + std::to_string(code) + ")";
        return false;
    }

    sockaddr_in bound{};
    net::SocketLength size = sizeof(bound);
    impl_->port.store(::getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &size) == 0
                          ? ntohs(bound.sin_port)
                          : config.port);
    impl_->listener.store(listener);

    const std::shared_ptr<Impl> self = impl_;
    impl_->acceptThread = std::thread([self] { self->AcceptLoop(self); });
    return true;
}

void WebServer::Stop() {
    if (!impl_ || impl_->stopping.exchange(true)) return;

    if (const auto listener = impl_->listener.exchange(net::kInvalidSocket); listener != net::kInvalidSocket) {
        net::CloseSocket(listener);
    }
    {
        // Shutting the connection sockets down (instead of closing them here)
        // makes recv/send fail in the connection threads, which then close the
        // sockets themselves and cannot race with this function.
        std::lock_guard lock(impl_->connectionsMutex);
        for (const auto socket : impl_->connections) net::ShutdownBoth(socket);
    }
    if (impl_->acceptThread.joinable()) impl_->acceptThread.join();

    std::unique_lock lock(impl_->connectionsMutex);
    impl_->idle.wait_for(lock, std::chrono::seconds(3), [this] { return impl_->activeConnections.load() == 0; });
    impl_->port.store(0);
}

std::uint16_t WebServer::Port() const noexcept { return impl_ ? impl_->port.load() : 0; }
bool WebServer::Running() const noexcept { return impl_ && impl_->listener.load() != net::kInvalidSocket; }
std::size_t WebServer::Viewers() const noexcept { return impl_ ? static_cast<std::size_t>(impl_->viewers.load()) : 0; }
std::size_t WebServer::Listeners() const noexcept { return impl_ ? static_cast<std::size_t>(impl_->listeners.load()) : 0; }

} // namespace vibez::server
