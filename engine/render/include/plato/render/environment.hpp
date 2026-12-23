// The environment: the light a scene is lit by, the sky behind it, and the film it is seen on.
//
// Lighting is a distant sun (with shadows), a fill from the opposite side, and ambient
// light. Sky is everything at infinity: the deep-space colour, a nebula band, the stars
// (point sprites, generated from a seed or from a catalogue), and the sun's disc, drawn where the
// sun light comes from. Film turns the light that arrives into a picture: exposure, bloom
// and a tone curve. All three travel in every FrameView; an EnvironmentDef
// (plato.Environment, registered by render::register_types) is them together as a definition
// file, so a scene's look is data:
//
//   assets/sandbox/environment.env.json
//   {
//     "$type": "plato.Environment@1",
//     "$id": "sandbox.environment",
//     "lighting": { "sun_direction": [0.45, 0.75, 0.5], "shadows": { "distance": 150 } },
//     "sky": { "star_count": 12000, "nebula_strength": 0.5 },
//     "film": { "exposure": { "automatic": true }, "tone": "neutral" }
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
#include <string_view>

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
    vec3 ambient{0.06F};    ///< from everywhere alike, besides the sky's own light
    /// How much of the sky's light (its colour, nebula and milky way) falls on things and is
    /// reflected in them: 1 is as much as is seen there.
    f32 sky_light = 1.0F;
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
    /// How bright the disc is, in white surfaces in its light. The real one is 46,000: more
    /// than a picture's range, and all of it would be bloom.
    f32 sun_brightness = 60.0F;
};

/// How much light the picture is taken with. A stop is a factor of two; at 0 a white surface
/// facing a sun of colour 1 is just white.
struct Exposure {
    f32 stops = 0.0F; ///< brighter (above 0) or darker; on top of the automatic one
    /// Follow the picture: what is lit in it is brought to a middle brightness. Empty space
    /// does not count, however much of the picture it is.
    bool automatic = false;
    f32 min_stops = -4.0F; ///< the automatic one stays between these
    f32 max_stops = 2.0F;  ///< more would make day of a night
    f32 seconds = 0.6F;    ///< how long it takes to come most of the way (0: at once)
};

/// Light that spreads in the lens around what is very bright.
struct Bloom {
    f32 strength = 0.04F; ///< the share of the light that spreads (0: none; 1: all of it)
    f32 spread = 0.55F;   ///< how far: 0 a few pixels to 1 across the picture
};

/// From light to picture.
struct Film {
    Exposure exposure{};
    /// neutral: colours as they are, only what is brighter than 0.76 eased towards white.
    /// aces, agx: a film's contrast, over the whole range. none: cut off at white.
    std::string tone = "neutral";
    Bloom bloom{};
};

enum class ToneCurve : u8 { None, Neutral, Aces, Agx };
[[nodiscard]] Result<ToneCurve> parse_tone(std::string_view name);

/// plato.Environment@1: a scene's lighting, sky and film, as a definition file.
struct EnvironmentDef {
    Lighting lighting{};
    Sky sky{};
    Film film{};

    /// Directions not zero, counts and sizes in range (see the fields).
    [[nodiscard]] Result<> validate() const;
};

} // namespace plato::render
