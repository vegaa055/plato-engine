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

} // namespace plato::geometry
