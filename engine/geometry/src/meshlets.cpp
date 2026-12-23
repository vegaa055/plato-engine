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

Meshlet meshlet_of(const MeshData& mesh, u32 first_index, u32 index_count) {
    const meshopt_Bounds bounds = meshopt_computeClusterBounds(
        mesh.indices.data() + first_index, index_count, &mesh.vertices.front().position.x,
        mesh.vertices.size(), sizeof(Vertex));
    return {.centre = vec3(bounds.center[0], bounds.center[1], bounds.center[2]),
            .radius = bounds.radius,
            .cone_axis = vec3(bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2]),
            .cone_cutoff = bounds.cone_cutoff,
            .first_index = first_index,
            .index_count = index_count};
}

} // namespace

std::vector<Meshlet> build_meshlets(MeshData& mesh) {
    PLATO_PROFILE_ZONE("geometry::build_meshlets");
    const usize indices = mesh.indices.size();
    if (indices == 0 || indices % 3 != 0 ||
        !std::ranges::all_of(mesh.indices, [&](u32 i) { return i < mesh.vertices.size(); })) {
        return {};
    }
    if (indices <= usize{3} * max_meshlet_triangles) {
        return {meshlet_of(mesh, 0, static_cast<u32>(indices))};
    }

    std::vector<meshopt_Meshlet> pieces(
        meshopt_buildMeshletsBound(indices, max_vertices, max_meshlet_triangles));
    std::vector<u32> piece_vertices(indices);
    std::vector<u8> corners(indices);
    pieces.resize(meshopt_buildMeshlets(
        pieces.data(), piece_vertices.data(), corners.data(), mesh.indices.data(), indices,
        &mesh.vertices.front().position.x, mesh.vertices.size(), sizeof(Vertex), max_vertices,
        max_meshlet_triangles, cone_weight));

    std::vector<Meshlet> meshlets;
    meshlets.reserve(pieces.size());
    u32 next = 0;
    for (const meshopt_Meshlet& piece : pieces) {
        const u32 first = next;
        for (const u8 corner :
             std::span(corners).subspan(piece.triangle_offset, usize{3} * piece.triangle_count)) {
            mesh.indices[next++] = piece_vertices[piece.vertex_offset + corner];
        }
        meshlets.push_back(meshlet_of(mesh, first, next - first));
    }
    return meshlets;
}

} // namespace plato::geometry
