// Mesh data: triangles on the CPU, as generators, loaders and voxel meshers make them
// and the renderer uploads them. Plain data, with no GPU or engine state, so code below
// the renderer (voxels, physics collision shapes) can make and read meshes too.
//
// Shading is part of the data. Smooth meshes share vertices between triangles and
// average their normals; flat meshes give every triangle its own three vertices with
// the face's normal and one colour per face: the low-poly look.
//
//   geometry::MeshData sphere = geometry::make_icosphere(1.0F, 2, colour, Shading::Smooth);
//   geometry::flatten(sphere);           // the same triangles, faceted
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <vector>

namespace plato::geometry {

/// One vertex, interleaved. render::Vertex is this; lib/geometry.slang's Vertex must match.
struct Vertex {
    vec3 position;
    vec3 normal; ///< Unit length, pointing out of the surface.
    vec3 color;  ///< Linear RGB.
    /// Where it is in the material's textures: (0, 0) their top left, (1, 1) the bottom right,
    /// and past that they repeat. Generated meshes have none: zero.
    vec2 uv{0.0F};
};
static_assert(sizeof(Vertex) == 44);

/// Which joints of a skeleton (skeleton.hpp) move a vertex, and how much each: the weights
/// add up to 255. lib/geometry.slang's SkinVertex must match.
struct SkinVertex {
    u8 joints[4] = {};
    u8 weights[4] = {255, 0, 0, 0};
};
static_assert(sizeof(SkinVertex) == 8);

/// Triangles wind counter-clockwise seen from outside (the front side).
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
    /// One for each vertex of a mesh that a skeleton moves; else empty.
    std::vector<SkinVertex> skin = {};

    [[nodiscard]] usize triangle_count() const noexcept { return indices.size() / 3; }
};

enum class Shading : u8 {
    Smooth, ///< shared vertices, averaged normals
    Flat,   ///< a vertex triple per triangle, face normals, one colour per face
};

/// Makes every triangle flat: its own three vertices, the face normal, and the average
/// of its vertices' colours. Degenerate triangles are dropped.
void flatten(MeshData& mesh);

/// Recomputes vertex normals from the triangles around each vertex, weighted by area.
/// Vertices that no triangle uses get +y.
void compute_smooth_normals(MeshData& mesh);

struct Bounds {
    vec3 min{0.0F};
    vec3 max{0.0F};
    f32 radius = 0.0F; ///< of the smallest origin-centred sphere around the vertices
};
[[nodiscard]] Bounds bounds(const MeshData& mesh);

/// The volume enclosed (by the divergence theorem): positive when the triangles wind
/// counter-clockwise from outside, as they must. For a closed mesh only.
[[nodiscard]] f64 signed_volume(const MeshData& mesh);

/// Whether the triangles form a closed surface: every edge, after welding vertices at
/// the same position, is shared by exactly two triangles, once in each direction.
[[nodiscard]] bool is_closed(const MeshData& mesh);

} // namespace plato::geometry
