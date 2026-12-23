// Engine plumes (ADR 0043): the glowing exhaust of a rocket engine. In a vacuum it spreads
// wide and thins out fast; in air it is held together, and shows a row of bright knots where
// the pressure swings to and fro.
//
//   { "$type": "plato.Plume@1", "$id": "sandbox.plumes.main",
//     "nozzle": 0.3, "length": 14, "core_color": [1, 0.85, 0.6], "edge_color": [1, 0.4, 0.12] }
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

namespace plato::render {

/// plato.Plume@1: at full throttle.
struct PlumeDef {
    f32 nozzle = 0.25F; ///< radius of the nozzle's mouth, m
    f32 length = 10.0F; ///< to where nothing is seen of it, m
    f32 spread = 0.35F; ///< in a vacuum, how much its radius grows with each metre, m
    vec3 core_color{1.0F, 0.85F, 0.65F};
    vec3 edge_color{1.0F, 0.42F, 0.14F};
    f32 brightness = 3.0F; ///< at the mouth, looking across it, in white surfaces in the sun
    f32 knots = 0.6F;      ///< how much the knots stand out, in air at the ground's pressure, 0-1
    f32 flicker = 0.15F;   ///< how unsteady it is, 0-1

    [[nodiscard]] Result<> validate() const;
    bool operator==(const PlumeDef&) const = default;
};

/// A plume in a frame.
struct PlumeView {
    PlumeDef def{};
    dvec3 position{0.0};            ///< the middle of the nozzle's mouth
    dvec3 direction{0.0, 0.0, 1.0}; ///< which way the exhaust goes, unit
    f32 throttle = 1.0F;            ///< 0-1
    f32 pressure = 0.0F;            ///< of the air around, in Earth's at sea level
    f32 phase = 0.0F;               ///< s: what its flicker goes by
};

} // namespace plato::render
