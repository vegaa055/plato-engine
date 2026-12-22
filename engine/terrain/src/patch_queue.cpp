#include <plato/core/time.hpp>
#include <plato/terrain/patch_queue.hpp>

#include <algorithm>
#include <utility>

namespace plato::terrain {

PatchQueue::PatchQueue(JobSystem* jobs)
    : jobs_(jobs) {}

PatchQueue::~PatchQueue() {
    wait();
}

void PatchQueue::submit(u64 owner, std::shared_ptr<const Surface> surface, const PatchKey& key) {
    auto result = std::make_shared<MadePatch>();
    result->owner = owner;
    result->key = key;
    auto work = [result, surface = std::move(surface)] {
        const Stopwatch timer;
        result->patch = make_patch(*surface, result->key);
        result->milliseconds = timer.elapsed_seconds() * 1000.0;
    };
    JobHandle job;
    if (jobs_ == nullptr) {
        work();
    } else {
        job = jobs_->submit(std::move(work), JobPriority::Low);
    }
    pending_.push_back({.job = std::move(job), .result = std::move(result)});
}

std::vector<MadePatch> PatchQueue::collect(usize most) {
    std::vector<MadePatch> made;
    std::erase_if(pending_, [&](Pending& pending) {
        if (made.size() >= most || !pending.job.done()) {
            return false;
        }
        made.push_back(std::move(*pending.result));
        return true;
    });
    return made;
}

bool PatchQueue::contains(u64 owner, const PatchKey& key) const noexcept {
    return std::ranges::any_of(pending_, [&](const Pending& pending) {
        return pending.result->owner == owner && pending.result->key == key;
    });
}

void PatchQueue::wait() {
    if (jobs_ == nullptr) {
        return;
    }
    for (const Pending& pending : pending_) {
        jobs_->wait(pending.job);
    }
}

} // namespace plato::terrain
