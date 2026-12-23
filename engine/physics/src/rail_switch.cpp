// On rails and off (ADR 0030).
//
// It runs at the end of the tick (PostSim), when both kinds of body stand at the same
// time: those on rails where their Orbit or Coast put them, those off rails where physics
// did. A switch copies the state across, and the next tick goes on from it:
//   - promoted: its RigidBody's velocity becomes its rails' (the Coast's, or the Orbit's at
//     this time), and physics makes its body there next tick;
//   - demoted: its Coast's velocity becomes the body's, or its Orbit's elements are worked
//     out from where it is and how it moves, with this time as their epoch.
// A body close to solid ground (ADR 0039), or about to be, is off its rails wherever the
// foci are: rails go through the ground, and a craft that has landed is to stay landed.
// Its position is its Transform's either way, and its rotation and angular velocity stay
// in its Transform and RigidBody: on rails it turns at that angular velocity.
#include "rail_switch.hpp"

#include <plato/core/log.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/orbit.hpp>
#include <plato/sim/rails.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <string>
#include <vector>

namespace plato::physics::detail {

namespace {

std::string name_of(const ecs::Registry& registry, ecs::Entity entity) {
    if (const auto* name = registry.try_get<ecs::Name>(entity)) {
        return std::format("'{}'", name->value);
    }
    return std::format("entity {}", entt::to_integral(entity));
}

/// A focus, placed in its frame.
struct Placed {
    ecs::Entity frame = ecs::null_entity;
    dvec3 position{0.0};
    f64 reach = 1.0;
};

/// How a body on its rails moves now.
dvec3 rail_velocity(const ecs::Registry& registry, ecs::Entity entity, f64 now) {
    if (const auto* coast = registry.try_get<sim::Coast>(entity)) {
        return coast->velocity;
    }
    if (const auto* orbit = registry.try_get<sim::Orbit>(entity)) {
        const f64 gm = sim::orbit_gm(registry, entity);
        if (gm > 0.0) {
            return sim::state_of(orbit->elements, gm, now - orbit->epoch).velocity;
        }
    }
    return dvec3(0.0);
}

/// What a body on its rails goes round: its orbit's gravitational parameter, or its
/// parent's. 0 if nothing pulls it.
f64 rail_gm(const ecs::Registry& registry, ecs::Entity entity) {
    if (registry.all_of<sim::Orbit>(entity)) {
        return sim::orbit_gm(registry, entity);
    }
    const ecs::Entity parent = ecs::parent_of(registry, entity);
    const auto* source =
        parent != ecs::null_entity ? registry.try_get<sim::GravitySource>(parent) : nullptr;
    return source != nullptr ? source->gm : 0.0;
}

/// Whether a body falling freely comes within `margin` metres of the ground in the next
/// `dt` seconds. By its path, not its speed: at a high time warp a tick is long, and an
/// orbit that only comes lower in it is not a landing.
bool meets_ground(const PhysicsWorld* physics, ecs::Entity frame, const sim::StateVector& state,
                  f64 gm, f64 margin, f64 dt) {
    if (physics == nullptr) {
        return false;
    }
    const auto below = physics->ground_below(frame, state.position);
    if (!below) {
        return false; // no ground in its frame
    }
    if (below->altitude < margin) {
        return true;
    }
    const sim::Conic path = gm > 0.0 ? sim::Conic(state, gm) : sim::Conic();
    constexpr int looks = 16;
    for (int look = 1; look <= looks; ++look) {
        const f64 later = dt * look / looks;
        const dvec3 there =
            gm > 0.0 ? path.at(later).position : state.position + later * state.velocity;
        if (!std::isfinite(glm::dot(there, there))) {
            return true; // a straight fall, all the way to the centre
        }
        const auto then = physics->ground_below(frame, there, margin);
        if (then && then->altitude < margin) {
            return true;
        }
    }
    return false;
}

/// m: taken off its rails under the first, and not put back on them under the second.
constexpr f64 close_to_ground = 1000.0;
constexpr f64 clear_of_ground = 1500.0;

void promote(ecs::Registry& registry, ecs::Entity entity, f64 now, RailStats& stats,
             std::string_view why) {
    auto& rails = registry.get<sim::RailSwitch>(entity);
    registry.get<RigidBody>(entity).velocity = rail_velocity(registry, entity, now);
    rails.off_rails = true;
    ++stats.promotions;
    PLATO_LOG_INFO("Rails: {} leaves its rails, {}", name_of(registry, entity), why);
}

/// Puts a body back on its rails; false (with why) if its orbit cannot be worked out.
bool demote(ecs::Registry& registry, ecs::Entity entity, f64 now, RailStats& stats,
            std::string_view why) {
    auto& rails = registry.get<sim::RailSwitch>(entity);
    const auto& body = registry.get<RigidBody>(entity);
    if (auto* coast = registry.try_get<sim::Coast>(entity)) {
        coast->velocity = body.velocity;
    } else if (auto* orbit = registry.try_get<sim::Orbit>(entity)) {
        const f64 gm = sim::orbit_gm(registry, entity);
        if (gm > 0.0) {
            const auto elements =
                sim::elements_of({.position = registry.get<ecs::Transform>(entity).position,
                                  .velocity = body.velocity},
                                 gm);
            if (!elements) {
                PLATO_LOG_WARN("Rails: {} stays off its rails: its orbit: {}",
                               name_of(registry, entity), elements.error().message);
                return false;
            }
            orbit->elements = *elements;
            orbit->epoch = now;
        }
    }
    rails.off_rails = false;
    ++stats.demotions;
    PLATO_LOG_INFO("Rails: {} goes back on its rails, {}", name_of(registry, entity), why);
    return true;
}

} // namespace

void switch_rails(ecs::World& world, const ecs::SystemContext& context) {
    ecs::Registry& registry = world.registry();
    RailStats& stats = world.resources().get<RailStats>();
    const auto* physics = world.resources().find<PhysicsWorld>();
    const f64 now = context.time + context.dt;
    std::erase_if(stats.held, [&](ecs::Entity entity) {
        return !registry.valid(entity) || !registry.all_of<sim::RailSwitch>(entity);
    });

    std::vector<Placed> foci;
    for (auto [entity, focus, transform] : registry.view<sim::Focus, ecs::Transform>().each()) {
        if (focus.validate()) {
            foci.push_back({.frame = ecs::parent_of(registry, entity),
                            .position = transform.position,
                            .reach = focus.reach});
        }
    }
    std::vector<ecs::Entity> entities;
    for (const ecs::Entity entity : registry.view<sim::RailSwitch, RigidBody, ecs::Transform>()) {
        entities.push_back(entity);
    }
    std::sort(entities.begin(), entities.end()); // the same order every run
    const sim::Frames frames = sim::Frames::now(registry);

    stats.on_rails = 0;
    stats.off_rails = 0;
    for (const ecs::Entity entity : entities) {
        const auto& rails = registry.get<sim::RailSwitch>(entity);
        if (!rails.validate() || !registry.any_of<sim::Coast, sim::Orbit>(entity)) {
            continue; // physics names what is wrong
        }
        ecs::Transform& transform = registry.get<ecs::Transform>(entity);
        const ecs::Entity frame = ecs::parent_of(registry, entity);
        // How near the nearest focus is, in units of its reach.
        f64 nearest = std::numeric_limits<f64>::infinity();
        for (const Placed& focus : foci) {
            const dvec3 there = frames.point(focus.position, focus.frame, frame);
            nearest = std::min(nearest, glm::length(there - transform.position) / focus.reach);
        }
        if (rails.off_rails) {
            const std::string refused = physics != nullptr ? physics->refusal(entity) : "";
            if (!refused.empty() && physics->waiting(entity)) {
                // Not ready yet (its voxels are being made): on its rails meanwhile, so it
                // keeps moving, and promoted again next tick.
                PLATO_LOG_DEBUG("Rails: {} waits on its rails: {}", name_of(registry, entity),
                                refused);
                registry.get<sim::RailSwitch>(entity).off_rails = false;
            } else if (!refused.empty()) {
                // Physics would not take it: back on its rails, and kept there.
                PLATO_LOG_WARN("Rails: {} cannot leave its rails: {}", name_of(registry, entity),
                               refused);
                stats.held.insert(entity);
                demote(registry, entity, now, stats, "as physics will not take it");
            } else if (nearest > rails.demote && physics != nullptr && physics->joined(entity)) {
                // Held to other bodies: off its rails until it is free (ADR 0031).
            } else if (nearest > rails.demote &&
                       meets_ground(physics, frame,
                                    {.position = transform.position,
                                     .velocity = registry.get<RigidBody>(entity).velocity},
                                    rail_gm(registry, entity), clear_of_ground, context.dt)) {
                // Landed, or about to.
            } else if (nearest > rails.demote) {
                demote(registry, entity, now, stats, "far from the action");
            }
        } else {
            // Its rails moved it this tick; it turns as it was turning.
            const dvec3 spin = registry.get<RigidBody>(entity).angular_velocity;
            const f64 rate = glm::length(spin);
            if (rate > 0.0) {
                transform.rotation = glm::normalize(glm::angleAxis(rate * context.dt, spin / rate) *
                                                    transform.rotation);
            }
            if (stats.held.contains(entity)) {
                // Physics will not take it.
            } else if (nearest < rails.promote) {
                promote(registry, entity, now, stats, "near the action");
            } else if (meets_ground(physics, frame,
                                    {.position = transform.position,
                                     .velocity = rail_velocity(registry, entity, now)},
                                    rail_gm(registry, entity), close_to_ground, context.dt)) {
                promote(registry, entity, now, stats, "close to the ground");
            }
        }
        ++(registry.get<sim::RailSwitch>(entity).off_rails ? stats.off_rails : stats.on_rails);
    }
}

} // namespace plato::physics::detail
