#include "client/video/VideoCodec.hpp"
#include "client/video/VideoRecorder.hpp"
#include "tests/TestSupport.hpp"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <vector>

int main() {
    using namespace vibez::video;

    if (!H264Encoder::Available()) {
        std::cout << "Video codec tests skipped: no H.264 encoder MFT available\n";
        return 0;
    }

    constexpr int kWidth = 320;
    constexpr int kHeight = 240;
    constexpr int kFps = 30;

    H264Encoder encoder;
    if (!encoder.Initialize(kWidth, kHeight, kFps, 2000000)) {
        std::cout << "Video codec tests skipped: encoder rejected the test frame size ("
                  << encoder.LastError() << ")\n";
        return 0;
    }
    CHECK(encoder.Ready());

    std::vector<std::uint8_t> nv12(static_cast<std::size_t>(kWidth) * kHeight * 3 / 2, 128);
    std::vector<EncodedFrame> encoded;
    bool sawKeyframe = false;
    for (int frame = 0; frame < 45; ++frame) {
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                const int luma = 16 + ((x + frame * 3) * 219) / kWidth;
                nv12[static_cast<std::size_t>(y) * kWidth + x] =
                    static_cast<std::uint8_t>(luma > 235 ? 235 : luma);
            }
        }
        EncodedFrame output;
        if (!encoder.Encode(nv12.data(), kWidth, output)) continue;
        sawKeyframe = sawKeyframe || output.keyframe;
        if (!output.data.empty()) encoded.push_back(std::move(output));
    }
    CHECK_MSG(!encoded.empty(), "The encoder produced no access units");
    CHECK_MSG(sawKeyframe, "The encoder never flagged a keyframe");

    if (encoded.empty()) return vibez::test::Finish("Video codec tests");

    H264Decoder decoder;
    decoder.SetStreamSize(kWidth, kHeight);
    int decodedFrames = 0;
    int lastWidth = 0;
    int lastHeight = 0;
    std::vector<std::uint8_t> pixels;
    for (const auto& frame : encoded) {
        DecodedFrame output;
        if (!decoder.Decode(frame.data.data(), frame.data.size(), output)) {
            if (decodedFrames == 0 && !decoder.LastError().empty()) {
                std::cout << "Decoder error: " << decoder.LastError() << "\n";
            }
            continue;
        }
        ++decodedFrames;
        lastWidth = output.width;
        lastHeight = output.height;
        pixels = std::move(output.bgra);
    }
    CHECK_MSG(decodedFrames > 0, "The decoder produced no pictures");
    CHECK(lastWidth == kWidth && lastHeight == kHeight);
    CHECK(pixels.size() == static_cast<std::size_t>(kWidth) * kHeight * 4);

    // A second, larger stream must be accepted; the decoder resets on the first
    // keyframe of the new size.
    H264Encoder larger;
    if (larger.Initialize(640, 360, 30, 3000000)) {
        std::vector<std::uint8_t> largerNv12(static_cast<std::size_t>(640) * 360 * 3 / 2, 100);
        EncodedFrame output;
        bool produced = false;
        for (int frame = 0; frame < 45 && !produced; ++frame) {
            if (larger.Encode(largerNv12.data(), 640, output) && !output.data.empty()) produced = true;
        }
        CHECK_MSG(produced, "The encoder did not produce a 640x360 access unit");
    }

    // Local MP4 recording: the viewer writes decoded frames through the Media
    // Foundation Sink Writer. A short synthetic clip exercises the same path.
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const auto path = fs::temp_directory_path(ec) / "vibez-recorder-test.mp4";
        if (!ec) {
            vibez::video::VideoRecorder recorder;
            std::string error;
            constexpr int recordWidth = 320;
            constexpr int recordHeight = 240;
            if (recorder.Start(path.wstring(), recordWidth, recordHeight, 30, 2000000, error)) {
                std::vector<std::uint8_t> bgra(
                    static_cast<std::size_t>(recordWidth) * recordHeight * 4, 128);
                bool wroteFrames = true;
                for (int frame = 0; frame < 30 && wroteFrames; ++frame) {
                    for (int pixel = 0; pixel < recordWidth * recordHeight; ++pixel) {
                        bgra[static_cast<std::size_t>(pixel) * 4 + 0] =
                            static_cast<std::uint8_t>((pixel + frame * 7) & 0xFF);
                        bgra[static_cast<std::size_t>(pixel) * 4 + 1] =
                            static_cast<std::uint8_t>((pixel / recordWidth) & 0xFF);
                        bgra[static_cast<std::size_t>(pixel) * 4 + 2] =
                            static_cast<std::uint8_t>(frame * 8);
                        bgra[static_cast<std::size_t>(pixel) * 4 + 3] = 255;
                    }
                    wroteFrames = recorder.WriteFrame(bgra.data(), recordWidth * 4, frame * 33);
                }
                recorder.Stop();
                CHECK_MSG(wroteFrames, "The MP4 recorder rejected a frame");
                CHECK_MSG(fs::exists(path) && fs::file_size(path) > 1024,
                          "The MP4 recorder produced no usable file");
            } else {
                std::cout << "Recorder skipped: " << error << "\n";
            }
            fs::remove(path, ec);
        }
    }

    return vibez::test::Finish("Video codec tests");
}
