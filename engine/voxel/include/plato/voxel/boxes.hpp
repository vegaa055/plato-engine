// A chunk's solid voxels as boxes: what a collider is built from (ADR 0029).
//
//   for (const VoxelBox& box : solid_boxes(chunk)) { ... box.min, box.size ... }
//
// Greedy, in three passes: from each solid voxel not yet covered (x fastest, then y,
// then z), a run along x, then as many rows of that run along y as are solid and not
// yet covered, then as many such layers along z. The boxes cover every solid voxel once
// and no empty one; a chunk of one solid type is one box. Types are not told apart:
// a collider does not care what a voxel is made of.
#pragma once

#include <plato/voxel/chunk.hpp>

#include <vector>

namespace plato::voxel {

/// Voxels [min, min + size) of a chunk, in its local coordinates.
struct VoxelBox {
    ivec3 min{0};
    ivec3 size{0};

    bool operator==(const VoxelBox&) const = default;
};

[[nodiscard]] std::vector<VoxelBox> solid_boxes(const Chunk& chunk);

} // namespace plato::voxel
