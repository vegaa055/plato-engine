// A patch of terrain as the GPU reads it: what plato::terrain makes and plato::render
// draws (ADR 0035). Below both, so neither needs the other.
//
// Every patch is a grid of patch_cells x patch_cells squares, row by row: vertex (i, j) is
// at j * patch_row + i. All have the same triangles, so there is one index buffer.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <vector>

namespace plato::geometry {

/// Squares along a patch's side. Even: the vertices with even (i, j) are the ones the
/// patch's parent has there.
constexpr u32 patch_cells = 32;
constexpr u32 patch_row = patch_cells + 1;
constexpr u32 patch_vertices = patch_row * patch_row;
constexpr u32 patch_triangles = 2 * patch_cells * patch_cells;

/// Mirrors TerrainVertex in terrain.slang.
struct TerrainVertex {
    /// From the planet's centre, in the planet's grid units. Whole numbers, so patches that
    /// share a vertex hold the very same one, and the GPU works out the same place for it.
    ivec3 position{0};
    u32 normal = 0;        ///< encode_normal
    u32 coarse_normal = 0; ///< the parent patch's; only at even (i, j)
    /// The square roots of linear RGB, 8 bits each, red lowest; the top 8: 255 for water.
    u32 color = 0;
};
static_assert(sizeof(TerrainVertex) == 24);

/// A unit vector in 32 bits: octahedral, 16 bits a component. terrain.slang decodes it.
[[nodiscard]] u32 encode_normal(const dvec3& normal) noexcept;
[[nodiscard]] dvec3 decode_normal(u32 packed) noexcept;

/// Every patch's triangles, counter-clockwise from outside. Each square is cut along
/// (i, j)-(i+1, j+1), so four of them cover a square of the parent's exactly, cut included.
[[nodiscard]] std::vector<u16> patch_indices();

} // namespace plato::geometry
