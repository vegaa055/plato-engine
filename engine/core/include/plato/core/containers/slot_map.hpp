// SlotMap<T>: stores values contiguously and hands out stable generational handles.
//
//   SlotMap<Texture> textures;
//   Handle<Texture> h = textures.insert(load(...));
//   if (Texture* t = textures.get(h)) { ... }     // nullptr once erased
//   for (Texture& t : textures) { ... }           // dense, cache-friendly iteration
//   textures.erase(h);
//
// Layout: values live in a dense array (no holes). Each handle names a *slot*; the slot
// records where its value currently sits in the dense array, plus a generation that
// changes whenever the value is erased. Erasing moves the last value into the hole,
// so values move but handles never break.
//
// Costs: insert, erase and lookup are O(1). Pointers and references to values are
// invalidated by insert and erase; handles are not.
#pragma once

#include <plato/core/assert.hpp>
#include <plato/core/containers/handle.hpp>
#include <plato/core/types.hpp>

#include <algorithm>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace plato {

template <class T, class Tag = T>
class SlotMap {
public:
    using value_type = T;
    using HandleType = Handle<Tag>;
    using iterator = typename std::vector<T>::iterator;
    using const_iterator = typename std::vector<T>::const_iterator;

    template <class... Args>
    HandleType emplace(Args&&... args) {
        // Make room first, so nothing below can throw once the value is constructed.
        grow_if_full(dense_to_slot_);
        if (free_head_ == no_slot) {
            PLATO_VERIFY(slots_.size() < max_slots, "SlotMap is full ({} slots)", slots_.size());
            grow_if_full(slots_);
        }
        values_.emplace_back(std::forward<Args>(args)...);

        u32 slot_index = 0;
        if (free_head_ != no_slot) {
            slot_index = free_head_;
            free_head_ = slots_[slot_index].dense_or_next_free;
        } else {
            slot_index = static_cast<u32>(slots_.size());
            slots_.push_back(Slot{0, 1});
        }
        const auto dense_index = static_cast<u32>(values_.size() - 1);
        slots_[slot_index].dense_or_next_free = dense_index;
        dense_to_slot_.push_back(slot_index);
        return HandleType(slot_index, slots_[slot_index].generation);
    }

    HandleType insert(const T& value) { return emplace(value); }
    HandleType insert(T&& value) { return emplace(std::move(value)); }

    /// Removes the value. Returns false if the handle was null or stale.
    bool erase(HandleType handle) {
        if (!contains(handle)) {
            return false;
        }
        Slot& slot = slots_[handle.index()];
        const u32 dense_index = slot.dense_or_next_free;
        const auto last_index = static_cast<u32>(values_.size() - 1);

        if (dense_index != last_index) {
            // Move the last value into the hole and repoint its slot.
            values_[dense_index] = std::move(values_[last_index]);
            const u32 moved_slot = dense_to_slot_[last_index];
            dense_to_slot_[dense_index] = moved_slot;
            slots_[moved_slot].dense_or_next_free = dense_index;
        }
        values_.pop_back();
        dense_to_slot_.pop_back();

        retire(handle.index());
        return true;
    }

    [[nodiscard]] bool contains(HandleType handle) const noexcept {
        return !handle.is_null() && handle.index() < slots_.size() &&
               slots_[handle.index()].generation == handle.generation();
    }

    /// The value, or nullptr if the handle is null or stale.
    [[nodiscard]] T* get(HandleType handle) noexcept {
        return contains(handle) ? &values_[slots_[handle.index()].dense_or_next_free] : nullptr;
    }
    [[nodiscard]] const T* get(HandleType handle) const noexcept {
        return contains(handle) ? &values_[slots_[handle.index()].dense_or_next_free] : nullptr;
    }

    /// Unchecked in release builds: the handle must be valid.
    [[nodiscard]] T& operator[](HandleType handle) noexcept {
        PLATO_ASSERT(contains(handle), "stale or null {}", handle);
        return values_[slots_[handle.index()].dense_or_next_free];
    }
    [[nodiscard]] const T& operator[](HandleType handle) const noexcept {
        PLATO_ASSERT(contains(handle), "stale or null {}", handle);
        return values_[slots_[handle.index()].dense_or_next_free];
    }

    /// The handle of the value at position `dense_index` in iteration order.
    [[nodiscard]] HandleType handle_at(usize dense_index) const noexcept {
        PLATO_ASSERT(dense_index < values_.size(), "index {} out of range", dense_index);
        const u32 slot_index = dense_to_slot_[dense_index];
        return HandleType(slot_index, slots_[slot_index].generation);
    }

    /// Removes every value; every outstanding handle becomes stale.
    void clear() noexcept {
        for (const u32 slot_index : dense_to_slot_) {
            retire(slot_index);
        }
        values_.clear();
        dense_to_slot_.clear();
    }

    void reserve(usize count) {
        values_.reserve(count);
        dense_to_slot_.reserve(count);
        slots_.reserve(count);
    }

    [[nodiscard]] usize size() const noexcept { return values_.size(); }
    [[nodiscard]] bool empty() const noexcept { return values_.empty(); }
    /// Slots ever created (live and free).
    [[nodiscard]] usize slot_count() const noexcept { return slots_.size(); }

    [[nodiscard]] std::span<T> values() noexcept { return values_; }
    [[nodiscard]] std::span<const T> values() const noexcept { return values_; }

    [[nodiscard]] iterator begin() noexcept { return values_.begin(); }
    [[nodiscard]] iterator end() noexcept { return values_.end(); }
    [[nodiscard]] const_iterator begin() const noexcept { return values_.begin(); }
    [[nodiscard]] const_iterator end() const noexcept { return values_.end(); }

private:
    struct Slot {
        u32 dense_or_next_free; ///< Live: position in values_. Free: next free slot.
        u32 generation;         ///< Never 0, so the null handle never matches.
    };

    static constexpr u32 no_slot = std::numeric_limits<u32>::max();
    static constexpr usize max_slots = no_slot;

    /// Invalidate the slot's handles and put it on the free list.
    void retire(u32 slot_index) noexcept {
        Slot& slot = slots_[slot_index];
        ++slot.generation;
        if (slot.generation == 0) {
            slot.generation = 1; // skip the null generation on wrap-around
        }
        slot.dense_or_next_free = free_head_;
        free_head_ = slot_index;
    }

    template <class Vector>
    static void grow_if_full(Vector& vector) {
        if (vector.size() == vector.capacity()) {
            vector.reserve(std::max<usize>(8, vector.capacity() * 2));
        }
    }

    std::vector<T> values_;
    std::vector<u32> dense_to_slot_;
    std::vector<Slot> slots_;
    u32 free_head_ = no_slot;
};

} // namespace plato
