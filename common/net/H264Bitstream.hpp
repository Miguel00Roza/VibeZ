#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

namespace vibez::net {

// One NAL unit found inside an Annex B access unit. `offset` points at the NAL
// header byte (the start code is not included) and `size` counts only the NAL.
struct NalUnit {
    std::size_t offset{};
    std::size_t size{};
    std::uint8_t type{}; // nal_unit_type (header byte & 0x1F)
};

// Splits an Annex B byte stream (00 00 01 / 00 00 00 01 start codes) into its
// NAL units. A four-byte start code is detected at its second zero, so a single
// zero just before a following start code is treated as that code's zero_byte.
// Trailing zeros at the very end of the buffer are kept: they belong to the last
// NAL. This is safe for the encoder output this project produces because
// emulation prevention keeps raw zeros out of the RBSP tail.
inline std::vector<NalUnit> SplitAnnexB(const std::span<const std::uint8_t> data) {
    std::vector<NalUnit> units;
    const auto findStart = [&](const std::size_t from) {
        for (std::size_t position = from; position + 3 <= data.size(); ++position) {
            if (data[position] == 0 && data[position + 1] == 0 && data[position + 2] == 1) return position;
        }
        return data.size();
    };

    std::size_t start = findStart(0);
    while (start < data.size()) {
        const std::size_t begin = start + 3;
        if (begin >= data.size()) break;
        std::size_t end = findStart(begin);
        // A four-byte start code is matched at its second zero, so one trailing
        // zero here is the code's zero_byte and not part of the NAL payload.
        // Only the middle of the buffer can hide that extra byte: the last NAL
        // extends to the end, where a legitimate 0x00 must be kept.
        if (end < data.size() && end > begin && data[end - 1] == 0) --end;
        if (end > begin) {
            units.push_back({begin, end - begin, static_cast<std::uint8_t>(data[begin] & 0x1F)});
        }
        start = end < data.size() ? findStart(end) : data.size();
    }
    return units;
}

// Everything a WebCodecs VideoDecoder needs to start an AVC stream: the SPS/PPS
// pair, the avcC description box and the matching codec string.
struct AvcConfig {
    std::vector<std::uint8_t> sps;
    std::vector<std::uint8_t> pps;
    std::vector<std::uint8_t> avcC;
    std::string codec;

    [[nodiscard]] bool Valid() const noexcept { return avcC.size() >= 7 && !codec.empty(); }
};

// Builds the avcC box (ISO/IEC 14496-15) from one SPS and one PPS, and derives
// the "avc1.PPCCLL" codec string from the SPS profile/compatibility/level.
inline bool BuildAvcConfig(const std::span<const std::uint8_t> sps, const std::span<const std::uint8_t> pps,
                           AvcConfig& config) {
    if (sps.size() < 4 || sps.size() > 0xFFFF || pps.empty() || pps.size() > 0xFFFF) return false;

    config.sps.assign(sps.begin(), sps.end());
    config.pps.assign(pps.begin(), pps.end());

    std::vector<std::uint8_t> avcC;
    avcC.reserve(11 + sps.size() + pps.size());
    avcC.push_back(1);          // configurationVersion
    avcC.push_back(sps[1]);     // AVCProfileIndication
    avcC.push_back(sps[2]);     // profile_compatibility
    avcC.push_back(sps[3]);     // AVCLevelIndication
    avcC.push_back(0xFF);       // reserved + lengthSizeMinusOne = 3 (4-byte NAL lengths)
    avcC.push_back(0xE1);       // reserved + numOfSequenceParameterSets = 1
    const auto push16 = [&avcC](const std::size_t value) {
        const auto length = static_cast<std::uint16_t>(value);
        avcC.push_back(static_cast<std::uint8_t>(length >> 8));
        avcC.push_back(static_cast<std::uint8_t>(length & 0xFF));
    };
    push16(sps.size());
    avcC.insert(avcC.end(), sps.begin(), sps.end());
    avcC.push_back(1);          // numOfPictureParameterSets
    push16(pps.size());
    avcC.insert(avcC.end(), pps.begin(), pps.end());
    config.avcC = std::move(avcC);

    char codec[24]{};
    std::snprintf(codec, sizeof(codec), "avc1.%02X%02X%02X", sps[1], sps[2], sps[3]);
    config.codec = codec;
    return true;
}

// Extracts the first SPS and PPS carried by an Annex B access unit. A keyframe
// produced after a loss or requested by a viewer normally carries both.
inline bool ExtractAvcConfig(const std::span<const std::uint8_t> annexb, AvcConfig& config) {
    const auto units = SplitAnnexB(annexb);
    const NalUnit* sps = nullptr;
    const NalUnit* pps = nullptr;
    for (const auto& unit : units) {
        if (unit.type == 7 && sps == nullptr) sps = &unit;
        else if (unit.type == 8 && pps == nullptr) pps = &unit;
    }
    if (sps == nullptr || pps == nullptr) return false;
    return BuildAvcConfig(std::span<const std::uint8_t>(annexb.data() + sps->offset, sps->size),
                          std::span<const std::uint8_t>(annexb.data() + pps->offset, pps->size), config);
}

// Rewrites an Annex B access unit into the length-prefixed (AVC) sample format
// that WebCodecs expects when a `description` is configured. Parameter sets are
// removed because they already travel in the avcC box. `keyframe` reports an
// IDR slice (type 5) so the caller can correct a missing sender flag.
inline bool AnnexBToAvc(const std::span<const std::uint8_t> annexb, std::vector<std::uint8_t>& out,
                        bool& keyframe) {
    const auto units = SplitAnnexB(annexb);
    if (units.empty()) return false;

    out.clear();
    keyframe = false;
    for (const auto& unit : units) {
        if (unit.type == 7 || unit.type == 8) continue;
        if (unit.type == 5) keyframe = true;
        if (unit.size > 0xFFFFFFFFu) return false;
        const auto length = static_cast<std::uint32_t>(unit.size);
        out.push_back(static_cast<std::uint8_t>(length >> 24));
        out.push_back(static_cast<std::uint8_t>((length >> 16) & 0xFF));
        out.push_back(static_cast<std::uint8_t>((length >> 8) & 0xFF));
        out.push_back(static_cast<std::uint8_t>(length & 0xFF));
        out.insert(out.end(), annexb.begin() + static_cast<std::ptrdiff_t>(unit.offset),
                   annexb.begin() + static_cast<std::ptrdiff_t>(unit.offset + unit.size));
    }
    return !out.empty();
}

} // namespace vibez::net
