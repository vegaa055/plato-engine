#include <plato/core/time.hpp>
#include <plato/voxel/mesher.hpp>
#include <plato/voxel/meshing_queue.hpp>

namespace plato::voxel {

MeshingQueue::MeshingQueue(JobSystem* jobs)
    : jobs_(jobs) {}

MeshingQueue::~MeshingQueue() {
    wait();
}

u64 MeshingQueue::submit(u64 owner, const VoxelVolume& volume, ivec3 chunk,
                         std::shared_ptr<const std::vector<vec3>> colors) {
    const u64 ticket = next_ticket_++;
    auto result = std::make_shared<ChunkMesh>();
    result->owner = owner;
    result->chunk = chunk;
    result->ticket = ticket;
    auto work = [result, colors = std::move(colors), voxel_size = volume.voxel_size(),
                 around = ChunkNeighborhood::gather(volume, chunk)] {
        const Stopwatch timer;
        result->mesh = greedy_mesh(around, *colors, voxel_size);
        result->meshlets = geometry::build_meshlets(result->mesh);
        result->milliseconds = timer.elapsed_seconds() * 1000.0;
    };
    if (jobs_ == nullptr) {
        work();
        pending_.push_back({.job = {}, .result = std::move(result)});
    } else {
        // High priority: meshes are waited for by the frames that show them.
        JobHandle job = jobs_->submit(std::move(work), JobPriority::High);
        pending_.push_back({.job = std::move(job), .result = std::move(result)});
    }
    return ticket;
}

std::vector<ChunkMesh> MeshingQueue::collect() {
    std::vector<ChunkMesh> done;
    std::erase_if(pending_, [&](Pending& pending) {
        if (!pending.job.done()) {
            return false;
        }
        done.push_back(std::move(*pending.result));
        return true;
    });
    return done;
}

void MeshingQueue::wait() {
    if (jobs_ == nullptr) {
        return;
    }
    for (const Pending& pending : pending_) {
        jobs_->wait(pending.job);
    }
}

} // namespace plato::voxel
