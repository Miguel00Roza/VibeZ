#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vibez::video {

// One encoded H.264 access unit in Annex-B format (start codes preserved). The
// transport fragments it; the receiver concatenates the fragments back into a
// single buffer before handing it to H264Decoder.
struct EncodedFrame {
    std::vector<std::uint8_t> data;
    bool keyframe{};
};

// Decoded picture in tightly packed BGRA (top-down). The UI wraps the bytes in
// a QImage without another conversion.
struct DecodedFrame {
    int width{};
    int height{};
    std::vector<std::uint8_t> bgra;

    [[nodiscard]] bool Empty() const noexcept { return width <= 0 || height <= 0 || bgra.empty(); }
};

// Hardware-first Media Foundation H.264 encoder with a software fallback. The
// class is intentionally synchronous: the capture timer feeds one frame at a
// time and the MFT hands the access unit back before Encode returns.
class H264Encoder {
public:
    H264Encoder();
    ~H264Encoder();
    H264Encoder(const H264Encoder&) = delete;
    H264Encoder& operator=(const H264Encoder&) = delete;

    // Returns false when no usable MFT exists or the requested size/rate is
    // rejected. Callers fall back to JPEG and never leave the user without a
    // share. `hardware` reports whether a hardware MFT was selected.
    bool Initialize(int width, int height, int fps, int bitrateBps);
    bool Reconfigure(int width, int height, int fps, int bitrateBps);
    void Reset();
    void SetBitrate(int bitrateBps);
    void RequestKeyframe() noexcept;

    // Encodes one NV12 frame. `stride` is the Y-plane stride in bytes; the UV
    // plane follows immediately after (stride * height when tightly packed).
    bool Encode(const std::uint8_t* nv12, int stride, EncodedFrame& out);

    [[nodiscard]] bool Ready() const noexcept;
    [[nodiscard]] bool Hardware() const noexcept;
    [[nodiscard]] const std::string& LastError() const noexcept;

    // Quick capability probe used by the UI before offering H.264.
    [[nodiscard]] static bool Available();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Media Foundation H.264 decoder. Recreates the underlying MFT when the stream
// resolution changes, which is what the decoder reports through
// MF_E_TRANSFORM_STREAM_CHANGE on the keyframe that follows a reconfiguration.
class H264Decoder {
public:
    H264Decoder();
    ~H264Decoder();
    H264Decoder(const H264Decoder&) = delete;
    H264Decoder& operator=(const H264Decoder&) = delete;

    // Result of feeding one access unit. `Pending` means the MFT accepted the
    // packet but still owes a picture (a pipeline delay, common in low-latency
    // hardware decoders). Callers must not mistake it for a lost reference and
    // request a keyframe on every tick.
    enum class DecodeStatus { Frame, Pending, Failed };

    DecodeStatus DecodeFrame(const std::uint8_t* data, std::size_t size, DecodedFrame& out);
    // Convenience for tests and callers that only care about a picture.
    bool Decode(const std::uint8_t* data, std::size_t size, DecodedFrame& out) {
        return DecodeFrame(data, size, out) == DecodeStatus::Frame;
    }
    void Reset();
    // Optional hint for decoders that reject an input type without a frame
    // size. The UI passes the resolver's announced share dimensions.
    void SetStreamSize(int width, int height);
    [[nodiscard]] bool Ready() const noexcept;
    [[nodiscard]] const std::string& LastError() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Converts tightly packed BGRA/RGB32 pixels to NV12, the encoder's input
// format. Kept here so capture code does not depend on Media Foundation.
void BgraToNv12(const std::uint8_t* bgra, int width, int height, int stride, std::vector<std::uint8_t>& out);

// Converts tightly packed NV12 (BT.709 limited range) back to BGRA/RGB32. Used
// by the capture path to produce the low-rate JPEG companion from the GPU
// converted frame without another GPU readback.
void Nv12ToBgra(const std::uint8_t* nv12, int width, int height, int stride, std::vector<std::uint8_t>& out);

} // namespace vibez::video
