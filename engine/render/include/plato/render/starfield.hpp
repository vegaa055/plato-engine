// The starfield: stars at infinity, generated from a seed and drawn as point sprites.
//
// A star is a direction, an apparent magnitude and a colour. Magnitudes follow the sky's
// own statistics, roughly: each magnitude fainter holds about three times as many
// stars, from a handful brighter than 0 down to the naked eye's limit (6.5). Colours
// come from a temperature (red dwarfs and giants to blue-white stars) through a
// black body, softened towards white, as stars look to the eye. A share of the stars
// crowds into the galactic band, the plane around `galactic_pole` the nebula follows.
//
// Plain CPU data: the renderer generates it when the sky's star settings change and
// uploads it as it is (Star is the GPU's layout).
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <vector>

namespace plato::render {

struct Sky;

/// One star; 32 bytes, as the stars shader reads it.
struct Star {
    vec3 direction{0.0F, 0.0F, -1.0F}; ///< unit, world space
    f32 magnitude = 6.0F;              ///< apparent: smaller is brighter, 0 is Vega-bright
    vec3 color{1.0F};                  ///< linear RGB, brightest channel 1
    f32 temperature = 5800.0F;         ///< kelvin
};
static_assert(sizeof(Star) == 32);

struct StarFieldDesc {
    u32 seed = 1;
    u32 count = 12000;
    vec3 galactic_pole{0.0F, 1.0F, 0.0F}; ///< any length
    f32 band_width = 0.3F;                ///< radians: spread either side of the band
    f32 galactic_share = 0.4F;            ///< of the stars, in the band (0-1)
};

/// The star settings of `sky`.
[[nodiscard]] StarFieldDesc starfield_desc(const Sky& sky) noexcept;

inline constexpr f32 brightest_magnitude = -1.5F;
inline constexpr f32 faintest_magnitude = 6.5F;

/// `desc.count` stars, the same for the same desc.
[[nodiscard]] std::vector<Star> generate_starfield(const StarFieldDesc& desc);

/// A black body's colour at `kelvin` (1000-40000), linear RGB, brightest channel 1.
[[nodiscard]] vec3 blackbody_color(f32 kelvin) noexcept;

/// Light from a star of `magnitude` relative to one of magnitude 0.
[[nodiscard]] f32 star_flux(f32 magnitude) noexcept;

} // namespace plato::render
