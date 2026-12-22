// A planet's surface as data: a definition that says how big it is and what its ground is
// made of, so it lives in an asset file, hot-reloads and is tuned in the inspector.
//
//   assets/terrain/terra.terrain.json
//   {
//     "$type": "plato.Terrain@1",
//     "$id": "terrain.terra",
//     "radius": 6371000,
//     "seed": 11,
//     "layers": [ { "kind": "fbm", "feature": 5e6, "height": 4000, "octaves": 9 },
//                 { "kind": "ridged", "feature": 4e5, "height": 5000, "octaves": 12,
//                   "fade_from": 100, "fade_to": 1500 } ],
//     "sea": true,
//     "colors": [ { "height": 0, "color": [0.5, 0.45, 0.3] },
//                 { "height": 4000, "color": [0.9, 0.9, 0.95] } ]
//   }
//
// The ground's height above `radius` is a heightmap's, if there is one, plus every layer's,
// added in order. Heights are in metres and colours linear RGB.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>

#include <string>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::terrain {

/// plato.TerrainLayer: one kind of relief.
struct TerrainLayer {
    /// "fbm": rolling ground, up and down by at most `height`.
    /// "ridged": sharp crests, 0 to `height`.
    /// "craters": bowls with raised rims, the largest `height` deep and `feature` across.
    std::string kind = "fbm";
    f64 feature = 1000.0; ///< metres: the size of the largest features
    f64 height = 100.0;   ///< metres
    u32 octaves = 8;      ///< each half the size of the one before
    f64 gain = 0.5;       ///< and this much of its height
    /// Where the ground so far is below `fade_from` the layer is absent; it is whole from
    /// `fade_to` up. Equal: everywhere.
    f64 fade_from = 0.0;
    f64 fade_to = 0.0;
    f64 density = 1.0; ///< craters: how many of the places for one have one (0-1)
};

/// plato.TerrainHeightmap: heights from a file of 16-bit little-endian numbers, row by row
/// from the north, each row eastwards from longitude -180 degrees (longitude 0 is +z, 90
/// east +x, north +y): the "RAW16" that elevation tools write. Sampled bicubically.
struct TerrainHeightmap {
    std::string file; ///< relative to the definition's folder; empty: none
    u32 width = 0;
    u32 height = 0;
    f64 low = 0.0;     ///< metres that 0 stands for
    f64 high = 1000.0; ///< metres that 65535 stands for
};

/// plato.TerrainColor: what the ground looks like at a height; between two, a mix.
struct TerrainColor {
    f64 height = 0.0;
    vec3 color{0.5F};
};

/// plato.Terrain@1.
struct TerrainDef {
    f64 radius = 6.371e6; ///< metres: where height 0 is
    u32 seed = 1;
    TerrainHeightmap heightmap{};
    std::vector<TerrainLayer> layers = {};

    bool sea = false; ///< water up to sea_level
    f64 sea_level = 0.0;
    vec3 shallow_color{0.03F, 0.16F, 0.2F};
    vec3 deep_color{0.005F, 0.02F, 0.06F};
    f64 deep_at = 500.0; ///< metres of water to reach deep_color

    std::vector<TerrainColor> colors = {}; ///< by height, lowest first; empty: grey
    f64 color_noise = 0.0;                 ///< metres the colours' heights wander by
    f64 color_feature = 1000.0;            ///< metres: over what distance
    f64 polar_height = 0.0; ///< metres added at the poles when looking up a colour (ice caps)
    vec3 steep_color{0.2F, 0.18F, 0.16F}; ///< bare rock
    f32 steep_from = 0.5F;                ///< slope (rise over run) where it starts to show
    f32 steep_to = 0.9F;                  ///< and where nothing else does

    /// Metres between vertices at the finest level, about (the level is a whole number).
    f64 finest = 0.5;

    /// Sizes positive, 1-24 octaves, at most 16 layers of known kinds, colours in order of
    /// height, and no ground below a tenth of the radius.
    [[nodiscard]] Result<> validate() const;
};

/// Registers plato.Terrain and its parts with reflect.
Result<> register_types(reflect::TypeRegistry& types);

} // namespace plato::terrain
