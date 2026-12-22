// "Docking" (ADR 0031).
#pragma once

#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>

namespace plato::physics::detail {

/// At the end of a tick: parts docked ports asked to undock (or whose joint went), and
/// docks free ports that meet, with a fixed joint.
void dock(ecs::World& world, const ecs::SystemContext& context);

} // namespace plato::physics::detail
