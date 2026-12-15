#include <plato/core/assert.hpp>
#include <plato/rhi/deletion_queue.hpp>

#include <utility>

namespace plato::rhi {

DeletionQueue::~DeletionQueue() {
    // Leaking GPU objects is better than destroying ones the GPU may still use, but it
    // is still a bug in the owner's shutdown order.
    PLATO_ASSERT(entries_.empty(), "{} GPU objects were never destroyed (flush() missing)",
                 entries_.size());
}

void DeletionQueue::push(u64 safe_after, Destroy destroy) {
    PLATO_ASSERT(static_cast<bool>(destroy), "pushed an empty destroy function");
    entries_.push_back({.safe_after = safe_after, .destroy = std::move(destroy)});
}

usize DeletionQueue::collect(u64 completed) {
    // Entries are mostly in safe_after order, but not always (an object can be given
    // extra margin), so scan them all and keep the ones not yet due, in order.
    usize ran = 0;
    std::deque<Entry> pending;
    while (!entries_.empty()) {
        Entry entry = std::move(entries_.front());
        entries_.pop_front();
        if (entry.safe_after <= completed) {
            entry.destroy();
            ++ran;
        } else {
            pending.push_back(std::move(entry));
        }
    }
    entries_ = std::move(pending);
    return ran;
}

usize DeletionQueue::flush() {
    usize ran = 0;
    while (!entries_.empty()) {
        Entry entry = std::move(entries_.front());
        entries_.pop_front();
        entry.destroy();
        ++ran;
    }
    return ran;
}

} // namespace plato::rhi
