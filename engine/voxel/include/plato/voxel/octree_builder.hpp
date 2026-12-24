// A volume's voxels as a geometry::Octree, to be drawn without making triangles (ADR 0045).
//
//   OctreeBuilder builder;
//   builder.update(volume, volume.take_dirty(), colors, &jobs);
//   if (auto tree = builder.assemble()) { renderer.create_octree(tree->octree, "Asteroid"); }
//
// Every chunk is a part of its own, kept: after an edit only those chunks are made again that
// changed, on the job system's threads, and all parts are then put together under what is above
// them. The result is the same as if all had been made anew.
//
// Only what can be seen has a colour that counts. A voxel with solid ones on all six sides takes
// that of whatever is around it, so the inside of a body is a few large nodes whatever it is made
// of; and the colour of a node that is not solid throughout is the average of the sides of its
// voxels that are open.
#pragma once

#include <plato/core/result.hpp>
#include <plato/geometry/octree.hpp>
#include <plato/voxel/volume.hpp>

#include <span>
#include <unordered_map>
#include <vector>

namespace plato {
class JobSystem;
}

namespace plato::voxel {

struct VolumeOctree {
    geometry::Octree octree;
    ivec3 origin{0}; ///< the voxel of the volume that is the octree's first
};

class OctreeBuilder {
public:
    /// Makes the parts of `changed` chunks again (VoxelVolume::take_dirty), and of those it has
    /// not seen yet. `colors` by voxel id, linear; ids past its end are magenta, as in meshes.
    /// Null `jobs`: on the calling thread. Returns how many parts were made.
    usize update(const VoxelVolume& volume, std::span<const ivec3> changed,
                 std::span<const vec3> colors, JobSystem* jobs = nullptr);

    /// All parts together; no nodes if every voxel is empty. Fails if the volume is larger than
    /// an octree can be.
    [[nodiscard]] Result<VolumeOctree> assemble() const;

private:
    /// A chunk's own octree: 5 levels, its root first.
    struct Part {
        std::vector<geometry::OctreeNode> nodes; ///< none: the chunk is empty
        vec3 color{0.0F};                        ///< summed over its open sides
        u32 sides = 0;                           ///< how many those are
    };
    [[nodiscard]] static Part make_part(const VoxelVolume& volume, ivec3 chunk,
                                        std::span<const vec3> colors);

    std::unordered_map<ivec3, Part, ChunkHash> parts_; ///< empty ones too
};

} // namespace plato::voxel
