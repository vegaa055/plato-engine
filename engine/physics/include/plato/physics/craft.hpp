// Spacecraft (ADR 0028): a rigid body with thrusters, fuel, reaction wheels and flight
// assist.
//
// A craft is an entity with a plato.RigidBody (dynamic) and a plato.Craft, which names a
// plato.CraftDef:
//
//   { "$type": "plato.CraftDef@1", "$id": "game.crafts.shuttle",
//     "dry_mass": 8000, "fuel": 2000,
//     "thrusters": [ { "def": "game.thrusters.main", "position": [0, 0, 3],
//                      "direction": [0, 0, -1] }, ... ],
//     "wheels": { "torque": [2000, 2000, 1000], "momentum": 20000 },
//     "assist": "game.assist.shuttle" }
//
// Each thruster pushes the craft along its `direction` from where it is mounted, both in
// the craft's axes (x right, y up, forward -z), at up to its plato.ThrusterDef's thrust,
// burning fuel at thrust / (isp g0). The fuel's mass is part of the craft's: a burn makes
// it lighter as Tsiolkovsky says, and its inertia falls in proportion (the fuel is taken
// to be spread as the hull is). The body's definition gives only how the mass is spread.
//
// plato.CraftControls says what the pilot wants, in the craft's axes, -1 to 1 per axis:
// `translate` and `rotate`. Without assist, they ask for that fraction of the force and
// torque the craft can give that way. With assist (a plato.FlightAssistDef), they ask
// for a rate of turn (rotation assist) and a velocity relative to the craft's frame
// (translation assist), each held by a PID controller whose gains are data; centred,
// they hold still. Translation assist also cancels gravity.
//
// Every physics step, the wanted torque goes to the reaction wheels first (no fuel, until
// they hold all the momentum they can), and the rest, with the wanted force, to the
// thrusters: each gets a throttle from 0 to 1, so that together they come as close as
// they can. Thrusters that would push against each other are not fired.
#pragma once

#include <plato/assets/asset_ref.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <string>
#include <vector>

namespace plato::physics {

/// Standard gravity, m/s^2: an engine of specific impulse `isp` s has an exhaust
/// velocity of isp * g0.
inline constexpr f64 standard_gravity = 9.80665;

/// plato.ThrusterDef: a kind of thruster.
struct ThrusterDef {
    f64 thrust = 1000.0; ///< N, at full throttle
    f64 isp = 300.0;     ///< s, specific impulse
    std::string plume;   ///< what its exhaust looks like, for whoever draws it (a plato.Plume)

    [[nodiscard]] Result<> validate() const;
};

/// A thruster on a craft.
struct ThrusterMount {
    assets::AssetRef<ThrusterDef> def;
    dvec3 position{0.0};             ///< m, in the craft's axes, from its origin (scaled with it)
    dvec3 direction{0.0, 0.0, -1.0}; ///< which way it pushes the craft, in its axes

    [[nodiscard]] Result<> validate() const;
};

/// A craft's reaction wheels: torque without fuel, until they are saturated.
struct ReactionWheels {
    dvec3 torque{0.0};  ///< N m, the most about each of the craft's axes
    f64 momentum = 0.0; ///< N m s, the most each axis's wheel can hold

    [[nodiscard]] Result<> validate() const;
};

/// A PID controller's gains. The output is an acceleration (m/s^2 or rad/s^2), so the
/// gains suit any craft, whatever its mass.
struct Pid {
    f64 kp = 0.0;                ///< 1/s: acceleration per unit of error
    f64 ki = 0.0;                ///< 1/s^2
    f64 kd = 0.0;                ///< 1: on the measurement, so a new target gives no kick
    f64 integral_limit = 1000.0; ///< the most the integral term may give

    [[nodiscard]] Result<> validate() const;
};

/// plato.FlightAssistDef: how assist flies a craft.
struct FlightAssistDef {
    dvec3 max_rate{1.0};   ///< rad/s about each axis, at full stick
    dvec3 max_speed{50.0}; ///< m/s along each axis, at full stick (translation assist)
    Pid rotation{.kp = 4.0};
    Pid translation{.kp = 1.0};

    [[nodiscard]] Result<> validate() const;
};

/// plato.CraftDef: what a craft is made of.
struct CraftDef {
    f64 dry_mass = 1000.0; ///< kg, without fuel
    f64 fuel = 0.0;        ///< kg, a full tank
    std::vector<ThrusterMount> thrusters;
    ReactionWheels wheels;
    assets::AssetRef<FlightAssistDef> assist; ///< none: controls always ask directly

    [[nodiscard]] Result<> validate() const;
};

/// plato.Craft: makes a rigid body a craft. Physics writes back the fuel and the wheels'
/// momentum; set them to refuel, or to spin the wheels down.
struct Craft {
    assets::AssetRef<CraftDef> def;
    f64 fuel = -1.0;           ///< kg aboard; negative: a full tank
    dvec3 wheel_momentum{0.0}; ///< N m s, in the craft's axes

    bool operator==(const Craft&) const = default;
};

/// plato.CraftControls: what the pilot asks for, -1 to 1 per axis of the craft.
struct CraftControls {
    dvec3 translate{0.0};
    dvec3 rotate{0.0};               ///< about x (pitch), y (yaw) and z (roll)
    bool assist_rotation = true;     ///< rotate asks for a rate of turn; centred, stop turning
    bool assist_translation = false; ///< translate asks for a velocity; centred, stop

    bool operator==(const CraftControls&) const = default;
};

/// What a craft did in its latest step.
struct CraftStatus {
    f64 mass = 0.0;    ///< kg
    f64 fuel = 0.0;    ///< kg
    f64 carried = 0.0; ///< kg of bodies fixed to it (joints.hpp), which it moves too
    /// m/s left: Tsiolkovsky, at its thrusters' mean exhaust velocity, with what it carries
    f64 delta_v = 0.0;
    dvec3 force{0.0};           ///< N, from the thrusters, in the craft's axes
    dvec3 torque{0.0};          ///< N m, from thrusters and wheels, about the centre of mass
    dvec3 wanted_force{0.0};    ///< N: what the controls or assist asked for
    dvec3 wanted_torque{0.0};   ///< N m
    dvec3 wheel_momentum{0.0};  ///< N m s, in the craft's axes
    std::vector<f64> throttles; ///< 0 to 1, one per thruster, in the definition's order
    std::vector<f64> thrusts;   ///< N, each thruster's thrust now
};

} // namespace plato::physics
