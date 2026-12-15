#include <plato/core/containers/triple_buffer.hpp>

#include <doctest/doctest.h>

#include <array>
#include <atomic>
#include <thread>

using plato::TripleBuffer;
using plato::u64;

TEST_CASE("nothing new until the producer publishes") {
    TripleBuffer<int> buffer(-1);
    CHECK_FALSE(buffer.update());
    CHECK(buffer.read_buffer() == -1);

    buffer.write_buffer() = 10;
    CHECK(buffer.read_buffer() == -1); // not published yet
    buffer.publish();

    CHECK(buffer.update());
    CHECK(buffer.read_buffer() == 10);
    CHECK_FALSE(buffer.update()); // nothing newer
    CHECK(buffer.read_buffer() == 10);
}

TEST_CASE("the consumer skips to the newest value") {
    TripleBuffer<int> buffer;
    for (int i = 1; i <= 5; ++i) {
        buffer.write_buffer() = i;
        buffer.publish();
    }
    CHECK(buffer.update());
    CHECK(buffer.read_buffer() == 5);
}

TEST_CASE("producer and consumer never share a slot") {
    TripleBuffer<int> buffer;
    for (int i = 0; i < 20; ++i) {
        if (i % 2 == 0) {
            buffer.write_buffer() = i;
            buffer.publish();
        }
        if (i % 3 == 0) {
            buffer.update();
        }
        CHECK(&buffer.write_buffer() != &buffer.read_buffer());
    }
}

namespace {

// Large enough that a torn (half-written) read would be visible.
struct Snapshot {
    u64 sequence = 0;
    std::array<u64, 64> data{};
};

} // namespace

TEST_CASE("concurrent producer and consumer see only whole snapshots, in order") {
    constexpr u64 last = 100'000;
    TripleBuffer<Snapshot> buffer;

    std::thread producer([&buffer] {
        for (u64 sequence = 1; sequence <= last; ++sequence) {
            Snapshot& snapshot = buffer.write_buffer();
            snapshot.sequence = sequence;
            for (std::size_t i = 0; i < snapshot.data.size(); ++i) {
                snapshot.data[i] = sequence + i;
            }
            buffer.publish();
        }
    });

    u64 seen = 0;
    u64 updates = 0;
    u64 torn = 0;
    u64 out_of_order = 0;
    while (seen < last) {
        if (!buffer.update()) {
            std::this_thread::yield();
            continue;
        }
        const Snapshot& snapshot = buffer.read_buffer();
        ++updates;
        if (snapshot.sequence <= seen) {
            ++out_of_order;
        }
        seen = snapshot.sequence;
        for (std::size_t i = 0; i < snapshot.data.size(); ++i) {
            if (snapshot.data[i] != snapshot.sequence + i) {
                ++torn;
                break;
            }
        }
    }
    producer.join();

    CHECK(seen == last);
    CHECK(torn == 0);
    CHECK(out_of_order == 0);
    CHECK(updates >= 1);
    MESSAGE("consumer observed " << updates << " of " << last << " snapshots");
}
