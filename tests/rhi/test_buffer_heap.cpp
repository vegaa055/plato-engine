// Pieces of GPU memory on a real (headless) device. Skipped without Vulkan.
#include <plato/rhi/buffer_heap.hpp>
#include <plato/rhi/device.hpp>

#include <doctest/doctest.h>

#include <utility>
#include <vector>

using namespace plato;
using namespace plato::rhi;

TEST_CASE("a buffer heap: pieces apart in shared pages, large ones in their own") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    constexpr u64 page_size = u64{64} * 1024;
    {
        BufferHeap heap(
            *device,
            {.name = "Pieces", .page_size = page_size, .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT});
        CHECK(heap.bytes() == 0); // nothing until something is asked for

        std::vector<BufferRange> pieces;
        u64 used = 0;
        for (u32 i = 0; i < 20; ++i) {
            const u64 size = 100 + 700 * u64{i};
            const auto piece = heap.allocate(size, 16);
            REQUIRE(piece);
            CHECK(piece->size == size);
            CHECK(piece->offset % 16 == 0);
            CHECK(piece->address == heap.page(piece->page).device_address() + piece->offset);
            CHECK(piece->offset + size <= heap.page(piece->page).size());
            for (const BufferRange& other : pieces) {
                CHECK((other.page != piece->page || other.offset + other.size <= piece->offset ||
                       piece->offset + piece->size <= other.offset));
            }
            pieces.push_back(*piece);
            used += size;
        }
        CHECK(heap.used_bytes() == used);
        CHECK(heap.bytes() % page_size == 0);
        CHECK(heap.bytes() >= used);

        // What is given back is used again.
        const u64 pages = heap.bytes();
        for (const BufferRange& piece : pieces) {
            heap.free(piece);
        }
        CHECK(heap.used_bytes() == 0);
        CHECK(heap.bytes() == pages);
        for (u32 i = 0; i < 100; ++i) {
            const auto piece = heap.allocate(page_size / 2, 256);
            REQUIRE(piece);
            heap.free(*piece);
        }
        CHECK(heap.bytes() == pages);

        // Larger than a page: a page of its own, which goes with it, and whose place the next
        // one takes.
        const auto large = heap.allocate(3 * page_size + 4, 16);
        REQUIRE(large);
        CHECK(large->offset == 0);
        CHECK(heap.bytes() >= pages + 3 * page_size + 4);
        const auto small = heap.allocate(8, 16);
        REQUIRE(small);
        CHECK(small->page != large->page);
        heap.free(*large);
        CHECK(heap.bytes() == pages);
        const auto next = heap.allocate(2 * page_size, 16);
        REQUIRE(next);
        CHECK(next->page == large->page);

        BufferHeap moved = std::move(heap);
        CHECK(moved.used_bytes() == 2 * page_size + 8);
        moved.free(*next);
        moved.clear(); // whatever is left
        CHECK(moved.bytes() == 0);
        CHECK(moved.used_bytes() == 0);
        CHECK_FALSE(moved.allocate(0, 16));
    }
    CHECK(device->validation_counts().errors == 0);
}
