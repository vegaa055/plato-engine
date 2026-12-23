// Meshing chunks on worker threads.
//
//   MeshingQueue queue(&jobs);
//   for (ivec3 chunk : volume.take_dirty()) queue.submit(body_id, volume, chunk, colors);
//   ...each frame...
//   for (ChunkMesh& done : queue.collect()) {
//       if (done.ticket > shown[done.chunk].ticket) upload(done.mesh);   // newest wins
//   }
//
// submit() copies the chunk and its border (ChunkNeighborhood::gather) on the calling
// thread, the one that owns the volume, and queues the meshing as a job: the volume can
// be edited again at once. collect() hands back the meshes finished since the last call.
//
// Results can arrive out of order: a chunk edited twice in quick succession may have
// its second mesh finish first. Every submission gets a ticket, higher than all before
// it; keep the highest ticket shown per chunk and drop results with a lower one.
#pragma once

#include <plato/core/jobs.hpp>
#include <plato/geometry/mesh_data.hpp>
#include <plato/geometry/meshlets.hpp>
#include <plato/voxel/volume.hpp>

#include <memory>
#include <vector>

namespace plato::voxel {

struct ChunkMesh {
    u64 owner = 0; ///< whatever the submitter passed: which volume it is
    ivec3 chunk{0};
    u64 ticket = 0;
    geometry::MeshData mesh;
    std::vector<geometry::Meshlet> meshlets; ///< of `mesh`
    f64 milliseconds = 0.0;                  ///< meshing time, on its worker
};

class MeshingQueue {
public:
    /// Null `jobs`: mesh on the calling thread, in submit().
    explicit MeshingQueue(JobSystem* jobs);
    /// Waits for the meshing still running (its results are dropped).
    ~MeshingQueue();
    MeshingQueue(const MeshingQueue&) = delete;
    MeshingQueue& operator=(const MeshingQueue&) = delete;

    /// Returns the submission's ticket.
    u64 submit(u64 owner, const VoxelVolume& volume, ivec3 chunk,
               std::shared_ptr<const std::vector<vec3>> colors);
    /// The meshes finished since the last call.
    [[nodiscard]] std::vector<ChunkMesh> collect();
    /// Submitted and not yet collected.
    [[nodiscard]] usize pending() const noexcept { return pending_.size(); }
    /// Waits until every submission has finished (collect() then returns them all).
    void wait();

private:
    struct Pending {
        JobHandle job;
        std::shared_ptr<ChunkMesh> result;
    };

    JobSystem* jobs_;
    std::vector<Pending> pending_;
    u64 next_ticket_ = 1;
};

} // namespace plato::voxel
