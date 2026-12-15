// TripleBuffer<T>: lock-free handoff of the latest value from one producer thread to
// one consumer thread. This is how the simulation publishes snapshots to the renderer.
//
//   Producer (sim thread):                Consumer (render thread):
//     Snapshot& s = tb.write_buffer();      if (tb.update()) { /* new data */ }
//     fill(s);                              const Snapshot& s = tb.read_buffer();
//     tb.publish();
//
// Three slots: the producer always owns one (back), the consumer always owns one
// (front), and the third (middle) is exchanged atomically between them. Neither side
// ever waits or sees a half-written value. If the producer publishes several times
// before the consumer updates, the consumer skips straight to the newest.
//
// The renderer interpolates between the previous and current simulation states, so a
// published snapshot should carry both (or the consumer keeps a copy of the last one).
//
// Exactly one producer thread and one consumer thread. Slots are reused, so the
// producer must overwrite every field it relies on before publishing.
#pragma once

#include <plato/core/memory/memory.hpp>
#include <plato/core/types.hpp>

#include <array>
#include <atomic>

namespace plato {

template <class T>
class TripleBuffer {
public:
    TripleBuffer() = default;
    explicit TripleBuffer(const T& initial)
        : slots_{initial, initial, initial} {}

    TripleBuffer(const TripleBuffer&) = delete;
    TripleBuffer& operator=(const TripleBuffer&) = delete;
    TripleBuffer(TripleBuffer&&) = delete;
    TripleBuffer& operator=(TripleBuffer&&) = delete;
    ~TripleBuffer() = default;

    // --- Producer side ---------------------------------------------------------

    /// The slot the producer fills. Owned by the producer until publish().
    [[nodiscard]] T& write_buffer() noexcept { return slots_[back_]; }

    /// Hand the write buffer to the consumer and take a fresh one to write into next.
    void publish() noexcept {
        // Release: the consumer must see everything written to the slot.
        // Acquire: the consumer must have finished reading the slot we get back.
        const u8 previous =
            middle_.exchange(static_cast<u8>(back_ | new_data_bit), std::memory_order_acq_rel);
        back_ = static_cast<u8>(previous & index_mask);
    }

    // --- Consumer side ---------------------------------------------------------

    /// Take the newest published value, if there is one. Returns true when
    /// read_buffer() changed.
    bool update() noexcept {
        if ((middle_.load(std::memory_order_relaxed) & new_data_bit) == 0) {
            return false;
        }
        const u8 previous = middle_.exchange(front_, std::memory_order_acq_rel);
        front_ = static_cast<u8>(previous & index_mask);
        return true;
    }

    /// The consumer's current value. Stays the same until the next successful update().
    [[nodiscard]] const T& read_buffer() const noexcept { return slots_[front_]; }

private:
    static constexpr u8 index_mask = 0b011;
    static constexpr u8 new_data_bit = 0b100;

    std::array<T, 3> slots_{};
    // Each side's index sits on its own cache line, so the two threads never
    // contend on anything but the middle exchange.
    alignas(cache_line_size) std::atomic<u8> middle_{1};
    alignas(cache_line_size) u8 back_ = 0;  ///< Producer only.
    alignas(cache_line_size) u8 front_ = 2; ///< Consumer only.
};

} // namespace plato
