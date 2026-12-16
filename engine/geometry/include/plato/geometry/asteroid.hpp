// Low-poly asteroids: an icosphere pushed in and out by seeded noise, pocked with
// craters, and stretched to its size. The same parameters give the same rock on every
// machine, so a world can name an asteroid by its seed.
//
//   const auto rock = geometry::make_asteroid(vec3(40.0F, 28.0F, 32.0F), 3,
//                                             {.seed = 7}, grey, Shading::Flat);
#pragma once

#include <plato/core/result.hpp>
#include <plato/geometry/mesh_data.hpp>

namespace plato::geometry {

/// The shape of an asteroid beyond its size. Lengths are fractions of its radius.
struct AsteroidParams {
    u32 seed = 1;
    f32 roughness = 0.2F;       ///< how far the noise pushes the surface in and out
    f32 frequency = 1.4F;       ///< noise features per radius: higher is lumpier
    u32 octaves = 4;            ///< noise detail (1-12)
    u32 craters = 10;           ///< how many (0-256)
    f32 crater_size = 0.35F;    ///< the largest crater's radius
    f32 crater_depth = 0.12F;   ///< the deepest crater's depth
    f32 color_variation = 0.2F; ///< patchiness of the colour (0: uniform)

    [[nodiscard]] Result<> validate() const;
};

/// An asteroid `size` across (an ellipsoid before the noise), from an icosphere with
/// `subdivisions` (at most max_icosphere_subdivisions). Closed, counter-clockwise from
/// outside, every vertex at a radius of at least 20% of the size.
[[nodiscard]] MeshData make_asteroid(vec3 size, u32 subdivisions, const AsteroidParams& params,
                                     vec3 color, Shading shading);

} // namespace plato::geometry
