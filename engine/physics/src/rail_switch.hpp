// "Rail switch" (ADR 0030): hands bodies between their rails and physics.
#pragma once

#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>

namespace plato::physics::detail {

/// At the end of a tick: promotes the bodies with a plato.RailSwitch now near a
/// plato.Focus, demotes those now far from every one, and turns those still on rails by
/// their angular velocity.
void switch_rails(ecs::World& world, const ecs::SystemContext& context);

} // namespace plato::physics::detail
