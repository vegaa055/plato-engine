// ThinnedHistory<T>: a whole run's samples in bounded memory.
//
// Where a RingBuffer keeps the latest N values, this keeps values from the very first
// on, evenly spread: once it is full, it drops every other one and from then on keeps
// only every second value added (then every fourth, and so on). A graph of it shows the
// run from its start, coarser the longer it runs.
//
// What it holds depends only on what was added, so it is deterministic. The newest value
// added may not be in it (stride() > 1): keep that yourself if you need it. It never
// allocates after construction. Not thread-safe.
#pragma once

#include <plato/core/types.hpp>

#include <algorithm>
#include <span>
#include <vector>

namespace plato {

template <class T>
class ThinnedHistory {
public:
    /// Keeps at most `capacity` values (rounded up to an even number, at least 2).
    explicit ThinnedHistory(usize capacity = 4096)
        : capacity_(std::max<usize>(capacity + capacity % 2, 2)) {
        values_.reserve(capacity_);
    }

    void add(const T& value) {
        if (added_ % stride_ == 0) {
            if (values_.size() == capacity_) {
                // The kept ones are the 0th, stride-th, 2 stride-th...; keep the even ones.
                for (usize i = 0; 2 * i < capacity_; ++i) {
                    values_[i] = values_[2 * i];
                }
                values_.resize(capacity_ / 2);
                stride_ *= 2; // capacity is even, so this value is a multiple of it too
            }
            values_.push_back(value);
        }
        ++added_;
    }

    void clear() noexcept {
        values_.clear();
        added_ = 0;
        stride_ = 1;
    }

    /// The kept values, oldest first; the first is the first ever added.
    [[nodiscard]] std::span<const T> values() const noexcept { return values_; }
    [[nodiscard]] usize size() const noexcept { return values_.size(); }
    [[nodiscard]] bool empty() const noexcept { return values_.empty(); }
    [[nodiscard]] usize capacity() const noexcept { return capacity_; }
    /// Every stride()-th value added is kept: 1 until it first fills up.
    [[nodiscard]] u64 stride() const noexcept { return stride_; }
    /// Values added since construction or clear().
    [[nodiscard]] u64 added() const noexcept { return added_; }

private:
    usize capacity_;
    std::vector<T> values_;
    u64 added_ = 0;
    u64 stride_ = 1;
};

} // namespace plato
