#include "common/net/H264Bitstream.hpp"
#include "tests/TestSupport.hpp"

#include <cstdint>
#include <vector>

namespace {
using vibez::net::AnnexBToAvc;
using vibez::net::AvcConfig;
using vibez::net::BuildAvcConfig;
using vibez::net::ExtractAvcConfig;
using vibez::net::SplitAnnexB;

std::vector<std::uint8_t> Bytes(const std::initializer_list<std::uint8_t> values) {
    return std::vector<std::uint8_t>(values);
}

void Append(std::vector<std::uint8_t>& out, const std::initializer_list<std::uint8_t> values) {
    out.insert(out.end(), values.begin(), values.end());
}

std::uint32_t ReadU32(const std::vector<std::uint8_t>& data, const std::size_t offset) {
    return (static_cast<std::uint32_t>(data[offset]) << 24) |
           (static_cast<std::uint32_t>(data[offset + 1]) << 16) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 8) |
           static_cast<std::uint32_t>(data[offset + 3]);
}

// Minimal but well-formed looking SPS/PPS/IDR/P slices. The parser does not
// decode them; it only needs the Annex B framing, the NAL types and the SPS
// profile bytes used by the codec string.
std::vector<std::uint8_t> Sps() { return Bytes({0x67, 0x42, 0xE0, 0x1E, 0x8C, 0x68}); }
std::vector<std::uint8_t> Pps() { return Bytes({0x68, 0xCE, 0x3C, 0x80}); }
std::vector<std::uint8_t> Idr() { return Bytes({0x65, 0x88, 0x84, 0x21, 0x00}); }
std::vector<std::uint8_t> PFrame() { return Bytes({0x41, 0x9A, 0x22, 0x00}); }

std::vector<std::uint8_t> KeyframeAnnexB() {
    std::vector<std::uint8_t> data;
    Append(data, {0x00, 0x00, 0x00, 0x01});
    for (const auto value : Sps()) data.push_back(value);
    Append(data, {0x00, 0x00, 0x01});
    for (const auto value : Pps()) data.push_back(value);
    Append(data, {0x00, 0x00, 0x00, 0x01});
    for (const auto value : Idr()) data.push_back(value);
    return data;
}
} // namespace

int main() {
    // Annex B splitting handles both 3- and 4-byte start codes and reports the
    // exact NAL type for each unit.
    {
        const auto data = KeyframeAnnexB();
        const auto units = SplitAnnexB(data);
        CHECK(units.size() == 3);
        if (units.size() == 3) {
            CHECK(units[0].type == 7);
            CHECK(units[1].type == 8);
            CHECK(units[2].type == 5);
            CHECK(data[units[0].offset] == 0x67);
            CHECK(units[0].size == Sps().size());
            CHECK(units[1].size == Pps().size());
            CHECK(units[2].size == Idr().size());
        }
    }

    // A stream without start codes has no NAL units.
    {
        const auto units = SplitAnnexB(Bytes({0x65, 0x88, 0x84}));
        CHECK(units.empty());
    }

    // avcC layout: version, profile, compatibility, level, 4-byte lengths,
    // one SPS, one PPS, in the exact order WebCodecs expects.
    {
        const auto sps = Sps();
        const auto pps = Pps();
        AvcConfig config;
        CHECK(BuildAvcConfig(sps, pps, config));
        CHECK(config.Valid());
        CHECK(config.codec == "avc1.42E01E");
        const auto& box = config.avcC;
        CHECK(box[0] == 1);
        CHECK(box[1] == 0x42);
        CHECK(box[2] == 0xE0);
        CHECK(box[3] == 0x1E);
        CHECK(box[4] == 0xFF);
        CHECK(box[5] == 0xE1);
        CHECK((box[6] << 8 | box[7]) == sps.size());
        CHECK(box.size() == 11 + sps.size() + pps.size());
    }

    // An SPS too short to describe a profile is rejected instead of producing a
    // broken configuration box.
    {
        AvcConfig config;
        CHECK(!BuildAvcConfig(Bytes({0x67, 0x42}), Pps(), config));
        CHECK(!config.Valid());
    }

    // Extracting from a real access unit fills SPS, PPS and the codec string.
    {
        AvcConfig config;
        CHECK(ExtractAvcConfig(KeyframeAnnexB(), config));
        CHECK(config.Valid());
        CHECK(config.sps == Sps());
        CHECK(config.pps == Pps());
        CHECK(config.codec == "avc1.42E01E");
    }

    // A delta frame carries no parameter sets, so extraction must fail; the
    // caller keeps the configuration cached from the last keyframe.
    {
        AvcConfig config;
        std::vector<std::uint8_t> delta;
        Append(delta, {0x00, 0x00, 0x00, 0x01});
        for (const auto value : PFrame()) delta.push_back(value);
        CHECK(!ExtractAvcConfig(delta, config));
    }

    // Conversion drops SPS/PPS, writes 4-byte big-endian lengths and detects
    // the IDR NAL even when the sender flagged the frame incorrectly.
    {
        std::vector<std::uint8_t> avc;
        bool keyframe = false;
        CHECK(AnnexBToAvc(KeyframeAnnexB(), avc, keyframe));
        CHECK(keyframe);
        CHECK(avc.size() == 4 + Idr().size());
        if (avc.size() == 4 + Idr().size()) {
            CHECK(ReadU32(avc, 0) == Idr().size());
            CHECK(avc[4] == 0x65);
        }
    }

    {
        std::vector<std::uint8_t> delta;
        Append(delta, {0x00, 0x00, 0x00, 0x01});
        for (const auto value : PFrame()) delta.push_back(value);
        std::vector<std::uint8_t> avc;
        bool keyframe = true;
        CHECK(AnnexBToAvc(delta, avc, keyframe));
        CHECK(!keyframe);
        CHECK(avc.size() == 4 + PFrame().size());
        CHECK(ReadU32(avc, 0) == PFrame().size());
    }

    // An access unit with only parameter sets has no sample to decode.
    {
        std::vector<std::uint8_t> onlyConfig;
        Append(onlyConfig, {0x00, 0x00, 0x00, 0x01});
        for (const auto value : Sps()) onlyConfig.push_back(value);
        Append(onlyConfig, {0x00, 0x00, 0x00, 0x01});
        for (const auto value : Pps()) onlyConfig.push_back(value);
        std::vector<std::uint8_t> avc;
        bool keyframe = false;
        CHECK(!AnnexBToAvc(onlyConfig, avc, keyframe));
    }

    return vibez::test::Finish("h264 bitstream tests");
}
