// Octrees of voxels, drawn without triangles (ADR 0045): Renderer::create_octree uploads a
// geometry::Octree and returns a handle; an OctreeInstance places it in the world for one frame.
//
// Each pixel goes through the tree by itself, down to a single voxel or to what is no larger
// than the pixel. They are lit, shadowed and hidden like meshes, and with Rays seen by those.
#pragma once

#include <plato/core/containers/handle.hpp>
#include <plato/core/math.hpp>
#include <plato/geometry/octree.hpp>
#include <plato/render/material.hpp>

namespace plato::render {

using OctreeHandle = Handle<struct OctreeTag>;

struct OctreeInstance {
    OctreeHandle octree{};
    /// Null (or destroyed): the renderer's default. Its textures count for nothing (voxels have
    /// no texture coordinates), nor do its sidedness and blending.
    MaterialHandle material{};
    dvec3 position{0.0}; ///< of the tree's first corner
    dquat orientation{1.0, 0.0, 0.0, 0.0};
    dvec3 scale{1.0}; ///< metres a voxel, along each axis; none may be 0
    vec3 tint{1.0F};  ///< multiplies the voxels' colours
    bool cast_shadows = true;
};

} // namespace plato::render
