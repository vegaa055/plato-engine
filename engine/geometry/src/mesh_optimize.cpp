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

/// Moves each vertex to `remap` of it, of which there are `count`; indices follow.
void apply(MeshData& mesh, const std::vector<u32>& remap, usize count) {
    std::vector<Vertex> vertices(count);
    meshopt_remapVertexBuffer(vertices.data(), mesh.vertices.data(), mesh.vertices.size(),
                              sizeof(Vertex), remap.data());
    if (!mesh.skin.empty()) {
        std::vector<SkinVertex> skin(count);
        meshopt_remapVertexBuffer(skin.data(), mesh.skin.data(), mesh.skin.size(),
                                  sizeof(SkinVertex), remap.data());
        mesh.skin = std::move(skin);
    }
    meshopt_remapIndexBuffer(mesh.indices.data(), mesh.indices.data(), mesh.indices.size(),
                             remap.data());
    mesh.vertices = std::move(vertices);
}

/// Merge vertices whose bytes are identical; indices follow.
void weld(MeshData& mesh) {
    const meshopt_Stream streams[]{{mesh.vertices.data(), sizeof(Vertex), sizeof(Vertex)},
                                   {mesh.skin.data(), sizeof(SkinVertex), sizeof(SkinVertex)}};
    std::vector<u32> remap(mesh.vertices.size());
    const usize unique =
        meshopt_generateVertexRemapMulti(remap.data(), mesh.indices.data(), mesh.indices.size(),
                                         mesh.vertices.size(), streams, mesh.skin.empty() ? 1 : 2);
    apply(mesh, remap, unique);
}

/// Vertices in the order in which the triangles use them; those that none does are dropped.
void order_for_fetch(MeshData& mesh) {
    std::vector<u32> remap(mesh.vertices.size());
    const usize used = meshopt_optimizeVertexFetchRemap(remap.data(), mesh.indices.data(),
                                                        mesh.indices.size(), mesh.vertices.size());
    apply(mesh, remap, used);
}

bool usable(const MeshData& mesh) {
    return !mesh.vertices.empty() &&
           (mesh.skin.empty() || mesh.skin.size() == mesh.vertices.size()) &&
           mesh.indices.size() >= 3 && mesh.indices.size() % 3 == 0 &&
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
    order_for_fetch(mesh);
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
    order_for_fetch(mesh);
    stats.triangles_after = mesh.triangle_count();
    stats.error = error;
    return stats;
}

} // namespace plato::geometry
