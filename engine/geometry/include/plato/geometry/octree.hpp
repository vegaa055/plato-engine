// Octree: voxels as a tree in which empty space, and solid blocks of one colour, are single
// nodes however large they are (ADR 0045). Rays go through it, on the GPU
// (render/shaders/lib/octree.slang) and here: across an empty node in one step, and no deeper
// than what is still large enough to be seen, so what is far away costs little.
//
// It is a cube of 2^levels voxels a side with its first corner at 0, all in voxels; whoever uses
// it knows where that is. A node's children are next to each other, only those that hold
// something, in the order of their octants (bit 0: the upper half in x, 1: y, 2: z). A node says
// how far after itself the first of them is, so a part of a tree can be moved as it is. One
// without children is solid all through.
//
// Every node has a colour: a solid one its own, others what is seen of the voxels in them, on
// average. Made from voxels by voxel::OctreeBuilder.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <optional>
#include <vector>

namespace plato::geometry {

/// Must match OctreeNode in octree.slang.
struct OctreeNode {
    /// The furthest that a node's children can be after it.
    static constexpr u32 most_offset = (1U << 24U) - 1U;

    u32 children = 0; ///< bits 0-7: which octants hold something, 8-31: where the first is
    u32 color = 0;    ///< encode_octree_color

    [[nodiscard]] constexpr u32 mask() const noexcept { return children & 0xFFU; }
    [[nodiscard]] constexpr u32 offset() const noexcept { return children >> 8U; }
    [[nodiscard]] constexpr bool solid() const noexcept { return mask() == 0; }
    bool operator==(const OctreeNode&) const = default;
};
static_assert(sizeof(OctreeNode) == 8);

/// Linear RGB (0-1), as the square roots of it, 8 bits each: finer steps where it is dark.
[[nodiscard]] u32 encode_octree_color(const vec3& color) noexcept;
[[nodiscard]] vec3 decode_octree_color(u32 color) noexcept;

struct Octree {
    static constexpr u32 most_levels = 16;

    std::vector<OctreeNode> nodes; ///< the root first; none: nothing in it
    u32 levels = 0;                ///< the cube is 2^levels voxels a side

    [[nodiscard]] i32 side() const noexcept { return i32{1} << levels; }
    /// The solid node that holds `voxel`, null if that is empty or outside.
    [[nodiscard]] const OctreeNode* find(ivec3 voxel) const noexcept;
};

struct OctreeHit {
    f32 distance = 0.0F; ///< along the ray, in lengths of its direction
    ivec3 normal{0};     ///< of the side it was entered through; 0 if the ray began in it
    u32 color = 0;
};

/// How large a node has to be to be looked into: `size` + `spread` for each length of the
/// direction gone, voxels. 0: down to single voxels.
struct OctreeDetail {
    f32 size = 0.0F;
    f32 spread = 0.0F;
};

/// The first of what is solid along origin + t * direction, `from` <= t <= `to`, or of what is
/// too small to be looked into. The shader's march() is its twin.
[[nodiscard]] std::optional<OctreeHit> raycast(const Octree& octree, const vec3& origin,
                                               const vec3& direction, f32 from, f32 to,
                                               const OctreeDetail& detail = {}) noexcept;

} // namespace plato::geometry
