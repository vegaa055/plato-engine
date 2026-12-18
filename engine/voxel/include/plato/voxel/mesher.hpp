// Greedy meshing: a chunk's visible faces, merged into as few rectangles as they make.
//
//   const ChunkNeighborhood around = ChunkNeighborhood::gather(volume, chunk);
//   geometry::MeshData mesh = greedy_mesh(around, colors, volume.voxel_size());
//
// A face is drawn where a solid voxel meets an empty one. For each of the six
// directions and each of the 32 slices across it, the faces in that slice form a
// 32 x 32 mask of voxel ids; equal neighbours are merged, first into rows, then rows
// into rectangles, and each rectangle becomes one quad (two triangles). A flat wall of
// one type is two triangles however large it is.
//
// The mesher reads a ChunkNeighborhood: a copy of the chunk with a one-voxel border
// from its six face neighbours (faces against them are hidden when they are solid).
// Gathering it is the only step that touches the volume, so it is done on the thread
// that owns the volume and the meshing itself can run anywhere.
//
// Output: positions in metres from the chunk's first corner (chunk_origin x voxel
// size), flat normals, the voxel type's colour, counter-clockwise from outside. Merged
// quads meet with T-junctions; at worst a pixel of background shows through along them.
#pragma once

#include <plato/geometry/mesh_data.hpp>
#include <plato/voxel/volume.hpp>

#include <span>
#include <vector>

namespace plato::voxel {

/// A chunk and the face-adjacent layer of its neighbours: 34^3 ids, x fastest. Edges
/// and corners of the border are left empty (no face depends on them).
struct ChunkNeighborhood {
    static constexpr i32 size = chunk_size + 2;

    std::vector<VoxelId> voxels = std::vector<VoxelId>(static_cast<usize>(size * size * size));

    /// `local` in [-1, 32] on each axis.
    [[nodiscard]] VoxelId at(ivec3 local) const noexcept {
        return voxels[static_cast<usize>((local.x + 1) +
                                         size * ((local.y + 1) + size * (local.z + 1)))];
    }
    void put(ivec3 local, VoxelId id) noexcept {
        voxels[static_cast<usize>((local.x + 1) + size * ((local.y + 1) + size * (local.z + 1)))] =
            id;
    }

    [[nodiscard]] static ChunkNeighborhood gather(const VoxelVolume& volume, ivec3 chunk);
};

/// The visible faces, merged greedily. `colors` by voxel id; ids past its end are drawn
/// magenta.
[[nodiscard]] geometry::MeshData greedy_mesh(const ChunkNeighborhood& around,
                                             std::span<const vec3> colors, f64 voxel_size);
/// One quad per visible face, nothing merged: the reference greedy_mesh is tested
/// against.
[[nodiscard]] geometry::MeshData naive_mesh(const ChunkNeighborhood& around,
                                            std::span<const vec3> colors, f64 voxel_size);

} // namespace plato::voxel
