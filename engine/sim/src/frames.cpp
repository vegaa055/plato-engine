#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/diagnostics.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/integrators.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/particles.hpp>
#include <plato/sim/rails.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace plato::sim {

namespace {

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

void on_frame_added(ecs::Registry& registry, ecs::Entity entity) {
    registry.emplace_or_replace<ecs::FrameOrigin>(entity);
}

void on_frame_removed(ecs::Registry& registry, ecs::Entity entity) {
    registry.remove<ecs::FrameOrigin>(entity);
}

/// The world transform `alpha` of the way between ticks (the latest if there is no
/// previous one), or, `now`, from the local transforms as they are; the identity without
/// one.
ecs::Transform shown(const ecs::Registry& registry, ecs::Entity entity, f64 alpha, bool now) {
    if (now || !registry.all_of<ecs::WorldTransform>(entity)) {
        return ecs::compute_world_transform(registry, entity);
    }
    return alpha >= 1.0 ? registry.get<ecs::WorldTransform>(entity).value
                        : ecs::interpolated_world_transform(registry, entity, alpha);
}

} // namespace

Result<> ReferenceFrame::validate() const {
    if (!finite(velocity) || !finite(angular_velocity)) {
        return fail(ErrorCode::InvalidData, "velocity and angular_velocity must be finite");
    }
    if (!(extent >= 0.0) || !std::isfinite(extent)) {
        return fail(ErrorCode::InvalidData, "extent must be 0 or more metres, not {}", extent);
    }
    return {};
}

Frames Frames::build(const ecs::Registry& registry, f64 alpha) {
    return build(registry, alpha, false);
}

Frames Frames::now(const ecs::Registry& registry) {
    return build(registry, 1.0, true);
}

Frames Frames::build(const ecs::Registry& registry, f64 alpha, bool now) {
    Frames frames;
    // Parents before children: a frame's parent frame is added before it. Frames are
    // few, so walking up from each is fine.
    std::vector<std::pair<u32, ecs::Entity>> by_depth;
    for (const ecs::Entity entity : registry.view<ReferenceFrame>()) {
        u32 depth = 0;
        for (ecs::Entity up = ecs::frame_of(registry, entity); up != ecs::null_entity;
             up = ecs::frame_of(registry, up)) {
            ++depth;
        }
        by_depth.emplace_back(depth, entity);
    }
    std::ranges::sort(by_depth, [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first
                                  : entt::to_integral(a.second) < entt::to_integral(b.second);
    });
    for (const auto& [depth, entity] : by_depth) {
        const ReferenceFrame& frame = registry.get<ReferenceFrame>(entity);
        const ecs::Entity enclosing = ecs::frame_of(registry, entity);
        const ecs::Transform at = shown(registry, entity, alpha, now);
        // velocity and angular_velocity are in the Transform's (parent's) space; the
        // tree wants the enclosing frame's axes.
        const ecs::Entity parent = ecs::parent_of(registry, entity);
        const dquat parent_rotation = parent != ecs::null_entity && parent != enclosing
                                          ? shown(registry, parent, alpha, now).rotation
                                          : dquat(1.0, 0.0, 0.0, 0.0);
        // A body that gravity moves is a frame that moves as it does.
        const auto* affected = registry.try_get<GravityAffected>(entity);
        const dvec3 velocity =
            frame.velocity + (affected != nullptr ? affected->velocity : dvec3(0.0));
        const auto* name = registry.try_get<ecs::Name>(entity);
        const FrameId id =
            frames.tree_.add(name != nullptr && !name->value.empty()
                                 ? name->value
                                 : std::format("frame {}", entt::to_integral(entity)),
                             frames.id(enclosing),
                             {.position = at.position,
                              .velocity = parent_rotation * velocity,
                              .orientation = at.rotation,
                              .angular_velocity = parent_rotation * frame.angular_velocity},
                             frame.extent);
        frames.entities_.push_back(entity);
        frames.ids_.emplace(entity, id);
    }
    return frames;
}

FrameId Frames::id(ecs::Entity frame) const {
    const auto found = ids_.find(frame);
    return found != ids_.end() ? found->second : root_frame;
}

ecs::Entity Frames::entity(FrameId frame) const {
    return frame == root_frame || !tree_.valid(frame) ? ecs::null_entity
                                                      : entities_[frame.index - 1];
}

std::string Frames::name(ecs::Entity frame) const {
    return tree_.name(id(frame));
}

ecs::Transform Frames::pose(ecs::Entity from, ecs::Entity to) const {
    const Motion m = tree_.relative(id(from), id(to));
    return {.position = m.position, .rotation = m.orientation, .scale = dvec3(1.0)};
}

ecs::Transform Frames::transform(const ecs::Transform& transform, ecs::Entity from,
                                 ecs::Entity to) const {
    const FrameId a = id(from);
    const FrameId b = id(to);
    return {.position = tree_.point(transform.position, a, b),
            .rotation = tree_.orientation(transform.rotation, a, b),
            .scale = transform.scale};
}

dvec3 Frames::point(const dvec3& position, ecs::Entity from, ecs::Entity to) const {
    return tree_.point(position, id(from), id(to));
}

dvec3 Frames::direction(const dvec3& direction, ecs::Entity from, ecs::Entity to) const {
    return tree_.direction(direction, id(from), id(to));
}

StateVector Frames::state(const StateVector& state, ecs::Entity from, ecs::Entity to) const {
    return tree_.convert(state, id(from), id(to));
}

Motion Frames::motion(const Motion& motion, ecs::Entity from, ecs::Entity to) const {
    return tree_.convert(motion, id(from), id(to));
}

Frames::Located Frames::locate(const dvec3& position, ecs::Entity in) const {
    const sim::Located at = tree_.locate(position, id(in));
    return {.frame = entity(at.frame), .position = at.position};
}

void change_frame(ecs::Registry& registry, ecs::Entity entity, const ecs::Transform& change) {
    if (auto* latest = registry.try_get<ecs::WorldTransform>(entity)) {
        latest->value = ecs::compose(change, latest->value);
    }
    if (auto* previous = registry.try_get<ecs::PreviousWorldTransform>(entity)) {
        previous->value = ecs::compose(change, previous->value);
    }
    if (registry.all_of<ecs::FrameOrigin>(entity)) {
        return; // its descendants are measured from it, which has not changed
    }
    for (const ecs::Entity child : ecs::children(registry, entity)) {
        change_frame(registry, child, change);
    }
}

Result<> move_into_frame(ecs::World& world, ecs::Entity entity, ecs::Entity frame,
                         const Frames& frames) {
    ecs::Registry& registry = world.registry();
    const ecs::Entity from = ecs::parent_of(registry, entity);
    if (from == frame) {
        return {};
    }
    ecs::Transform& transform = registry.get<ecs::Transform>(entity);
    const ecs::Transform there = frames.transform(transform, from, frame);
    if (auto moved = ecs::set_parent(world, entity, frame); !moved) {
        return moved;
    }
    registry.get<ecs::Transform>(entity) = there;
    change_frame(registry, entity, frames.pose(from, frame));
    return {};
}

Result<> register_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<ReferenceFrame>("plato.ReferenceFrame"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = register_integrator_types(types); !added) {
        return added;
    }
    if (auto added = register_particle_types(types); !added) {
        return added;
    }
    if (auto added = register_gravity_types(types); !added) {
        return added;
    }
    if (auto added = register_rail_types(types); !added) {
        return added;
    }
    return register_diagnostic_types(types);
}

Result<> add_components(ecs::ComponentTypes& components) {
    if (auto added = components.add<ReferenceFrame>(); !added) {
        return added;
    }
    if (auto added = add_rail_components(components); !added) {
        return added;
    }
    if (auto added = add_particle_components(components); !added) {
        return added;
    }
    return add_gravity_components(components);
}

void init_frames(ecs::World& world) {
    ecs::Registry& registry = world.registry();
    registry.on_construct<ReferenceFrame>().connect<&on_frame_added>();
    registry.on_destroy<ReferenceFrame>().connect<&on_frame_removed>();
    for (const ecs::Entity entity : registry.view<ReferenceFrame>()) {
        on_frame_added(registry, entity);
    }
    if (!world.resources().contains<Frames>()) {
        world.resources().emplace<Frames>();
    }
    if (!world.resources().contains<Celestials>()) {
        world.resources().emplace<Celestials>();
    }
}

void move_frames(ecs::World& world, f64 dt) {
    for (auto [entity, transform, frame] :
         world.registry().view<ecs::Transform, ReferenceFrame>().each()) {
        transform.position += frame.velocity * dt;
        // Exact for a constant rate over the step: |w| dt about w.
        const f64 rate = glm::length(frame.angular_velocity);
        if (rate > 0.0) {
            transform.rotation = glm::normalize(
                glm::angleAxis(rate * dt, frame.angular_velocity / rate) * transform.rotation);
        }
    }
}

void add_frame_systems(ecs::Schedule& schedule) {
    using ecs::Access;
    using ecs::Phase;
    schedule.add(
        Phase::Sim, "Move frames",
        [](ecs::World& world, const ecs::SystemContext& context) {
            move_frames(world, context.dt);
        },
        Access().read<ReferenceFrame>().write<ecs::Transform>());
    schedule.add(
        Phase::PostSim, "Build frames",
        [](ecs::World& world, const ecs::SystemContext&) {
            world.resources().get<Frames>() = Frames::build(world.registry());
        },
        Access()
            .read<ReferenceFrame, GravityAffected, ecs::WorldTransform, ecs::Hierarchy, ecs::Name>()
            .write_resource<Frames>());
}

} // namespace plato::sim
