#include "common/video/FrameCompare.hpp"
#include "tests/TestSupport.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace {
using vibez::video::SamePixels;

// Builds a frame with `stride` bytes per row and fills the visible pixels with
// a deterministic pattern; padding keeps whatever the vector was initialised
// with so the tests can prove it is ignored.
std::vector<std::uint8_t> MakeFrame(const int width, const int height, const int stride, const std::uint8_t seed) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(stride) * static_cast<std::size_t>(height), 0xEE);
    for (int row = 0; row < height; ++row) {
        for (int column = 0; column < width * 4; ++column) {
            bytes[static_cast<std::size_t>(row) * static_cast<std::size_t>(stride) +
                  static_cast<std::size_t>(column)] = static_cast<std::uint8_t>(seed + row * 31 + column);
        }
    }
    return bytes;
}
} // namespace

int main() {
    // Identical frames with the same layout compare equal.
    {
        const auto first = MakeFrame(16, 8, 64, 7);
        const auto second = first;
        CHECK(SamePixels(first.data(), 64, second.data(), 64, 16, 8, 4));
    }

    // A different stride is fine as long as the visible pixels match; the
    // padding QImage adds for alignment must not count as a change.
    {
        const auto first = MakeFrame(16, 8, 64, 7);
        const auto second = MakeFrame(16, 8, 128, 7);
        CHECK(SamePixels(first.data(), 64, second.data(), 128, 16, 8, 4));
    }

    // A single changed byte is detected.
    {
        const auto first = MakeFrame(16, 8, 64, 7);
        auto second = first;
        second[2 * 64 + 5] ^= 0xFF;
        CHECK(!SamePixels(first.data(), 64, second.data(), 64, 16, 8, 4));
    }

    // Padding changes alone are not a change of the visible picture: with a
    // 16 px wide frame (64 visible bytes) a 128-byte stride leaves 64 bytes of
    // padding per row that must be ignored, while a visible byte still counts.
    {
        const auto first = MakeFrame(16, 8, 128, 7);
        auto changed = first;
        changed[10] ^= 0xFF;
        CHECK(!SamePixels(first.data(), 128, changed.data(), 128, 16, 8, 4));
        auto padded = first;
        for (int row = 0; row < 8; ++row) {
            padded[static_cast<std::size_t>(row) * 128 + 100] ^= 0xFF;
        }
        CHECK(SamePixels(first.data(), 128, padded.data(), 128, 16, 8, 4));
    }

    // Invalid geometry or a stride shorter than the row is never "equal", so a
    // caller cannot accidentally skip a frame on bad input.
    {
        const auto frame = MakeFrame(16, 8, 64, 7);
        CHECK(!SamePixels(nullptr, 64, frame.data(), 64, 16, 8, 4));
        CHECK(!SamePixels(frame.data(), 64, nullptr, 64, 16, 8, 4));
        CHECK(!SamePixels(frame.data(), 64, frame.data(), 64, 0, 8, 4));
        CHECK(!SamePixels(frame.data(), 64, frame.data(), 64, 16, 0, 4));
        CHECK(!SamePixels(frame.data(), 32, frame.data(), 64, 16, 8, 4));
    }

    return vibez::test::Finish("frame compare tests");
}
