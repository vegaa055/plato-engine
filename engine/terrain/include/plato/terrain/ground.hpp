// The ground as something to stand on (ADR 0039): which finest patches lie near a place, and
// a patch's triangles for a physics engine. No physics here: plato::physics asks for these.
//
//   std::vector<terrain::PatchKey> keys;
//   terrain::patches_near(surface, direction, 5.0, finest_level(surface.def()), 1024, keys);
//   for (const auto& key : keys) { use(terrain::make_ground_mesh(surface, key)); }
//
// The triangles are the drawn ones at the finest level, cut the same way, but not rounded to
// the planet's grid unit: what is drawn is within a grid unit of them (8 mm on the Earth).
#pragma once

#include <plato/core/math.hpp>
#include <plato/terrain/cube_sphere.hpp>
#include <plato/terrain/surface.hpp>

#include <vector>

namespace plato {
class JobSystem;
}

namespace plato::terrain {

/// The patch of `level` that a direction from the planet's centre (unit) goes through.
[[nodiscard]] PatchKey patch_at(const dvec3& direction, u32 level) noexcept;

/// Every patch of `level` with ground within `reach` metres (along the ground) of where
/// `direction` meets it, and perhaps a few just beyond: into `out`, nearest first, about.
/// False if there are more than `most`: then the nearest `most`, about.
bool patches_near(const Surface& surface, const dvec3& direction, f64 reach, u32 level, usize most,
                  std::vector<PatchKey>& out);

/// A patch's surface (the ground, or the water over it) as triangles, counter-clockwise from
/// outside.
struct GroundMesh {
    dvec3 origin{0.0}; ///< from the planet's centre, m: what the vertices are measured from
    std::vector<vec3> vertices;
    std::vector<u32> indices; ///< three a triangle
    /// The first `own` triangles are the patch's. The rest are its rim: the neighbours' first
    /// row of squares beyond each edge, so that how the ground bends across the edge is known.
    u32 own = 0;
};
/// About 1.2 thousand surface heights: a few milliseconds, shared among `jobs`' threads if
/// there are any. The same mesh either way.
[[nodiscard]] GroundMesh make_ground_mesh(const Surface& surface, const PatchKey& key,
                                          JobSystem* jobs = nullptr);

} // namespace plato::terrain
