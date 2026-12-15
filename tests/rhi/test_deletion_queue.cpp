#include <plato/rhi/deletion_queue.hpp>

#include <doctest/doctest.h>

#include <memory>
#include <vector>

using plato::u64;
using plato::rhi::DeletionQueue;

TEST_CASE("entries run once the GPU passes their value, oldest first") {
    DeletionQueue queue;
    std::vector<int> ran;
    queue.push(2, [&] { ran.push_back(1); });
    queue.push(2, [&] { ran.push_back(2); });
    queue.push(3, [&] { ran.push_back(3); });

    CHECK(queue.collect(0) == 0);
    CHECK(queue.collect(1) == 0);
    CHECK(ran.empty());

    CHECK(queue.collect(2) == 2);
    CHECK(ran == std::vector{1, 2});
    CHECK(queue.size() == 1);

    CHECK(queue.collect(10) == 1);
    CHECK(ran == std::vector{1, 2, 3});
    CHECK(queue.empty());
}

TEST_CASE("out-of-order values are kept until due, without reordering the rest") {
    DeletionQueue queue;
    std::vector<int> ran;
    queue.push(5, [&] { ran.push_back(5); }); // given extra margin
    queue.push(3, [&] { ran.push_back(3); });
    queue.push(4, [&] { ran.push_back(4); });

    CHECK(queue.collect(4) == 2);
    CHECK(ran == std::vector{3, 4});
    CHECK(queue.collect(5) == 1);
    CHECK(ran == std::vector{3, 4, 5});
}

TEST_CASE("each entry runs exactly once") {
    DeletionQueue queue;
    int runs = 0;
    queue.push(1, [&] { ++runs; });
    (void)queue.collect(1);
    (void)queue.collect(1);
    (void)queue.collect(100);
    (void)queue.flush();
    CHECK(runs == 1);
}

TEST_CASE("flush runs everything regardless of value") {
    DeletionQueue queue;
    int runs = 0;
    for (u64 value = 1; value <= 5; ++value) {
        queue.push(value * 1000, [&] { ++runs; });
    }
    CHECK(queue.flush() == 5);
    CHECK(runs == 5);
    CHECK(queue.empty());
}

TEST_CASE("move-only resources can be captured") {
    DeletionQueue queue;
    auto resource = std::make_unique<int>(42);
    int seen = 0;
    queue.push(1, [&seen, owned = std::move(resource)] { seen = *owned; });
    (void)queue.collect(1);
    CHECK(seen == 42);
}
