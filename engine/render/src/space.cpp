#include <plato/render/space.hpp>

#include <algorithm>
#include <cmath>

namespace plato::render {

namespace {

/// The part of a disc of radius 1 that is further than `u` from its middle's level.
f64 beyond(f64 u) noexcept {
    const f64 x = std::clamp(u, -1.0, 1.0);
    return (std::acos(x) - x * std::sqrt(1.0 - x * x)) / pi;
}

} // namespace

f64 sun_uncovered(f64 apart, f64 sun, f64 ball) noexcept {
    if (apart >= sun + ball) {
        return 1.0;
    }
    const f64 d = apart / sun;
    const f64 b = ball / sun;
    if (b > 20.0) {
        return 1.0 - beyond(d - b); // its edge is as good as straight
    }
    if (d <= std::abs(b - 1.0)) {
        return b >= 1.0 ? 0.0 : 1.0 - b * b; // all of the sun, or a ring of it is left
    }
    // Where two discs overlap: a segment of each.
    const f64 x = (d * d + 1.0 - b * b) / (2.0 * d);
    return std::clamp(1.0 - beyond(x) - b * b * beyond((d - x) / b), 0.0, 1.0);
}

f64 sun_uncovered(const dvec3& from, const SpaceBall& sun, const SpaceBall& ball) noexcept {
    const dvec3 to_sun = sun.position - from;
    const dvec3 to_ball = ball.position - from;
    const f64 sun_away = glm::length(to_sun);
    const f64 ball_away = glm::length(to_ball);
    if (!(sun_away > sun.radius) || !(ball_away > 0.0) || ball_away >= sun_away) {
        return 1.0;
    }
    const dvec3 way = to_sun / sun_away;
    const f64 along = glm::dot(to_ball, way);
    return sun_uncovered(std::atan2(glm::length(to_ball - way * along), along),
                         std::asin(sun.radius / sun_away),
                         std::asin(std::min(ball.radius / ball_away, 1.0)));
}

f64 sun_uncovered(const dvec3& from, const SpaceView& space) noexcept {
    if (!(space.sun.radius > 0.0)) {
        return 1.0;
    }
    f64 light = 1.0;
    for (const SpaceBall& ball : space.balls) {
        light *= sun_uncovered(from, space.sun, ball);
    }
    return light;
}

} // namespace plato::render
