// Making patches on worker threads.
//
//   PatchQueue queue(&jobs);
//   queue.submit(planet, surface, key);
//   ...each frame...
//   for (MadePatch& made : queue.collect()) { ... }
#pragma once

#include <plato/core/jobs.hpp>
#include <plato/terrain/patch.hpp>

#include <memory>
#include <vector>

namespace plato::terrain {

struct MadePatch {
    u64 owner = 0; ///< whatever the submitter passed: which planet it is
    PatchKey key;
    Patch patch;
    f64 milliseconds = 0.0; ///< on its worker
};

class PatchQueue {
public:
    /// Null `jobs`: patches are made on the calling thread, in submit().
    explicit PatchQueue(JobSystem* jobs);
    /// Waits for the patches still being made (and drops them).
    ~PatchQueue();
    PatchQueue(const PatchQueue&) = delete;
    PatchQueue& operator=(const PatchQueue&) = delete;

    /// At low priority: a frame's own work goes first.
    void submit(u64 owner, std::shared_ptr<const Surface> surface, const PatchKey& key);
    /// The patches finished since the last call, oldest first; at most `most`.
    [[nodiscard]] std::vector<MadePatch> collect(usize most);
    /// Whether the patch has been submitted and not yet collected.
    [[nodiscard]] bool contains(u64 owner, const PatchKey& key) const noexcept;
    [[nodiscard]] usize pending() const noexcept { return pending_.size(); }
    /// Waits until every patch submitted is made.
    void wait();

private:
    struct Pending {
        JobHandle job;
        std::shared_ptr<MadePatch> result;
    };

    JobSystem* jobs_;
    std::vector<Pending> pending_;
};

} // namespace plato::terrain
