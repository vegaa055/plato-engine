// Coming down on a planet (ADR 0039): putting things on its ground by latitude and
// longitude, and an autopilot that lands a craft there.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>

namespace plato::reflect {
class TypeRegistry;
}

namespace sandbox {

using namespace plato;

/// sandbox.OnGround: where an entity starts on its parent's ground (a plato.GroundCollider):
/// only the terrain knows how high that is. Loading a scene places the entity, upright, and
/// takes this away; a saved world has the plain plato.Transform.
struct OnGround {
    f64 latitude = 0.0;  ///< degrees, north up
    f64 longitude = 0.0; ///< degrees, east up; 0 is the planet's +z
    f64 altitude = 0.0;  ///< m from the ground to the entity's origin
    f64 heading = 0.0;   ///< degrees from north, clockwise: where its -z points
    dvec3 velocity{0.0}; ///< m/s, of a plato.RigidBody: to its right, up, and backwards

    [[nodiscard]] Result<> validate() const;
};

/// sandbox.AutoLand (saved): flies a craft with a flight assist down to the ground under it,
/// upright, and shuts it down there. The keys take over when they fly it (Tab).
struct AutoLand {
    f64 stands = 1.0;       ///< m from the ground to its origin once it has landed
    f64 touchdown = 0.8;    ///< m/s: how fast it comes down at the end
    f64 fastest = 40.0;     ///< m/s: and at most
    f64 deceleration = 0.8; ///< m/s^2: how hard it brakes from one to the other
    bool landed = false;

    /// All but `landed` positive.
    [[nodiscard]] Result<> validate() const;
};

Result<> register_landing_types(reflect::TypeRegistry& types);
Result<> add_landing_components(ecs::ComponentTypes& components);
/// Puts every sandbox.OnGround where it says. For loading a scene, before its first tick.
Result<> place_on_ground(ecs::World& world);
/// "Autopilots" (Sim). Add it before the physics systems, which act on the controls it sets.
void add_landing_systems(ecs::Schedule& schedule);

} // namespace sandbox
