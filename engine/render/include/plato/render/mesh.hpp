// Meshes: CPU-side geometry, and handles to its GPU copy.
//
// MeshData is plain data (vertices and 32-bit indices) that can come from anywhere:
// geometry's generators, a file loader later. Renderer::create_mesh uploads it and returns a
// MeshHandle; a MeshInstance places a mesh in the world for one frame.
#pragma once

#include <plato/core/containers/handle.hpp>
#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/geometry/mesh_data.hpp>
#include <plato/render/material.hpp>

#include <span>
#include <vector>

namespace plato::render {

/// Vertices and triangles: geometry's types (lib/geometry.slang's Vertex must match). Generators
/// are in plato/geometry/.
using Vertex = geometry::Vertex;
using MeshData = geometry::MeshData;

using MeshHandle = Handle<struct MeshTag>;

/// One mesh to draw this frame, placed in the world (double precision).
struct MeshInstance {
    MeshHandle mesh{};
    /// Null (or destroyed): the renderer's default material, white lambert.
    MaterialHandle material{};
    dvec3 position{0.0};
    dquat orientation{1.0, 0.0, 0.0, 0.0};
    dvec3 scale{1.0};
    /// Multiplies the vertex colours.
    vec3 tint{1.0F};
    /// Casts shadows from the sun (opaque materials only).
    bool cast_shadows = true;
    /// For a mesh with joints: what moves its vertices, one for each joint (geometry::sample).
    /// Without them it is as it was modelled. They must last until the frame is drawn.
    std::span<const mat4> joints{};
};

} // namespace plato::render
