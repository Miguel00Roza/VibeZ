#include "common/net/OutboundQueue.hpp"
#include "tests/TestSupport.hpp"

#include <cstdint>
#include <vector>

namespace {
std::vector<std::uint8_t> Bytes(const std::size_t count, const std::uint8_t value = 0) {
    return std::vector<std::uint8_t>(count, value);
}

std::vector<std::uint8_t> ReadAll(vibez::net::OutboundQueue& queue) {
    std::vector<std::uint8_t> out;
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    while (queue.Front(data, size)) {
        out.insert(out.end(), data, data + size);
        queue.Advance(size);
    }
    return out;
}
} // namespace

int main() {
    using vibez::net::OutboundQueue;

    // FIFO order and byte accounting. A partially written message keeps its
    // remainder at the front instead of being re-sent from the start.
    {
        OutboundQueue queue;
        CHECK(queue.Push(OutboundQueue::Kind::Control, Bytes(3, 'a')));
        CHECK(queue.Push(OutboundQueue::Kind::Audio, Bytes(2, 'b')));
        CHECK(queue.Bytes() == 5);
        CHECK(queue.MessageCount() == 2);

        const std::uint8_t* data = nullptr;
        std::size_t size = 0;
        CHECK(queue.Front(data, size));
        CHECK(size == 3);
        CHECK(data[0] == 'a');
        queue.Advance(1);
        CHECK(queue.Bytes() == 4);
        CHECK(queue.Front(data, size));
        CHECK(size == 2);
        CHECK(data[0] == 'a' && data[1] == 'a');
        queue.Advance(2);

        CHECK(queue.Front(data, size));
        CHECK(size == 2 && data[0] == 'b');
        queue.Advance(2);
        CHECK(queue.Empty());
        CHECK(queue.Bytes() == 0);
    }

    // Video is sacrificed, oldest first, so control and voice always fit under
    // the high-water mark.
    {
        OutboundQueue::Config config;
        config.highWaterBytes = 30;
        config.hardLimitBytes = 200;
        OutboundQueue queue(config);
        CHECK(queue.Push(OutboundQueue::Kind::Video, Bytes(10, 1)));
        CHECK(queue.Push(OutboundQueue::Kind::Video, Bytes(10, 2)));
        CHECK(queue.Push(OutboundQueue::Kind::Control, Bytes(10, 3)));
        CHECK(queue.MessageCount() == 3);

        // Fits after dropping the oldest queued video.
        CHECK(queue.Push(OutboundQueue::Kind::Video, Bytes(10, 4)));
        CHECK(queue.DroppedMessages() == 1);
        CHECK(queue.MessageCount() == 3);
        CHECK(queue.Bytes() == 30);

        const auto all = ReadAll(queue);
        CHECK(all.size() == 30);
        CHECK(all[0] == 3);   // control jumped ahead of queued video
        CHECK(all[10] == 2);  // oldest video was sacrificed
        CHECK(all[20] == 4);  // newest video survives
    }

    // Control/audio keep their arrival order but move ahead of unstarted video.
    {
        OutboundQueue::Config config;
        config.highWaterBytes = 1024;
        config.hardLimitBytes = 1024;
        OutboundQueue queue(config);
        CHECK(queue.Push(OutboundQueue::Kind::Video, Bytes(4, 'v')));
        CHECK(queue.Push(OutboundQueue::Kind::Audio, Bytes(2, 'a')));
        CHECK(queue.Push(OutboundQueue::Kind::Control, Bytes(2, 'c')));
        const auto all = ReadAll(queue);
        CHECK(all.size() == 8);
        CHECK(all[0] == 'a' && all[1] == 'a');
        CHECK(all[2] == 'c' && all[3] == 'c');
        CHECK(all[4] == 'v');
    }

    // A message that already started transmitting is never dropped: dropping it
    // would truncate the length-prefixed stream and desynchronise the peer.
    {
        OutboundQueue::Config config;
        config.highWaterBytes = 20;
        config.hardLimitBytes = 200;
        OutboundQueue queue(config);
        CHECK(queue.Push(OutboundQueue::Kind::Video, Bytes(10, 7)));
        queue.Advance(5);
        CHECK(queue.Bytes() == 5);

        CHECK(queue.Push(OutboundQueue::Kind::Video, Bytes(10, 8)));
        CHECK(queue.DroppedMessages() == 0);
        CHECK(queue.Bytes() == 15);

        const std::uint8_t* data = nullptr;
        std::size_t size = 0;
        CHECK(queue.Front(data, size));
        CHECK(size == 5);
        CHECK(data[0] == 7);
    }

    // Control/audio fail only when the peer is truly gone (hard limit).
    {
        OutboundQueue::Config config;
        config.highWaterBytes = 10;
        config.hardLimitBytes = 20;
        OutboundQueue queue(config);
        CHECK(queue.Push(OutboundQueue::Kind::Control, Bytes(10)));
        CHECK(queue.Push(OutboundQueue::Kind::Audio, Bytes(10)));
        CHECK(queue.Bytes() == 20);
        CHECK(!queue.Push(OutboundQueue::Kind::Control, Bytes(5)));
        CHECK(queue.Bytes() == 20);

        // Video beyond the hard limit is dropped but still reported as handled.
        CHECK(queue.Push(OutboundQueue::Kind::Video, Bytes(50)));
        CHECK(queue.DroppedMessages() == 1);
        CHECK(queue.Bytes() == 20);
    }

    // Message-count bound protects against a flood of tiny control packets.
    {
        OutboundQueue::Config config;
        config.maxMessages = 2;
        config.highWaterBytes = 1024;
        config.hardLimitBytes = 1024;
        OutboundQueue queue(config);
        CHECK(queue.Push(OutboundQueue::Kind::Control, Bytes(1)));
        CHECK(queue.Push(OutboundQueue::Kind::Control, Bytes(1)));
        CHECK(queue.Push(OutboundQueue::Kind::Video, Bytes(1)));
        CHECK(queue.DroppedMessages() == 1);
        CHECK(queue.MessageCount() == 2);
        CHECK(!queue.Push(OutboundQueue::Kind::Control, Bytes(1)));
    }

    // Empty messages are ignored rather than counted.
    {
        OutboundQueue queue;
        CHECK(queue.Push(OutboundQueue::Kind::Control, {}));
        CHECK(queue.Empty());
    }

    return vibez::test::Finish("outbound queue tests");
}
