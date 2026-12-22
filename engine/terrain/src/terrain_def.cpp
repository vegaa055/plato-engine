#include <plato/reflect/registry.hpp>
#include <plato/terrain/terrain_def.hpp>

#include <algorithm>
#include <cmath>

namespace plato::terrain {

Result<> TerrainDef::validate() const {
    if (!(radius >= 1.0 && radius <= 1e9)) {
        return fail(ErrorCode::InvalidData, "radius must be 1 m to 1e9 m, not {}", radius);
    }
    if (!(finest > 0.0)) {
        return fail(ErrorCode::InvalidData, "finest must be positive, not {}", finest);
    }
    if (layers.size() > 16) {
        return fail(ErrorCode::InvalidData, "at most 16 layers, not {}", layers.size());
    }
    f64 relief = 0.0;
    for (usize i = 0; i < layers.size(); ++i) {
        const TerrainLayer& layer = layers[i];
        if (layer.kind != "fbm" && layer.kind != "ridged" && layer.kind != "craters") {
            return fail(ErrorCode::InvalidData,
                        "layer {}: kind must be fbm, ridged or craters, not '{}'", i, layer.kind);
        }
        if (!(layer.feature > 0.0) || !std::isfinite(layer.feature) || !(layer.height >= 0.0) ||
            !std::isfinite(layer.height)) {
            return fail(ErrorCode::InvalidData,
                        "layer {}: feature must be positive and height not negative", i);
        }
        if (layer.octaves < 1 || layer.octaves > 24 || !(layer.gain > 0.0 && layer.gain <= 1.0)) {
            return fail(ErrorCode::InvalidData, "layer {}: 1-24 octaves, and a gain in (0, 1]", i);
        }
        if (!(layer.fade_to >= layer.fade_from) ||
            !(layer.density >= 0.0 && layer.density <= 1.0)) {
            return fail(ErrorCode::InvalidData,
                        "layer {}: fade_to must not be below fade_from, and density 0-1", i);
        }
        f64 share = 0.0;
        for (u32 octave = 0; octave < layer.octaves; ++octave) {
            share += std::pow(layer.gain, octave);
        }
        relief += layer.kind == "craters" ? layer.height * share : layer.height;
    }
    if (!heightmap.file.empty()) {
        if (heightmap.width < 4 || heightmap.height < 2 || heightmap.width > 65536 ||
            heightmap.height > 32768 || heightmap.width % 2 != 0) {
            return fail(ErrorCode::InvalidData,
                        "a heightmap is 4-65536 by 2-32768 numbers, its width even, not {} by {}",
                        heightmap.width, heightmap.height);
        }
        if (!(heightmap.high >= heightmap.low) || !std::isfinite(heightmap.high - heightmap.low)) {
            return fail(ErrorCode::InvalidData, "a heightmap's high must not be below its low");
        }
        relief += std::max(std::abs(heightmap.low), std::abs(heightmap.high));
    }
    if (!(relief <= 0.9 * radius)) {
        return fail(ErrorCode::InvalidData,
                    "up to {} m of relief is too much for a radius of {} m (at most 0.9 of it)",
                    relief, radius);
    }
    if (sea && (!(std::abs(sea_level) <= 0.9 * radius) || !(deep_at > 0.0))) {
        return fail(ErrorCode::InvalidData,
                    "sea_level must be within 0.9 of the radius, and deep_at positive");
    }
    if (!std::ranges::is_sorted(colors, {}, &TerrainColor::height)) {
        return fail(ErrorCode::InvalidData, "colors must be in order of height, lowest first");
    }
    if (!(color_noise >= 0.0) || !(color_feature > 0.0) || !std::isfinite(polar_height)) {
        return fail(ErrorCode::InvalidData,
                    "color_noise must not be negative, and color_feature must be positive");
    }
    if (!(steep_from >= 0.0F && steep_to > steep_from)) {
        return fail(ErrorCode::InvalidData, "steep_to must be above steep_from, both slopes");
    }
    return {};
}

Result<> register_types(reflect::TypeRegistry& types) {
    for (auto added :
         {types.add<TerrainLayer>("plato.TerrainLayer"),
          types.add<TerrainHeightmap>("plato.TerrainHeightmap"),
          types.add<TerrainColor>("plato.TerrainColor"), types.add<TerrainDef>("plato.Terrain")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

} // namespace plato::terrain
