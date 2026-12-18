#include <plato/core/log.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/nbody.hpp>

#include <algorithm>
#include <cmath>

namespace plato::sim {

namespace {

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/// Who is in the system now: its children with a Transform that are affected, and those
/// that pull. Returns whether that changed since the last tick.
bool gather_members(const ecs::Registry& registry, ecs::Entity system, GravityRun& run) {
    run.scratch_affected.clear();
    run.scratch_sources.clear();
    for (const ecs::Entity child : ecs::children(registry, system)) {
        if (!registry.all_of<ecs::Transform>(child)) {
            continue;
        }
        if (registry.all_of<GravityAffected>(child)) {
            run.scratch_affected.push_back(child);
        }
        if (registry.all_of<GravitySource>(child)) {
            run.scratch_sources.push_back(child);
        }
    }
    if (run.scratch_affected == run.affected && run.scratch_sources == run.sources) {
        return false;
    }
    run.affected.swap(run.scratch_affected);
    run.sources.swap(run.scratch_sources);
    run.state.resize(run.affected.size());
    run.field.resize(run.sources.size());
    run.source_body.assign(run.sources.size(), -1);
    for (usize k = 0; k < run.sources.size(); ++k) {
        const auto found = std::find(run.affected.begin(), run.affected.end(), run.sources[k]);
        if (found != run.affected.end()) {
            run.source_body[k] = found - run.affected.begin();
        }
    }
    run.integrator.reset_step(); // the bodies changed: Dormand–Prince starts afresh
    return true;
}

void step_system(ecs::Registry& registry, ecs::Entity entity, const GravitySystem& system,
                 GravityRun& run, f64 time, f64 dt, JobSystem* jobs) {
    if (run.def != system.integrator || (run.error.empty() && run.integrator.def() != run.def)) {
        run.def = system.integrator;
        auto made = Integrator::create(system.integrator);
        if (!made) {
            run.error = made.error().message;
            PLATO_LOG_ERROR("Gravity: {}", run.error);
            return;
        }
        run.integrator = std::move(*made);
        run.error.clear();
    }
    if (!run.error.empty()) {
        return;
    }
    gather_members(registry, entity, run);
    run.last = {};
    if (run.affected.empty()) {
        return;
    }

    // Read the bodies: something else (an editor, a teleport) may have moved them.
    for (usize i = 0; i < run.affected.size(); ++i) {
        run.state.position[i] = registry.get<ecs::Transform>(run.affected[i]).position;
        run.state.velocity[i] = registry.get<GravityAffected>(run.affected[i]).velocity;
    }
    for (usize k = 0; k < run.sources.size(); ++k) {
        const ecs::Entity source = run.sources[k];
        run.field.set(k, registry.get<ecs::Transform>(source).position,
                      registry.get<GravitySource>(source).gm);
    }
    run.state.time = time;

    const f64 softening = system.softening;
    const auto pull = [&run, softening, jobs](f64, std::span<const dvec3> x, std::span<const dvec3>,
                                              std::span<dvec3> a) {
        for (usize k = 0; k < run.source_body.size(); ++k) {
            if (const i64 body = run.source_body[k]; body >= 0) {
                run.field.set_position(k, x[static_cast<usize>(body)]);
            }
        }
        gravity_accelerations(run.field, x, a, softening, jobs);
    };
    run.last = run.integrator.advance(run.state, dt, pull);

    for (usize i = 0; i < run.affected.size(); ++i) {
        const dvec3& x = run.state.position[i];
        const dvec3& v = run.state.velocity[i];
        if (!finite(x) || !finite(v)) {
            run.error = "a body's state is no longer finite (two bodies met without "
                        "softening?); the system has stopped";
            PLATO_LOG_ERROR("Gravity: {}", run.error);
            return;
        }
    }
    for (usize i = 0; i < run.affected.size(); ++i) {
        registry.get<ecs::Transform>(run.affected[i]).position = run.state.position[i];
        registry.get<GravityAffected>(run.affected[i]).velocity = run.state.velocity[i];
    }
}

void gravity_system(ecs::World& world, const ecs::SystemContext& context) {
    step_gravity(world, context.time, context.dt, context.jobs);
}

} // namespace

Result<> GravitySystem::validate() const {
    if (auto valid = integrator.validate(); !valid) {
        return fail(valid.error().code, "integrator: {}", valid.error().message);
    }
    if (!(softening >= 0.0) || !std::isfinite(softening)) {
        return fail(ErrorCode::InvalidData, "softening must be 0 or more metres, not {}",
                    softening);
    }
    return {};
}

Result<> GravitySource::validate() const {
    if (!(gm >= 0.0) || !std::isfinite(gm)) {
        return fail(ErrorCode::InvalidData, "gm must be 0 or more m^3/s^2, not {}", gm);
    }
    return {};
}

Result<> GravityAffected::validate() const {
    if (!finite(velocity)) {
        return fail(ErrorCode::InvalidData, "velocity must be finite");
    }
    return {};
}

Result<> register_gravity_types(reflect::TypeRegistry& types) {
    for (auto added : {types.add<GravitySystem>("plato.GravitySystem"),
                       types.add<GravitySource>("plato.GravitySource"),
                       types.add<GravityAffected>("plato.GravityAffected")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> add_gravity_components(ecs::ComponentTypes& components) {
    for (auto added : {components.add<GravitySystem>(), components.add<GravitySource>(),
                       components.add<GravityAffected>()}) {
        if (!added) {
            return added;
        }
    }
    return {};
}

void init_gravity(ecs::World& world) {
    if (!world.resources().contains<GravityRuns>()) {
        world.resources().emplace<GravityRuns>();
    }
}

void step_gravity(ecs::World& world, f64 time, f64 dt, JobSystem* jobs) {
    init_gravity(world);
    ecs::Registry& registry = world.registry();
    auto& runs = world.resources().get<GravityRuns>().runs;
    std::erase_if(runs, [&registry](const auto& entry) {
        return !registry.valid(entry.first) || !registry.all_of<GravitySystem>(entry.first);
    });
    for (auto [entity, system] : registry.view<GravitySystem>().each()) {
        step_system(registry, entity, system, runs[entity], time, dt, jobs);
    }
}

void add_gravity_systems(ecs::Schedule& schedule) {
    schedule.add(ecs::Phase::Sim, "Gravity", gravity_system,
                 ecs::Access()
                     .read<GravitySystem, GravitySource, ecs::Hierarchy>()
                     .write<GravityAffected, ecs::Transform>()
                     .write_resource<GravityRuns>());
}

} // namespace plato::sim
