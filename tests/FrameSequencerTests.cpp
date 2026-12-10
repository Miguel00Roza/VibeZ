#include "common/net/FrameSequencer.hpp"
#include "tests/TestSupport.hpp"

namespace {
using vibez::net::FrameSequencer;
using Verdict = FrameSequencer::Verdict;

// Codec classes as used by the client (VideoCodec::Jpeg/H264/JpegCompat).
constexpr std::uint8_t kJpeg = 0;
constexpr std::uint8_t kH264 = 1;
constexpr std::uint8_t kCompat = 2;
} // namespace

int main() {
    // The first frame of a stream always establishes its position.
    {
        FrameSequencer sequencer;
        CHECK(sequencer.Next(1, kH264, 10) == Verdict::Deliver);
    }

    // Consecutive frames deliver.
    {
        FrameSequencer sequencer;
        CHECK(sequencer.Next(1, kH264, 10) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kH264, 11) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kH264, 12) == Verdict::Deliver);
    }

    // Sparse ids are normal: the sender numbers the H.264 stream and the JPEG
    // companion from one counter, and the server filters one codec per viewer.
    // A jump must not be mistaken for loss.
    {
        FrameSequencer sequencer;
        CHECK(sequencer.Next(1, kH264, 10) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kH264, 13) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kH264, 21) == Verdict::Deliver);
    }

    // A duplicate or a late frame of the same stream is stale.
    {
        FrameSequencer sequencer;
        CHECK(sequencer.Next(1, kH264, 10) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kH264, 11) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kH264, 11) == Verdict::Stale);
        CHECK(sequencer.Next(1, kH264, 9) == Verdict::Stale);
        // The high-water mark is unchanged, so the next frame is still fresh.
        CHECK(sequencer.Next(1, kH264, 12) == Verdict::Deliver);
    }

    // Codecs interleave on one counter but are ordered independently.
    {
        FrameSequencer sequencer;
        CHECK(sequencer.Next(1, kH264, 10) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kCompat, 11) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kH264, 12) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kCompat, 13) == Verdict::Deliver);
        // An id that is old for H.264 can still be the next companion frame.
        CHECK(sequencer.Next(1, kCompat, 13) == Verdict::Stale);
    }

    // Senders share the frame id space independently.
    {
        FrameSequencer sequencer;
        CHECK(sequencer.Next(1, kH264, 100) == Verdict::Deliver);
        CHECK(sequencer.Next(2, kH264, 5) == Verdict::Deliver);
        CHECK(sequencer.Next(2, kH264, 6) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kH264, 101) == Verdict::Deliver);
    }

    // The 32-bit id wraps without a false stale verdict.
    {
        FrameSequencer sequencer;
        CHECK(sequencer.Next(7, kH264, 0xFFFFFFFFu) == Verdict::Deliver);
        CHECK(sequencer.Next(7, kH264, 0) == Verdict::Deliver);
        CHECK(sequencer.Next(7, kH264, 1) == Verdict::Deliver);
    }

    // A gap is reported once, for the next delivered frame of that stream only.
    {
        FrameSequencer sequencer;
        CHECK(sequencer.Next(1, kH264, 10) == Verdict::Deliver);
        CHECK(!sequencer.TakeGap(1, kH264));
        sequencer.MarkGap(1, kH264);
        CHECK(sequencer.TakeGap(1, kH264));
        CHECK(!sequencer.TakeGap(1, kH264));
    }

    // A gap on one codec does not leak into another codec or sender.
    {
        FrameSequencer sequencer;
        sequencer.MarkGap(1, kH264);
        CHECK(!sequencer.TakeGap(1, kCompat));
        CHECK(!sequencer.TakeGap(2, kH264));
        CHECK(sequencer.TakeGap(1, kH264));
    }

    // Forget drops every stream of one sender; Reset drops all of them.
    {
        FrameSequencer sequencer;
        CHECK(sequencer.Next(1, kH264, 500) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kCompat, 500) == Verdict::Deliver);
        CHECK(sequencer.Next(2, kH264, 500) == Verdict::Deliver);
        sequencer.MarkGap(1, kH264);
        sequencer.Forget(1);
        CHECK(sequencer.Next(1, kH264, 2) == Verdict::Deliver);
        CHECK(sequencer.Next(1, kCompat, 2) == Verdict::Deliver);
        CHECK(!sequencer.TakeGap(1, kH264));
        // Sender 2 kept its state.
        CHECK(sequencer.Next(2, kH264, 500) == Verdict::Stale);
        sequencer.Reset();
        CHECK(sequencer.Next(2, kH264, 2) == Verdict::Deliver);
    }

    return vibez::test::Finish("frame sequencer tests");
}
