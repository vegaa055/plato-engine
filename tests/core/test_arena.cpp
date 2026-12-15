#include <plato/core/memory/arena.hpp>
#include <plato/core/memory/memory.hpp>

#include <doctest/doctest.h>

#include <cstring>
#include <memory_resource>
#include <new>
#include <utility>
#include <vector>

#include "support/assert_capture.hpp"

using plato::LinearArena;
using plato::usize;
using namespace plato::literals;

static_assert(plato::align_up(0, 16) == 0);
static_assert(plato::align_up(1, 16) == 16);
static_assert(plato::align_up(16, 16) == 16);
static_assert(plato::align_up(17, 8) == 24);
static_assert(!plato::is_power_of_two(0));
static_assert(plato::is_power_of_two(1));
static_assert(plato::is_power_of_two(64));
static_assert(!plato::is_power_of_two(96));
static_assert(4_KiB == 4096);
static_assert(2_MiB == 2 * 1024 * 1024);
static_assert(1_GiB == usize{1} << 30U);

TEST_CASE("arena allocations are aligned and packed") {
    LinearArena arena(1_KiB);

    void* a = arena.allocate_bytes(3, 1);
    void* b = arena.allocate_bytes(8, 8);
    CHECK(static_cast<std::byte*>(b) - static_cast<std::byte*>(a) == 8);
    CHECK(plato::is_aligned(b, 8));
    CHECK(arena.used() == 16);

    void* c = arena.allocate_bytes(1, 64);
    CHECK(plato::is_aligned(c, 64));
    CHECK(arena.used() == 65);
    CHECK(arena.remaining() == 1024 - 65);
}

TEST_CASE("a full arena refuses allocations") {
    LinearArena arena(64);
    CHECK(arena.try_allocate_bytes(64, 1) != nullptr);
    CHECK(arena.try_allocate_bytes(1, 1) == nullptr);
    CHECK(arena.used() == 64);

    const plato::test::AssertCapture capture;
    CHECK(arena.allocate_bytes(1, 1) == nullptr); // VERIFY fires; handler continues
    CHECK(capture.failures().size() == 1);
}

TEST_CASE("reset, markers and scopes release memory") {
    LinearArena arena(1_KiB);
    (void)arena.allocate_bytes(100);

    const auto marker = arena.mark();
    (void)arena.allocate_bytes(200, 1); // alignment 1: no padding before it
    {
        const plato::ArenaScope scope(arena);
        (void)arena.allocate_bytes(300);
        CHECK(arena.used() >= 600);
    }
    CHECK(arena.used() == marker.offset + 200);

    arena.rewind(marker);
    CHECK(arena.used() == marker.offset);

    arena.reset();
    CHECK(arena.used() == 0);
    CHECK(arena.peak() >= 600); // the high-water mark survives resets
}

TEST_CASE("released arena memory is poisoned when asserts are enabled") {
    LinearArena arena(256);
    auto* bytes = static_cast<unsigned char*>(arena.allocate_bytes(16, 1));
    std::memset(bytes, 0x11, 16);
    arena.reset();
    if constexpr (plato::test::asserts_enabled) {
        CHECK(bytes[0] == 0xCD);
        CHECK(bytes[15] == 0xCD);
    }
}

TEST_CASE("make and make_array construct objects") {
    struct Sample {
        double time;
        double value;
    };

    LinearArena arena(1_KiB);
    Sample* one = arena.make<Sample>(Sample{1.0, 2.0});
    CHECK(one->time == 1.0);
    CHECK(plato::is_aligned(one, alignof(Sample)));

    const auto many = arena.make_array<Sample>(10);
    CHECK(many.size() == 10);
    for (const Sample& sample : many) {
        CHECK(sample.time == 0.0); // value-initialized
        CHECK(sample.value == 0.0);
    }
}

TEST_CASE("std::pmr containers can allocate from an arena") {
    LinearArena arena(4_KiB);
    {
        std::pmr::vector<int> numbers(&arena);
        for (int i = 0; i < 100; ++i) {
            numbers.push_back(i);
        }
        CHECK(numbers[99] == 99);
    }
    CHECK(arena.used() >= 100 * sizeof(int));

    LinearArena tiny(16);
    std::pmr::vector<int> too_many(&tiny);
    CHECK_THROWS_AS(too_many.resize(100), std::bad_alloc);
}

TEST_CASE("arenas move") {
    LinearArena a(512);
    (void)a.allocate_bytes(10);

    LinearArena b(std::move(a));
    CHECK(b.capacity() == 512);
    CHECK(b.used() == 10);
    CHECK(a.capacity() == 0); // NOLINT(bugprone-use-after-move): checking moved-from state
    CHECK(a.try_allocate_bytes(1) == nullptr);

    LinearArena c(64);
    c = std::move(b);
    CHECK(c.capacity() == 512);
}
