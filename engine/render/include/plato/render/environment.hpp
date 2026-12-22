// The environment: the light a scene is lit by and the sky behind it.
//
// Lighting is a distant sun (with shadows), a fill from the opposite side, and ambient
// light. Sky is everything at infinity: the deep-space colour, a nebula band, the stars
// (point sprites, generated from a seed or from a catalogue), and the sun's disc, drawn where the
// sun light comes from. Both travel in every FrameView; an EnvironmentDef (plato.Environment,
// registered by render::register_types) is the two together as a definition file, so
// a scene's look is data:
//
//   assets/sandbox/environment.env.json
//   {
//     "$type": "plato.Environment@1",
//     "$id": "sandbox.environment",
//     "lighting": { "sun_direction": [0.45, 0.75, 0.5], "shadows": { "distance": 150 } },
//     "sky": { "star_count": 12000, "nebula_strength": 0.5 }
//   }
//
// The renderer bakes the nebula into a cube map and generates the stars only when their
// settings change, so changing the sky every frame (the background colour, say) is
// cheap, but changing the nebula or the star seed every frame is not.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <string>

namespace plato::render {

/// The sun's shadows: cascaded shadow maps fitted around the camera.
struct Shadows {
    bool enabled = true;
    f32 distance = 150.0F; ///< metres from the camera that receive shadows; they fade out
    u32 cascades = 4;      ///< 1-4; nearer cascades are sharper
    /// How the distance is split between cascades: 0 evenly, 1 logarithmically (nearer
    /// cascades much smaller).
    f32 split = 0.75F;
    /// Metres towards the sun past a cascade's own region that may still hold casters.
    f32 caster_reach = 1000.0F;
    f32 softness = 1.0F;        ///< filter radius, in shadow-map texels (0-4)
    f32 bias = 1.0F;            ///< scales the bias against self-shadowing (0-10)
    bool show_cascades = false; ///< tint each cascade's region (debugging)
};

/// Colours are linear RGB: what a white lambert surface facing the light shows.
struct Lighting {
    vec3 sun_direction{0.45F, 0.75F, 0.5F}; ///< towards the sun, world space (any length)
    vec3 sun_color{0.94F};
    vec3 fill_color{0.12F}; ///< keeps faces turned from the sun readable
    vec3 ambient{0.06F};
    Shadows shadows{};
};

/// The sky at infinity. Linear RGB.
struct Sky {
    vec3 background_color{0.004F, 0.006F, 0.02F}; ///< deep space; may change every frame
    // The nebula and the milky way, baked into a cube map when these change.
    vec3 nebula_color{0.20F, 0.08F, 0.30F};
    f32 nebula_strength = 0.5F;             ///< 0: none
    f32 nebula_scale = 2.5F;                ///< noise frequency across the sky
    f32 milky_way = 0.5F;                   ///< glow of unresolved stars along the band
    vec3 galactic_pole{0.25F, 0.9F, 0.35F}; ///< normal of the galactic band (any length)
    f32 band_width = 0.3F;                  ///< radians, either side of the band's plane
    /// The real stars: a plato.StarCatalog's name. The app loads it into the FrameView; the
    /// four settings below then say nothing. Empty: stars generated from them.
    std::string star_catalog;
    // The stars, generated when the first four change.
    u32 star_seed = 1;
    u32 star_count = 12000;     ///< up to 100 000
    f32 galactic_stars = 0.4F;  ///< share of stars crowded into the band
    f32 star_brightness = 1.0F; ///< scales every star; may change every frame
    f32 star_size = 1.0F;       ///< scales their sprites (pixels); may change every frame
    // The sun's disc, in the sun light's direction and colour.
    f32 sun_diameter = 0.53F; ///< degrees across, as seen (0: no disc)
    f32 sun_glow = 1.0F;      ///< the halo around it (0: none)
};

/// plato.Environment@1: a scene's lighting and sky, as a definition file.
struct EnvironmentDef {
    Lighting lighting{};
    Sky sky{};

    /// Directions not zero, counts and sizes in range (see the fields).
    [[nodiscard]] Result<> validate() const;
};

} // namespace plato::render
