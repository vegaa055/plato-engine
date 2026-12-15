// LinearArena: a bump allocator for short-lived scratch memory.
//
// Allocation moves an offset forward; nothing is freed individually. Everything is
// released at once with reset(), or back to a saved point with rewind()/ArenaScope.
// The typical use is a per-frame arena, reset at the start of every frame.
//
//   LinearArena frame(4_MiB);
//   auto positions = frame.make_array<vec3>(count);   // std::span<vec3>
//   std::pmr::vector<u32> visible(&frame);            // standard containers work too
//   ...
//   frame.reset();
//
// Destructors are never run: make<T>() only accepts trivially destructible types.
// Not thread-safe; give each thread its own arena.
#pragma once

#include <plato/core/assert.hpp>
#include <plato/core/memory/memory.hpp>
#include <plato/core/types.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <memory_resource>
#include <new>
#include <span>
#include <type_traits>
#include <utility>

namespace plato {

struct ArenaMarker {
    usize offset = 0;
};

class LinearArena final : public std::pmr::memory_resource {
public:
    /// Reserves `capacity` bytes up front. The arena never grows.
    explicit LinearArena(usize capacity);
    ~LinearArena() override;

    LinearArena(const LinearArena&) = delete;
    LinearArena& operator=(const LinearArena&) = delete;
    LinearArena(LinearArena&& other) noexcept;
    LinearArena& operator=(LinearArena&& other) noexcept;

    /// Returns nullptr when the arena is full. `alignment` must be a power of two.
    [[nodiscard]] void* try_allocate_bytes(usize size,
                                           usize alignment = alignof(std::max_align_t)) noexcept {
        PLATO_ASSERT(is_power_of_two(alignment), "alignment {} is not a power of two", alignment);
        const auto base = reinterpret_cast<std::uintptr_t>(buffer_);
        const usize start = align_up(base + offset_, alignment) - base;
        if (start > capacity_ || size > capacity_ - start) {
            return nullptr;
        }
        offset_ = start + size;
        peak_ = std::max(peak_, offset_);
        return buffer_ + start;
    }

    /// Like try_allocate_bytes(), but running out of space is a fatal error.
    [[nodiscard]] void* allocate_bytes(usize size, usize alignment = alignof(std::max_align_t)) {
        void* memory = try_allocate_bytes(size, alignment);
        PLATO_VERIFY(memory != nullptr, "arena exhausted: requested {} bytes with {} of {} used",
                     size, offset_, capacity_);
        return memory;
    }

    /// Construct one T in the arena. Running out of space is a fatal error; the
    /// nullptr return is only reachable if the assert handler chose to continue.
    template <class T, class... Args>
    [[nodiscard]] T* make(Args&&... args) {
        static_assert(std::is_trivially_destructible_v<T>,
                      "arena memory is released without running destructors");
        void* memory = allocate_bytes(sizeof(T), alignof(T));
        if (memory == nullptr) {
            return nullptr;
        }
        return ::new (memory) T(std::forward<Args>(args)...);
    }

    /// `count` value-initialized Ts (zeroed for plain data). Same failure rule as make().
    template <class T>
    [[nodiscard]] std::span<T> make_array(usize count) {
        static_assert(std::is_trivially_destructible_v<T>,
                      "arena memory is released without running destructors");
        if (count > std::numeric_limits<usize>::max() / sizeof(T)) {
            PLATO_VERIFY(false, "array of {} elements overflows", count);
            return {};
        }
        T* first = static_cast<T*>(allocate_bytes(sizeof(T) * count, alignof(T)));
        if (first == nullptr) {
            return {};
        }
        std::uninitialized_value_construct_n(first, count);
        return {first, count};
    }

    [[nodiscard]] ArenaMarker mark() const noexcept { return {offset_}; }

    /// Release everything allocated after `marker` was taken.
    void rewind(ArenaMarker marker) noexcept;

    /// Release everything.
    void reset() noexcept { rewind({}); }

    [[nodiscard]] usize used() const noexcept { return offset_; }
    [[nodiscard]] usize capacity() const noexcept { return capacity_; }
    [[nodiscard]] usize remaining() const noexcept { return capacity_ - offset_; }
    /// Highest `used()` ever reached: use it to size arenas.
    [[nodiscard]] usize peak() const noexcept { return peak_; }

private:
    void* do_allocate(usize bytes, usize alignment) override;
    void do_deallocate(void* /*p*/, usize /*bytes*/, usize /*alignment*/) noexcept override {}
    [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this == &other;
    }

    void release() noexcept;

    std::byte* buffer_ = nullptr;
    usize capacity_ = 0;
    usize offset_ = 0;
    usize peak_ = 0;
};

/// Rewinds an arena to where it was when the scope began.
class ArenaScope {
public:
    explicit ArenaScope(LinearArena& arena) noexcept
        : arena_(arena)
        , marker_(arena.mark()) {}
    ~ArenaScope() { arena_.rewind(marker_); }

    ArenaScope(const ArenaScope&) = delete;
    ArenaScope& operator=(const ArenaScope&) = delete;
    ArenaScope(ArenaScope&&) = delete;
    ArenaScope& operator=(ArenaScope&&) = delete;

private:
    LinearArena& arena_;
    ArenaMarker marker_;
};

} // namespace plato
