// Star clusters to start from: Plummer spheres (ADR 0033).
//
// Ten thousand stars are too many to write in a world file. plato.InitialCluster says what
// they are instead, and they are made when the world is loaded: the same ones each time,
// from their seed.
//
//   { "name": "west", "components": {
//       "plato.Transform": { "position": [-100, 0, 0], "scale": [0.5, 0.5, 0.5] },
//       "plato.GravityAffected": { "velocity": [0.2, 0, 0] },
//       "plato.InitialCluster": { "bodies": 5000, "gm": 60, "scale_radius": 20 },
//       "sandbox.Model": { ... } } }
//
// The entity is the pattern: each star is a copy of it, with its own share of the gm and
// its own place and velocity about the entity's.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/world.hpp>
#include <plato/sim/orbit.hpp>

#include <vector>

namespace plato::reflect {
class TypeRegistry;
}
namespace plato::ecs {
class ComponentTypes;
}

namespace plato::sim {

/// plato.InitialCluster: a Plummer sphere of stars like this entity, which becomes the
/// first of them; the others are its new siblings. Applied once, when a world is loaded
/// (apply_initial_clusters), and then removed.
struct InitialCluster {
    u32 bodies = 1000;      ///< at most max_cluster_bodies
    f64 gm = 0.0;           ///< of all of them together, m^3/s^2
    f64 scale_radius = 1.0; ///< Plummer's a, m: a third of the mass is within it
    f64 cutoff = 5.0;       ///< no star is farther out than this many scale radii
    u32 seed = 1;

    [[nodiscard]] Result<> validate() const;
    bool operator==(const InitialCluster&) const = default;
};
inline constexpr u32 max_cluster_bodies = 200'000;

/// A Plummer sphere in balance under its own gravity, its centre of mass at rest at the
/// origin: positions and velocities drawn from its distribution (Aarseth, Henon & Wielen
/// 1974). Every body has the same share of the gm.
[[nodiscard]] std::vector<StateVector> plummer_sphere(const InitialCluster& cluster);

/// Makes the stars of every plato.InitialCluster, and removes the component. `components`:
/// what a star copies from the entity (all but plato.Key, which names one entity). Fails,
/// making none, if one has no plato.Transform or plato.GravityAffected, or has children.
[[nodiscard]] Result<> apply_initial_clusters(ecs::World& world,
                                              const ecs::ComponentTypes& components);

[[nodiscard]] Result<> register_cluster_types(reflect::TypeRegistry& types);

} // namespace plato::sim
