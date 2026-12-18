#include <plato/render/environment.hpp>

#include <cmath>

namespace plato::render {
namespace {

/// `value` in [low, high] (and not NaN).
bool within(f32 value, f32 low, f32 high) noexcept {
    return value >= low && value <= high;
}

bool usable_direction(vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && glm::length(v) > 1e-6F;
}

bool usable_color(vec3 c) noexcept {
    return within(c.r, 0.0F, 1e4F) && within(c.g, 0.0F, 1e4F) && within(c.b, 0.0F, 1e4F);
}

} // namespace

Result<> EnvironmentDef::validate() const {
    const Shadows& shadows = lighting.shadows;
    if (!usable_direction(lighting.sun_direction)) {
        return fail(ErrorCode::InvalidData, "lighting.sun_direction must not be zero");
    }
    if (!usable_color(lighting.sun_color) || !usable_color(lighting.fill_color) ||
        !usable_color(lighting.ambient)) {
        return fail(ErrorCode::InvalidData, "lighting colours must be 0 or more");
    }
    if (shadows.cascades < 1 || shadows.cascades > 4) {
        return fail(ErrorCode::InvalidData, "shadows.cascades must be 1-4, not {}",
                    shadows.cascades);
    }
    if (!within(shadows.distance, 0.1F, 1e6F) || !within(shadows.caster_reach, 0.0F, 1e7F)) {
        return fail(ErrorCode::InvalidData,
                    "shadows.distance must be 0.1-1e6 m and caster_reach 0-1e7 m ({}, {})",
                    shadows.distance, shadows.caster_reach);
    }
    if (!within(shadows.split, 0.0F, 1.0F) || !within(shadows.softness, 0.0F, 4.0F) ||
        !within(shadows.bias, 0.0F, 10.0F)) {
        return fail(ErrorCode::InvalidData,
                    "shadows: split 0-1, softness 0-4 and bias 0-10 (not {}, {}, {})",
                    shadows.split, shadows.softness, shadows.bias);
    }
    if (!usable_color(sky.background_color) || !usable_color(sky.nebula_color)) {
        return fail(ErrorCode::InvalidData, "sky colours must be 0 or more");
    }
    if (!within(sky.nebula_strength, 0.0F, 10.0F) || !within(sky.nebula_scale, 0.1F, 100.0F) ||
        !within(sky.milky_way, 0.0F, 10.0F)) {
        return fail(ErrorCode::InvalidData,
                    "sky: nebula_strength 0-10, nebula_scale 0.1-100, milky_way 0-10");
    }
    if (!usable_direction(sky.galactic_pole) || !within(sky.band_width, 0.01F, 3.15F)) {
        return fail(ErrorCode::InvalidData,
                    "sky.galactic_pole must not be zero, and band_width must be 0.01-3.15");
    }
    if (sky.star_count > 100'000 || !within(sky.galactic_stars, 0.0F, 1.0F) ||
        !within(sky.star_brightness, 0.0F, 100.0F) || !within(sky.star_size, 0.1F, 10.0F)) {
        return fail(ErrorCode::InvalidData,
                    "sky: star_count up to 100000, galactic_stars 0-1, star_brightness 0-100, "
                    "star_size 0.1-10");
    }
    if (!within(sky.sun_diameter, 0.0F, 30.0F) || !within(sky.sun_glow, 0.0F, 10.0F)) {
        return fail(ErrorCode::InvalidData, "sky: sun_diameter 0-30 degrees, sun_glow 0-10");
    }
    return {};
}

} // namespace plato::render
