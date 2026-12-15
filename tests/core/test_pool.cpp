#include <plato/core/memory/memory.hpp>
#include <plato/core/memory/pool.hpp>

#include <doctest/doctest.h>

#include <set>
#include <vector>

#include "support/assert_capture.hpp"

using plato::ObjectPool;
using plato::PoolAllocator;

TEST_CASE("pool block stride covers size, alignment and the free-list link") {
    CHECK(PoolAllocator(1, 1).block_stride() == sizeof(void*));
    CHECK(PoolAllocator(24, 16).block_stride() == 32);
    CHECK(PoolAllocator(64, 64).block_stride() == 64);
}

TEST_CASE("freed blocks are reused first") {
    PoolAllocator pool(32, 8, 16);
    void* a = pool.allocate();
    void* b = pool.allocate();
    CHECK(a != b);
    CHECK(pool.live_count() == 2);

    pool.deallocate(a);
    CHECK(pool.live_count() == 1);
    CHECK(pool.allocate() == a);
    pool.deallocate(a);
    pool.deallocate(b);
    CHECK(pool.live_count() == 0);
}

TEST_CASE("blocks keep their address as the pool grows") {
    PoolAllocator pool(sizeof(int), alignof(int), 4);
    std::vector<int*> blocks;
    for (int i = 0; i < 10; ++i) {
        auto* block = static_cast<int*>(pool.allocate());
        *block = i;
        blocks.push_back(block);
    }
    CHECK(pool.chunk_count() == 3);
    CHECK(pool.capacity() == 12);
    for (int i = 0; i < 10; ++i) {
        CHECK(*blocks[static_cast<std::size_t>(i)] == i);
    }

    const std::set<int*> unique(blocks.begin(), blocks.end());
    CHECK(unique.size() == 10);
    for (int* block : blocks) {
        pool.deallocate(block);
    }
}

TEST_CASE("owns() recognizes block starts only") {
    PoolAllocator pool(16, 8, 4);
    void* block = pool.allocate();
    const int on_stack = 0;
    CHECK(pool.owns(block));
    CHECK_FALSE(pool.owns(&on_stack));
    CHECK_FALSE(pool.owns(static_cast<std::byte*>(block) + 1));
    pool.deallocate(block);
}

TEST_CASE("double frees and foreign pointers are caught when asserts are enabled") {
    if constexpr (!plato::test::asserts_enabled) {
        return;
    }
    const plato::test::AssertCapture capture;
    PoolAllocator pool(16, 8, 4);
    void* block = pool.allocate();
    pool.deallocate(block);
    pool.deallocate(block); // second free: reported and refused
    CHECK(capture.failures().size() == 1);
    CHECK(pool.live_count() == 0);

    int foreign = 0;
    pool.deallocate(&foreign);
    CHECK(capture.failures().size() == 2);

    // The free list is intact: two allocations give two distinct blocks.
    void* x = pool.allocate();
    void* y = pool.allocate();
    CHECK(x != y);
    pool.deallocate(x);
    pool.deallocate(y);
}

namespace {

struct Tracked {
    static inline int alive = 0;
    int value;
    explicit Tracked(int v)
        : value(v) {
        ++alive;
    }
    ~Tracked() { --alive; }
    Tracked(const Tracked&) = delete;
    Tracked& operator=(const Tracked&) = delete;
    Tracked(Tracked&&) = delete;
    Tracked& operator=(Tracked&&) = delete;
};

struct alignas(64) CacheLineSized {
    char payload[100];
};

} // namespace

TEST_CASE("ObjectPool constructs and destroys objects") {
    ObjectPool<Tracked> pool(8);
    Tracked* a = pool.create(1);
    Tracked* b = pool.create(2);
    CHECK(Tracked::alive == 2);
    CHECK(a->value == 1);
    CHECK(b->value == 2);
    CHECK(pool.size() == 2);
    CHECK(pool.owns(a));

    pool.destroy(a);
    pool.destroy(b);
    pool.destroy(nullptr);
    CHECK(Tracked::alive == 0);
    CHECK(pool.size() == 0);
}

TEST_CASE("ObjectPool honours over-aligned types") {
    ObjectPool<CacheLineSized> pool(4);
    std::vector<CacheLineSized*> objects;
    for (int i = 0; i < 9; ++i) {
        objects.push_back(pool.create());
        CHECK(plato::is_aligned(objects.back(), 64));
    }
    for (CacheLineSized* object : objects) {
        pool.destroy(object);
    }
}
