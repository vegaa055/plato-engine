#include <plato/core/profile.hpp>
#include <plato/geometry/meshlets.hpp>

#include <algorithm>
#include <span>

#include <meshoptimizer.h>

namespace plato::geometry {
namespace {

/// meshoptimizer's most. Flat meshes, with three vertices to a triangle, reach it first.
constexpr usize max_vertices = 256;
/// How much meshlets are chosen for facing one way, over being round (0-1).
constexpr f32 cone_weight = 0.25F;

/// A level has at most this share of the triangles of the one before, or it is not worth it.
constexpr f64 least_saving = 0.8;
/// And is off by no more than this share of the mesh's size: past that it is another shape.
constexpr f32 most_error = 0.1F;

Meshlet meshlet_of(std::span<const Vertex> vertices, std::span<const u32> triangles,
                   u32 first_index) {
    const meshopt_Bounds bounds =
        meshopt_computeClusterBounds(triangles.data(), triangles.size(),
                                     &vertices.front().position.x, vertices.size(), sizeof(Vertex));
    return {.centre = vec3(bounds.center[0], bounds.center[1], bounds.center[2]),
            .radius = bounds.radius,
            .cone_axis = vec3(bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2]),
            .cone_cutoff = bounds.cone_cutoff,
            .first_index = first_index,
            .index_count = static_cast<u32>(triangles.size())};
}

} // namespace

std::vector<Meshlet> build_meshlets(std::span<const Vertex> vertices, std::span<u32> indices,
                                    u32 first_index) {
    PLATO_PROFILE_ZONE("geometry::build_meshlets");
    if (indices.empty() || indices.size() % 3 != 0 ||
        !std::ranges::all_of(indices, [&](u32 i) { return i < vertices.size(); })) {
        return {};
    }
    if (indices.size() <= usize{3} * max_meshlet_triangles) {
        return {meshlet_of(vertices, indices, first_index)};
    }

    std::vector<meshopt_Meshlet> pieces(
        meshopt_buildMeshletsBound(indices.size(), max_vertices, max_meshlet_triangles));
    std::vector<u32> piece_vertices(indices.size());
    std::vector<u8> corners(indices.size());
    pieces.resize(
        meshopt_buildMeshlets(pieces.data(), piece_vertices.data(), corners.data(), indices.data(),
                              indices.size(), &vertices.front().position.x, vertices.size(),
                              sizeof(Vertex), max_vertices, max_meshlet_triangles, cone_weight));

    std::vector<Meshlet> meshlets;
    meshlets.reserve(pieces.size());
    usize next = 0;
    for (const meshopt_Meshlet& piece : pieces) {
        const usize first = next;
        for (const u8 corner :
             std::span(corners).subspan(piece.triangle_offset, usize{3} * piece.triangle_count)) {
            indices[next++] = piece_vertices[piece.vertex_offset + corner];
        }
        meshlets.push_back(meshlet_of(vertices, indices.subspan(first, next - first),
                                      first_index + static_cast<u32>(first)));
    }
    return meshlets;
}

std::vector<Meshlet> build_meshlets(MeshData& mesh) {
    return build_meshlets(mesh.vertices, mesh.indices, 0);
}

MeshDetail build_detail(MeshData& mesh, u32 most_levels) {
    PLATO_PROFILE_ZONE("geometry::build_detail");
    MeshDetail detail{.meshlets = build_meshlets(mesh), .levels = {}};
    if (detail.meshlets.empty()) {
        return detail;
    }
    const std::vector<u32> full = mesh.indices;
    detail.levels.push_back({.first_index = 0,
                             .index_count = static_cast<u32>(full.size()),
                             .first_meshlet = 0,
                             .meshlet_count = static_cast<u32>(detail.meshlets.size()),
                             .error = 0.0F});
    const f32* positions = &mesh.vertices.front().position.x;
    const f32 size = meshopt_simplifyScale(positions, mesh.vertices.size(), sizeof(Vertex));
    // Which vertices go first is a matter of normals and colours too; how far the surface moves is
    // of positions alone.
    constexpr f32 weights[]{0.5F, 0.5F, 0.5F, 0.25F, 0.25F, 0.25F};
    std::vector<u32> coarser(full.size());
    while (detail.levels.size() < most_levels &&
           detail.levels.back().index_count > 3 * max_meshlet_triangles) {
        const MeshLevel& finer = detail.levels.back();
        const usize wanted = finer.index_count / 6 * 3;
        f32 error = 0.0F;
        coarser.resize(full.size());
        const usize count = meshopt_simplifyWithAttributes(
            coarser.data(), full.data(), full.size(), positions, mesh.vertices.size(),
            sizeof(Vertex), &mesh.vertices.front().normal.x, sizeof(Vertex), weights,
            std::size(weights), nullptr, wanted, most_error, meshopt_SimplifyPrune, &error);
        if (count == 0 ||
            static_cast<f64>(count) > least_saving * static_cast<f64>(finer.index_count)) {
            break;
        }
        coarser.resize(count);
        meshopt_optimizeVertexCache(coarser.data(), coarser.data(), count, mesh.vertices.size());
        const auto first_index = static_cast<u32>(mesh.indices.size());
        const std::vector<Meshlet> meshlets = build_meshlets(mesh.vertices, coarser, first_index);
        const MeshLevel level{.first_index = first_index,
                              .index_count = static_cast<u32>(count),
                              .first_meshlet = static_cast<u32>(detail.meshlets.size()),
                              .meshlet_count = static_cast<u32>(meshlets.size()),
                              // Never less than the finer one's: levels are chosen in order.
                              .error = std::max(error * size, finer.error)};
        mesh.indices.insert(mesh.indices.end(), coarser.begin(), coarser.end());
        detail.meshlets.insert(detail.meshlets.end(), meshlets.begin(), meshlets.end());
        detail.levels.push_back(level);
    }
    return detail;
}

u32 choose_level(std::span<const MeshLevel> levels, f32 allowed) noexcept {
    u32 chosen = 0;
    for (u32 l = 1; l < levels.size() && levels[l].error <= allowed; ++l) {
        chosen = l;
    }
    return chosen;
}

} // namespace plato::geometry
