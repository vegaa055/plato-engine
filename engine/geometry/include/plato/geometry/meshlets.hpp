// Meshlets: a mesh in small pieces, each drawn or left out on its own (meshoptimizer).
//
//   geometry::MeshData mesh = ...;
//   std::vector<geometry::Meshlet> meshlets = geometry::build_meshlets(mesh);
//
// The parts of a mesh that are out of view, behind something, or facing away need not be
// drawn. Which they are is asked of each meshlet by its sphere and its cone; the renderer
// asks on the GPU (ADR 0042). The triangles stay the same, in another order: a meshlet's
// follow each other in the index buffer, so that drawing one is an ordinary indexed draw.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/geometry/mesh_data.hpp>

#include <span>
#include <vector>

namespace plato::geometry {

/// Triangles in a meshlet at most. A mesh of no more is one meshlet.
inline constexpr u32 max_meshlet_triangles = 256;

struct Meshlet {
    /// The sphere around its vertices.
    vec3 centre{0.0F};
    f32 radius = 0.0F;
    /// All its triangles face away from an eye at `e` (in the mesh's space) if
    /// dot(centre - e, cone_axis) >= cone_cutoff * length(centre - e) + radius.
    /// A cutoff of 1: there is no such place.
    vec3 cone_axis{0.0F, 0.0F, 1.0F};
    f32 cone_cutoff = 1.0F;
    u32 first_index = 0;
    u32 index_count = 0;
};

/// Splits `mesh`, reordering its indices. None for a mesh that has no triangles, or whose
/// indices are not whole triangles of its vertices.
[[nodiscard]] std::vector<Meshlet> build_meshlets(MeshData& mesh);
/// The same for some of a mesh's triangles: `indices`, which begin at `first_index` of its
/// index buffer.
[[nodiscard]] std::vector<Meshlet> build_meshlets(std::span<const Vertex> vertices,
                                                  std::span<u32> indices, u32 first_index);

/// A mesh in more or less detail, for near and far.
struct MeshLevel {
    u32 first_index = 0;
    u32 index_count = 0;
    u32 first_meshlet = 0;
    u32 meshlet_count = 0;
    /// How far its surface is from the full mesh's at most, about, in the mesh's units.
    f32 error = 0.0F;
};

/// How a mesh is drawn: its levels, the finest first, and the meshlets of all of them.
struct MeshDetail {
    std::vector<Meshlet> meshlets;
    std::vector<MeshLevel> levels;
};

/// More levels than any mesh needs: each has half the triangles of the one before.
inline constexpr u32 most_mesh_levels = 10;

/// Splits `mesh` into meshlets, and makes coarser levels of it (`most_levels` with the full
/// one, at most), whose triangles are put after its own in the index buffer. All use the same
/// vertices. It stops where fewer triangles would not look like the mesh any more, or are too
/// few to be worth it: a mesh of one meshlet has one level, and so has a faceted one, whose
/// triangles share no vertices. Nothing for a mesh that
/// build_meshlets() has nothing for.
[[nodiscard]] MeshDetail build_detail(MeshData& mesh, u32 most_levels = most_mesh_levels);

/// The coarsest of `levels` that is off by no more than `allowed` (in the mesh's units).
[[nodiscard]] u32 choose_level(std::span<const MeshLevel> levels, f32 allowed) noexcept;

} // namespace plato::geometry
