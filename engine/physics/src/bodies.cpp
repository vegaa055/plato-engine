// Rigid body definitions: their checks and registration. The systems are in
// physics_world.cpp, the only place Jolt is seen.
#include <plato/ecs/events.hpp>
#include <plato/ecs/key.hpp>
#include <plato/ecs/world.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/physics/craft.hpp>

#include <cmath>

#include "joints_detail.hpp"
#include "rail_switch.hpp"

namespace plato::physics {

namespace {

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool positive(f64 value) {
    return value > 0.0 && std::isfinite(value);
}

bool not_negative(f64 value) {
    return value >= 0.0 && std::isfinite(value);
}

} // namespace

Result<> ColliderShape::validate() const {
    if (kind == "sphere") {
        if (!positive(radius)) {
            return fail(ErrorCode::InvalidData, "a sphere's radius must be above 0 m, not {}",
                        radius);
        }
    } else if (kind == "box") {
        if (!positive(half_extents.x) || !positive(half_extents.y) || !positive(half_extents.z)) {
            return fail(ErrorCode::InvalidData,
                        "a box's half_extents must be above 0 m, not ({}, {}, {})", half_extents.x,
                        half_extents.y, half_extents.z);
        }
    } else if (kind == "capsule" || kind == "cylinder") {
        if (!positive(radius) || !positive(half_height)) {
            return fail(ErrorCode::InvalidData,
                        "a {}'s radius and half_height must be above 0 m, not {} and {}", kind,
                        radius, half_height);
        }
    } else {
        return fail(ErrorCode::InvalidData,
                    "unknown shape kind '{}': sphere, box, capsule or cylinder", kind);
    }
    if (!finite(position)) {
        return fail(ErrorCode::InvalidData, "position must be finite");
    }
    const f64 length = glm::length(dvec4(rotation.x, rotation.y, rotation.z, rotation.w));
    if (!std::isfinite(length) || std::abs(length - 1.0) > 1e-6) {
        return fail(ErrorCode::InvalidData, "rotation must be a unit quaternion (length {})",
                    length);
    }
    if (!not_negative(density)) {
        return fail(ErrorCode::InvalidData, "density must be 0 (the body's) or more, not {}",
                    density);
    }
    return {};
}

Result<> ColliderDef::validate() const {
    if (shapes.empty()) {
        return fail(ErrorCode::InvalidData, "a collider needs at least one shape");
    }
    for (usize i = 0; i < shapes.size(); ++i) {
        if (auto valid = shapes[i].validate(); !valid) {
            return fail(valid.error().code, "shapes[{}]: {}", i, valid.error().message);
        }
    }
    return {};
}

Result<> RigidBodyDef::validate() const {
    if (motion != "dynamic" && motion != "kinematic" && motion != "static") {
        return fail(ErrorCode::InvalidData, "unknown motion '{}': dynamic, kinematic or static",
                    motion);
    }
    if (!positive(density)) {
        return fail(ErrorCode::InvalidData, "density must be above 0 kg/m^3, not {}", density);
    }
    if (!not_negative(mass)) {
        return fail(ErrorCode::InvalidData, "mass must be 0 (from the shapes) or more, not {}",
                    mass);
    }
    if (!not_negative(friction) || !not_negative(restitution) || restitution > 1.0) {
        return fail(ErrorCode::InvalidData,
                    "friction must be 0 or more and restitution 0 to 1, not {} and {}", friction,
                    restitution);
    }
    if (!not_negative(linear_damping) || !not_negative(angular_damping)) {
        return fail(ErrorCode::InvalidData, "damping must be 0 or more, not {} and {}",
                    linear_damping, angular_damping);
    }
    if (!positive(max_speed) || !positive(max_spin)) {
        return fail(ErrorCode::InvalidData, "max_speed and max_spin must be above 0, not {} and {}",
                    max_speed, max_spin);
    }
    if (quality != "discrete" && quality != "continuous") {
        return fail(ErrorCode::InvalidData, "unknown quality '{}': discrete or continuous",
                    quality);
    }
    return {};
}

Result<> GroundCollider::validate() const {
    if (!not_negative(friction) || !not_negative(restitution) || restitution > 1.0) {
        return fail(ErrorCode::InvalidData,
                    "friction must be 0 or more and restitution 0 to 1, not {} and {}", friction,
                    restitution);
    }
    return {};
}

Result<> register_types(reflect::TypeRegistry& types) {
    for (auto added :
         {types.add<ColliderDef>("plato.ColliderDef"),
          types.add<RigidBodyDef>("plato.RigidBodyDef"), types.add<RigidBody>("plato.RigidBody"),
          types.add<ThrusterDef>("plato.ThrusterDef"),
          types.add<FlightAssistDef>("plato.FlightAssistDef"),
          types.add<CraftDef>("plato.CraftDef"), types.add<Craft>("plato.Craft"),
          types.add<CraftControls>("plato.CraftControls"), types.add<Joint>("plato.Joint"),
          types.add<DockingPort>("plato.DockingPort"),
          types.add<GroundCollider>("plato.GroundCollider")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> add_components(ecs::ComponentTypes& components) {
    for (auto added :
         {components.add<RigidBody>(), components.add<Craft>(), components.add<CraftControls>(),
          components.add<Joint>(), components.add<DockingPort>(), components.add<GroundCollider>(),
          components.add<ecs::Key>()}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

void init_physics(ecs::World& world, const PhysicsDesc& desc) {
    world.resources().emplace<PhysicsWorld>(desc);
    ecs::add_events<Impact>(world, ecs::EventCadence::Tick);
    ecs::add_events<JointBroken>(world, ecs::EventCadence::Tick);
    ecs::add_events<Docking>(world, ecs::EventCadence::Tick);
    world.resources().emplace<RailStats>();
}

void add_physics_systems(ecs::Schedule& schedule) {
    // Declares nothing, so it runs alone, on the stepping thread: it loads definitions,
    // makes and removes bodies, and gives Jolt every thread.
    schedule.add(ecs::Phase::Sim, "Rigid bodies",
                 [](ecs::World& world, const ecs::SystemContext& context) {
                     if (auto* physics = world.resources().find<PhysicsWorld>()) {
                         physics->step(world, context.dt, context.normal_dt, context.jobs);
                         for (const Impact& impact : physics->impacts()) {
                             ecs::send_event(world, impact);
                         }
                         for (const JointBroken& broke : physics->broken_joints()) {
                             ecs::send_event(world, broke);
                         }
                     }
                 });
    // Alone: it makes and removes joint entities.
    schedule.add(ecs::Phase::PostSim, "Docking", detail::dock);
    // Alone too: it adds and removes bodies' rails state, and reads physics.
    schedule.add(ecs::Phase::PostSim, "Rail switch", detail::switch_rails);
}

sim::WarpLimit physics_warp_limit(const ecs::World& world, f64 normal_dt) {
    const auto* physics = world.resources().find<PhysicsWorld>();
    return physics != nullptr ? physics->warp_limit(normal_dt) : sim::WarpLimit{};
}

} // namespace plato::physics
