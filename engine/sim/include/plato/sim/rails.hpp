// Bodies on rails in a world (ADR 0023): moved by solving their orbits, not by stepping.
//
// plato.Orbit puts an entity on a fixed orbit about its parent's origin: a moon, a station.
// Where it is depends on the time alone, so it is exact after any number of years and at
// any tick length.
//
// plato.Coast is a craft that falls freely: patched conics (patched_conics.hpp) about the
// body whose sphere of influence it is in.
//
// The bodies whose pull a coasting craft feels are the celestial bodies: the entities with
// plato.GravitySource and a plato.ReferenceFrame that does not turn. A planet and its moon:
//
//   { "name": "planet",
//     "components": { "plato.Transform": {}, "plato.ReferenceFrame": { "extent": 2000 },
//                     "plato.GravitySource": { "gm": 33000, "radius": 30 } },
//     "children": [
//       { "name": "moon",
//         "components": { "plato.Transform": {}, "plato.ReferenceFrame": {},
//                         "plato.GravitySource": { "gm": 660, "radius": 8 },
//                         "plato.Orbit": { "elements": { "semi_major_axis": 300 } } } },
//       { "name": "craft",
//         "components": { "plato.Transform": { "position": [60, 0, 0] },
//                         "plato.Coast": { "velocity": [0, 0, -30] } } } ] }
//
// Being in a body's frame is being its child: when a coasting craft crosses into the
// moon's sphere it becomes a child of the moon, with its position and velocity measured
// from there, and when it leaves, the planet's again.
//
// On rails and off (ADR 0030): a body with a plato.RailSwitch as well is on its rails (its
// Orbit or Coast) while it is far from every plato.Focus, and simulated in full near one
// (as a rigid body: physics switches it, plato/physics/bodies.hpp). While it is off rails,
// "Orbits" and "Coast" leave it alone.
//
// "Orbits" (Sim) moves the orbits and their frames and rebuilds the Celestials resource;
// "Coast" then moves the craft. Both give the state at the end of the tick. A body's
// surface-fixed frame is a child of its own that turns: things on rails are not in it.
#pragma once

#include <plato/core/result.hpp>
#include <plato/ecs/world.hpp>
#include <plato/sim/orbit.hpp>
#include <plato/sim/patched_conics.hpp>

#include <string>
#include <unordered_map>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}
namespace plato::ecs {
class ComponentTypes;
class Schedule;
} // namespace plato::ecs

namespace plato::sim {

/// plato.Orbit: on rails about the parent's origin, in the parent's axes. It sets the
/// entity's Transform position, and its ReferenceFrame's velocity if it is a frame.
struct Orbit {
    OrbitalElements elements{};
    f64 epoch = 0.0; ///< s: the time of `elements.mean_anomaly`
    /// The orbit's gravitational parameter, m^3/s^2. 0: the parent's GravitySource's, and
    /// this entity's own with it. Set it for an orbit about something that is not a body,
    /// such as a barycentre.
    f64 gm = 0.0;
    /// Whether this body's ReferenceFrame extent is kept at its sphere of influence (if it
    /// pulls, its parent does and its orbit is closed). Off: the extent is what you give it.
    bool sets_extent = true;

    /// The elements valid, the epoch finite, gm finite and not negative.
    [[nodiscard]] Result<> validate() const;
};

/// plato.Coast: falls freely about its parent, a celestial body. Its position is its
/// Transform's. Write either to steer it (a burn): its path is worked out again from there.
/// It comes to rest where its path meets a body's surface.
struct Coast {
    dvec3 velocity{0.0}; ///< m/s, in its parent's axes
    /// How far ahead to keep its path worked out, s, for drawing it or asking what comes.
    f64 lookahead = 0.0;

    /// Velocity finite; lookahead finite and not negative.
    [[nodiscard]] Result<> validate() const;
};

/// plato.RailSwitch: on rails far from the action, simulated in full near it (ADR 0030).
/// Distances are from each plato.Focus, scaled by its `reach`; between the two, it stays
/// as it is, so it does not switch back and forth at the edge.
struct RailSwitch {
    f64 promote = 1000.0;   ///< m: nearer than this to a focus, it leaves its rails
    f64 demote = 1500.0;    ///< m: farther than this from every focus, it goes back on them
    bool off_rails = false; ///< which it is now: physics moves it, not its rails

    /// 0 < promote <= demote, both finite.
    [[nodiscard]] Result<> validate() const;
};

/// plato.Focus: where the action is, such as the player's craft. Its position is its
/// Transform's, in its parent, which is a frame or nothing.
struct Focus {
    f64 reach = 1.0; ///< scales every RailSwitch's distances, for this focus

    /// Positive and finite.
    [[nodiscard]] Result<> validate() const;
};

/// Whether an entity is off rails now: moved by something else (physics), not its rails.
[[nodiscard]] bool off_rails(const ecs::Registry& registry, ecs::Entity entity);

/// A coasting craft's path, from where it is now (derived, never saved). It flies along
/// this very path, so what is drawn of it is where it will go.
struct CoastRun {
    ConicPath path;      ///< bodies by their index in Celestials
    std::string error;   ///< why it does not move, if it does not
    dvec3 position{0.0}; ///< what the last tick wrote: anything else is a change
    dvec3 velocity{0.0};
    ecs::Entity parent = ecs::null_entity;
    u64 celestials = 0;  ///< Celestials::version the path was worked out with
    bool landed = false; ///< at rest, its path over
};

/// The celestial bodies of a world (a resource): "Orbits" keeps it.
struct Celestials {
    CelestialSystem system;
    std::vector<ecs::Entity> entities; ///< by index in `system`
    std::unordered_map<ecs::Entity, i32> index;
    /// Goes up when a body is added, removed or changed: paths worked out before are stale.
    u64 version = 0;

    /// An entity's index, or -1 if it is not a celestial body.
    [[nodiscard]] i32 find(ecs::Entity entity) const;
};

/// An orbit's gravitational parameter: its own `gm`, or its parent's source's and its own
/// source's. 0 if neither says.
[[nodiscard]] f64 orbit_gm(const ecs::Registry& registry, ecs::Entity entity);

/// Registers plato.OrbitalElements, plato.Orbit, plato.Coast, plato.RailSwitch and
/// plato.Focus.
[[nodiscard]] Result<> register_rail_types(reflect::TypeRegistry& types);
/// Lets world files hold plato.Orbit, plato.Coast, plato.RailSwitch and plato.Focus.
[[nodiscard]] Result<> add_rail_components(ecs::ComponentTypes& components);

/// Puts every Orbit where it is at `time` and brings Celestials up to date (adding it if
/// it is missing), as "Orbits" does.
void move_orbits(ecs::World& world, f64 time);
/// Moves every Coast to where it is at `to`, from where it is now, at `from`. Any time
/// apart: every sphere it crosses on the way is crossed. Call move_orbits(world, to) first,
/// as "Orbits" does.
void move_coasts(ecs::World& world, f64 from, f64 to);
/// For a world just loaded: puts its orbits where they are at `time`, with no streak from
/// where its file had them.
void place_on_rails(ecs::World& world, f64 time);
/// Sim "Orbits" and "Coast". Add them after add_frame_systems(), and before
/// add_gravity_systems().
void add_rail_systems(ecs::Schedule& schedule);

} // namespace plato::sim
