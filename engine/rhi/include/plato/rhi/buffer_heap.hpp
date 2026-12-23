// BufferHeap: many small pieces of data in a few large GPU buffers.
//
// A buffer per mesh means binding it before each draw, so draws that the GPU itself writes
// (indirect ones) could not go from mesh to mesh. Pieces of one buffer can: a page is bound
// once, and shaders reach what is in it by address.
//
//   auto heap = BufferHeap(device, {.name = "Geometry", .usage = ...});
//   const BufferRange range = heap.allocate(bytes, 16).value();
//   uploader.upload(heap.page(range.page), data, range.offset);
//   ...later, once the GPU is done with it:  heap.free(range);
//
// Pages are made as they are needed and kept, except those of pieces larger than a page:
// each such piece has a page of its own, which goes when it does. (VMA's virtual allocator
// keeps the books.)
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/vulkan.hpp>

#include <string>
#include <string_view>
#include <vector>

struct VmaVirtualBlock_T; // NOLINT(readability-identifier-naming): VMA's own name

namespace plato::rhi {

class Device;

struct BufferHeapDesc {
    std::string_view name;
    u64 page_size = u64{32} * 1024 * 1024;
    /// Device addresses and being copied to are added to it.
    VkBufferUsageFlags usage = 0;
};

/// A piece of a heap.
struct BufferRange {
    u32 page = 0;
    u64 offset = 0; ///< in the page, bytes
    u64 size = 0;
    VkDeviceAddress address = 0;
    void* allocation = nullptr; ///< the heap's own
};

/// Move-only. The GPU must be done with all of it when it goes.
class BufferHeap {
public:
    BufferHeap(const Device& device, const BufferHeapDesc& desc);
    ~BufferHeap();
    BufferHeap(const BufferHeap&) = delete;
    BufferHeap& operator=(const BufferHeap&) = delete;
    BufferHeap(BufferHeap&& other) noexcept;
    BufferHeap& operator=(BufferHeap&& other) noexcept;

    /// `alignment`: of its offset (and address), a power of two up to 256.
    [[nodiscard]] Result<BufferRange> allocate(u64 size, u64 alignment);
    /// The GPU must be done with it.
    void free(const BufferRange& range);

    /// The buffer that a range is in.
    [[nodiscard]] const Buffer& page(u32 index) const { return pages_[index].buffer; }
    /// GPU memory set aside, and how much of it is in use.
    [[nodiscard]] u64 bytes() const noexcept;
    [[nodiscard]] u64 used_bytes() const noexcept { return used_; }

    /// Everything, at once.
    void clear() noexcept;

private:
    struct Page {
        Buffer buffer; ///< none: gone, its place free for another
        VmaVirtualBlock_T* block = nullptr;
        bool single = false; ///< of one piece, larger than pages are
    };
    [[nodiscard]] Result<u32> add_page(u64 size, bool single);
    [[nodiscard]] bool take(u32 page, u64 size, u64 alignment, BufferRange& out);

    const Device* device_;
    std::string name_;
    u64 page_size_;
    VkBufferUsageFlags usage_;
    std::vector<Page> pages_;
    u64 used_ = 0;
};

} // namespace plato::rhi
