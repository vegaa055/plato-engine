// DeletionQueue: destroy GPU objects only once the GPU has finished with them.
//
// With several frames in flight, the GPU may still be reading an object the CPU no
// longer needs (an old swapchain after a resize, a buffer replaced this frame). Instead
// of destroying it now, push its destruction with the GPU timeline value after which
// it is safe; collect() runs every entry the GPU has passed.
//
//   deletions.push(timeline.last_submitted(), [=] { vkDestroyBuffer(device, buffer, nullptr); });
//   ...each frame:  deletions.collect(timeline.completed());
//   ...shutdown:    device.wait_idle(); deletions.flush();
//
// Pure bookkeeping: no Vulkan calls of its own, so it is tested without a GPU.
#pragma once

#include <plato/core/types.hpp>

#include <deque>
#include <functional>

namespace plato::rhi {

class DeletionQueue {
public:
    using Destroy = std::move_only_function<void()>;

    DeletionQueue() = default;
    ~DeletionQueue();
    DeletionQueue(const DeletionQueue&) = delete;
    DeletionQueue& operator=(const DeletionQueue&) = delete;
    DeletionQueue(DeletionQueue&&) noexcept = default;
    DeletionQueue& operator=(DeletionQueue&&) noexcept = default;

    /// Run `destroy` once the GPU timeline reaches `safe_after`.
    void push(u64 safe_after, Destroy destroy);

    /// Run every entry with safe_after <= completed, oldest first. Returns how many ran.
    usize collect(u64 completed);

    /// Run everything now. Only after the GPU is idle (or at shutdown).
    usize flush();

    [[nodiscard]] usize size() const noexcept { return entries_.size(); }
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }

private:
    struct Entry {
        u64 safe_after;
        Destroy destroy;
    };
    std::deque<Entry> entries_;
};

} // namespace plato::rhi
