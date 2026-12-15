// Pool allocators for many objects of one size.
//
// PoolAllocator hands out fixed-size blocks from chunks it allocates as needed.
// Freed blocks go on a free list and are reused first. Blocks never move, so
// pointers stay valid until the block is freed, even as the pool grows.
//
// ObjectPool<T> is the typed version: create() constructs, destroy() destructs.
//
//   ObjectPool<Contact> contacts;
//   Contact* c = contacts.create(a, b, normal);
//   ...
//   contacts.destroy(c);
//
// With asserts enabled, freeing a pointer the pool does not own, or freeing a
// block twice, is caught. Not thread-safe.
#pragma once

#include <plato/core/assert.hpp>
#include <plato/core/types.hpp>

#include <new>
#include <utility>
#include <vector>

namespace plato {

class PoolAllocator {
public:
    PoolAllocator(usize block_size, usize block_alignment, usize blocks_per_chunk = 256);
    ~PoolAllocator();

    PoolAllocator(const PoolAllocator&) = delete;
    PoolAllocator& operator=(const PoolAllocator&) = delete;
    PoolAllocator(PoolAllocator&& other) noexcept;
    PoolAllocator& operator=(PoolAllocator&& other) noexcept;

    /// One uninitialized block. Grows the pool when no free block is left.
    [[nodiscard]] void* allocate();
    void deallocate(void* block) noexcept;

    /// True when `pointer` is the start of a block from this pool (live or free).
    [[nodiscard]] bool owns(const void* pointer) const noexcept;

    [[nodiscard]] usize live_count() const noexcept { return live_count_; }
    [[nodiscard]] usize capacity() const noexcept { return chunks_.size() * blocks_per_chunk_; }
    [[nodiscard]] usize chunk_count() const noexcept { return chunks_.size(); }
    /// Distance between blocks: the requested size rounded up for alignment.
    [[nodiscard]] usize block_stride() const noexcept { return stride_; }

private:
    struct FreeBlock {
        FreeBlock* next;
    };

    void grow();
    void release() noexcept;
    /// Global block index, or capacity() if `pointer` is not a block of this pool.
    [[nodiscard]] usize block_index(const void* pointer) const noexcept;

    usize stride_ = 0;
    usize alignment_ = 0;
    usize blocks_per_chunk_ = 0;
    std::vector<std::byte*> chunks_;
    FreeBlock* free_list_ = nullptr;
    usize live_count_ = 0;
    // Per-block liveness, filled in only when asserts are enabled (to catch double
    // frees). The member always exists so the class layout never depends on build flags.
    std::vector<bool> live_;
};

template <class T>
class ObjectPool {
public:
    explicit ObjectPool(usize objects_per_chunk = 256)
        : pool_(sizeof(T), alignof(T), objects_per_chunk) {}

    /// Every object must be destroyed before the pool is.
    ~ObjectPool() {
        PLATO_ASSERT(pool_.live_count() == 0, "ObjectPool destroyed with {} live objects",
                     pool_.live_count());
    }

    ObjectPool(const ObjectPool&) = delete;
    ObjectPool& operator=(const ObjectPool&) = delete;
    ObjectPool(ObjectPool&&) noexcept = default;
    ObjectPool& operator=(ObjectPool&&) noexcept = default;

    template <class... Args>
    [[nodiscard]] T* create(Args&&... args) {
        void* block = pool_.allocate();
        try {
            return ::new (block) T(std::forward<Args>(args)...);
        } catch (...) {
            pool_.deallocate(block);
            throw;
        }
    }

    /// Destroys and frees `object`. Null is ignored.
    void destroy(T* object) noexcept {
        if (object == nullptr) {
            return;
        }
        object->~T();
        pool_.deallocate(object);
    }

    [[nodiscard]] bool owns(const T* object) const noexcept { return pool_.owns(object); }
    [[nodiscard]] usize size() const noexcept { return pool_.live_count(); }
    [[nodiscard]] usize capacity() const noexcept { return pool_.capacity(); }

private:
    PoolAllocator pool_;
};

} // namespace plato
