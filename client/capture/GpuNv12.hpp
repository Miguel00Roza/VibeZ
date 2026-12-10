#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;

namespace vibez::capture {

// A tightly packed NV12 image produced on the GPU. `stride` is the Y-plane
// pitch in bytes; the UV plane follows immediately after (stride * height) and
// is itself width bytes per row.
struct Nv12Image {
    std::vector<std::uint8_t> bytes;
    int width{};
    int height{};
    int stride{};

    [[nodiscard]] bool Empty() const noexcept {
        return width <= 0 || height <= 0 || bytes.empty();
    }
};

// Converts an incoming BGRA texture to NV12 using the D3D11 video processor, so
// the screen-sharing path never runs a per-pixel loop on the CPU. The output is
// BT.709 limited range, matching the CPU BgraToNv12 used by the encoder.
//
// The class is intentionally Windows-only and keeps no windowing dependency:
// callers hand it the device/context they already use for capture. It is not
// thread-safe; the WGC callback is the only producer.
class GpuNv12Converter {
public:
    GpuNv12Converter();
    ~GpuNv12Converter();
    GpuNv12Converter(const GpuNv12Converter&) = delete;
    GpuNv12Converter& operator=(const GpuNv12Converter&) = delete;

    bool Initialize(ID3D11Device* device, ID3D11DeviceContext* context);
    // `source` must be a BGRA texture with exactly `width` x `height` pixels.
    // `maxWidth` limits the output (0 keeps the full width); the video processor
    // scales on the GPU, so the encoder never receives a bigger picture than
    // the share settings allow.
    bool Convert(ID3D11Texture2D* source, int maxWidth, Nv12Image& out);
    void Reset();

    [[nodiscard]] bool Ready() const noexcept;
    [[nodiscard]] const std::string& LastError() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vibez::capture
