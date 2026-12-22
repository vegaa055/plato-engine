// Joints' and docking ports' checks, and "Docking" (ADR 0031). Jolt's joints are in
// physics_world.cpp.
#include <plato/core/log.hpp>
#include <plato/ecs/events.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/key.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/physics/joints.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <string>
#include <vector>

#include "joints_detail.hpp"

namespace plato::physics {

namespace {

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool not_negative(f64 value) {
    return value >= 0.0 && std::isfinite(value);
}

bool positive(f64 value) {
    return value > 0.0 && std::isfinite(value);
}

} // namespace

Result<> Joint::validate() const {
    if (kind != "fixed" && kind != "hinge" && kind != "point" && kind != "distance") {
        return fail(ErrorCode::InvalidData, "unknown kind '{}': fixed, hinge, point or distance",
                    kind);
    }
    if (a.empty()) {
        return fail(ErrorCode::InvalidData, "a must name a body's plato.Key");
    }
    if (a == b) {
        return fail(ErrorCode::InvalidData, "a and b are the same body, '{}'", a);
    }
    if (!finite(anchor_a) || !finite(anchor_b) || !finite(axis) || !finite(b_position) ||
        !std::isfinite(b_rotation.w) || !std::isfinite(b_rotation.x) ||
        !std::isfinite(b_rotation.y) || !std::isfinite(b_rotation.z)) {
        return fail(ErrorCode::InvalidData, "its anchors, axis and pose must be finite");
    }
    if (glm::length(axis) <= 1e-9) {
        return fail(ErrorCode::InvalidData, "its axis must not be 0");
    }
    if (placed && std::abs(glm::length(b_rotation) - 1.0) > 1e-6) {
        return fail(ErrorCode::InvalidData, "b_rotation must be a unit quaternion");
    }
    constexpr f64 half_turn = std::numbers::pi;
    if (!(min_angle >= -half_turn && min_angle <= max_angle && max_angle <= half_turn)) {
        return fail(ErrorCode::InvalidData,
                    "the angles must be -pi <= min_angle <= max_angle <= pi, not {} and {}",
                    min_angle, max_angle);
    }
    if (!not_negative(min_length) || !not_negative(max_length) ||
        (max_length > 0.0 && max_length < min_length)) {
        return fail(ErrorCode::InvalidData,
                    "the lengths must be 0 or more and max_length (if set) no less than "
                    "min_length, not {} and {}",
                    min_length, max_length);
    }
    if (!not_negative(stiffness) || !not_negative(damping) || !not_negative(break_force) ||
        !not_negative(break_torque)) {
        return fail(ErrorCode::InvalidData,
                    "stiffness, damping, break_force and break_torque must be 0 or more");
    }
    return {};
}

Result<> DockingPort::validate() const {
    if (!finite(position) || !finite(direction) || glm::length(direction) <= 1e-9) {
        return fail(ErrorCode::InvalidData,
                    "position and direction must be finite, and the direction not 0");
    }
    if (!positive(range) || !positive(speed) || !(angle > 0.0 && angle < std::numbers::pi)) {
        return fail(ErrorCode::InvalidData,
                    "range and speed must be above 0, and angle between 0 and pi (not {}, {} "
                    "and {})",
                    range, speed, angle);
    }
    if (!not_negative(push) || !not_negative(strength)) {
        return fail(ErrorCode::InvalidData, "push and strength must be 0 or more");
    }
    return {};
}

namespace detail {

namespace {

std::string name_of(const ecs::Registry& registry, ecs::Entity entity) {
    if (const auto* name = registry.try_get<ecs::Name>(entity)) {
        return name->value;
    }
    return std::format("entity {}", entt::to_integral(entity));
}

/// A port as it is this tick.
struct Placed {
    ecs::Entity body = ecs::null_entity;
    ecs::Entity frame = ecs::null_entity;
    dvec3 point{0.0};    ///< in the frame
    dvec3 facing{0.0};   ///< outward, unit, in the frame's axes
    dvec3 velocity{0.0}; ///< of the port's point
};

/// The body's key, given one if it has none (unique: its entity).
std::string key_of(ecs::Registry& registry, ecs::Entity entity) {
    if (const auto* key = registry.try_get<ecs::Key>(entity)) {
        return key->value;
    }
    std::string key = std::format("docking.{}", entt::to_integral(entity));
    while (ecs::find_key(registry, key).entity != ecs::null_entity) {
        key += "'";
    }
    registry.emplace<ecs::Key>(entity, key);
    return key;
}

/// Parts two docked bodies: their joint goes, and each is pushed back along the first's
/// port, sharing `push` by their masses.
void part(ecs::World& world, const PhysicsWorld* physics, ecs::Entity a, ecs::Entity b,
          ecs::Entity joint, f64 push) {
    ecs::Registry& registry = world.registry();
    if (joint != ecs::null_entity && registry.valid(joint)) {
        world.destroy(joint);
    }
    if (push > 0.0 && physics != nullptr && registry.valid(a) && registry.valid(b)) {
        const auto& port = registry.get<DockingPort>(a);
        const dvec3 out = registry.get<ecs::Transform>(a).rotation * glm::normalize(port.direction);
        const auto mass_a = physics->mass_of(a);
        const auto mass_b = physics->mass_of(b);
        const f64 ma = mass_a ? mass_a->mass : 0.0;
        const f64 mb = mass_b ? mass_b->mass : 0.0;
        if (ma + mb > 0.0) {
            // A body that does not move (mass 0) takes none of it.
            const f64 share_a = ma > 0.0 ? (mb > 0.0 ? mb / (ma + mb) : 1.0) : 0.0;
            const f64 share_b = mb > 0.0 ? (ma > 0.0 ? ma / (ma + mb) : 1.0) : 0.0;
            registry.get<RigidBody>(a).velocity -= out * (push * share_a);
            registry.get<RigidBody>(b).velocity += out * (push * share_b);
        }
    }
    for (const ecs::Entity body : {a, b}) {
        if (registry.valid(body)) {
            if (auto* port = registry.try_get<DockingPort>(body)) {
                port->joint.clear();
                port->armed = false;
                port->undock = false;
            }
        }
    }
    ecs::send_event(world, Docking{.a = std::min(a, b),
                                   .b = std::max(a, b),
                                   .joint = ecs::null_entity,
                                   .docked = false});
    PLATO_LOG_INFO("Docking: '{}' and '{}' parted", name_of(registry, a), name_of(registry, b));
}

} // namespace

void dock(ecs::World& world, const ecs::SystemContext& /*context*/) {
    ecs::Registry& registry = world.registry();
    const auto* physics = world.resources().find<PhysicsWorld>();
    if (physics == nullptr) {
        return;
    }
    std::vector<ecs::Entity> bodies;
    for (const ecs::Entity entity : registry.view<DockingPort, RigidBody, ecs::Transform>()) {
        if (registry.get<DockingPort>(entity).validate()) {
            bodies.push_back(entity);
        }
    }
    std::sort(bodies.begin(), bodies.end()); // the same order every run

    // Docked ports: parted if asked, or if their joint went or broke.
    for (const ecs::Entity entity : bodies) {
        auto& port = registry.get<DockingPort>(entity);
        if (port.joint.empty()) {
            port.undock = false;
            continue;
        }
        const ecs::Entity joint = ecs::find_key(registry, port.joint).entity;
        const auto* held = joint != ecs::null_entity ? registry.try_get<Joint>(joint) : nullptr;
        ecs::Entity other = ecs::null_entity;
        if (held != nullptr) {
            const auto* mine = registry.try_get<ecs::Key>(entity);
            const std::string& theirs =
                mine != nullptr && held->a == mine->value ? held->b : held->a;
            other = theirs.empty() ? ecs::null_entity : ecs::find_key(registry, theirs).entity;
        }
        if (held == nullptr || held->broken) {
            part(world, nullptr, entity, other, joint, 0.0);
        } else if (port.undock ||
                   (other != ecs::null_entity && registry.all_of<DockingPort>(other) &&
                    registry.get<DockingPort>(other).undock)) {
            part(world, physics, entity, other, joint, std::max(port.push, 0.0));
        }
    }

    std::vector<Placed> free;
    for (const ecs::Entity entity : bodies) {
        const auto& port = registry.get<DockingPort>(entity);
        const auto mass = physics->mass_of(entity);
        if (!port.joint.empty() || !mass) {
            continue; // docked, or not simulated
        }
        const auto& transform = registry.get<ecs::Transform>(entity);
        const auto& body = registry.get<RigidBody>(entity);
        const dvec3 point = transform.position + transform.rotation * port.position;
        free.push_back({.body = entity,
                        .frame = ecs::parent_of(registry, entity),
                        .point = point,
                        .facing = transform.rotation * glm::normalize(port.direction),
                        .velocity = body.velocity + glm::cross(body.angular_velocity,
                                                               point - mass->center_of_mass)});
    }
    // A port that undocked docks again only once it is well away from every other.
    for (const Placed& one : free) {
        auto& port = registry.get<DockingPort>(one.body);
        if (port.armed) {
            continue;
        }
        const bool clear = std::ranges::none_of(free, [&](const Placed& two) {
            return two.body != one.body && two.frame == one.frame &&
                   glm::length(two.point - one.point) < 2.0 * port.range;
        });
        port.armed = clear;
    }
    for (usize i = 0; i < free.size(); ++i) {
        for (usize j = i + 1; j < free.size(); ++j) {
            const Placed& one = free[i];
            const Placed& two = free[j];
            auto& first = registry.get<DockingPort>(one.body);
            auto& second = registry.get<DockingPort>(two.body);
            if (one.frame != two.frame || !first.armed || !second.armed || !first.joint.empty() ||
                !second.joint.empty()) {
                continue;
            }
            const f64 range = std::min(first.range, second.range);
            const f64 angle = std::min(first.angle, second.angle);
            const f64 speed = std::min(first.speed, second.speed);
            if (glm::length(two.point - one.point) > range ||
                glm::dot(one.facing, two.facing) > -std::cos(angle) ||
                glm::length(two.velocity - one.velocity) > speed) {
                continue;
            }
            // Docked: a fixed joint, holding them as they are now.
            const std::string key_a = key_of(registry, one.body);
            const std::string key_b = key_of(registry, two.body);
            std::string key = std::format("dock.{}.{}", key_a, key_b);
            while (ecs::find_key(registry, key).entity != ecs::null_entity) {
                key += "'";
            }
            const f64 strengths[] = {first.strength, second.strength};
            f64 strength = 0.0;
            for (const f64 each : strengths) {
                if (each > 0.0) {
                    strength = strength > 0.0 ? std::min(strength, each) : each;
                }
            }
            const ecs::Entity joint = world.create();
            registry.emplace<ecs::Name>(joint,
                                        std::format("docking: {} + {}", name_of(registry, one.body),
                                                    name_of(registry, two.body)));
            registry.emplace<ecs::Key>(joint, key);
            Joint held;
            held.a = key_a;
            held.b = key_b;
            held.kind = "fixed";
            held.break_force = strength;
            registry.emplace<Joint>(joint, std::move(held));
            if (one.frame != ecs::null_entity) {
                if (auto moved = ecs::set_parent(world, joint, one.frame); !moved) {
                    PLATO_LOG_WARN("Docking: {}", moved.error().message);
                }
            }
            first.joint = key;
            second.joint = key;
            ecs::send_event(world, Docking{.a = one.body, .b = two.body, .joint = joint});
            PLATO_LOG_INFO("Docking: '{}' docked with '{}'", name_of(registry, one.body),
                           name_of(registry, two.body));
        }
    }
}

} // namespace detail

} // namespace plato::physics
