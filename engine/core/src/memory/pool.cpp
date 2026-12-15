#include <plato/core/memory/memory.hpp>
#include <plato/core/memory/pool.hpp>

#include <algorithm>
#include <cstring>
#include <functional>

namespace plato {
namespace {

// Freed blocks (past the free-list link) are filled with this in builds with asserts.
constexpr int freed_fill = 0xDD;

} // namespace

PoolAllocator::PoolAllocator(usize block_size, usize block_alignment, usize blocks_per_chunk)
    : alignment_(std::max(block_alignment, alignof(FreeBlock)))
    , blocks_per_chunk_(blocks_per_chunk) {
    PLATO_VERIFY(block_size > 0, "pool block size must be non-zero");
    PLATO_VERIFY(blocks_per_chunk > 0, "pool chunk must hold at least one block");
    PLATO_VERIFY(is_power_of_two(block_alignment), "alignment {} is not a power of two",
                 block_alignment);
    // Every block must be able to hold the free-list link while it is free.
    stride_ = align_up(std::max(block_size, sizeof(FreeBlock)), alignment_);
}

PoolAllocator::~PoolAllocator() {
    release();
}

PoolAllocator::PoolAllocator(PoolAllocator&& other) noexcept
    : stride_(other.stride_)
    , alignment_(other.alignment_)
    , blocks_per_chunk_(other.blocks_per_chunk_)
    , chunks_(std::move(other.chunks_))
    , free_list_(std::exchange(other.free_list_, nullptr))
    , live_count_(std::exchange(other.live_count_, 0))
    , live_(std::move(other.live_)) {
    other.chunks_.clear();
}

PoolAllocator& PoolAllocator::operator=(PoolAllocator&& other) noexcept {
    if (this != &other) {
        release();
        stride_ = other.stride_;
        alignment_ = other.alignment_;
        blocks_per_chunk_ = other.blocks_per_chunk_;
        chunks_ = std::move(other.chunks_);
        other.chunks_.clear();
        free_list_ = std::exchange(other.free_list_, nullptr);
        live_count_ = std::exchange(other.live_count_, 0);
        live_ = std::move(other.live_);
    }
    return *this;
}

void* PoolAllocator::allocate() {
    if (free_list_ == nullptr) {
        grow();
    }
    FreeBlock* block = free_list_;
    free_list_ = block->next;
    ++live_count_;
#if defined(PLATO_ENABLE_ASSERTS) && PLATO_ENABLE_ASSERTS
    live_[block_index(block)] = true;
#endif
    return block;
}

void PoolAllocator::deallocate(void* block) noexcept {
    if (block == nullptr) {
        return;
    }
#if defined(PLATO_ENABLE_ASSERTS) && PLATO_ENABLE_ASSERTS
    const usize index = block_index(block);
    const bool owned = index < capacity();
    PLATO_ASSERT(owned, "pointer {} does not belong to this pool", block);
    const bool live = owned && live_[index];
    PLATO_ASSERT(!owned || live, "block {} freed twice", block);
    if (!live) {
        return; // if the assert handler chose to continue, refuse rather than corrupt
    }
    live_[index] = false;
    if (stride_ > sizeof(FreeBlock)) {
        std::memset(static_cast<std::byte*>(block) + sizeof(FreeBlock), freed_fill,
                    stride_ - sizeof(FreeBlock));
    }
#endif
    free_list_ = ::new (block) FreeBlock{free_list_};
    --live_count_;
}

bool PoolAllocator::owns(const void* pointer) const noexcept {
    return block_index(pointer) < capacity();
}

void PoolAllocator::grow() {
    const usize chunk_bytes = stride_ * blocks_per_chunk_;
    auto* chunk =
        static_cast<std::byte*>(::operator new(chunk_bytes, std::align_val_t{alignment_}));
    chunks_.push_back(chunk);
#if defined(PLATO_ENABLE_ASSERTS) && PLATO_ENABLE_ASSERTS
    live_.resize(capacity(), false);
#endif
    // Link blocks back to front, so they are handed out in address order.
    for (usize i = blocks_per_chunk_; i-- > 0;) {
        free_list_ = ::new (chunk + (i * stride_)) FreeBlock{free_list_};
    }
}

void PoolAllocator::release() noexcept {
    for (std::byte* chunk : chunks_) {
        ::operator delete(chunk, std::align_val_t{alignment_});
    }
    chunks_.clear();
    free_list_ = nullptr;
}

usize PoolAllocator::block_index(const void* pointer) const noexcept {
    const auto* byte = static_cast<const std::byte*>(pointer);
    const usize chunk_bytes = stride_ * blocks_per_chunk_;
    const std::less<const std::byte*> before; // total order, valid across allocations
    for (usize c = 0; c < chunks_.size(); ++c) {
        const std::byte* first = chunks_[c];
        if (before(byte, first) || !before(byte, first + chunk_bytes)) {
            continue;
        }
        const auto offset = static_cast<usize>(byte - first);
        if (offset % stride_ != 0) {
            return capacity(); // inside a block, not at its start
        }
        return (c * blocks_per_chunk_) + (offset / stride_);
    }
    return capacity();
}

} // namespace plato
