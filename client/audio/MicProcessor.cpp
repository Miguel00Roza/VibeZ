#include "client/audio/MicProcessor.hpp"

#include <speex/speex_echo.h>
#include <speex/speex_preprocess.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <mutex>
#include <vector>

namespace vibez::audio {
namespace {

constexpr float kHighPassHz = 90.0F;
constexpr int kEchoTailMs = 200;
constexpr float kAgcTarget = 12000.0F;
constexpr int kEchoSuppressDb = -40;
// 300 ms hold keeps the gate open through the natural gaps between words.
constexpr int kGateHoldFrames = 15;
constexpr float kGateRelease = 0.72F;

std::int16_t ToPcm(const float value) {
    return static_cast<std::int16_t>(std::lround(std::clamp(value, -32768.0F, 32767.0F)));
}

} // namespace

struct MicProcessor::Impl {
    mutable std::mutex mutex;
    int sampleRate{48000};
    int frameSamples{960};
    AudioProcessingSettings settings;

    SpeexEchoState* echo{};
    SpeexPreprocessState* preprocess{};
    bool preprocessActive{};

    std::deque<std::int16_t> reference;
    std::size_t maxReference{48000}; // one second of history
    std::vector<std::int16_t> referenceScratch;
    std::vector<std::int16_t> echoScratch;
    std::vector<std::int16_t> highPassScratch;

    float highPassAlpha{};
    float highPassPrevIn{};
    float highPassPrevOut{};

    float gateGain{1.0F};
    int gateHold{};
    std::atomic_bool voiceActive{true};

    ~Impl() { ReleaseStates(); }

    void ReleaseStates() {
        if (preprocess) {
            speex_preprocess_state_destroy(preprocess);
            preprocess = nullptr;
        }
        if (echo) {
            speex_echo_state_destroy(echo);
            echo = nullptr;
        }
    }

    void ApplySettingsLocked() {
        if (!preprocess) return;
        int denoise = settings.noiseSuppression ? 1 : 0;
        int agc = settings.automaticGain ? 1 : 0;
        int vad = settings.voiceActivityDetection ? 1 : 0;
        speex_preprocess_ctl(preprocess, SPEEX_PREPROCESS_SET_DENOISE, &denoise);
        speex_preprocess_ctl(preprocess, SPEEX_PREPROCESS_SET_AGC, &agc);
        speex_preprocess_ctl(preprocess, SPEEX_PREPROCESS_SET_VAD, &vad);

        float agcTarget = kAgcTarget;
        speex_preprocess_ctl(preprocess, SPEEX_PREPROCESS_SET_AGC_LEVEL, &agcTarget);
        int noiseSuppress = std::clamp(settings.noiseSuppressionLevel, -60, -6);
        speex_preprocess_ctl(preprocess, SPEEX_PREPROCESS_SET_NOISE_SUPPRESS, &noiseSuppress);
        int echoSuppress = kEchoSuppressDb;
        speex_preprocess_ctl(preprocess, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS, &echoSuppress);

        SpeexEchoState* echoState = settings.echoCancellation ? echo : nullptr;
        speex_preprocess_ctl(preprocess, SPEEX_PREPROCESS_SET_ECHO_STATE, echoState);

        preprocessActive = settings.echoCancellation || settings.noiseSuppression ||
                           settings.automaticGain || settings.voiceActivityDetection;
    }

    void Configure(const int rate, const int frame, const AudioProcessingSettings& newSettings) {
        std::lock_guard lock(mutex);
        ReleaseStates();
        sampleRate = rate > 0 ? rate : 48000;
        frameSamples = frame > 0 ? frame : 960;
        settings = newSettings;

        highPassAlpha = 1.0F / (1.0F + 2.0F * 3.14159265358979323846F * kHighPassHz /
                                          static_cast<float>(sampleRate));
        highPassPrevIn = 0.0F;
        highPassPrevOut = 0.0F;
        gateGain = 1.0F;
        gateHold = 0;
        voiceActive.store(!settings.voiceActivityDetection);
        reference.clear();
        maxReference = static_cast<std::size_t>(sampleRate);
        referenceScratch.assign(static_cast<std::size_t>(frameSamples), 0);
        echoScratch.assign(static_cast<std::size_t>(frameSamples), 0);
        highPassScratch.assign(static_cast<std::size_t>(frameSamples), 0);

        preprocess = speex_preprocess_state_init(frameSamples, sampleRate);
        if (settings.echoCancellation) {
            const int filterLength = sampleRate * kEchoTailMs / 1000;
            echo = speex_echo_state_init(frameSamples, filterLength);
            if (echo) {
                int echoRate = sampleRate;
                speex_echo_ctl(echo, SPEEX_ECHO_SET_SAMPLING_RATE, &echoRate);
            }
        }
        ApplySettingsLocked();
    }
};

MicProcessor::MicProcessor() : impl_(std::make_unique<Impl>()) {}
MicProcessor::~MicProcessor() = default;

void MicProcessor::Configure(const int sampleRate, const int frameSamples,
                             const AudioProcessingSettings& settings) {
    impl_->Configure(sampleRate, frameSamples, settings);
}

void MicProcessor::SetSettings(const AudioProcessingSettings& settings) {
    std::lock_guard lock(impl_->mutex);
    impl_->settings = settings;
    if (!settings.echoCancellation && impl_->echo) {
        speex_echo_state_destroy(impl_->echo);
        impl_->echo = nullptr;
    } else if (settings.echoCancellation && !impl_->echo && impl_->frameSamples > 0) {
        const int filterLength = impl_->sampleRate * kEchoTailMs / 1000;
        impl_->echo = speex_echo_state_init(impl_->frameSamples, filterLength);
        if (impl_->echo) {
            int echoRate = impl_->sampleRate;
            speex_echo_ctl(impl_->echo, SPEEX_ECHO_SET_SAMPLING_RATE, &echoRate);
        }
    }
    impl_->ApplySettingsLocked();
}

void MicProcessor::PushPlaybackReference(const std::span<const std::int16_t> samples) {
    if (samples.empty()) return;
    std::lock_guard lock(impl_->mutex);
    impl_->reference.insert(impl_->reference.end(), samples.begin(), samples.end());
    while (impl_->reference.size() > impl_->maxReference) impl_->reference.pop_front();
}

void MicProcessor::Process(const std::span<const std::int16_t> input, const std::span<std::int16_t> output) {
    std::lock_guard lock(impl_->mutex);
    const std::size_t frames = std::min({input.size(), output.size(),
                                         static_cast<std::size_t>(impl_->frameSamples)});
    if (frames == 0) return;

    // 1. High-pass: removes DC offset and the low rumble that makes the
    //    denoiser and the AGC work harder than they need to.
    auto& hp = impl_->highPassScratch;
    for (std::size_t i = 0; i < frames; ++i) {
        const float x = static_cast<float>(input[i]);
        const float y = impl_->highPassAlpha * (impl_->highPassPrevOut + x - impl_->highPassPrevIn);
        impl_->highPassPrevIn = x;
        impl_->highPassPrevOut = y;
        hp[i] = ToPcm(y);
    }

    // 2. Echo cancellation against the most recent playback frame. The
    //    adaptive tail absorbs the WASAPI output latency.
    auto& staged = impl_->echoScratch;
    if (impl_->settings.echoCancellation && impl_->echo) {
        auto& ref = impl_->referenceScratch;
        if (impl_->reference.size() >= frames) {
            std::copy(impl_->reference.end() - static_cast<std::ptrdiff_t>(frames),
                      impl_->reference.end(), ref.begin());
        } else {
            // Not enough history yet: pad with silence on the left so the
            // newest samples stay aligned with the current capture frame.
            const auto have = impl_->reference.size();
            std::fill(ref.begin(), ref.begin() + static_cast<std::ptrdiff_t>(frames - have), 0);
            std::copy(impl_->reference.begin(), impl_->reference.end(),
                      ref.begin() + static_cast<std::ptrdiff_t>(frames - have));
        }
        speex_echo_cancellation(impl_->echo, hp.data(), ref.data(), staged.data());
    } else {
        std::copy(hp.begin(), hp.begin() + static_cast<std::ptrdiff_t>(frames), staged.begin());
    }

    // 3. Noise suppression, AGC and VAD.
    if (impl_->preprocessActive && impl_->preprocess) {
        const int vad = speex_preprocess_run(impl_->preprocess, staged.data());
        impl_->voiceActive.store(vad != 0);
    } else {
        impl_->voiceActive.store(true);
    }

    // 4. VAD gate: stay open through short pauses, fade out sustained silence.
    if (impl_->settings.voiceActivityDetection) {
        if (impl_->voiceActive.load()) {
            impl_->gateHold = kGateHoldFrames;
            impl_->gateGain = 1.0F;
        } else if (impl_->gateHold > 0) {
            --impl_->gateHold;
        } else {
            impl_->gateGain *= kGateRelease;
        }
    } else {
        impl_->gateGain = 1.0F;
    }

    const float gate = impl_->gateGain;
    for (std::size_t i = 0; i < frames; ++i) {
        output[i] = gate >= 0.999F ? staged[i]
                                   : ToPcm(static_cast<float>(staged[i]) * gate);
    }
    for (std::size_t i = frames; i < output.size(); ++i) output[i] = 0;
}

bool MicProcessor::VoiceActive() const noexcept { return impl_->voiceActive.load(); }

void MicProcessor::Reset() {
    std::lock_guard lock(impl_->mutex);
    if (impl_->echo) speex_echo_state_reset(impl_->echo);
    impl_->reference.clear();
    impl_->highPassPrevIn = 0.0F;
    impl_->highPassPrevOut = 0.0F;
    impl_->gateGain = 1.0F;
    impl_->gateHold = 0;
    impl_->voiceActive.store(!impl_->settings.voiceActivityDetection);
}

} // namespace vibez::audio
