#include <plato/core/profile.hpp>
#include <plato/geometry/mesh_optimize.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include <meshoptimizer.h>

namespace plato::geometry {
namespace {

constexpr u32 cache_size = 16;

const f32* positions(const MeshData& mesh) {
    return &mesh.vertices.front().position.x;
}

/// Merge vertices whose bytes are identical; indices follow.
void weld(MeshData& mesh) {
    std::vector<u32> remap(mesh.vertices.size());
    const usize unique =
        meshopt_generateVertexRemap(remap.data(), mesh.indices.data(), mesh.indices.size(),
                                    mesh.vertices.data(), mesh.vertices.size(), sizeof(Vertex));
    std::vector<Vertex> vertices(unique);
    meshopt_remapVertexBuffer(vertices.data(), mesh.vertices.data(), mesh.vertices.size(),
                              sizeof(Vertex), remap.data());
    meshopt_remapIndexBuffer(mesh.indices.data(), mesh.indices.data(), mesh.indices.size(),
                             remap.data());
    mesh.vertices = std::move(vertices);
}

bool usable(const MeshData& mesh) {
    return !mesh.vertices.empty() && mesh.indices.size() >= 3 && mesh.indices.size() % 3 == 0 &&
           std::ranges::all_of(mesh.indices, [&](u32 i) { return i < mesh.vertices.size(); });
}

} // namespace

f32 average_cache_miss_ratio(const MeshData& mesh) {
    if (!usable(mesh)) {
        return 0.0F;
    }
    return meshopt_analyzeVertexCache(mesh.indices.data(), mesh.indices.size(),
                                      mesh.vertices.size(), cache_size, 0, 0)
        .acmr;
}

OptimizeStats optimize(MeshData& mesh) {
    PLATO_PROFILE_ZONE("geometry::optimize");
    OptimizeStats stats{.vertices_before = mesh.vertices.size(),
                        .vertices_after = mesh.vertices.size(),
                        .acmr_before = average_cache_miss_ratio(mesh)};
    if (!usable(mesh)) {
        stats.acmr_after = stats.acmr_before;
        return stats;
    }
    weld(mesh);
    meshopt_optimizeVertexCache(mesh.indices.data(), mesh.indices.data(), mesh.indices.size(),
                                mesh.vertices.size());
    // Up to 5% more cache misses for less overdraw: meshoptimizer's suggested balance.
    meshopt_optimizeOverdraw(mesh.indices.data(), mesh.indices.data(), mesh.indices.size(),
                             positions(mesh), mesh.vertices.size(), sizeof(Vertex), 1.05F);
    const usize used =
        meshopt_optimizeVertexFetch(mesh.vertices.data(), mesh.indices.data(), mesh.indices.size(),
                                    mesh.vertices.data(), mesh.vertices.size(), sizeof(Vertex));
    mesh.vertices.resize(used); // vertices no triangle uses are dropped
    stats.vertices_after = mesh.vertices.size();
    stats.acmr_after = average_cache_miss_ratio(mesh);
    return stats;
}

SimplifyStats simplify(MeshData& mesh, f32 ratio, f32 max_error) {
    PLATO_PROFILE_ZONE("geometry::simplify");
    SimplifyStats stats{.triangles_before = mesh.triangle_count(),
                        .triangles_after = mesh.triangle_count()};
    if (!usable(mesh) || !(ratio < 1.0F)) {
        return stats;
    }
    weld(mesh);
    const usize target = std::max<usize>(
        3, static_cast<usize>(std::lround(static_cast<f64>(mesh.triangle_count()) *
                                          static_cast<f64>(std::max(ratio, 0.0F)))) *
               3);
    std::vector<u32> indices(mesh.indices.size());
    f32 error = 0.0F;
    const usize count =
        meshopt_simplify(indices.data(), mesh.indices.data(), mesh.indices.size(), positions(mesh),
                         mesh.vertices.size(), sizeof(Vertex), target, std::max(max_error, 0.0F),
                         meshopt_SimplifyLockBorder, &error);
    indices.resize(count);
    mesh.indices = std::move(indices);
    const usize used =
        meshopt_optimizeVertexFetch(mesh.vertices.data(), mesh.indices.data(), mesh.indices.size(),
                                    mesh.vertices.data(), mesh.vertices.size(), sizeof(Vertex));
    mesh.vertices.resize(used);
    stats.triangles_after = mesh.triangle_count();
    stats.error = error;
    return stats;
}

} // namespace plato::geometry
