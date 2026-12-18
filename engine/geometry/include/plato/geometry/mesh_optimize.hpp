// Mesh optimisation (meshoptimizer): the same triangles, in the order a GPU draws fastest.
//
//   geometry::OptimizeStats stats = geometry::optimize(mesh);
//
// optimize() welds identical vertices, reorders triangles for the post-transform vertex
// cache and then for overdraw, and reorders vertices in the order the triangles first
// use them (fetch locality). Nothing is moved or lost: the mesh draws the same image.
// simplify() is the lossy one: it removes triangles until a target share is left or the
// shape would move by more than an error bound, keeping the mesh's borders.
#pragma once

#include <plato/geometry/mesh_data.hpp>

namespace plato::geometry {

/// The vertex cache's cost: vertices transformed per triangle (0.5 at best, 3 at worst;
/// about 0.6-0.7 is good for most meshes), for a 16-entry FIFO cache.
[[nodiscard]] f32 average_cache_miss_ratio(const MeshData& mesh);

struct OptimizeStats {
    usize vertices_before = 0;
    usize vertices_after = 0; ///< fewer when identical vertices were welded
    f32 acmr_before = 0.0F;   ///< average_cache_miss_ratio()
    f32 acmr_after = 0.0F;
};

/// Weld, then order for the vertex cache, overdraw and vertex fetch. Lossless.
OptimizeStats optimize(MeshData& mesh);

struct SimplifyStats {
    usize triangles_before = 0;
    usize triangles_after = 0;
    f32 error = 0.0F; ///< the largest deviation, relative to the mesh's size
};

/// Keep about `ratio` (0-1] of the triangles, never moving the surface by more than
/// `max_error` of the mesh's size; open borders stay where they are. A no-op for a ratio
/// of 1. Welds first; run optimize() afterwards.
SimplifyStats simplify(MeshData& mesh, f32 ratio, f32 max_error);

} // namespace plato::geometry
