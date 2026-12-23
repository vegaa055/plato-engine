// What is in space around the things a frame draws, and falls on or lies before them
// (ADR 0043): where the sun is, what can cover it (eclipses), the air around planets, rings
// and their shadows, nebulae, and engines' exhaust. Everything lit asks of all of it how much
// sunlight reaches it.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/render/atmosphere.hpp>
#include <plato/render/nebula.hpp>
#include <plato/render/plume.hpp>
#include <plato/render/rings.hpp>

#include <span>

namespace plato::render {

/// A ball: the sun, or what can come before it. Positions here are where the camera's is
/// given.
struct SpaceBall {
    dvec3 position{0.0};
    f64 radius = 0.0; ///< m; 0: none
};

struct AtmosphereView {
    const AtmosphereDef* def = nullptr; ///< valid; must last until draw() returns
    dvec3 position{0.0};                ///< of the planet's middle
    f64 radius = 0.0;                   ///< of the ground, m
    /// The ground is a ball just so large: the air ends there, where a mesh's flat triangles lie
    /// deeper too. Not for ground with heights.
    bool smooth = false;
};

struct RingsView {
    const RingsDef* def = nullptr;
    dvec3 position{0.0};
    dvec3 axis{0.0, 1.0, 0.0}; ///< what they lie around, unit
};

struct NebulaView {
    const NebulaDef* def = nullptr;
    dvec3 position{0.0};
    dquat orientation{1.0, 0.0, 0.0, 0.0};
    f64 radius = 0.0; ///< m
};

/// Of each kind, at most these are drawn: the ones that look largest.
inline constexpr usize max_space_balls = 16;
inline constexpr usize max_atmospheres = 4;
inline constexpr usize max_rings = 4;
inline constexpr usize max_nebulae = 4;
inline constexpr usize max_plumes = 512;

/// With nothing in it, a frame is as if there were no such thing.
struct SpaceView {
    /// The sun, if it is somewhere: each point then has it where it really is from there. Its
    /// colour stays the Lighting's, however far it is. Without: far off in the Lighting's
    /// direction, as large as the Sky has its disc.
    SpaceBall sun{};
    /// What can come between something and the sun: planets and moons, not the sun itself.
    /// With an atmosphere, or not.
    std::span<const SpaceBall> balls{};
    std::span<const AtmosphereView> atmospheres{};
    std::span<const RingsView> rings{};
    std::span<const NebulaView> nebulae{};
    std::span<const PlumeView> plumes{};

    [[nodiscard]] bool empty() const noexcept {
        return balls.empty() && atmospheres.empty() && rings.empty() && nebulae.empty() &&
               plumes.empty() && sun.radius <= 0.0;
    }
};

/// How much of the sun's disc shows past a ball: 1 all of it to 0 none. `apart`: the angle
/// between the middles of the two; `sun`, `ball`: the angles their radii take up. Radians.
/// lib/space.slang has its twin.
[[nodiscard]] f64 sun_uncovered(f64 apart, f64 sun, f64 ball) noexcept;
/// The same as seen from `from`.
[[nodiscard]] f64 sun_uncovered(const dvec3& from, const SpaceBall& sun,
                                const SpaceBall& ball) noexcept;
/// And past all of the view's balls. 1 if the sun is not a ball.
[[nodiscard]] f64 sun_uncovered(const dvec3& from, const SpaceView& space) noexcept;

} // namespace plato::render
