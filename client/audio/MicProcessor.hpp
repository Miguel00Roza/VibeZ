#pragma once

#include <cstdint>
#include <memory>
#include <span>

namespace vibez::audio {

// Discord-style microphone treatment. Every switch is independent so the user
// can trade CPU for quality the same way the big clients do.
struct AudioProcessingSettings {
    bool echoCancellation{true};
    bool noiseSuppression{true};
    bool automaticGain{true};
    // Voice activity detection drives the noise gate that removes the hiss
    // between words. Turn it off to keep the microphone always open.
    bool voiceActivityDetection{true};
    // Minimum level, in dBFS, for the gate to consider a frame as speech.
    // Higher values are less sensitive (only louder voices open the gate).
    int voiceActivityThresholdDb{-45};
    // Maximum attenuation applied by the denoiser, in dB (negative).
    int noiseSuppressionLevel{-25};
};

// Runs the microphone chain before Opus:
// high-pass -> echo cancellation -> noise suppression -> AGC -> VAD gate.
// The echo canceller needs the audio currently leaving the speakers, so the
// playback thread feeds it through PushPlaybackReference().
//
// Process() and PushPlaybackReference() are called from different threads and
// are internally serialized; Configure()/Reset() may run from the UI thread.
class MicProcessor {
public:
    MicProcessor();
    ~MicProcessor();
    MicProcessor(const MicProcessor&) = delete;
    MicProcessor& operator=(const MicProcessor&) = delete;

    void Configure(int sampleRate, int frameSamples, const AudioProcessingSettings& settings);
    void SetSettings(const AudioProcessingSettings& settings);
    // Reference must be 48 kHz mono; a large block is fine. The frame delayed by
    // the playback buffer is used for each Process() call so the canceller sees
    // what is actually audible in the room right now.
    void PushPlaybackReference(std::span<const std::int16_t> samples);
    // input.size() must match the configured frame size.
    void Process(std::span<const std::int16_t> input, std::span<std::int16_t> output);
    [[nodiscard]] bool VoiceActive() const noexcept;
    void Reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vibez::audio
