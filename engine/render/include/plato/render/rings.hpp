// Planetary rings (ADR 0043): a flat sheet of countless small bodies around a planet, drawn as
// one. How much of it is there, and its colour, go by the distance from the planet.
//
//   assets/rings/saturn.rings.json
//   {
//     "$type": "plato.Rings@1",
//     "$id": "rings.saturn",
//     "bands": [
//       { "radius": 74658000, "depth": 0.05, "color": [0.35, 0.32, 0.28] },
//       { "radius": 92000000, "depth": 0.12, "color": [0.42, 0.38, 0.33] },
//       ...
//     ],
//     "ringlets": 0.4, "ringlet_width": 300000
//   }
//
// Light is scattered once by the sheet's bodies, which look like small moons: bright when
// the sun is behind the viewer, and darker, not black, on the side turned from the sun, where
// the light that gets through is seen. The planet's shadow falls on them, and theirs on it.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <vector>

namespace plato::render {

/// The rings at one distance from the middle; between two of these they go evenly from one to
/// the other. Two at the same radius make an edge.
struct RingBand {
    f64 radius = 0.0; ///< m
    f32 depth = 0.0F; ///< optical depth: straight through, exp(-depth) of the light passes
    vec3 color{0.8F}; ///< of the light a body in them meets, what it gives back
    bool operator==(const RingBand&) const = default;
};

/// plato.Rings@1.
struct RingsDef {
    std::vector<RingBand>
        bands{};             ///< inmost first; there is nothing before the first or after the last
    f32 ringlets = 0.0F;     ///< how much the depth varies in narrow ringlets, 0-1
    f64 ringlet_width = 3e5; ///< m
    u32 seed = 1;

    /// 2-256 bands at rising radii, depths 0-100, colours 0-1.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const RingsDef&) const = default;
};

/// The rings by their distance from the middle, evenly from the inner edge to the outer, for
/// the shaders: rgb the colour, a how much light comes straight through. Then the same with
/// half as many, each two's mean, and so on down to one: for rings seen small, and shadows
/// from far.
struct RingProfile {
    static constexpr u32 size = 2048;
    static constexpr u32 levels = 12;

    std::vector<vec4> texels;
    f64 inner = 0.0;
    f64 outer = 0.0;

    /// At `radius`, seen `width` m wide (0: the finest).
    [[nodiscard]] vec4 at(f64 radius, f64 width = 0.0) const noexcept;
};
/// Of a valid definition.
[[nodiscard]] RingProfile make_ring_profile(const RingsDef& def);

} // namespace plato::render
