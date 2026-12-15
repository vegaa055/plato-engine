// RingBuffer<T>: a fixed-capacity FIFO queue that never allocates after construction.
//
// Two ways to add when full:
//   push_back()      refuses (returns false): for queues where nothing may be lost.
//   push_overwrite() drops the oldest value: for histories such as orbit trails,
//                    frame-time graphs or probe samples, where only the latest N matter.
//
// Index 0 is the oldest value. T must be default-constructible and move-assignable:
// all `capacity` values exist from construction on. Not thread-safe.
#pragma once

#include <plato/core/assert.hpp>
#include <plato/core/types.hpp>

#include <cstddef>
#include <iterator>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace plato {

template <class T>
class RingBuffer {
    static_assert(std::is_default_constructible_v<T>,
                  "RingBuffer<T> needs a default-constructible T");
    static_assert(std::is_move_assignable_v<T>, "RingBuffer<T> needs a move-assignable T");

    template <bool IsConst>
    class Iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using Owner = std::conditional_t<IsConst, const RingBuffer, RingBuffer>;
        using reference = std::conditional_t<IsConst, const T&, T&>;
        using pointer = std::conditional_t<IsConst, const T*, T*>;

        Iterator() noexcept = default;
        Iterator(Owner* owner, usize position) noexcept
            : owner_(owner)
            , position_(position) {}

        reference operator*() const noexcept { return (*owner_)[position_]; }
        pointer operator->() const noexcept { return &(*owner_)[position_]; }
        Iterator& operator++() noexcept {
            ++position_;
            return *this;
        }
        Iterator operator++(int) noexcept {
            Iterator previous = *this;
            ++position_;
            return previous;
        }
        bool operator==(const Iterator& other) const noexcept {
            return position_ == other.position_;
        }

    private:
        Owner* owner_ = nullptr;
        usize position_ = 0;
    };

public:
    using value_type = T;
    using iterator = Iterator<false>;
    using const_iterator = Iterator<true>;

    explicit RingBuffer(usize capacity)
        : storage_(capacity) {
        PLATO_VERIFY(capacity > 0, "RingBuffer capacity must be non-zero");
    }

    /// Adds at the back. Returns false (and drops `value`) when full.
    bool push_back(T value) {
        if (full()) {
            return false;
        }
        storage_[physical(size_)] = std::move(value);
        ++size_;
        return true;
    }

    /// Adds at the back; when full, the oldest value is overwritten.
    void push_overwrite(T value) {
        if (full()) {
            storage_[head_] = std::move(value); // the oldest slot becomes the newest
            head_ = physical(1);
        } else {
            storage_[physical(size_)] = std::move(value);
            ++size_;
        }
    }

    /// Removes and returns the oldest value, or nullopt when empty.
    std::optional<T> pop_front() {
        if (empty()) {
            return std::nullopt;
        }
        std::optional<T> value(std::move(storage_[head_]));
        head_ = physical(1);
        --size_;
        return value;
    }

    [[nodiscard]] T& operator[](usize index) noexcept {
        PLATO_ASSERT(index < size_, "index {} out of range (size {})", index, size_);
        return storage_[physical(index)];
    }
    [[nodiscard]] const T& operator[](usize index) const noexcept {
        PLATO_ASSERT(index < size_, "index {} out of range (size {})", index, size_);
        return storage_[physical(index)];
    }

    [[nodiscard]] T& front() noexcept { return (*this)[0]; }
    [[nodiscard]] const T& front() const noexcept { return (*this)[0]; }
    [[nodiscard]] T& back() noexcept { return (*this)[size_ - 1]; }
    [[nodiscard]] const T& back() const noexcept { return (*this)[size_ - 1]; }

    void clear() noexcept {
        head_ = 0;
        size_ = 0;
    }

    [[nodiscard]] usize size() const noexcept { return size_; }
    [[nodiscard]] usize capacity() const noexcept { return storage_.size(); }
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] bool full() const noexcept { return size_ == storage_.size(); }

    [[nodiscard]] iterator begin() noexcept { return {this, 0}; }
    [[nodiscard]] iterator end() noexcept { return {this, size_}; }
    [[nodiscard]] const_iterator begin() const noexcept { return {this, 0}; }
    [[nodiscard]] const_iterator end() const noexcept { return {this, size_}; }

private:
    /// Storage position of logical index `offset` (0 = oldest).
    [[nodiscard]] usize physical(usize offset) const noexcept {
        const usize position = head_ + offset;
        return position >= storage_.size() ? position - storage_.size() : position;
    }

    std::vector<T> storage_;
    usize head_ = 0;
    usize size_ = 0;
};

} // namespace plato
