// The checks of the definitions of nebulae and plumes.
#include <plato/render/nebula.hpp>
#include <plato/render/plume.hpp>

namespace plato::render {

namespace {

bool within(f32 value, f32 least, f32 most) noexcept {
    return value >= least && value <= most;
}
bool within(const vec3& value, f32 least, f32 most) noexcept {
    return within(value.x, least, most) && within(value.y, least, most) &&
           within(value.z, least, most);
}

} // namespace

Result<> NebulaDef::validate() const {
    if (!within(feature, 0.05F, 4.0F)) {
        return fail(ErrorCode::InvalidData, "feature must be 0.05-4 radii, not {}", feature);
    }
    if (!within(raggedness, 0.0F, 1.0F) || !within(hollow, 0.0F, 1.0F)) {
        return fail(ErrorCode::InvalidData, "raggedness and hollow must be 0-1");
    }
    if (!within(thickness, 0.0F, 100.0F) || !within(glow, 0.0F, 1000.0F)) {
        return fail(ErrorCode::InvalidData, "thickness must be 0-100 and glow 0-1000");
    }
    if (!within(dust_color, 0.0F, 1.0F) || !within(gas_color, 0.0F, 1.0F) ||
        !within(hot_color, 0.0F, 1.0F)) {
        return fail(ErrorCode::InvalidData, "colours must be 0-1 on every channel");
    }
    if (stars.size() > max_stars) {
        return fail(ErrorCode::InvalidData, "a nebula has at most {} stars, not {}", max_stars,
                    stars.size());
    }
    for (const NebulaStar& star : stars) {
        if (!within(star.position, -1.0F, 1.0F) || !within(star.color, 0.0F, 1.0F) ||
            !within(star.brightness, 0.0F, 1000.0F)) {
            return fail(ErrorCode::InvalidData, "a nebula's star must be within a radius of its "
                                                "middle, its colour 0-1 and brightness 0-1000");
        }
    }
    return {};
}

Result<> PlumeDef::validate() const {
    if (!within(nozzle, 1e-3F, 100.0F) || !within(length, 0.01F, 1e4F) ||
        !within(spread, 0.0F, 3.0F)) {
        return fail(ErrorCode::InvalidData,
                    "nozzle must be 0.001-100 m, length 0.01-10000 m, spread 0-3");
    }
    if (!within(core_color, 0.0F, 1.0F) || !within(edge_color, 0.0F, 1.0F)) {
        return fail(ErrorCode::InvalidData, "colours must be 0-1 on every channel");
    }
    if (!within(brightness, 0.0F, 1000.0F) || !within(knots, 0.0F, 1.0F) ||
        !within(flicker, 0.0F, 1.0F)) {
        return fail(ErrorCode::InvalidData, "brightness must be 0-1000, knots and flicker 0-1");
    }
    return {};
}

} // namespace plato::render
