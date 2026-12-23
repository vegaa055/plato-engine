#include <plato/core/assert.hpp>
#include <plato/rhi/buffer_heap.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <format>
#include <utility>

#include "vma.hpp"

namespace plato::rhi {

BufferHeap::BufferHeap(const Device& device, const BufferHeapDesc& desc)
    : device_(&device)
    , name_(desc.name)
    , page_size_(desc.page_size)
    , usage_(desc.usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
             VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {}

BufferHeap::~BufferHeap() {
    clear();
}

BufferHeap::BufferHeap(BufferHeap&& other) noexcept
    : device_(other.device_)
    , name_(std::move(other.name_))
    , page_size_(other.page_size_)
    , usage_(other.usage_)
    , pages_(std::exchange(other.pages_, {}))
    , used_(std::exchange(other.used_, 0)) {}

BufferHeap& BufferHeap::operator=(BufferHeap&& other) noexcept {
    if (this != &other) {
        clear();
        device_ = other.device_;
        name_ = std::move(other.name_);
        page_size_ = other.page_size_;
        usage_ = other.usage_;
        pages_ = std::exchange(other.pages_, {});
        used_ = std::exchange(other.used_, 0);
    }
    return *this;
}

Result<u32> BufferHeap::add_page(u64 size, bool single) {
    // In the place of one that is gone, if there is one: ranges know pages by their place.
    const auto gone =
        std::ranges::find_if(pages_, [](const Page& page) { return page.block == nullptr; });
    const auto index = static_cast<u32>(gone - pages_.begin());
    auto buffer = Buffer::create(*device_, {.name = std::format("{} {}", name_, index),
                                            .size = size,
                                            .usage = usage_,
                                            .memory = MemoryUsage::GpuOnly});
    if (!buffer) {
        return std::unexpected(std::move(buffer.error()));
    }
    Page page{.buffer = std::move(*buffer), .block = nullptr, .single = single};
    VmaVirtualBlockCreateInfo info{};
    info.size = size;
    if (const VkResult r = vmaCreateVirtualBlock(&info, &page.block); r != VK_SUCCESS) {
        return vk_fail("vmaCreateVirtualBlock", r);
    }
    if (index == pages_.size()) {
        pages_.push_back(std::move(page));
    } else {
        pages_[index] = std::move(page);
    }
    return index;
}

bool BufferHeap::take(u32 page, u64 size, u64 alignment, BufferRange& out) {
    VmaVirtualAllocationCreateInfo info{};
    info.size = size;
    info.alignment = alignment;
    VmaVirtualAllocation allocation = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    if (vmaVirtualAllocate(pages_[page].block, &info, &allocation, &offset) != VK_SUCCESS) {
        return false;
    }
    out = {.page = page,
           .offset = offset,
           .size = size,
           .address = pages_[page].buffer.device_address() + offset,
           .allocation = allocation};
    used_ += size;
    return true;
}

Result<BufferRange> BufferHeap::allocate(u64 size, u64 alignment) {
    if (size == 0) {
        return fail(ErrorCode::InvalidArgument, "nothing to allocate from '{}'", name_);
    }
    BufferRange range;
    const bool single = size > page_size_;
    if (!single) {
        for (u32 p = 0; p < pages_.size(); ++p) {
            if (pages_[p].block != nullptr && !pages_[p].single &&
                take(p, size, alignment, range)) {
                return range;
            }
        }
    }
    const auto added = add_page(single ? size : page_size_, single);
    if (!added) {
        return std::unexpected(added.error());
    }
    if (!take(*added, size, alignment, range)) {
        return fail(ErrorCode::OutOfMemory, "{} bytes do not fit a new page of '{}'", size, name_);
    }
    return range;
}

void BufferHeap::free(const BufferRange& range) {
    if (range.allocation == nullptr) {
        return;
    }
    PLATO_ASSERT(range.page < pages_.size(), "a range of another heap");
    Page& page = pages_[range.page];
    vmaVirtualFree(page.block, static_cast<VmaVirtualAllocation>(range.allocation));
    used_ -= range.size;
    if (page.single) {
        vmaDestroyVirtualBlock(page.block);
        page = {};
    }
}

u64 BufferHeap::bytes() const noexcept {
    u64 sum = 0;
    for (const Page& page : pages_) {
        sum += page.buffer.size();
    }
    return sum;
}

void BufferHeap::clear() noexcept {
    for (Page& page : pages_) {
        if (page.block != nullptr) {
            vmaClearVirtualBlock(page.block);
            vmaDestroyVirtualBlock(page.block);
        }
    }
    pages_.clear();
    used_ = 0;
}

} // namespace plato::rhi
