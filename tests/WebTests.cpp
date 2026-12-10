#include "common/net/SocketCompat.hpp"
#include "common/protocol/Protocol.hpp"
#include "server/include/vibez/server/Server.hpp"
#include "server/src/ScreenStream.hpp"
#include "server/src/SystemAudio.hpp"
#include "server/src/WebServer.hpp"
#include "tests/TestSupport.hpp"

#include <opus.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace net = vibez::net;

using vibez::protocol::ControlType;
using vibez::protocol::MediaType;
using vibez::server::ScreenStreamHub;
using vibez::server::SessionInfo;
using vibez::server::SystemAudioHub;
using vibez::server::WebServer;
using vibez::server::WebServerConfig;

std::uint16_t BoundPort(const net::SocketHandle socket) {
    sockaddr_in address{};
    net::SocketLength size = sizeof(address);
    return ::getsockname(socket, reinterpret_cast<sockaddr*>(&address), &size) == 0 ? ntohs(address.sin_port) : 0;
}

std::uint16_t FindFreePort() {
    const auto socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == net::kInvalidSocket) return 0;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == net::kSocketError) {
        net::CloseSocket(socket);
        return 0;
    }
    const auto port = BoundPort(socket);
    net::CloseSocket(socket);
    return port;
}

std::vector<std::uint8_t> FakeJpeg(const std::size_t size, const std::uint8_t seed) {
    std::vector<std::uint8_t> data(size);
    for (std::size_t index = 0; index < data.size(); ++index) {
        data[index] = static_cast<std::uint8_t>(seed + index * 7);
    }
    if (data.size() >= 2) {
        data[0] = 0xFF;
        data[1] = 0xD8;
    }
    return data;
}

// Minimal Annex B access units. The hub does not decode them: it only needs
// the framing, the SPS profile bytes for the avcC box and the IDR NAL type.
std::vector<std::uint8_t> H264KeyframeData() {
    return {0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xE0, 0x1E, 0x8C, 0x68,
            0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80,
            0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x21, 0x00};
}

std::vector<std::uint8_t> H264DeltaData() {
    return {0x00, 0x00, 0x00, 0x01, 0x41, 0x9A, 0x22, 0x00, 0x11, 0x22};
}

std::vector<std::vector<std::uint8_t>> Split(const std::vector<std::uint8_t>& data, const std::size_t chunk) {
    std::vector<std::vector<std::uint8_t>> parts;
    for (std::size_t offset = 0; offset < data.size(); offset += chunk) {
        const auto end = (std::min)(data.size(), offset + chunk);
        parts.emplace_back(data.begin() + static_cast<std::ptrdiff_t>(offset),
                           data.begin() + static_cast<std::ptrdiff_t>(end));
    }
    return parts;
}

// Encodes a short 440 Hz tone as 20 ms Opus frames, mirroring the client's
// system-audio stream.
std::vector<std::vector<std::uint8_t>> EncodeOpusFrames(const int count) {
    std::vector<std::vector<std::uint8_t>> frames;
    int error{};
    OpusEncoder* encoder = opus_encoder_create(48000, 1, OPUS_APPLICATION_AUDIO, &error);
    if (!encoder || error != OPUS_OK) {
        if (encoder) opus_encoder_destroy(encoder);
        return frames;
    }
    opus_encoder_ctl(encoder, OPUS_SET_BITRATE(64000));

    constexpr int kSamples = 960;
    std::uint64_t sampleIndex = 0;
    std::array<std::uint8_t, 4000> encoded{};
    for (int frame = 0; frame < count; ++frame) {
        std::array<opus_int16, kSamples> pcm{};
        for (int index = 0; index < kSamples; ++index) {
            const double time = static_cast<double>(sampleIndex + index) / 48000.0;
            pcm[index] = static_cast<opus_int16>(std::sin(2.0 * 3.141592653589793 * 440.0 * time) * 10000.0);
        }
        sampleIndex += kSamples;
        const int bytes = opus_encode(encoder, pcm.data(), kSamples, encoded.data(), static_cast<opus_int32>(encoded.size()));
        if (bytes <= 0) break;
        frames.emplace_back(encoded.begin(), encoded.begin() + bytes);
    }
    opus_encoder_destroy(encoder);
    return frames;
}

void PushAudioFrame(vibez::server::SystemAudioHub& hub, const std::uint32_t session, const std::uint32_t sequence,
                    const std::vector<std::uint8_t>& payload, const bool systemAudio = true) {
    vibez::protocol::MediaHeader header;
    header.type = MediaType::Audio;
    header.sessionId = session;
    header.sequence = sequence;
    header.timestamp = static_cast<std::uint64_t>(sequence) * 960;
    header.payloadSize = static_cast<std::uint16_t>(payload.size());
    header.flags = systemAudio ? vibez::protocol::kMediaFlagSystemAudio : 0;
    header.fragmentCount = 1;
    header.fragmentIndex = 0;
    header.frameId = 0;
    hub.PushPacket(header, payload);
}

bool HasAudibleSample(const std::vector<std::int16_t>& samples) {
    return std::any_of(samples.begin(), samples.end(), [](const std::int16_t value) {
        return value > 200 || value < -200;
    });
}

void PushFrame(ScreenStreamHub& hub, const std::uint32_t session, const std::uint32_t frameId, const bool keyframe,
               const std::vector<std::uint8_t>& jpeg, const std::size_t chunk = 32,
               const std::vector<std::size_t>* order = nullptr, const std::uint8_t extraFlags = 0) {
    const auto parts = Split(jpeg, chunk);
    std::vector<std::size_t> indices(parts.size());
    for (std::size_t index = 0; index < parts.size(); ++index) indices[index] = index;
    if (order != nullptr) indices = *order;

    for (const auto index : indices) {
        if (index >= parts.size()) continue;
        vibez::protocol::MediaHeader header;
        header.type = MediaType::Video;
        header.sessionId = session;
        header.frameId = frameId;
        header.fragmentIndex = static_cast<std::uint16_t>(index);
        header.fragmentCount = static_cast<std::uint16_t>(parts.size());
        header.payloadSize = static_cast<std::uint16_t>(parts[index].size());
        header.flags = static_cast<std::uint8_t>((keyframe ? vibez::protocol::kMediaFlagKeyframe : 0) | extraFlags);
        hub.PushFragment(header, parts[index]);
    }
}

net::SocketHandle ConnectTo(const std::uint16_t port) {
    const auto socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == net::kInvalidSocket) return net::kInvalidSocket;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == net::kSocketError) {
        net::CloseSocket(socket);
        return net::kInvalidSocket;
    }
    net::SetRecvTimeout(socket, 5000);
    return socket;
}

bool SendBytes(const net::SocketHandle socket, const void* data, const std::size_t size) {
    const auto* bytes = static_cast<const char*>(data);
    std::size_t sent{};
    while (sent < size) {
        const int result = net::SendBytes(socket, bytes + sent, size - sent, net::SendFlags());
        if (result <= 0) return false;
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

std::string ReadUntilClosed(const net::SocketHandle socket, const std::size_t limit = 1 << 20) {
    std::string data;
    std::array<char, 4096> buffer{};
    while (data.size() < limit) {
        const int received = net::RecvBytes(socket, buffer.data(), buffer.size(), 0);
        if (received <= 0) break;
        data.append(buffer.data(), static_cast<std::size_t>(received));
    }
    return data;
}

std::string ReadUntil(const net::SocketHandle socket, const std::string_view needle, const std::size_t limit = 1 << 20) {
    std::string data;
    std::array<char, 4096> buffer{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (data.size() < limit && std::chrono::steady_clock::now() < deadline) {
        const int received = net::RecvBytes(socket, buffer.data(), buffer.size(), 0);
        if (received <= 0) break;
        data.append(buffer.data(), static_cast<std::size_t>(received));
        if (data.find(needle) != std::string::npos) break;
    }
    return data;
}

int StatusCode(const std::string& response) {
    return response.size() >= 12 ? std::atoi(response.substr(9, 3).c_str()) : 0;
}

std::string_view BodyOf(const std::string& response) {
    const auto end = response.find("\r\n\r\n");
    if (end == std::string::npos) return {};
    return std::string_view(response.data() + end + 4, response.size() - end - 4);
}

std::string HttpGet(const std::uint16_t port, const std::string& target) {
    const auto socket = ConnectTo(port);
    if (socket == net::kInvalidSocket) return {};
    const std::string request = "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    std::string response;
    if (SendBytes(socket, request.data(), request.size())) response = ReadUntilClosed(socket);
    net::CloseSocket(socket);
    return response;
}

std::string RawRequest(const std::uint16_t port, const std::string& request) {
    const auto socket = ConnectTo(port);
    if (socket == net::kInvalidSocket) return {};
    std::string response;
    if (SendBytes(socket, request.data(), request.size())) response = ReadUntilClosed(socket);
    net::CloseSocket(socket);
    return response;
}

// Reads just the head and a prefix of a streaming response instead of waiting
// for the server to close the (potentially endless) connection.
std::string HttpPrefix(const std::uint16_t port, const std::string& target, const std::size_t bytes,
                       const std::chrono::milliseconds timeout = std::chrono::milliseconds(3000)) {
    const auto socket = ConnectTo(port);
    if (socket == net::kInvalidSocket) return {};
    const std::string request = "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    std::string response;
    if (SendBytes(socket, request.data(), request.size())) {
        std::array<char, 4096> buffer{};
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (response.size() < bytes && std::chrono::steady_clock::now() < deadline) {
            const int received = net::RecvBytes(socket, buffer.data(), buffer.size(), 0);
            if (received <= 0) break;
            response.append(buffer.data(), static_cast<std::size_t>(received));
        }
    }
    net::CloseSocket(socket);
    return response;
}

void TestReassembly() {
    ScreenStreamHub hub;
    hub.SyncSessions({{1, "Alice", 2, "Amigos", true, 640, 480}});
    CHECK(hub.Streams().size() == 1);
    CHECK(hub.Streams().front().name == "Alice");
    CHECK(hub.Streams().front().channel == "Amigos");

    const auto jpeg = FakeJpeg(100, 11);
    // Seven fragments delivered out of order must still reassemble.
    const std::vector<std::size_t> order{6, 2, 0, 5, 1, 4, 3};
    PushFrame(hub, 1, 7, true, jpeg, 16, &order);
    auto frame = hub.LatestFrame(1);
    CHECK_MSG(frame.has_value(), "Out-of-order fragments were not reassembled");
    if (frame) {
        CHECK(frame->generation > 0);
        CHECK(frame->keyframe);
        CHECK(frame->jpeg && *frame->jpeg == jpeg);
    }

    // Duplicated datagrams must not corrupt the frame or double count.
    const std::vector<std::size_t> withDuplicate{0, 0, 1, 2, 3, 4, 5};
    const auto second = FakeJpeg(90, 21);
    PushFrame(hub, 1, 9, false, second, 16, &withDuplicate);
    frame = hub.LatestFrame(1);
    CHECK(frame && frame->jpeg && *frame->jpeg == second);

    // An incomplete frame is never published.
    const auto generation = frame ? frame->generation : 0;
    const auto parts = Split(second, 16);
    vibez::protocol::MediaHeader partial;
    partial.type = MediaType::Video;
    partial.sessionId = 1;
    partial.frameId = 20;
    partial.fragmentCount = static_cast<std::uint16_t>(parts.size());
    partial.payloadSize = static_cast<std::uint16_t>(parts.front().size());
    hub.PushFragment(partial, parts.front());
    frame = hub.LatestFrame(1);
    CHECK(frame && frame->generation == generation);

    // A datagram bigger than the frame budget is dropped instead of buffered.
    ScreenStreamHub budget;
    budget.SyncSessions({{3, "Bob", 2, "Amigos", true, 640, 480}});
    vibez::protocol::MediaHeader huge;
    huge.type = MediaType::Video;
    huge.sessionId = 3;
    huge.frameId = 1;
    huge.fragmentCount = 1;
    const std::vector<std::uint8_t> oversized(vibez::protocol::kMaxVideoFrameBytes + 1, 0x42);
    budget.PushFragment(huge, oversized);
    CHECK(!budget.LatestFrame(3).has_value());

    // A peer cannot change the fragment count of an in-flight frame; doing so
    // used to index outside the received map.
    ScreenStreamHub hostile;
    hostile.SyncSessions({{5, "Mallory", 2, "Amigos", true, 640, 480}});
    vibez::protocol::MediaHeader wide;
    wide.type = MediaType::Video;
    wide.sessionId = 5;
    wide.frameId = 1;
    wide.fragmentIndex = 0;
    wide.fragmentCount = 8;
    const std::vector<std::uint8_t> firstPartData{1, 2, 3, 4};
    hostile.PushFragment(wide, firstPartData);
    auto narrow = wide;
    narrow.fragmentCount = 2;
    narrow.fragmentIndex = 1;
    const std::vector<std::uint8_t> secondPartData{5, 6, 7, 8};
    hostile.PushFragment(narrow, secondPartData);
    CHECK(!hostile.LatestFrame(5).has_value());

    // H.264 access units never reach the JPEG hub; the low-rate companion does.
    ScreenStreamHub codecs;
    codecs.SyncSessions({{6, "Dan", 2, "Amigos", true, 640, 480}});
    const auto h264Bytes = FakeJpeg(120, 41);
    PushFrame(codecs, 6, 1, true, h264Bytes, 16, nullptr, vibez::protocol::kMediaFlagCodecH264);
    CHECK(!codecs.LatestFrame(6).has_value());
    const auto companion = FakeJpeg(80, 51);
    PushFrame(codecs, 6, 2, false, companion, 16, nullptr, vibez::protocol::kMediaFlagCodecJpegCompat);
    const auto companionFrame = codecs.LatestFrame(6);
    CHECK(companionFrame && companionFrame->jpeg && *companionFrame->jpeg == companion);

    // Sessions that are not sharing never publish frames.
    ScreenStreamHub muted;
    muted.SyncSessions({{4, "Carol", 2, "Amigos", false, 0, 0}});
    PushFrame(muted, 4, 1, true, jpeg, 16);
    CHECK(!muted.LatestFrame(4).has_value());
    CHECK(muted.Streams().empty());

    // Stopping a share drops the last frame; disconnect forgets the session.
    hub.SyncSessions({{1, "Alice", 2, "Amigos", false, 0, 0}});
    CHECK(!hub.LatestFrame(1).has_value());
    CHECK(hub.Streams().empty());
    hub.SyncSessions({});
    CHECK(hub.Streams().empty());
}

void TestH264Hub() {
    ScreenStreamHub hub;
    hub.SyncSessions({{7, "Eve", 2, "Amigos", true, 1280, 720}});

    // An H.264 keyframe is assembled in the dedicated map: it configures the
    // browser decoder but never touches the JPEG frame used by /stream.mjpeg.
    const auto keyframe = H264KeyframeData();
    PushFrame(hub, 7, 1, true, keyframe, 8, nullptr, vibez::protocol::kMediaFlagCodecH264);
    CHECK(!hub.LatestFrame(7).has_value());
    CHECK(hub.Streams().size() == 1);
    CHECK(hub.Streams().front().h264);

    const auto format = hub.H264FormatFor(7);
    CHECK_MSG(format.has_value(), "H.264 keyframe did not produce a decoder configuration");
    if (format) {
        CHECK(format->codec == "avc1.42E01E");
        CHECK(format->width == 1280);
        CHECK(format->height == 720);
        CHECK(!format->avcC.empty());
    }

    const auto first = hub.WaitForH264Frame(7, 0, std::chrono::milliseconds(50));
    CHECK_MSG(first.has_value(), "Buffered H.264 keyframe was not delivered");
    if (first) {
        CHECK(first->sessionId == 7);
        CHECK(first->keyframe);
        CHECK(first->frameId == 1);
        // Parameter sets travel in avcC; the sample is one length-prefixed IDR.
        CHECK(first->sample && first->sample->size() == 9);
        if (first->sample && first->sample->size() == 9) {
            CHECK((*first->sample)[0] == 0 && (*first->sample)[1] == 0 &&
                  (*first->sample)[2] == 0 && (*first->sample)[3] == 5);
            CHECK((*first->sample)[4] == 0x65);
        }
        const auto generation = first->generation;
        CHECK(!hub.WaitForH264Frame(7, generation, std::chrono::milliseconds(40)).has_value());

        // A delta frame reuses the cached SPS/PPS and keeps the frame counter.
        PushFrame(hub, 7, 2, false, H264DeltaData(), 8, nullptr, vibez::protocol::kMediaFlagCodecH264);
        const auto delta = hub.WaitForH264Frame(7, generation, std::chrono::milliseconds(50));
        CHECK(delta && !delta->keyframe && delta->frameId == 2 && delta->sample);
        if (!delta) return;
        CHECK(delta->sequence == first->sequence + 1);
        CHECK(!delta->discontinuity);

        // Frame ids are shared with the JPEG companion, so a gap alone must not
        // be treated as loss: the browser would request keyframes forever.
        PushFrame(hub, 7, 5, false, H264DeltaData(), 8, nullptr, vibez::protocol::kMediaFlagCodecH264);
        const auto gapped = hub.WaitForH264Frame(7, delta->generation, std::chrono::milliseconds(50));
        CHECK(gapped && !gapped->keyframe && !gapped->discontinuity);
        if (!gapped) return;

        // A genuinely incomplete older frame marks the next access unit as a
        // discontinuity so the page waits for a fresh IDR.
        vibez::protocol::MediaHeader partial;
        partial.type = MediaType::Video;
        partial.sessionId = 7;
        partial.frameId = 6;
        partial.fragmentIndex = 0;
        partial.fragmentCount = 2;
        partial.flags = vibez::protocol::kMediaFlagCodecH264;
        const auto deltaBytes = H264DeltaData();
        hub.PushFragment(partial, std::vector<std::uint8_t>(deltaBytes.begin(), deltaBytes.begin() + 8));
        PushFrame(hub, 7, 7, false, H264DeltaData(), 8, nullptr, vibez::protocol::kMediaFlagCodecH264);
        const auto hole = hub.WaitForH264Frame(7, gapped->generation, std::chrono::milliseconds(50));
        CHECK(hole && hole->discontinuity);
    }

    // A browser opening the route asks for a fresh keyframe; the request is
    // consumed once so the relay loop sends a single control message.
    CHECK(hub.RequestKeyframe(7));
    CHECK(hub.TakeKeyframeRequest(7));
    CHECK(!hub.TakeKeyframeRequest(7));

    // Ending the share removes the decoder configuration and the queued frames.
    hub.SyncSessions({{7, "Eve", 2, "Amigos", false, 0, 0}});
    CHECK(!hub.H264FormatFor(7).has_value());
    CHECK(!hub.WaitForH264Frame(7, 0, std::chrono::milliseconds(20)).has_value());
}

void TestAudioHub() {
    const auto frames = EncodeOpusFrames(12);
    CHECK_MSG(frames.size() == 12, "Opus encoder is not available");
    if (frames.empty()) return;

    SystemAudioHub hub;
    hub.SyncSessions({{1, "Alice", 2, "Amigos", true, 640, 480}});
    CHECK(hub.Resolve(0) == 1);
    CHECK(hub.Resolve(1) == 1);
    CHECK(!hub.HasRecentAudio(1));

    for (std::size_t index = 0; index < 5; ++index) {
        PushAudioFrame(hub, 1, static_cast<std::uint32_t>(index), frames[index]);
    }
    CHECK(hub.HasRecentAudio(1));
    CHECK(hub.HasRecentAudio(0));

    std::uint64_t cursor = 0;
    std::vector<std::int16_t> samples;
    CHECK_MSG(hub.Read(1, cursor, samples, 48000, std::chrono::milliseconds(200)), "No decoded audio");
    CHECK_MSG(samples.size() >= 960, "Expected at least one 20 ms frame");
    CHECK_MSG(HasAudibleSample(samples), "Decoded audio is silent");

    // A sequence gap is concealed instead of truncating the stream: one real
    // frame plus two PLC frames.
    const auto before = cursor;
    PushAudioFrame(hub, 1, 7, frames[5]);
    samples.clear();
    CHECK(hub.Read(1, cursor, samples, 48000, std::chrono::milliseconds(200)));
    CHECK_MSG(samples.size() == 960 * 3, "Gap was not concealed: got " + std::to_string(samples.size()));
    CHECK(cursor > before);

    // Normal voice audio is not part of the shared-computer stream.
    SystemAudioHub voice;
    voice.SyncSessions({{2, "Bob", 2, "Amigos", true, 640, 480}});
    PushAudioFrame(voice, 2, 0, frames[0], false);
    CHECK(!voice.HasRecentAudio(2));

    // A participant that stops sharing loses the decoder and the buffer.
    hub.SyncSessions({{1, "Alice", 2, "Amigos", false, 0, 0}});
    CHECK(!hub.HasRecentAudio(1));
    CHECK(!hub.Read(1, cursor, samples, 4800, std::chrono::milliseconds(50)));

    // Auto-follow switches to the newest sharer.
    hub.SyncSessions({{1, "Alice", 2, "Amigos", true, 640, 480},
                      {2, "Bob", 3, "Jogos", true, 800, 600}});
    CHECK(hub.Resolve(0) == 2);
    hub.SyncSessions({});
    CHECK(hub.Resolve(0) == 0);
    CHECK(!hub.HasRecentAudio(0));
    hub.Clear();
}

void TestWaitingAndAutofollow() {
    ScreenStreamHub hub;
    hub.SyncSessions({{1, "Alice", 2, "Amigos", true, 640, 480}});
    const auto first = FakeJpeg(64, 1);
    PushFrame(hub, 1, 1, true, first, 16);

    const auto immediate = hub.WaitForFrame(1, 0, std::chrono::milliseconds(50));
    CHECK(immediate && immediate->jpeg && *immediate->jpeg == first);
    const auto generation = immediate ? immediate->generation : 0;
    CHECK(!hub.WaitForFrame(1, generation, std::chrono::milliseconds(60)).has_value());
    CHECK(hub.NewestSession() == 1);

    // A second sharer becomes the newest one; auto-follow (session 0) follows.
    hub.SyncSessions({{1, "Alice", 2, "Amigos", true, 640, 480},
                      {2, "Bob", 2, "Amigos", true, 800, 600}});
    const auto second = FakeJpeg(70, 9);
    PushFrame(hub, 2, 1, true, second, 16);
    CHECK(hub.NewestSession() == 2);
    const auto followed = hub.WaitForFrame(0, 0, std::chrono::milliseconds(100));
    CHECK(followed && followed->sessionId == 2 && followed->jpeg && *followed->jpeg == second);
    CHECK(hub.Streams().front().id == 2);

    // Per-session isolation: Bob's frame must not leak into Alice's stream.
    CHECK(hub.LatestFrame(1) && *hub.LatestFrame(1)->jpeg == first);
    CHECK(!hub.LatestFrame(99).has_value());
}

void TestHttpServer() {
    auto hub = std::make_shared<ScreenStreamHub>();
    hub->SyncSessions({{1, "Alice", 2, "Amigos", true, 640, 480}});
    const auto jpeg = FakeJpeg(3000, 5);
    PushFrame(*hub, 1, 1, true, jpeg, 600);
    // The sender also publishes H.264 for browsers with WebCodecs.
    PushFrame(*hub, 1, 2, true, H264KeyframeData(), 8, nullptr, vibez::protocol::kMediaFlagCodecH264);

    auto audio = std::make_shared<SystemAudioHub>();
    audio->SyncSessions({{1, "Alice", 2, "Amigos", true, 640, 480}});
    const auto audioFrames = EncodeOpusFrames(6);
    CHECK_MSG(audioFrames.size() == 6, "Opus encoder is not available");
    for (std::size_t index = 0; index < audioFrames.size(); ++index) {
        PushAudioFrame(*audio, 1, static_cast<std::uint32_t>(index), audioFrames[index]);
    }

    WebServer web(hub, audio);
    std::string error;
    WebServerConfig config;
    config.port = 0;
    config.bindAddress = "127.0.0.1";
    config.maxViewers = 4;
    CHECK_MSG(web.Start(config, error), error);
    const auto port = web.Port();
    CHECK(port != 0);
    CHECK(web.Running());

    const auto page = HttpGet(port, "/");
    CHECK(StatusCode(page) == 200);
    CHECK(page.find("text/html") != std::string::npos);
    CHECK(page.find("VibeZ") != std::string::npos);
    CHECK(page.find("stream.mjpeg") != std::string::npos);
    CHECK(page.find("Ativar som") != std::string::npos);
    CHECK(page.find("/audio.pcm") != std::string::npos);
    // Picture-in-picture: the Document PiP path and the canvas/video fallback
    // both have to survive in the embedded page.
    CHECK(page.find("Picture-in-picture") != std::string::npos);
    CHECK(page.find("documentPictureInPicture") != std::string::npos);
    CHECK(page.find("requestPictureInPicture") != std::string::npos);
    // The viewer must fill the stage and must not show the raw FPS counter.
    CHECK(page.find("object-fit: contain") != std::string::npos);
    CHECK(page.find(" fps") == std::string::npos);

    const auto head = RawRequest(port, "HEAD / HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(StatusCode(head) == 200);
    CHECK(BodyOf(head).empty());

    const auto api = HttpGet(port, "/api/streams");
    CHECK(StatusCode(api) == 200);
    CHECK(api.find("\"name\":\"Alice\"") != std::string::npos);
    CHECK(api.find("\"channel\":\"Amigos\"") != std::string::npos);
    CHECK(api.find("\"fps\":") != std::string::npos);
    CHECK(api.find("\"audio\":true") != std::string::npos);
    CHECK(api.find("\"listeners\":") != std::string::npos);
    // The page calls JSON.parse on this body: a single missing quote (for
    // example ",width": instead of ",\"width\":") makes every browser show
    // "servidor fora do ar" as soon as somebody shares.
    CHECK(api.find("{\"id\":1,\"name\":\"Alice\",\"channelId\":2,\"channel\":\"Amigos\",\"width\":640,\"height\":480,\"fps\":") !=
          std::string::npos);
    CHECK(api.find(",width") == std::string::npos);

    // The browser can query and then consume the H.264 route, which starts at a
    // keyframe and carries one length-prefixed sample per frame.
    const auto h264Api = HttpGet(port, "/api/h264?session=1");
    CHECK(StatusCode(h264Api) == 200);
    CHECK(h264Api.find("\"available\":true") != std::string::npos);
    CHECK(h264Api.find("\"codec\":\"avc1.42E01E\"") != std::string::npos);
    CHECK(h264Api.find("\"description\":\"") != std::string::npos);

    const auto h264Prefix = HttpPrefix(port, "/stream.h264?session=1", 4096);
    CHECK(StatusCode(h264Prefix) == 200);
    CHECK(h264Prefix.find("application/octet-stream") != std::string::npos);
    const auto h264Body = BodyOf(h264Prefix);
    CHECK_MSG(h264Body.size() >= 22, "H.264 stream did not deliver a keyframe sample");
    if (h264Body.size() >= 22) {
        CHECK((static_cast<std::uint8_t>(h264Body[0]) & 1) == 1);
        const auto sampleLength = (static_cast<std::uint32_t>(static_cast<std::uint8_t>(h264Body[1])) << 24) |
                                  (static_cast<std::uint32_t>(static_cast<std::uint8_t>(h264Body[2])) << 16) |
                                  (static_cast<std::uint32_t>(static_cast<std::uint8_t>(h264Body[3])) << 8) |
                                  static_cast<std::uint32_t>(static_cast<std::uint8_t>(h264Body[4]));
        CHECK(sampleLength == 9);
    }

    // An unknown session has no decoder configuration at all.
    CHECK(StatusCode(HttpGet(port, "/api/h264?session=42")) == 503);

    for (const std::string target : {std::string("/snapshot.jpg"), std::string("/snapshot.jpg?session=1")}) {
        const auto snapshot = HttpGet(port, target);
        CHECK(StatusCode(snapshot) == 200);
        CHECK(snapshot.find("Content-Type: image/jpeg") != std::string::npos);
        const auto body = BodyOf(snapshot);
        CHECK(body.size() == jpeg.size());
        CHECK(std::memcmp(body.data(), jpeg.data(), jpeg.size()) == 0);
    }

    CHECK(StatusCode(HttpGet(port, "/snapshot.jpg?session=42")) == 503);

    const auto audioHead = RawRequest(port, "HEAD /audio.pcm?session=1 HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(StatusCode(audioHead) == 200);
    CHECK(audioHead.find("audio/L16") != std::string::npos);
    CHECK(BodyOf(audioHead).empty());

    const auto audioPrefix = HttpPrefix(port, "/audio.pcm?session=1", 8192);
    CHECK_MSG(StatusCode(audioPrefix) == 200, "Audio stream did not start");
    CHECK(audioPrefix.find("Content-Type: audio/L16;rate=48000;channels=1") != std::string::npos);
    CHECK_MSG(BodyOf(audioPrefix).size() >= 960 * 2 * 2, "Not enough decoded PCM was streamed");
    CHECK(StatusCode(HttpGet(port, "/audio.pcm?session=42")) == 503);

    // Auto-follow resolves to the newest sharer for both media types.
    CHECK(StatusCode(HttpPrefix(port, "/audio.pcm?session=0", 512)) == 200);

    CHECK(StatusCode(HttpGet(port, "/missing")) == 404);
    CHECK(StatusCode(RawRequest(port, "POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n\r\n")) == 405);
    CHECK(StatusCode(RawRequest(port, "garbage\r\n\r\n")) == 400);

    // Live stream: headers, first part, then a new frame delivered as a second part.
    const auto stream = ConnectTo(port);
    CHECK(stream != net::kInvalidSocket);
    if (stream != net::kInvalidSocket) {
        const std::string request = "GET /stream.mjpeg?session=1 HTTP/1.1\r\nHost: x\r\n\r\n";
        CHECK(SendBytes(stream, request.data(), request.size()));
        const auto firstPart = ReadUntil(stream, "Content-Length: 3000", 64 * 1024);
        CHECK(firstPart.find("multipart/x-mixed-replace") != std::string::npos);
        CHECK(firstPart.find("boundary=vibezframe") != std::string::npos);
        CHECK(firstPart.find("Content-Type: image/jpeg") != std::string::npos);

        const auto next = FakeJpeg(2800, 77);
        PushFrame(*hub, 1, 2, false, next, 600);
        const auto secondPart = ReadUntil(stream, "Content-Length: 2800", 64 * 1024);
        CHECK(secondPart.find("Content-Length: 2800") != std::string::npos);
        net::CloseSocket(stream);
    }

    // Wait for the viewer slot to be released before shutting down.
    for (int attempt = 0; attempt < 100 && web.Viewers() != 0; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(web.Viewers() == 0);

    web.Stop();
    CHECK(!web.Running());
    CHECK(web.Port() == 0);
}

void TestViewerLimit() {
    auto hub = std::make_shared<ScreenStreamHub>();
    auto audio = std::make_shared<SystemAudioHub>();
    WebServer web(hub, audio);
    std::string error;
    WebServerConfig config;
    config.port = 0;
    config.bindAddress = "127.0.0.1";
    config.maxViewers = 1;
    CHECK_MSG(web.Start(config, error), error);
    const auto port = web.Port();

    const auto first = ConnectTo(port);
    CHECK(first != net::kInvalidSocket);
    if (first != net::kInvalidSocket) {
        const std::string request = "GET /stream.mjpeg?session=0 HTTP/1.1\r\nHost: x\r\n\r\n";
        CHECK(SendBytes(first, request.data(), request.size()));
        const auto headers = ReadUntil(first, "multipart/x-mixed-replace", 4096);
        CHECK(headers.find("multipart/x-mixed-replace") != std::string::npos);
        for (int attempt = 0; attempt < 50 && web.Viewers() != 1; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK(web.Viewers() == 1);
        CHECK(StatusCode(HttpGet(port, "/stream.mjpeg")) == 503);
        net::CloseSocket(first);
    }
    web.Stop();
}

bool SendVideoFragments(const net::SocketHandle udp, const std::uint16_t port, const std::uint32_t session,
                        const std::vector<std::uint8_t>& jpeg) {
    constexpr std::size_t kChunk = vibez::protocol::kMaxMediaPayload;
    const auto count = (jpeg.size() + kChunk - 1) / kChunk;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    for (std::size_t index = 0; index < count; ++index) {
        const auto offset = index * kChunk;
        const auto bytes = (std::min)(kChunk, jpeg.size() - offset);
        vibez::protocol::MediaHeader header;
        header.type = MediaType::Video;
        header.sessionId = session;
        header.sequence = static_cast<std::uint32_t>(index);
        header.timestamp = 1;
        header.payloadSize = static_cast<std::uint16_t>(bytes);
        header.flags = vibez::protocol::kMediaFlagKeyframe;
        header.frameId = 1;
        header.fragmentIndex = static_cast<std::uint16_t>(index);
        header.fragmentCount = static_cast<std::uint16_t>(count);
        const auto headerBytes = vibez::protocol::EncodeMediaHeader(header);
        if (headerBytes.empty()) return false;
        std::vector<std::uint8_t> packet = headerBytes;
        packet.insert(packet.end(), jpeg.begin() + static_cast<std::ptrdiff_t>(offset),
                      jpeg.begin() + static_cast<std::ptrdiff_t>(offset + bytes));
        if (net::SendToBytes(udp, packet.data(), packet.size(), 0,
                             reinterpret_cast<const sockaddr*>(&address),
                             static_cast<net::SocketLength>(sizeof(address))) != static_cast<int>(packet.size())) {
            return false;
        }
    }
    return true;
}

bool SendAudioFragments(const net::SocketHandle udp, const std::uint16_t port, const std::uint32_t session,
                        const std::vector<std::vector<std::uint8_t>>& frames) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    for (std::size_t index = 0; index < frames.size(); ++index) {
        vibez::protocol::MediaHeader header;
        header.type = MediaType::Audio;
        header.sessionId = session;
        header.sequence = static_cast<std::uint32_t>(index);
        header.timestamp = static_cast<std::uint64_t>(index) * 960;
        header.payloadSize = static_cast<std::uint16_t>(frames[index].size());
        header.flags = vibez::protocol::kMediaFlagSystemAudio;
        header.fragmentCount = 1;
        header.fragmentIndex = 0;
        header.frameId = 0;
        const auto headerBytes = vibez::protocol::EncodeMediaHeader(header);
        if (headerBytes.empty()) return false;
        std::vector<std::uint8_t> packet = headerBytes;
        packet.insert(packet.end(), frames[index].begin(), frames[index].end());
        if (net::SendToBytes(udp, packet.data(), packet.size(), 0,
                             reinterpret_cast<const sockaddr*>(&address),
                             static_cast<net::SocketLength>(sizeof(address))) != static_cast<int>(packet.size())) {
            return false;
        }
    }
    return true;
}

std::optional<vibez::protocol::ControlMessage> ReadControl(const net::SocketHandle socket, std::vector<std::uint8_t>& inbox,
                                                          const int timeoutMs) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::array<std::uint8_t, 4096> buffer{};
    while (std::chrono::steady_clock::now() < deadline) {
        if (const auto message = vibez::protocol::TryReadControl(inbox)) return message;
        const int received = net::RecvBytes(socket, buffer.data(), buffer.size(), 0);
        if (received <= 0) break;
        inbox.insert(inbox.end(), buffer.begin(), buffer.begin() + received);
    }
    return vibez::protocol::TryReadControl(inbox);
}

// Full path: a real client shares through the real server, and an HTTP request
// retrieves exactly the JPEG that travelled over UDP.
void TestEndToEnd() {
    const auto mediaPort = FindFreePort();
    CHECK(mediaPort != 0);
    if (mediaPort == 0) return;

    vibez::server::Server server(mediaPort);
    vibez::server::WebConfig web;
    web.port = 0; // Ephemeral port, discovered through Server::WebPort().
    web.bindAddress = "127.0.0.1";
    server.SetWebConfig(web);
    std::thread serverThread([&] { (void)server.Run(); });

    auto control = net::kInvalidSocket;
    for (int attempt = 0; attempt < 100 && control == net::kInvalidSocket; ++attempt) {
        control = ConnectTo(mediaPort);
        if (control == net::kInvalidSocket) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK_MSG(control != net::kInvalidSocket, "Could not connect to the test server");
    if (control == net::kInvalidSocket) {
        server.RequestStop();
        serverThread.join();
        return;
    }

    vibez::protocol::Writer hello;
    hello.String("Alice", 32);
    hello.U16(40000);
    hello.String("", 128);
    const auto helloPacket = vibez::protocol::EncodeControl({ControlType::Hello, 1, hello.Data()});
    CHECK(!helloPacket.empty());
    CHECK(SendBytes(control, helloPacket.data(), helloPacket.size()));

    std::vector<std::uint8_t> inbox;
    std::uint32_t sessionId = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (sessionId == 0 && std::chrono::steady_clock::now() < deadline) {
        const auto message = ReadControl(control, inbox, 1000);
        if (!message) continue;
        if (message->type == ControlType::HelloAccepted) {
            vibez::protocol::Reader reader(message->payload);
            std::uint32_t channel{};
            if (!reader.U32(sessionId) || !reader.U32(channel)) sessionId = 0;
        }
    }
    CHECK_MSG(sessionId != 0, "The server did not accept the test client");

    vibez::protocol::Writer sharing;
    sharing.U8(1);
    sharing.U16(640);
    sharing.U16(480);
    const auto sharingPacket = vibez::protocol::EncodeControl({ControlType::SetSharing, 2, sharing.Data()});
    CHECK(SendBytes(control, sharingPacket.data(), sharingPacket.size()));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    const auto udp = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(udp != net::kInvalidSocket);
    const auto jpeg = FakeJpeg(2400, 31);
    CHECK(SendVideoFragments(udp, mediaPort, sessionId, jpeg));

    std::uint16_t webPort = 0;
    for (int attempt = 0; attempt < 100 && webPort == 0; ++attempt) {
        webPort = server.WebPort();
        if (webPort == 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK_MSG(webPort != 0, "The web viewer did not start");

    std::string snapshot;
    for (int attempt = 0; attempt < 100 && webPort != 0; ++attempt) {
        snapshot = HttpGet(webPort, "/snapshot.jpg?session=" + std::to_string(sessionId));
        if (StatusCode(snapshot) == 200) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK_MSG(StatusCode(snapshot) == 200, "The web viewer never received the shared frame");
    if (StatusCode(snapshot) == 200) {
        const auto body = BodyOf(snapshot);
        CHECK(body.size() == jpeg.size());
        CHECK(std::memcmp(body.data(), jpeg.data(), jpeg.size()) == 0);
    }

    const auto audioFrames = EncodeOpusFrames(30);
    CHECK_MSG(!audioFrames.empty(), "Opus encoder is not available");
    CHECK(SendAudioFragments(udp, mediaPort, sessionId, audioFrames));

    std::string audioPrefix;
    for (int attempt = 0; attempt < 100 && webPort != 0; ++attempt) {
        audioPrefix = HttpPrefix(webPort, "/audio.pcm?session=" + std::to_string(sessionId), 8192);
        if (StatusCode(audioPrefix) == 200 && BodyOf(audioPrefix).size() >= 960 * 2 * 2) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK_MSG(StatusCode(audioPrefix) == 200, "The web listener never received audio");
    CHECK(audioPrefix.find("Content-Type: audio/L16;rate=48000;channels=1") != std::string::npos);
    CHECK_MSG(BodyOf(audioPrefix).size() >= 960 * 2 * 2, "Not enough PCM reached the browser listener");

    const auto api = HttpGet(webPort, "/api/streams");
    CHECK(StatusCode(api) == 200);
    CHECK(api.find("\"name\":\"Alice\"") != std::string::npos);
    CHECK(api.find("\"audio\":true") != std::string::npos);
    CHECK(api.find("\"channel\":\"Lobby\",\"width\":640,\"height\":480,\"fps\":") != std::string::npos);
    CHECK(api.find(",width") == std::string::npos);

    // Stopping the share must remove the stream from the page immediately.
    vibez::protocol::Writer stopped;
    stopped.U8(0);
    stopped.U16(0);
    stopped.U16(0);
    const auto stoppedPacket = vibez::protocol::EncodeControl({ControlType::SetSharing, 3, stopped.Data()});
    CHECK(SendBytes(control, stoppedPacket.data(), stoppedPacket.size()));
    std::string cleared;
    for (int attempt = 0; attempt < 60; ++attempt) {
        cleared = HttpGet(webPort, "/api/streams");
        if (cleared.find("\"streams\":[]") != std::string::npos) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(cleared.find("\"streams\":[]") != std::string::npos);

    net::CloseSocket(control);
    net::CloseSocket(udp);
    server.RequestStop();
    serverThread.join();
    CHECK(server.WebPort() == 0);
}

} // namespace

int main() {
    net::SocketRuntime runtime;
    if (!runtime.Ok()) return 1;

    TestReassembly();
    TestH264Hub();
    TestAudioHub();
    TestWaitingAndAutofollow();
    TestHttpServer();
    TestViewerLimit();
    TestEndToEnd();

    return vibez::test::Finish("Web tests");
}
