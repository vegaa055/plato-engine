#include <plato/core/log.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/rails.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace plato::sim {

namespace {

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/// Whether an entity is a celestial body: it pulls, and is a frame that does not turn.
bool is_celestial(const ecs::Registry& registry, ecs::Entity entity) {
    const auto* source = registry.try_get<GravitySource>(entity);
    const auto* frame = registry.try_get<ReferenceFrame>(entity);
    return source != nullptr && source->gm > 0.0 && frame != nullptr &&
           frame->angular_velocity == dvec3(0.0) && registry.all_of<ecs::Transform>(entity);
}

/// The pull of the entity this one is a child of; null if it has none.
const GravitySource* parent_source(const ecs::Registry& registry, ecs::Entity entity) {
    const ecs::Entity parent = ecs::parent_of(registry, entity);
    const auto* source =
        parent != ecs::null_entity ? registry.try_get<GravitySource>(parent) : nullptr;
    return source != nullptr && source->gm > 0.0 ? source : nullptr;
}

/// The world's celestial bodies, parents before children.
Celestials gather_celestials(const ecs::Registry& registry) {
    std::vector<std::pair<u32, ecs::Entity>> by_depth;
    for (const ecs::Entity entity : registry.view<GravitySource, ReferenceFrame>()) {
        if (!is_celestial(registry, entity)) {
            continue;
        }
        u32 depth = 0;
        for (ecs::Entity up = ecs::parent_of(registry, entity); up != ecs::null_entity;
             up = ecs::parent_of(registry, up)) {
            ++depth;
        }
        by_depth.emplace_back(depth, entity);
    }
    std::ranges::sort(by_depth, [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first
                                  : entt::to_integral(a.second) < entt::to_integral(b.second);
    });

    Celestials found;
    for (const auto& [depth, entity] : by_depth) {
        const GravitySource& source = registry.get<GravitySource>(entity);
        CelestialBody body{.gm = source.gm,
                           .radius = source.radius,
                           .extent = registry.get<ReferenceFrame>(entity).extent};
        // On rails about another of them, or a root of its own.
        const auto* orbit = registry.try_get<Orbit>(entity);
        const i32 parent = found.find(ecs::parent_of(registry, entity));
        if (orbit != nullptr && parent >= 0) {
            body.parent = parent;
            body.orientation = registry.get<ecs::Transform>(entity).rotation;
            body.orbit = orbit->elements;
            body.orbit_gm = orbit_gm(registry, entity);
            body.epoch = orbit->epoch;
        }
        if (auto added = found.system.add(body); added) {
            found.index.emplace(entity, *added);
            found.entities.push_back(entity);
        } // else invalid, and validate() said so when it was loaded or edited
    }
    return found;
}

/// Puts an entity and its descendants' world transforms, latest and previous, through
/// `change`: the frame they are measured in has changed under them.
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

/// Works a craft's path out from where it is, at `time`.
void start_coast(const ecs::Registry& registry, ecs::Entity entity, const Coast& coast,
                 const Celestials& celestials, f64 time, CoastRun& run) {
    run.error.clear();
    run.landed = false;
    run.path = {};
    run.parent = ecs::parent_of(registry, entity);
    run.position = registry.get<ecs::Transform>(entity).position;
    run.velocity = coast.velocity;
    run.celestials = celestials.version;
    const i32 body = celestials.find(run.parent);
    if (body < 0) {
        run.error = "its parent is not a body it can coast about (a plato.GravitySource with "
                    "gm above 0 and a plato.ReferenceFrame that does not turn)";
    } else if (!finite(run.position) || !finite(run.velocity) || run.position == dvec3(0.0)) {
        run.error = "it is at its parent's centre, or nowhere";
    } else {
        run.path = begin_path(celestials.system, body,
                              {.position = run.position, .velocity = run.velocity}, time);
        return;
    }
    const auto* name = registry.try_get<ecs::Name>(entity);
    PLATO_LOG_ERROR("Coast: '{}' does not move: {}",
                    name != nullptr ? name->value : std::string("unnamed"), run.error);
}

void move_coast(ecs::World& world, ecs::Entity entity, const Celestials& celestials, f64 from,
                f64 to) {
    ecs::Registry& registry = world.registry();
    Coast& coast = registry.get<Coast>(entity);
    CoastRun& run = registry.get_or_emplace<CoastRun>(entity);
    const bool fresh = run.path.empty() && run.error.empty();
    if (fresh || run.celestials != celestials.version ||
        run.parent != ecs::parent_of(registry, entity) ||
        run.position != registry.get<ecs::Transform>(entity).position ||
        run.velocity != coast.velocity) {
        start_coast(registry, entity, coast, celestials, from, run);
    }
    if (!run.error.empty() || run.landed) {
        return;
    }
    // Where it goes this tick, whatever that crosses; then what comes after.
    while (run.path.end() < to && !run.path.impacts()) {
        extend_path(celestials.system, run.path, to);
        run.path.forget_before(std::min(to, run.path.end())); // a long leap keeps no history
    }
    run.path.forget_before(to);
    extend_path(celestials.system, run.path, to + coast.lookahead);

    const ConicSegment& segment = run.path.at(to);
    run.landed = run.path.impacts() && run.path.end() <= to;
    StateVector state = segment.at(run.landed ? run.path.end() : to);
    if (run.landed) {
        state.velocity = dvec3(0.0);
    }
    if (!finite(state.position) || !finite(state.velocity)) {
        run.error = "its path runs through the centre of a body (give its GravitySource a "
                    "radius)";
        PLATO_LOG_ERROR("Coast: {}", run.error);
        return;
    }

    const i32 was = celestials.find(run.parent);
    if (segment.body != was) {
        // Into another body's frame: its history this tick too, so it is drawn going on
        // from where it was.
        const CelestialSystem& system = celestials.system;
        const ecs::Transform change{.position =
                                        system.convert({}, was, segment.body, from).position,
                                    .rotation = system.orientation(was, segment.body),
                                    .scale = dvec3(1.0)};
        const ecs::Entity parent = celestials.entities[static_cast<usize>(segment.body)];
        if (auto moved = ecs::set_parent(world, entity, parent); !moved) {
            run.error = moved.error().message;
            PLATO_LOG_ERROR("Coast: {}", run.error);
            return;
        }
        run.parent = parent;
        change_frame(registry, entity, change);
        ecs::Transform& transform = registry.get<ecs::Transform>(entity);
        transform.rotation = glm::normalize(change.rotation * transform.rotation);
    }
    registry.get<ecs::Transform>(entity).position = state.position;
    coast.velocity = state.velocity;
    run.position = state.position;
    run.velocity = state.velocity;
}

} // namespace

Result<> Orbit::validate() const {
    if (auto valid = elements.validate(); !valid) {
        return fail(valid.error().code, "elements: {}", valid.error().message);
    }
    if (!std::isfinite(epoch)) {
        return fail(ErrorCode::InvalidData, "epoch must be finite");
    }
    if (!(gm >= 0.0) || !std::isfinite(gm)) {
        return fail(ErrorCode::InvalidData, "gm must be 0 or more m^3/s^2, not {}", gm);
    }
    return {};
}

Result<> Coast::validate() const {
    if (!finite(velocity)) {
        return fail(ErrorCode::InvalidData, "velocity must be finite");
    }
    if (!(lookahead >= 0.0) || !std::isfinite(lookahead)) {
        return fail(ErrorCode::InvalidData, "lookahead must be 0 or more seconds, not {}",
                    lookahead);
    }
    return {};
}

Result<> RailSwitch::validate() const {
    if (!(promote > 0.0) || !(demote >= promote) || !std::isfinite(demote)) {
        return fail(ErrorCode::InvalidData,
                    "promote must be above 0 m and demote no less, both finite (promote {}, "
                    "demote {})",
                    promote, demote);
    }
    return {};
}

Result<> Focus::validate() const {
    if (!(reach > 0.0) || !std::isfinite(reach)) {
        return fail(ErrorCode::InvalidData, "reach must be above 0, not {}", reach);
    }
    return {};
}

bool off_rails(const ecs::Registry& registry, ecs::Entity entity) {
    const auto* rails = registry.try_get<RailSwitch>(entity);
    return rails != nullptr && rails->off_rails;
}

i32 Celestials::find(ecs::Entity entity) const {
    const auto found = index.find(entity);
    return found != index.end() ? found->second : -1;
}

f64 orbit_gm(const ecs::Registry& registry, ecs::Entity entity) {
    const auto* orbit = registry.try_get<Orbit>(entity);
    if (orbit != nullptr && orbit->gm > 0.0) {
        return orbit->gm;
    }
    const GravitySource* primary = parent_source(registry, entity);
    if (primary == nullptr) {
        return 0.0;
    }
    const auto* own = registry.try_get<GravitySource>(entity);
    return primary->gm + (own != nullptr ? own->gm : 0.0);
}

Result<> register_rail_types(reflect::TypeRegistry& types) {
    for (auto added :
         {types.add<OrbitalElements>("plato.OrbitalElements"), types.add<Orbit>("plato.Orbit"),
          types.add<Coast>("plato.Coast"), types.add<RailSwitch>("plato.RailSwitch"),
          types.add<Focus>("plato.Focus")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> add_rail_components(ecs::ComponentTypes& components) {
    for (auto added : {components.add<Orbit>(), components.add<Coast>(),
                       components.add<RailSwitch>(), components.add<Focus>()}) {
        if (!added) {
            return added;
        }
    }
    return {};
}

void move_orbits(ecs::World& world, f64 time) {
    ecs::Registry& registry = world.registry();
    for (auto [entity, orbit, transform] : registry.view<Orbit, ecs::Transform>().each()) {
        if (off_rails(registry, entity)) {
            continue; // physics moves it (ADR 0030)
        }
        const f64 gm = orbit_gm(registry, entity);
        if (!(gm > 0.0)) {
            continue; // nothing to go round: it stays where it is
        }
        const StateVector state = state_of(orbit.elements, gm, time - orbit.epoch);
        transform.position = state.position;
        auto* frame = registry.try_get<ReferenceFrame>(entity);
        if (frame == nullptr) {
            continue;
        }
        frame->velocity = state.velocity;
        const auto* own = registry.try_get<GravitySource>(entity);
        const GravitySource* primary = parent_source(registry, entity);
        if (orbit.sets_extent && orbit.elements.eccentricity < 1.0 && own != nullptr &&
            own->gm > 0.0 && primary != nullptr) {
            frame->extent =
                sphere_of_influence(orbit.elements.semi_major_axis, own->gm, primary->gm);
        }
    }
    auto* celestials = world.resources().find<Celestials>();
    if (celestials == nullptr) {
        celestials = &world.resources().emplace<Celestials>();
    }
    Celestials now = gather_celestials(registry);
    if (now.system != celestials->system || now.entities != celestials->entities) {
        now.version = celestials->version + 1;
        *celestials = std::move(now);
    }
}

void move_coasts(ecs::World& world, f64 from, f64 to) {
    const auto* celestials = world.resources().find<Celestials>();
    if (celestials == nullptr) {
        return;
    }
    // Listed first: a craft may change parents as they go.
    std::vector<ecs::Entity> craft;
    for (const ecs::Entity entity : world.registry().view<Coast, ecs::Transform>()) {
        if (!off_rails(world.registry(), entity)) { // else physics moves it (ADR 0030)
            craft.push_back(entity);
        }
    }
    for (const ecs::Entity entity : craft) {
        move_coast(world, entity, *celestials, from, to);
    }
}

void place_on_rails(ecs::World& world, f64 time) {
    move_orbits(world, time);
    for (const ecs::Entity entity : world.registry().view<Orbit, ecs::Transform>()) {
        if (!off_rails(world.registry(), entity)) {
            ecs::settle(world, entity);
        }
    }
}

void add_rail_systems(ecs::Schedule& schedule) {
    using ecs::Access;
    using ecs::Phase;
    schedule.add(
        Phase::Sim, "Orbits",
        [](ecs::World& world, const ecs::SystemContext& context) {
            move_orbits(world, context.time + context.dt);
        },
        Access()
            .read<Orbit, GravitySource, ecs::Hierarchy>()
            .write<ecs::Transform, ReferenceFrame>()
            .write_resource<Celestials>());
    // Alone (no Access): a craft that crosses into another sphere changes parents.
    schedule.add(Phase::Sim, "Coast", [](ecs::World& world, const ecs::SystemContext& context) {
        move_coasts(world, context.time, context.time + context.dt);
    });
}

} // namespace plato::sim
