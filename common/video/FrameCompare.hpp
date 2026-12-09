#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace vibez::video {

// Exact pixel comparison used to skip a screen frame that did not change.
// Rows may have different padding because QImage keeps scanlines aligned, so
// only the visible bytes are compared. The scan stops at the first difference:
// a busy screen costs almost nothing while a static one pays a single memory
// pass, which is far cheaper than encoding and sending the same picture again.
inline bool SamePixels(const std::uint8_t* first, const int firstStride, const std::uint8_t* second,
                       const int secondStride, const int width, const int height, const int bytesPerPixel) {
    if (first == nullptr || second == nullptr || width <= 0 || height <= 0 || bytesPerPixel <= 0) return false;
    const auto rowBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(bytesPerPixel);
    if (firstStride <= 0 || secondStride <= 0 || static_cast<std::size_t>(firstStride) < rowBytes ||
        static_cast<std::size_t>(secondStride) < rowBytes) {
        return false;
    }
    for (int row = 0; row < height; ++row) {
        const auto* firstRow = first + static_cast<std::ptrdiff_t>(row) * firstStride;
        const auto* secondRow = second + static_cast<std::ptrdiff_t>(row) * secondStride;
        if (std::memcmp(firstRow, secondRow, rowBytes) != 0) return false;
    }
    return true;
}

} // namespace vibez::video
