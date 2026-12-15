#include <plato/core/containers/ring_buffer.hpp>

#include <doctest/doctest.h>

#include <memory>
#include <vector>

#include "support/assert_capture.hpp"

using plato::RingBuffer;

namespace {

template <class T>
std::vector<T> contents(const RingBuffer<T>& ring) {
    return std::vector<T>(ring.begin(), ring.end());
}

} // namespace

TEST_CASE("push_back refuses when full") {
    RingBuffer<int> ring(3);
    CHECK(ring.empty());
    CHECK(ring.push_back(1));
    CHECK(ring.push_back(2));
    CHECK(ring.push_back(3));
    CHECK(ring.full());
    CHECK_FALSE(ring.push_back(4));
    CHECK(contents(ring) == std::vector{1, 2, 3});
}

TEST_CASE("pop_front is first-in, first-out and wraps around") {
    RingBuffer<int> ring(3);
    ring.push_back(1);
    ring.push_back(2);
    ring.push_back(3);
    CHECK(ring.pop_front() == 1);
    CHECK(ring.pop_front() == 2);

    ring.push_back(4); // these wrap past the end of storage
    ring.push_back(5);
    CHECK(contents(ring) == std::vector{3, 4, 5});
    CHECK(ring.front() == 3);
    CHECK(ring.back() == 5);
    CHECK(ring[1] == 4);

    CHECK(ring.pop_front() == 3);
    CHECK(ring.pop_front() == 4);
    CHECK(ring.pop_front() == 5);
    CHECK_FALSE(ring.pop_front().has_value());
}

TEST_CASE("push_overwrite keeps the newest values") {
    RingBuffer<int> trail(4);
    for (int i = 1; i <= 10; ++i) {
        trail.push_overwrite(i);
    }
    CHECK(trail.size() == 4);
    CHECK(contents(trail) == std::vector{7, 8, 9, 10});
    CHECK(trail.front() == 7);
    CHECK(trail.back() == 10);
}

TEST_CASE("clear empties the buffer") {
    RingBuffer<int> ring(2);
    ring.push_back(1);
    ring.clear();
    CHECK(ring.empty());
    CHECK(ring.capacity() == 2);
    CHECK(ring.push_back(5));
    CHECK(ring.front() == 5);
}

TEST_CASE("RingBuffer holds move-only values") {
    RingBuffer<std::unique_ptr<int>> ring(2);
    ring.push_back(std::make_unique<int>(1));
    ring.push_overwrite(std::make_unique<int>(2));
    ring.push_overwrite(std::make_unique<int>(3));
    const auto oldest = ring.pop_front();
    REQUIRE(oldest.has_value());
    CHECK(**oldest == 2);
}

TEST_CASE("zero capacity is rejected") {
    const plato::test::AssertCapture capture;
    const RingBuffer<int> ring(0);
    CHECK(capture.failures().size() == 1);
}
