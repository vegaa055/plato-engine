// A world on a date, with the Sun, Moon and planets where they were (ADR 0037).
//
//   { "name": "solar system",
//     "components": { "plato.Transform": {}, "plato.ReferenceFrame": { "extent": 1e13 },
//                     "plato.Epoch": { "utc": "2026-12-22T18:00:00Z" },
//                     "plato.GravitySystem": { ... } },
//     "children": [
//       { "prefab": "body.earth",
//         "components": { "plato.Transform": {}, "plato.GravityAffected": {},
//                         "plato.InitialEphemeris": { "body": "Earth" } } }, ... ] }
//
// The date is that of the world's time 0; simulated seconds are TDB seconds from there. The
// ephemeris says where a body starts and how it moves; from then on the simulation moves
// it, as it does any other.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/world.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace plato::reflect {
class TypeRegistry;
}
namespace plato::ecs {
class ComponentTypes;
}

namespace plato::astro {

/// plato.Epoch: the date at the world's time 0. One a world, on any entity.
struct Epoch {
    std::string utc = "2000-01-01T12:00:00Z"; ///< see parse_utc()

    [[nodiscard]] Result<> validate() const;
    bool operator==(const Epoch&) const = default;
};

/// plato.InitialEphemeris: where an entity starts, taken from the ephemeris. Applied once,
/// when a world is loaded (apply_initial_ephemerides), and then removed.
///
/// It sets the entity's position, and how it moves: the velocity of its
/// plato.GravityAffected, or else of its plato.Coast; the elements of its plato.Orbit, the
/// orbit it is on at that moment; or else the velocity of its plato.ReferenceFrame.
struct InitialEphemeris {
    std::string body; ///< as astro::Ephemeris names it
    /// What is at the parent's origin; empty: the solar system's barycentre. The parent's
    /// axes must be the world's: not turned.
    std::string relative_to;
    /// Turn the entity as the body is turned at that moment, and its plato.ReferenceFrame at
    /// the rate it turns. For the ground: a child of the body, relative to that same body.
    bool spin = false;
    /// Or turn it so that its +x points from `body` at this one at that moment, its +y as near
    /// the ecliptic's north as that allows. "Sun": a child of a planet that starts with +x over
    /// the middle of the planet's day. It does not go on turning.
    std::string facing;

    [[nodiscard]] Result<> validate() const;
    bool operator==(const InitialEphemeris&) const = default;
};

/// Registers plato.Epoch and plato.InitialEphemeris.
[[nodiscard]] Result<> register_types(reflect::TypeRegistry& types);
/// Lets world files hold them (register_types first).
[[nodiscard]] Result<> add_components(ecs::ComponentTypes& components);

/// The world's date at time 0, in TDB seconds from J2000; none if it has no plato.Epoch.
/// Fails if it has two, or one that cannot be read.
[[nodiscard]] Result<std::optional<f64>> epoch_of(const ecs::World& world);
/// Places every entity with a plato.InitialEphemeris as it is at the world's time `time`, and
/// removes the component. `date` (TDB seconds from J2000), if given, is the date at `time`
/// instead of the file's, and the plato.Epoch is changed to it. `kernels` is the folder of the
/// data files. Does nothing in a world with none to place, such as a saved one. Fails, placing
/// nothing, without a plato.Epoch, for a date or body the ephemeris does not have, and for an
/// entity it could not set going.
[[nodiscard]] Result<> apply_initial_ephemerides(ecs::World& world, f64 time,
                                                 const std::filesystem::path& kernels,
                                                 std::optional<f64> date = {});

} // namespace plato::astro
