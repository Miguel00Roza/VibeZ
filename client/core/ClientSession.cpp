#include "client/core/ClientSession.hpp"

#include "client/audio/BoundedQueue.hpp"
#include "common/net/FrameSequencer.hpp"
#include "common/net/QualityStats.hpp"
#include "common/net/RateMeter.hpp"
#include "common/net/TokenBucketPacer.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <thread>
#include <unordered_map>
#include <utility>

namespace vibez::client {
namespace {
void SetAudioError(std::mutex& mutex, std::string& target, std::string text) {
    std::lock_guard lock(mutex);
    target = std::move(text);
}

std::uint64_t NowMilliseconds() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::uint64_t NowMicroseconds() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

constexpr std::size_t kVideoPayloadBytes = 1200;
// Reassembly is bounded by frames *and* bytes: an 8 MiB H.264 keyframe must
// not let a misbehaving sender pin hundreds of megabytes of partial frames.
constexpr std::size_t kMaxPendingVideoFrames = 12;
constexpr std::size_t kMaxPendingVideoBytes = 24 * 1024 * 1024;
constexpr std::uint64_t kPendingVideoTimeoutMs = 2000;
// The sender paces video to a target bitrate instead of dumping a whole frame
// into the socket. This keeps UDP buffers from overflowing and lets audio
// share the link. The value can be changed at runtime from the sharing dialog.
constexpr double kDefaultVideoBitrateBps = kVideoTargetBitrateBps;
// A TCP media tunnel is reliable but head-of-line blocks. Keep screen traffic
// modest there so voice and control stay responsive even on a slow uplink. The
// value matches the encoder/pacer floor; both sides use OutgoingBitrate().
constexpr double kTcpMediaVideoBitrateBps = 500000.0;
} // namespace

struct ClientSession::Impl {
    struct PendingVideoFrame {
        std::uint32_t frameId{};
        std::uint16_t fragmentCount{};
        bool keyframe{};
        bool h264{};
        bool jpegCompat{};
        std::uint64_t startedMs{};
        std::uint64_t lastMs{};
        std::size_t totalBytes{};
        std::vector<std::vector<std::uint8_t>> fragments;
        std::vector<bool> received;
        std::uint16_t receivedCount{};
    };

    struct VideoJob {
        std::vector<std::uint8_t> payload;
        VideoCodec codec{VideoCodec::Jpeg};
        bool keyframe{};
    };

    ClientSessionConfig config;
    NetworkClient network;
    audio::VoiceEngine voice;
    std::atomic_bool audioRunning{};
    mutable std::mutex audioErrorMutex;
    std::string audioError;
    std::atomic_uint32_t nextVideoSequence{1};
    std::atomic_uint32_t nextVideoFrameId{1};
    std::atomic<double> videoBitrateBps{kDefaultVideoBitrateBps};
    // AIMD controller for the outgoing video. The user-selected bitrate is the
    // ceiling; the controller backs off when viewers report loss and grows back
    // while the link stays healthy. Guarded because the UI thread changes the
    // bounds while the video thread ticks it.
    std::mutex abrMutex;
    net::AdaptiveBitrate abr{500000.0, kDefaultVideoBitrateBps, kDefaultVideoBitrateBps};
    std::uint64_t lastAbrMs{};
    std::mutex videoMutex;
    std::unordered_map<std::uint64_t, PendingVideoFrame> pendingVideo;
    std::deque<std::uint64_t> pendingOrder;
    std::size_t pendingVideoBytes{};
    // Drops late/duplicate frames and flags reference-chain gaps per codec.
    net::FrameSequencer frameSequencer;
    VideoFrameCallback videoCallback;
    std::atomic<std::uint64_t> receiveDropped{};
    audio::BlockingQueue<VideoJob> videoQueue{2};
    std::thread videoThread;
    std::atomic_bool videoStopping{};

    // Phase 0 instrumentation: FPS/bitrate of the local video pipeline. The send
    // meter is touched by the video thread and the receive meter by the network
    // thread, so a single mutex covers both when the UI samples them.
    mutable std::mutex mediaStatsMutex;
    net::RateMeter videoSendMeter;
    net::RateMeter videoReceiveMeter;

    void RecordVideoSent(const std::size_t bytes) {
        std::lock_guard lock(mediaStatsMutex);
        videoSendMeter.Add(bytes);
    }

    void RecordVideoReceived(const std::size_t bytes) {
        std::lock_guard lock(mediaStatsMutex);
        videoReceiveMeter.Add(bytes);
    }

    void ResetMediaStats() {
        std::lock_guard lock(mediaStatsMutex);
        videoSendMeter.Reset();
        videoReceiveMeter.Reset();
        receiveDropped.store(0);
    }

    static std::uint64_t VideoKey(const std::uint32_t sessionId, const std::uint32_t frameId) {
        return (static_cast<std::uint64_t>(sessionId) << 32) | frameId;
    }

    // Codec class used to keep the H.264 stream, the full JPEG fallback and the
    // JPEG companion in independent delivery order (they share one frame id
    // counter but are filtered per recipient).
    static std::uint8_t CodecClass(const PendingVideoFrame& frame) {
        return static_cast<std::uint8_t>(frame.h264 ? VideoCodec::H264
                                                    : (frame.jpegCompat ? VideoCodec::JpegCompat
                                                                        : VideoCodec::Jpeg));
    }

    // `lost` marks the frame as a real hole in the stream so the next delivered
    // frame of the same codec asks the decoder to wait for a keyframe. It is
    // false only while cleaning up frames that were already delivered or are
    // being delivered right now.
    void DropPending(const std::uint64_t key, const bool lost = true) {
        if (const auto it = pendingVideo.find(key); it != pendingVideo.end()) {
            if (lost) frameSequencer.MarkGap(static_cast<std::uint32_t>(key >> 32), CodecClass(it->second));
            pendingVideoBytes -= (std::min)(pendingVideoBytes, it->second.totalBytes);
            pendingVideo.erase(it);
        }
        pendingOrder.erase(std::remove(pendingOrder.begin(), pendingOrder.end(), key), pendingOrder.end());
    }

    void SubmitVideo(const MediaPacket& packet) {
        if (packet.type != protocol::MediaType::Video || packet.fragmentCount == 0 ||
            packet.fragmentCount > protocol::kMaxVideoFragments || packet.fragmentIndex >= packet.fragmentCount ||
            packet.payload.empty()) return;

        const auto now = NowMilliseconds();
        const auto key = VideoKey(packet.sessionId, packet.frameId);
        VideoFrame complete;
        VideoFrameCallback callback;
        bool deliver = false;
        {
            std::lock_guard lock(videoMutex);

            // Drop stale partial frames so a remote sender cannot grow memory.
            std::vector<std::uint64_t> stale;
            for (const auto& staleKey : pendingOrder) {
                const auto entry = pendingVideo.find(staleKey);
                if (entry == pendingVideo.end() || now - entry->second.lastMs > kPendingVideoTimeoutMs) {
                    stale.push_back(staleKey);
                }
            }
            for (const auto staleKey : stale) DropPending(staleKey);
            // Recompute the byte counter instead of touching it per entry.
            pendingVideoBytes = 0;
            for (const auto& [frameKey, frame] : pendingVideo) {
                (void)frameKey;
                pendingVideoBytes += frame.totalBytes;
            }

            auto [it, inserted] = pendingVideo.try_emplace(key);
            auto& pending = it->second;
            if (inserted) {
                pending.frameId = packet.frameId;
                pending.fragmentCount = packet.fragmentCount;
                pending.startedMs = now;
                pending.fragments.resize(packet.fragmentCount);
                pending.received.assign(packet.fragmentCount, false);
                pendingOrder.push_back(key);
                while (pendingOrder.size() > kMaxPendingVideoFrames) {
                    DropPending(pendingOrder.front());
                }
            } else if (pending.fragmentCount != packet.fragmentCount) {
                DropPending(key);
                return;
            }
            pending.lastMs = now;
            pending.keyframe = pending.keyframe || (packet.flags & protocol::kMediaFlagKeyframe) != 0;
            pending.h264 = pending.h264 || (packet.flags & protocol::kMediaFlagCodecH264) != 0;
            pending.jpegCompat = pending.jpegCompat || (packet.flags & protocol::kMediaFlagCodecJpegCompat) != 0;
            if (!pending.received[packet.fragmentIndex]) {
                pending.totalBytes += packet.payload.size();
                pendingVideoBytes += packet.payload.size();
                if (pending.totalBytes > protocol::kMaxVideoFrameBytes) {
                    DropPending(key);
                    return;
                }
                pending.fragments[packet.fragmentIndex] = packet.payload;
                pending.received[packet.fragmentIndex] = true;
                ++pending.receivedCount;
            }
            if (pending.receivedCount != pending.fragmentCount) {
                // Byte pressure: discard the oldest incomplete frame so a burst
                // of large keyframes cannot pin the whole budget.
                while (pendingVideoBytes > kMaxPendingVideoBytes && !pendingOrder.empty() &&
                       pendingOrder.front() != key) {
                    DropPending(pendingOrder.front());
                }
                return;
            }

            complete.sessionId = packet.sessionId;
            complete.frameId = pending.frameId;
            complete.keyframe = pending.keyframe;
            complete.codec = pending.h264 ? VideoCodec::H264
                                          : (pending.jpegCompat ? VideoCodec::JpegCompat : VideoCodec::Jpeg);
            complete.data.reserve(pending.totalBytes);
            for (const auto& fragment : pending.fragments) {
                complete.data.insert(complete.data.end(), fragment.begin(), fragment.end());
            }

            // Only a strictly newer frame of this codec may reach the decoder. A
            // late UDP datagram or a retransmitted small frame can complete after
            // a newer one; delivering it would break the H.264 reference chain or
            // make the JPEG viewer jump back.
            const auto codecClass = static_cast<std::uint8_t>(complete.codec);
            const bool fresh = frameSequencer.Next(complete.sessionId, codecClass, complete.frameId) ==
                               net::FrameSequencer::Verdict::Deliver;

            // Older frames are useless once a newer one completed, but only
            // within the same sender: different participants share the frame
            // id space independently. An incomplete one is a real hole, so flag
            // it for the stream being delivered.
            for (auto orderIt = pendingOrder.begin(); orderIt != pendingOrder.end();) {
                const auto entry = pendingVideo.find(*orderIt);
                const bool sameSender = static_cast<std::uint32_t>(*orderIt >> 32) == complete.sessionId;
                if (entry != pendingVideo.end() && sameSender && entry->second.frameId <= complete.frameId) {
                    if (fresh && entry->second.receivedCount != entry->second.fragmentCount) {
                        frameSequencer.MarkGap(complete.sessionId, CodecClass(entry->second));
                    }
                    orderIt = pendingOrder.erase(orderIt);
                    pendingVideoBytes -= (std::min)(pendingVideoBytes, entry->second.totalBytes);
                    pendingVideo.erase(entry);
                } else {
                    ++orderIt;
                }
            }
            if (fresh) {
                complete.discontinuity = frameSequencer.TakeGap(complete.sessionId, codecClass);
                deliver = true;
            }
            callback = videoCallback;
        }
        if (!deliver) {
            receiveDropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (callback) callback(complete);
        RecordVideoReceived(complete.data.size());
    }

    // Samples the receiver reports roughly once a second and adjusts the video
    // target. Called from the video thread only; the mutex protects the
    // controller from a concurrent SetVideoBitrate() on the UI thread.
    void UpdateAdaptiveBitrate() {
        const auto now = NowMilliseconds();
        if (lastAbrMs != 0 && now - lastAbrMs < 1000) return;
        lastAbrMs = now;
        const auto summary = network.Snapshot();
        {
            std::lock_guard lock(abrMutex);
            abr.OnReport(summary.outboundLoss, now);
            abr.Tick(now);
        }
        // Audio follows the same congestion signal, but with a hard floor: a
        // dropped video frame is cosmetic, dropped speech is not.
        const int opusBitrate = summary.outboundLoss >= 0.08 ? 16000
                               : summary.outboundLoss >= 0.02 ? 24000
                                                              : 32000;
        voice.SetMicrophoneBitrate(opusBitrate);
    }

    [[nodiscard]] double EffectiveVideoBitrate() {
        std::lock_guard lock(abrMutex);
        return abr.TargetBps();
    }

    // Target both the pacer and the encoder should use. ABR follows receiver
    // reports; the reliable TCP tunnel is additionally capped so a head-of-line
    // backlog cannot grow. Keeping this in one place prevents the encoder from
    // producing 8 Mbps frames that the pacer then has to drop.
    [[nodiscard]] double OutgoingBitrate() {
        if (network.TcpMediaActive()) return kTcpMediaVideoBitrateBps;
        return std::max(500000.0, EffectiveVideoBitrate());
    }

    void StartVideoThread() {
        videoStopping.store(false);
        lastAbrMs = 0;
        videoQueue.Reopen();
        videoQueue.Clear();
        videoThread = std::thread([this] {
            const auto fragmentBytes = kVideoPayloadBytes;
            net::TokenBucketPacer pacer;
            while (!videoStopping.load()) {
                VideoJob job;
                if (!videoQueue.WaitPop(job, std::chrono::milliseconds(100))) {
                    UpdateAdaptiveBitrate();
                    continue;
                }
                if (videoStopping.load()) break;
                UpdateAdaptiveBitrate();
                if (job.payload.empty() || job.payload.size() > protocol::kMaxVideoFrameBytes) continue;

                const auto fragmentCount = (job.payload.size() + fragmentBytes - 1) / fragmentBytes;
                if (fragmentCount == 0 || fragmentCount > protocol::kMaxVideoFragments) continue;
                const auto frameId = nextVideoFrameId.fetch_add(1);
                const auto timestamp = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
                std::uint8_t flags = job.keyframe ? protocol::kMediaFlagKeyframe : 0;
                if (job.codec == VideoCodec::H264) flags |= protocol::kMediaFlagCodecH264;
                if (job.codec == VideoCodec::JpegCompat) flags |= protocol::kMediaFlagCodecJpegCompat;
                const auto bitrate = OutgoingBitrate();
                pacer.Configure(bitrate);

                std::size_t sentFragments = 0;
                for (std::size_t index = 0; index < fragmentCount && !videoStopping.load(); ++index) {
                    const auto offset = index * fragmentBytes;
                    const auto bytes = std::min(fragmentBytes, job.payload.size() - offset);

                    // Token bucket instead of a strict per-fragment schedule: a
                    // keyframe can spend the accumulated burst immediately while
                    // the long-term rate still matches the target, so latency
                    // stays bounded without starving the encoder.
                    const double bits = static_cast<double>(bytes) * 8.0;
                    for (;;) {
                        const auto waitMicros = pacer.Reserve(bits, NowMicroseconds());
                        if (waitMicros == 0) break;
                        if (videoStopping.load()) break;
                        const auto slice = std::min<std::uint64_t>(waitMicros, 2000);
                        std::this_thread::sleep_for(std::chrono::microseconds(slice));
                    }
                    if (videoStopping.load()) break;
                    if (!network.SendVideo(nextVideoSequence.fetch_add(1), timestamp, flags, frameId,
                                           static_cast<std::uint16_t>(index), static_cast<std::uint16_t>(fragmentCount),
                                           std::span<const std::uint8_t>(job.payload.data() + offset, bytes))) {
                        break;
                    }
                    ++sentFragments;
                }
                // Count only complete frames: a partially queued frame would
                // otherwise inflate the reported FPS while the viewer sees none.
                if (sentFragments == fragmentCount) RecordVideoSent(job.payload.size());
            }
        });
    }

    void StopVideoThread() {
        videoStopping.store(true);
        videoQueue.Close();
        if (videoThread.joinable()) videoThread.join();
        videoQueue.Clear();
    }
};

ClientSession::ClientSession() : impl_(std::make_unique<Impl>()) {}
ClientSession::~ClientSession() { Stop(); }

bool ClientSession::Start(const ClientSessionConfig& config, std::string& error) {
    Stop();
    impl_->ResetMediaStats();
    {
        // A fresh session must not inherit partial frames or frame-id high-water
        // marks from a previous connection.
        std::lock_guard lock(impl_->videoMutex);
        impl_->pendingVideo.clear();
        impl_->pendingOrder.clear();
        impl_->pendingVideoBytes = 0;
        impl_->frameSequencer.Reset();
    }
    impl_->config = config;

    std::string networkError;
    if (!impl_->network.Start(config.network, networkError)) {
        error = networkError;
        return false;
    }

    impl_->network.SetAudioSink([this](const MediaPacket& packet) {
        if (packet.type != protocol::MediaType::Audio || !impl_->audioRunning.load()) return;
        const bool systemAudio = (packet.flags & protocol::kMediaFlagSystemAudio) != 0;
        impl_->voice.SubmitPacket(packet.sessionId, systemAudio, packet.sequence, packet.timestamp, packet.payload);
    });
    impl_->network.SetVideoSink([this](const MediaPacket& packet) { impl_->SubmitVideo(packet); });

    impl_->StartVideoThread();

    impl_->audioRunning.store(false);
    if (!config.enableAudio) {
        SetAudioError(impl_->audioErrorMutex, impl_->audioError, "Audio disabled by configuration");
    } else {
        std::string audioError;
        if (impl_->voice.Start(config.audio, [this](const audio::EncodedVoiceFrame& frame) {
                (void)impl_->network.SendAudio(frame.sequence, frame.timestamp, frame.payload, frame.systemAudio);
            }, audioError)) {
            impl_->voice.SetMicrophoneMuted(config.audio.microphoneMuted);
            SetAudioError(impl_->audioErrorMutex, impl_->audioError, {});
            impl_->audioRunning.store(true);
        } else {
            SetAudioError(impl_->audioErrorMutex, impl_->audioError, std::move(audioError));
        }
    }

    error.clear();
    return true;
}

void ClientSession::Stop() {
    impl_->audioRunning.store(false);
    impl_->StopVideoThread();
    impl_->network.Stop();
    impl_->voice.Stop();
}

bool ClientSession::RestartAudio(std::string& error) {
    if (!impl_->config.enableAudio) {
        error = "Audio disabled by configuration";
        SetAudioError(impl_->audioErrorMutex, impl_->audioError, error);
        return false;
    }
    impl_->audioRunning.store(false);
    if (!impl_->voice.Restart(error)) {
        SetAudioError(impl_->audioErrorMutex, impl_->audioError, error);
        return false;
    }
    impl_->voice.SetMicrophoneMuted(impl_->config.audio.microphoneMuted);
    SetAudioError(impl_->audioErrorMutex, impl_->audioError, error);
    impl_->audioRunning.store(true);
    return true;
}

bool ClientSession::SetAudioDevices(const std::wstring& captureDeviceId, const std::wstring& playbackDeviceId,
                                    std::string& error) {
    if (!impl_->config.enableAudio) {
        error = "Audio disabled by configuration";
        return false;
    }
    impl_->config.audio.captureDeviceId = captureDeviceId;
    impl_->config.audio.playbackDeviceId = playbackDeviceId;
    // Keep the streams alive while switching: the old ones are closed inside
    // Restart only after the new configuration is in place.
    if (!impl_->voice.SetDevices(captureDeviceId, playbackDeviceId, error)) {
        SetAudioError(impl_->audioErrorMutex, impl_->audioError, error);
        impl_->audioRunning.store(false);
        return false;
    }
    SetAudioError(impl_->audioErrorMutex, impl_->audioError, error);
    impl_->audioRunning.store(true);
    return true;
}

void ClientSession::SetMicrophoneGain(const float gain) { impl_->voice.SetMicrophoneGain(gain); }
void ClientSession::SetAudioProcessing(const audio::AudioProcessingSettings& settings) {
    impl_->config.audio.processing = settings;
    impl_->voice.SetAudioProcessing(settings);
}
void ClientSession::SetMasterVolume(const float volume) {
    impl_->config.audio.masterVolume = volume;
    impl_->voice.SetMasterVolume(volume);
}

void ClientSession::SetLocalMicrophoneMuted(const bool muted) { impl_->voice.SetMicrophoneMuted(muted); }

void ClientSession::SetDeafened(const bool deafened) { impl_->voice.SetDeafened(deafened); }

bool ClientSession::IsDeafened() const noexcept { return impl_->voice.IsDeafened(); }

bool ClientSession::IsRunning() const noexcept { return impl_->network.IsRunning(); }
bool ClientSession::AudioRunning() const noexcept { return impl_->audioRunning.load(); }
bool ClientSession::MicrophoneRunning() const noexcept { return impl_->voice.MicrophoneRunning(); }
bool ClientSession::PlaybackRunning() const noexcept { return impl_->voice.PlaybackRunning(); }
std::string ClientSession::MicrophoneError() const { return impl_->voice.MicrophoneError(); }
std::string ClientSession::AudioError() const {
    const auto last = impl_->voice.LastError();
    if (!last.empty()) return last;
    std::lock_guard lock(impl_->audioErrorMutex);
    return impl_->audioError;
}
ConnectionState ClientSession::State() const noexcept { return impl_->network.State(); }
std::uint32_t ClientSession::SessionId() const noexcept { return impl_->network.SessionId(); }

bool ClientSession::CreateChannel(const std::string& name) {
    if (name.empty() || name.size() > 64) return false;
    protocol::Writer writer;
    if (!writer.String(name, 64)) return false;
    return impl_->network.SendControl(protocol::ControlType::CreateChannel, writer.Data());
}

bool ClientSession::JoinChannel(const std::uint32_t channelId) {
    if (channelId == 0) return false;
    protocol::Writer writer;
    writer.U32(channelId);
    return impl_->network.SendControl(protocol::ControlType::JoinChannel, writer.Data());
}

bool ClientSession::LeaveChannel() {
    return impl_->network.SendControl(protocol::ControlType::LeaveChannel);
}

bool ClientSession::SetMicrophoneMuted(const bool muted) {
    impl_->voice.SetMicrophoneMuted(muted);
    protocol::Writer writer;
    writer.U8(muted ? 1 : 0);
    return impl_->network.SendControl(protocol::ControlType::SetMuted, writer.Data());
}

bool ClientSession::SetSharing(const bool sharing, const std::uint16_t width, const std::uint16_t height) {
    if (sharing && (width == 0 || height == 0)) return false;
    protocol::Writer writer;
    writer.U8(sharing ? 1 : 0);
    writer.U16(width);
    writer.U16(height);
    return impl_->network.SendControl(protocol::ControlType::SetSharing, writer.Data());
}

bool ClientSession::SetSystemAudioEnabled(const bool enabled, std::string& error) {
    if (!impl_->audioRunning.load()) {
        error = "Audio is not available";
        return false;
    }
    return impl_->voice.SetSystemAudioEnabled(enabled, error);
}

bool ClientSession::SystemAudioEnabled() const noexcept { return impl_->voice.IsSystemAudioEnabled(); }

bool ClientSession::SendVideoFrame(const std::span<const std::uint8_t> payload, const VideoCodec codec,
                                   const bool keyframe) {
    if (payload.empty() || payload.size() > protocol::kMaxVideoFrameBytes) return false;
    Impl::VideoJob job;
    job.payload.assign(payload.begin(), payload.end());
    job.codec = codec;
    job.keyframe = keyframe;
    // A keyframe was explicitly requested (or opens a share); make room so the
    // drop-oldest policy cannot throw it away behind live frames.
    if (keyframe) impl_->videoQueue.Clear();
    return impl_->videoQueue.TryPush(std::move(job));
}

bool ClientSession::ServerSupportsH264() const noexcept { return impl_->network.ServerSupportsH264(); }

bool ClientSession::CompanionNeeded() const noexcept { return impl_->network.CompanionNeeded(); }

void ClientSession::SetVideoBitrate(const double bitrateBps) noexcept {
    const auto ceiling = bitrateBps > 0.0 ? bitrateBps : kDefaultVideoBitrateBps;
    impl_->videoBitrateBps.store(ceiling);
    std::lock_guard lock(impl_->abrMutex);
    impl_->abr.SetBounds(std::min(500000.0, ceiling), ceiling);
    impl_->abr.SetTarget(ceiling);
}

void ClientSession::SetForceTcpMedia(const bool force) { impl_->network.SetForceTcpMedia(force); }
bool ClientSession::ForceTcpMedia() const noexcept { return impl_->network.ForceTcpMedia(); }
double ClientSession::VideoBitrateTarget() const noexcept { return impl_->OutgoingBitrate(); }
NetworkSummary ClientSession::NetworkSnapshot() const {
    auto summary = impl_->network.Snapshot();
    const auto now = NowMilliseconds();
    {
        std::lock_guard lock(impl_->mediaStatsMutex);
        const auto send = impl_->videoSendMeter.Take(now);
        const auto receive = impl_->videoReceiveMeter.Take(now);
        summary.media.framesSent = impl_->videoSendMeter.Events();
        summary.media.framesReceived = impl_->videoReceiveMeter.Events();
        summary.media.sendFps = send.eventsPerSecond;
        summary.media.sendBytesPerSecond = send.bytesPerSecond;
        summary.media.receiveFps = receive.eventsPerSecond;
        summary.media.framesDropped = impl_->receiveDropped.load(std::memory_order_relaxed);
    }
    // Sampled outside the stats lock: the video thread takes abrMutex before it
    // records a sent frame, so nesting the two locks here could deadlock.
    summary.media.targetBitrateBps = impl_->OutgoingBitrate();
    return summary;
}

bool ClientSession::RequestKeyframe(const std::uint32_t targetSessionId) {
    return impl_->network.RequestKeyframe(targetSessionId);
}

bool ClientSession::SendChat(const std::string& text) { return impl_->network.SendChat(text); }
bool ClientSession::SendTyping() { return impl_->network.SendTyping(); }

void ClientSession::SetVideoFrameCallback(VideoFrameCallback callback) {
    std::lock_guard lock(impl_->videoMutex);
    impl_->videoCallback = std::move(callback);
}

void ClientSession::SetUserVolume(const std::uint32_t userId, const float volume) { impl_->voice.SetUserVolume(userId, volume); }
void ClientSession::SetUserMuted(const std::uint32_t userId, const bool muted) { impl_->voice.SetUserMuted(userId, muted); }
void ClientSession::SetUserScreenVolume(const std::uint32_t userId, const float volume) { impl_->voice.SetUserScreenVolume(userId, volume); }
float ClientSession::LocalLevel() const noexcept { return impl_->voice.LocalLevel(); }
float ClientSession::UserLevel(const std::uint32_t userId) const { return impl_->voice.UserLevel(userId); }
float ClientSession::UserScreenLevel(const std::uint32_t userId) const { return impl_->voice.UserScreenLevel(userId); }
std::uint64_t ClientSession::ReceivedPackets() const noexcept { return impl_->voice.ReceivedPackets(); }
std::uint64_t ClientSession::ReceivedSystemPackets() const noexcept { return impl_->voice.ReceivedSystemPackets(); }

std::optional<NetworkEvent> ClientSession::TryPopEvent() { return impl_->network.TryPopEvent(); }
std::vector<NetworkEvent> ClientSession::PopEvents() { return impl_->network.PopEvents(); }

} // namespace vibez::client
