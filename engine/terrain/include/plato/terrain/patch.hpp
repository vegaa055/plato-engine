// Making one patch of a planet: its vertices, and the bounds the quadtree chooses by.
#pragma once

#include <plato/core/math.hpp>
#include <plato/geometry/terrain_patch.hpp>
#include <plato/terrain/cube_sphere.hpp>
#include <plato/terrain/surface.hpp>

#include <vector>

namespace plato::terrain {

/// Where a patch is, from the planet's centre.
struct PatchBounds {
    dvec3 centre{0.0}; ///< of a sphere around its vertices
    f64 radius = 0.0;
    dvec3 direction{0.0, 0.0, 1.0}; ///< towards its middle, unit
    f64 spread = 0.0;               ///< the angle from there to its farthest vertex, radians
    f64 top = 0.0; ///< the farthest from the planet's centre it or its descendants reach
};

struct Patch {
    std::vector<geometry::TerrainVertex> vertices; ///< geometry::patch_vertices of them
    PatchBounds bounds;
};

/// The planet's grid unit, metres: the smallest power of two that puts every place on its
/// surface, and every difference between two, within a 32-bit whole number. About 8 mm for
/// the Earth, 2 mm for the Moon.
[[nodiscard]] f64 grid_unit(const Surface& surface) noexcept;

/// The length of a patch's side at a level, about, metres.
[[nodiscard]] f64 patch_size(const Surface& surface, u32 level) noexcept;
/// The level whose vertices are nearest to the definition's `finest` apart, or finer.
[[nodiscard]] u32 finest_level(const TerrainDef& def) noexcept;

/// About 1.4 thousand surface heights: a few milliseconds.
[[nodiscard]] Patch make_patch(const Surface& surface, const PatchKey& key);

} // namespace plato::terrain
