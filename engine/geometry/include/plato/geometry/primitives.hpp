// Procedural primitives, centred on the origin. Sizes are full extents (a size of 1 is
// one metre across). Every mesh is closed and winds counter-clockwise from outside.
//
//   auto ball = geometry::make_icosphere(vec3(2.0F), 3, colour, Shading::Smooth);
//   auto drum = geometry::make_cylinder(vec3(1.0F, 0.5F, 1.0F), 24, colour, Shading::Flat);
//
// A size that differs per axis gives an ellipsoid, an elliptic cylinder or a cuboid.
#pragma once

#include <plato/geometry/mesh_data.hpp>

namespace plato::geometry {

/// A box with flat faces (24 vertices, 12 triangles).
[[nodiscard]] MeshData make_box(vec3 size, vec3 color);
/// Each face its own colour: +x, -x, +y, -y, +z, -z. Handy for checking orientation.
[[nodiscard]] MeshData make_box(vec3 size, const vec3 (&face_colors)[6]);

/// Longitude and latitude lines: `segments` around (at least 3), `rings` from pole to
/// pole (at least 2). Triangles crowd at the poles; prefer the icosphere for even ones.
[[nodiscard]] MeshData make_uv_sphere(vec3 size, u32 segments, u32 rings, vec3 color,
                                      Shading shading);

/// A subdivided icosahedron: 20 * 4^subdivisions near-equal triangles (at most 7
/// subdivisions: 327 680 triangles).
[[nodiscard]] MeshData make_icosphere(vec3 size, u32 subdivisions, vec3 color, Shading shading);
inline constexpr u32 max_icosphere_subdivisions = 7;

/// Along y, with flat caps: `segments` around (at least 3). Smooth shading rounds the
/// side; the caps and the edges around them stay sharp.
[[nodiscard]] MeshData make_cylinder(vec3 size, u32 segments, vec3 color, Shading shading);

} // namespace plato::geometry
