#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace vibez::video {

// Writes decoded screen frames to an MP4 file through the Media Foundation Sink
// Writer, which picks an installed H.264 encoder (hardware when available).
// Frames arrive as tightly packed BGRA from the viewer; the recorder converts
// them to NV12 so the Sink Writer does not have to negotiate an RGB input type.
class VideoRecorder {
public:
    VideoRecorder();
    ~VideoRecorder();
    VideoRecorder(const VideoRecorder&) = delete;
    VideoRecorder& operator=(const VideoRecorder&) = delete;

    bool Start(const std::wstring& path, int width, int height, int fps, int bitrateBps,
               std::string& error);
    bool WriteFrame(const std::uint8_t* bgra, int stride, std::int64_t timestampMs);
    void Stop();

    [[nodiscard]] bool Active() const noexcept;
    [[nodiscard]] int width() const;
    [[nodiscard]] int height() const;
    [[nodiscard]] const std::string& LastError() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vibez::video
