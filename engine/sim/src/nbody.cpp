#include <plato/core/log.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/rails.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace plato::sim {

namespace {

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/// Who is in the system now: its children with a Transform that are affected (and not on
/// rails), and those that pull. Returns whether that changed since the last tick.
bool gather_members(const ecs::Registry& registry, ecs::Entity system, GravityRun& run) {
    run.scratch_affected.clear();
    run.scratch_sources.clear();
    for (const ecs::Entity child : ecs::children(registry, system)) {
        if (!registry.all_of<ecs::Transform>(child)) {
            continue;
        }
        if (registry.all_of<GravityAffected>(child) && !registry.all_of<Orbit>(child)) {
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
    std::unordered_map<ecs::Entity, i64> bodies;
    bodies.reserve(run.affected.size());
    for (usize i = 0; i < run.affected.size(); ++i) {
        bodies.emplace(run.affected[i], static_cast<i64>(i));
    }
    for (usize k = 0; k < run.sources.size(); ++k) {
        if (const auto found = bodies.find(run.sources[k]); found != bodies.end()) {
            run.source_body[k] = found->second;
        }
    }
    run.integrator.reset_step(); // the bodies changed: Dormand–Prince starts afresh
    run.warp_integrator.reset_step();
    return true;
}

/// Puts the sources that move where their bodies are, or their orbits are at `time`.
void move_sources(GravityRun& run, f64 time, std::span<const dvec3> x) {
    for (const GravityRun::Rail& rail : run.rails) {
        run.field.set_position(rail.source,
                               state_of(rail.elements, rail.gm, time - rail.epoch).position);
    }
    for (usize k = 0; k < run.source_body.size(); ++k) {
        if (const i64 body = run.source_body[k]; body >= 0) {
            run.field.set_position(k, x[static_cast<usize>(body)]);
        }
    }
}

SystemTotals measure(GravityRun& run, JobSystem* jobs) {
    move_sources(run, run.state.time, run.state.position);
    return measure_system(run.state, run.field, run.source_body, run.softening, run.measuring,
                          jobs);
}

/// Reads the bodies from the world: something else (an editor, a teleport) may have moved
/// them since the last tick. Returns whether anything did, or changed a source.
bool read_bodies(const ecs::Registry& registry, GravityRun& run) {
    run.scratch_rails.clear();
    for (usize k = 0; k < run.sources.size(); ++k) {
        const auto* orbit = registry.try_get<Orbit>(run.sources[k]);
        const f64 gm = orbit != nullptr ? orbit_gm(registry, run.sources[k]) : 0.0;
        if (gm > 0.0) {
            run.scratch_rails.push_back(
                {.source = k, .elements = orbit->elements, .gm = gm, .epoch = orbit->epoch});
        }
    }
    bool changed = run.scratch_rails != run.rails;
    run.rails.swap(run.scratch_rails);
    const auto on_rails = [&run](usize k) {
        return std::ranges::contains(run.rails, k, &GravityRun::Rail::source);
    };
    for (usize i = 0; i < run.affected.size(); ++i) {
        const dvec3& position = registry.get<ecs::Transform>(run.affected[i]).position;
        const dvec3& velocity = registry.get<GravityAffected>(run.affected[i]).velocity;
        changed |= position != run.state.position[i] || velocity != run.state.velocity[i];
        run.state.position[i] = position;
        run.state.velocity[i] = velocity;
    }
    for (usize k = 0; k < run.sources.size(); ++k) {
        const dvec3& position = registry.get<ecs::Transform>(run.sources[k]).position;
        const f64 gm = registry.get<GravitySource>(run.sources[k]).gm;
        changed |= gm != run.field.gm()[k];
        if (run.source_body[k] < 0 && !on_rails(k)) { // the others are bodies, or move
            changed |= position != dvec3(run.field.x()[k], run.field.y()[k], run.field.z()[k]);
        }
        run.field.set(k, position, gm);
    }
    return changed;
}

/// The longest step a fixed-step integrator takes: a normal tick, unless its max_step
/// says it may take longer ones.
f64 longest_step(const IntegratorDef& def, f64 normal_dt) {
    return std::max(def.max_step, normal_dt);
}

/// How many steps no longer than `step` it takes to span `dt`.
f64 steps_in(f64 dt, f64 step) {
    return std::max(1.0, std::ceil(dt / step * (1.0 - 1e-12)));
}

bool adaptive(const Integrator& integrator) {
    return traits(integrator.method()).adaptive;
}

/// Makes the run's integrators if the system's definitions are not the ones they were made
/// from. False, with run.error, if they cannot be.
bool make_integrators(const GravitySystem& system, GravityRun& run) {
    const bool edited = run.def != system.integrator || run.warp_def != system.warp_integrator;
    const bool unmade = run.error.empty() && (run.integrator.def() != run.def ||
                                              run.warp_integrator.def() != run.warp_def);
    if (edited || unmade) {
        run.def = system.integrator;
        run.warp_def = system.warp_integrator;
        auto made = Integrator::create(run.def);
        auto made_warp = Integrator::create(run.warp_def);
        if (!made || !made_warp) {
            run.error = made ? std::format("warp_integrator: {}", made_warp.error().message)
                             : made.error().message;
            PLATO_LOG_ERROR("Gravity: {}", run.error);
            return false;
        }
        run.integrator = std::move(*made);
        run.warp_integrator = std::move(*made_warp);
        run.error.clear();
    }
    return run.error.empty();
}

/// Advances the run's bodies by `dt`, choosing the integrator by its length.
void advance(const GravitySystem& system, GravityRun& run, f64 time, f64 dt, f64 normal_dt,
             AccelerationFn pull) {
    run.last = {};
    run.last_dt = dt;
    run.warping = !adaptive(run.integrator) && steps_in(dt, longest_step(run.def, normal_dt)) >
                                                   static_cast<f64>(system.warp_after);
    const f64 normal_ticks = std::round(dt / normal_dt);
    if (run.warping || adaptive(run.integrator) || run.def.max_step > normal_dt ||
        normal_ticks <= 1.0 || std::abs(normal_ticks * normal_dt - dt) > 1e-9 * dt) {
        run.state.time = time;
        Integrator& active = run.warping ? run.warp_integrator : run.integrator;
        run.last = active.advance(run.state, dt, pull);
        return;
    }
    // The normal ticks this one spans, one at a time and at their own times: dividing `dt`
    // would give steps a rounding error away from theirs.
    const f64 first = std::round(time / normal_dt);
    const bool on_grid = first * normal_dt == time;
    for (f64 i = 0.0; i < normal_ticks; i += 1.0) {
        run.state.time = on_grid ? (first + i) * normal_dt : time + i * normal_dt;
        run.last.add(run.integrator.advance(run.state, normal_dt, pull));
    }
}

/// Brings the run up to date with the system's components at `time`, its probe started
/// if it needs to be. Whether there is anything to move.
bool prepare_system(ecs::Registry& registry, ecs::Entity entity, const GravitySystem& system,
                    GravityRun& run, f64 time, JobSystem* jobs) {
    if (!make_integrators(system, run)) {
        return false;
    }
    bool changed = gather_members(registry, entity, run);
    changed |= read_bodies(registry, run);
    changed |= run.softening != system.softening;
    run.softening = system.softening;
    run.theta = run.sources.size() >= tree_sources ? system.theta : 0.0;
    if (changed) {
        ++run.epoch;
    }
    run.last = {};
    const auto* probe = registry.try_get<GravityProbe>(entity);
    if (probe == nullptr || run.affected.empty()) {
        run.probe.reset();
    }
    if (run.affected.empty()) {
        return false;
    }
    run.state.time = time;
    if (probe != nullptr &&
        (!run.probe || run.probe->epoch != run.epoch || run.probe->settings != *probe)) {
        if (!run.probe) {
            run.probe.emplace();
        }
        run.probe->begin(*probe, run.epoch, measure(run, jobs));
    }
    return true;
}

void step_system(ecs::Registry& registry, ecs::Entity entity, const GravitySystem& system,
                 GravityRun& run, f64 time, f64 dt, f64 normal_dt, JobSystem* jobs) {
    if (!prepare_system(registry, entity, system, run, time, jobs)) {
        return;
    }

    const f64 softening = system.softening;
    const auto pull = [&run, softening, jobs](f64 t, std::span<const dvec3> x,
                                              std::span<const dvec3>, std::span<dvec3> a) {
        move_sources(run, t, x);
        run.tree.accelerations(run.field, x, a, softening, run.theta, jobs);
        run.pulls = run.tree.stats().pulls();
    };
    advance(system, run, time, dt, normal_dt, pull);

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
    if (run.probe && run.probe->due(run.state.time, dt)) {
        run.probe->add(measure(run, jobs));
    }
}

/// A body's share of an evaluation's work beside the pulls on it, a rail's and the
/// evaluation's own, in pulls.
constexpr f64 work_per_body = 4.0;
constexpr f64 work_per_rail = 64.0;
constexpr f64 work_per_evaluation = 128.0;
/// A body's share of building the tree, in pulls.
constexpr f64 tree_work_per_body = 40.0;

/// The longest tick one system can take.
f64 longest_tick(const GravitySystem& system, const GravityRun& run, f64 normal_dt) {
    const auto bodies = static_cast<f64>(run.affected.size());
    // The tree's work is only known once it has run; until then, take the direct sum's.
    const f64 pulls = run.theta > 0.0 && run.pulls > 0
                          ? static_cast<f64>(run.pulls) + bodies * tree_work_per_body
                          : bodies * static_cast<f64>(run.sources.size());
    const f64 work = pulls + bodies * work_per_body +
                     static_cast<f64>(run.rails.size()) * work_per_rail + work_per_evaluation;
    const f64 evaluations = std::max(1.0, gravity_tick_budget / work);
    // What a fixed-step integrator can span, steps no longer than `step`.
    const auto fixed = [evaluations](const Integrator& integrator, f64 step, f64 most_steps) {
        const auto each = static_cast<f64>(traits(integrator.method()).evaluations);
        return step * std::clamp(std::floor(evaluations / each), 1.0, most_steps);
    };
    // And an adaptive one: as much as the latest tick says, at most twice as long, and as
    // many of the steps it means to take next as there is room for.
    const auto adapted = [&run, evaluations, normal_dt](f64 from) {
        const Integrator& integrator = run.active();
        const auto used = static_cast<f64>(std::max<u64>(run.last.evaluations, 1));
        const auto each = static_cast<f64>(traits(integrator.method()).evaluations);
        const f64 steps = std::max(1.0, std::floor(evaluations / each));
        const f64 next = integrator.next_step() > 0.0 ? integrator.next_step() : normal_dt;
        return std::min(from * std::min(2.0, evaluations / used), next * steps);
    };
    if (adaptive(run.integrator)) {
        return adapted(std::max(run.last_dt, normal_dt));
    }
    const f64 normally = fixed(run.integrator, longest_step(run.def, normal_dt),
                               static_cast<f64>(system.warp_after));
    const f64 warped = !adaptive(run.warp_integrator)
                           ? fixed(run.warp_integrator, longest_step(run.warp_def, normal_dt),
                                   std::numeric_limits<f64>::infinity())
                       : run.warping ? adapted(run.last_dt)
                                     : 2.0 * longest_step(run.def, normal_dt) *
                                           static_cast<f64>(system.warp_after);
    return std::max(normally, warped);
}

void gravity_system(ecs::World& world, const ecs::SystemContext& context) {
    step_gravity(world, context.time, context.dt, context.jobs, context.normal_dt);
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
    if (!(theta >= 0.0 && theta <= max_theta)) {
        return fail(ErrorCode::InvalidData, "theta must be 0 (the direct sum) to {}, not {}",
                    max_theta, theta);
    }
    if (auto valid = warp_integrator.validate(); !valid) {
        return fail(valid.error().code, "warp_integrator: {}", valid.error().message);
    }
    if (!traits(*parse_integrator_method(warp_integrator.method)).adaptive &&
        !(warp_integrator.max_step > 0.0)) {
        return fail(ErrorCode::InvalidData,
                    "warp_integrator: {} needs a max_step: ticks have any length at high warp",
                    warp_integrator.method);
    }
    if (warp_after < 1) {
        return fail(ErrorCode::InvalidData, "warp_after must be 1 or more steps");
    }
    return {};
}

Result<> GravitySource::validate() const {
    if (!(gm >= 0.0) || !std::isfinite(gm)) {
        return fail(ErrorCode::InvalidData, "gm must be 0 or more m^3/s^2, not {}", gm);
    }
    if (!(radius >= 0.0) || !std::isfinite(radius)) {
        return fail(ErrorCode::InvalidData, "radius must be 0 or more metres, not {}", radius);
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
                       components.add<GravityAffected>(), components.add<GravityProbe>()}) {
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

namespace {

/// Every system's run, those of systems that are gone dropped.
std::unordered_map<ecs::Entity, GravityRun>& current_runs(ecs::World& world) {
    init_gravity(world);
    const ecs::Registry& registry = world.registry();
    auto& runs = world.resources().get<GravityRuns>().runs;
    std::erase_if(runs, [&registry](const auto& entry) {
        return !registry.valid(entry.first) || !registry.all_of<GravitySystem>(entry.first);
    });
    return runs;
}

} // namespace

void start_gravity(ecs::World& world, f64 time, JobSystem* jobs) {
    auto& runs = current_runs(world);
    ecs::Registry& registry = world.registry();
    for (auto [entity, system] : registry.view<GravitySystem>().each()) {
        static_cast<void>(prepare_system(registry, entity, system, runs[entity], time, jobs));
    }
}

void step_gravity(ecs::World& world, f64 time, f64 dt, JobSystem* jobs, f64 normal_dt) {
    auto& runs = current_runs(world);
    ecs::Registry& registry = world.registry();
    for (auto [entity, system] : registry.view<GravitySystem>().each()) {
        step_system(registry, entity, system, runs[entity], time, dt,
                    normal_dt > 0.0 ? normal_dt : dt, jobs);
    }
}

SystemTotals measure_gravity(GravityRun& run, JobSystem* jobs) {
    return measure(run, jobs);
}

TreeError tree_error(GravityRun& run, usize samples, JobSystem* jobs) {
    if (!(run.theta > 0.0)) {
        run.compared.reset();
        return {};
    }
    move_sources(run, run.state.time, run.state.position);
    run.compared = compare_with_direct(run.tree, run.field, run.state.position, run.softening,
                                       run.theta, samples, jobs);
    return *run.compared;
}

WarpLimit gravity_warp_limit(const ecs::World& world, f64 normal_dt) {
    WarpLimit limit;
    const auto* runs = world.resources().find<GravityRuns>();
    const ecs::Registry& registry = world.registry();
    for (auto [entity, system] : registry.view<GravitySystem>().each()) {
        f64 longest = normal_dt; // not run yet: what it will take is not known
        if (runs != nullptr && runs->runs.contains(entity)) {
            const GravityRun& run = runs->runs.at(entity);
            if (!run.error.empty() || run.affected.empty()) {
                continue; // nothing to move
            }
            longest = longest_tick(system, run, normal_dt);
        }
        if (longest < limit.longest_tick) {
            const auto* name = registry.try_get<ecs::Name>(entity);
            limit = {.longest_tick = longest, .what = name != nullptr ? name->value : "gravity"};
        }
    }
    return limit;
}

void add_gravity_systems(ecs::Schedule& schedule) {
    schedule.add(ecs::Phase::Sim, "Gravity", gravity_system,
                 ecs::Access()
                     .read<GravitySystem, GravitySource, GravityProbe, Orbit, ecs::Hierarchy>()
                     .write<GravityAffected, ecs::Transform>()
                     .write_resource<GravityRuns>());
}

} // namespace plato::sim
