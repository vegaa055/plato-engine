// Meshes: CPU-side geometry, and handles to its GPU copy.
//
// MeshData is plain data (vertices and 32-bit indices) that can come from anywhere: a
// generator here, a file loader later. Renderer::create_mesh uploads it and returns a
// MeshHandle; a MeshInstance places a mesh in the world for one frame.
#pragma once

#include <plato/core/containers/handle.hpp>
#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <vector>

namespace plato::render {

/// One vertex, interleaved. Must match VertexInput in mesh.slang (the pipeline checks).
struct Vertex {
    vec3 position;
    vec3 normal; ///< Unit length, pointing out of the surface.
    vec3 color;  ///< Linear RGB.
};
static_assert(sizeof(Vertex) == 36);

/// Triangles wind counter-clockwise seen from outside (the front side).
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
};

/// A box centred on the origin, with flat faces (24 vertices, 36 indices).
[[nodiscard]] MeshData make_box(vec3 half_extents, vec3 color);

/// Each face its own colour: +x, -x, +y, -y, +z, -z. Handy for checking orientation.
[[nodiscard]] MeshData make_box(vec3 half_extents, const vec3 (&face_colors)[6]);

using MeshHandle = Handle<struct MeshTag>;

/// One mesh to draw this frame, placed in the world (double precision).
struct MeshInstance {
    MeshHandle mesh{};
    dvec3 position{0.0};
    dquat orientation{1.0, 0.0, 0.0, 0.0};
    dvec3 scale{1.0};
    /// Multiplies the vertex colours.
    vec3 tint{1.0F};
};

} // namespace plato::render
