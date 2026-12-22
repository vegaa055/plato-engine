#include <plato/core/log.hpp>
#include <plato/core/random.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/cluster.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/particles.hpp>
#include <plato/sim/rails.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <iterator>
#include <utility>

namespace plato::sim {

namespace {

/// Which run an entity has. An entity id can come back as another entity's after a load;
/// a component cannot.
struct ParticleRunId {
    u64 id = 0;
};

/// More steps than this at once were not asked for by any tick (the system was off): the
/// time is skipped.
constexpr u64 most_steps_at_once = 4096;

bool finite(const dvec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool color_ok(const vec3& c) noexcept {
    return c.x >= 0.0F && c.x <= 1.0F && c.y >= 0.0F && c.y <= 1.0F && c.z >= 0.0F && c.z <= 1.0F;
}

u32 pack(const vec3& color) noexcept {
    const auto channel = [](f32 value) {
        return static_cast<u32>(std::clamp(value, 0.0F, 1.0F) * 255.0F + 0.5F);
    };
    const u32 rgb = channel(color.x) | (channel(color.y) << 8U) | (channel(color.z) << 16U);
    return rgb == 0 ? 0 : rgb | 0xff000000U;
}

/// Normally distributed, sigma 1 (Box-Muller, one of the pair).
f64 gaussian(Pcg32& random) {
    constexpr f64 turn = 6.283185307179586;
    const f64 radius = std::sqrt(-2.0 * std::log(1.0 - random.uniform()));
    return radius * std::cos(turn * random.uniform());
}

/// The pull of a uniform sphere at `offset` from the target, divided by that offset.
f64 sphere_pull(f64 gm, f64 radius, f64 distance) noexcept {
    const f64 r = std::max(distance, radius);
    return r > 0.0 ? gm / (r * r * r) : 0.0;
}

void make_disk(const ParticleCloud& cloud, f64 softening, const std::vector<ParticlePull>& pulls,
               std::vector<Particle>& out) {
    const ParticleDisk& disk = cloud.disk;
    const ParticleHalo& halo = cloud.halo;
    Pcg32 random(cloud.seed, 0x9e3779b97f4a7c15ULL);
    const dvec3 up = glm::normalize(cloud.normal);
    const dvec3 side = std::abs(up.x) < 0.9 ? dvec3(1.0, 0.0, 0.0) : dvec3(0.0, 1.0, 0.0);
    const dvec3 u = glm::normalize(glm::cross(side, up));
    const dvec3 v = glm::cross(up, u);

    // The halo's gm if it had no cutoff, and its scale widened by the softening.
    const f64 c2 = halo.cutoff * halo.cutoff;
    const f64 endless = halo.count > 0 ? halo.gm / std::pow(c2 / (1.0 + c2), 1.5) : 0.0;
    const f64 a2 = halo.scale_radius * halo.scale_radius + softening * softening;
    const f64 power = 2.0 - disk.falloff;
    const f64 inner = std::pow(disk.inner, power);
    const f64 outer = std::pow(disk.outer, power);
    for (u32 i = 0; i < disk.count; ++i) {
        // One draw a statement: the order of a call's arguments is the compiler's choice.
        const f64 r = std::pow(inner + (outer - inner) * random.uniform(), 1.0 / power);
        const f64 angle = random.uniform(0.0, 6.283185307179586);
        const dvec3 out_ward = std::cos(angle) * u + std::sin(angle) * v;
        const dvec3 along = glm::cross(up, out_ward);
        const f64 height = disk.thickness * gaussian(random);
        const f64 stir_x = gaussian(random);
        const f64 stir_y = gaussian(random);
        const f64 stir_z = gaussian(random);
        const f32 shade = static_cast<f32>(random.uniform(0.6, 1.0));

        f64 per_metre = endless * std::pow(r * r + a2, -1.5);
        for (const ParticlePull& pull : pulls) {
            const f64 off = glm::length(pull.position - cloud.position);
            if (off <= std::min(pull.radius, disk.inner)) { // the body at the centre
                per_metre += sphere_pull(pull.gm, pull.radius, r);
            }
        }
        const f64 speed = r * std::sqrt(per_metre);
        const f64 t = (r - disk.inner) / (disk.outer - disk.inner);
        const vec3 color = glm::mix(disk.inner_color, disk.outer_color, static_cast<f32>(t));
        out.push_back(
            {.position = cloud.position + r * out_ward + height * up,
             .velocity =
                 cloud.velocity + speed * (along + disk.dispersion * dvec3(stir_x, stir_y, stir_z)),
             .gm = 0.0,
             .color = pack(color * shade)});
    }
}

/// Where a body was at `t` (0 to 1) of the way through a tick of `dt` between two of its
/// states: the cubic through both places and velocities.
dvec3 between(const ParticleRun::Body& from, const ParticleRun::Body& to, f64 dt, f64 t) noexcept {
    const f64 t2 = t * t;
    const f64 t3 = t2 * t;
    return (2.0 * t3 - 3.0 * t2 + 1.0) * from.position + (t3 - 2.0 * t2 + t) * dt * from.velocity +
           (3.0 * t2 - 2.0 * t3) * to.position + (t3 - t2) * dt * to.velocity;
}

/// The bodies about a system's particles now, and their origin.
struct Outside {
    std::vector<ParticleRun::Body> bodies;
    ParticleRun::Body origin;
    bool origin_falls = false;
    f64 softening = 0.0;
    bool in_system = false;
};

dvec3 velocity_of(const ecs::Registry& registry, ecs::Entity entity, f64 time) {
    if (const auto* affected = registry.try_get<GravityAffected>(entity)) {
        return affected->velocity;
    }
    if (const auto* orbit = registry.try_get<Orbit>(entity)) {
        const f64 gm = orbit_gm(registry, entity);
        if (gm > 0.0) {
            return state_of(orbit->elements, gm, time - orbit->epoch).velocity;
        }
    }
    return dvec3(0.0);
}

ParticleRun::Body body_of(const ecs::Registry& registry, ecs::Entity entity, f64 time) {
    ParticleRun::Body body{.entity = entity};
    if (const auto* transform = registry.try_get<ecs::Transform>(entity)) {
        body.position = transform->position;
    }
    body.velocity = velocity_of(registry, entity, time);
    if (const auto* source = registry.try_get<GravitySource>(entity)) {
        body.gm = source->gm;
        body.radius = source->radius;
    }
    return body;
}

Outside look_around(const ecs::Registry& registry, ecs::Entity entity, f64 time) {
    Outside outside;
    const ecs::Entity parent = ecs::parent_of(registry, entity);
    const auto* system =
        parent != ecs::null_entity ? registry.try_get<GravitySystem>(parent) : nullptr;
    const auto add_children = [&](ecs::Entity of) {
        for (const ecs::Entity child : ecs::children(registry, of)) {
            if (const auto* source = registry.try_get<GravitySource>(child);
                source != nullptr && source->gm > 0.0) {
                outside.bodies.push_back(body_of(registry, child, time));
            }
        }
    };
    if (system != nullptr) {
        outside.in_system = true;
        outside.softening = system->softening;
        outside.origin = body_of(registry, entity, time);
        outside.origin_falls = registry.any_of<GravityAffected, Orbit>(entity);
        add_children(parent);
    } else {
        outside.origin.entity = entity;
        if (const auto* source = registry.try_get<GravitySource>(entity);
            source != nullptr && source->gm > 0.0) {
            outside.bodies.push_back(
                {.entity = entity, .gm = source->gm, .radius = source->radius});
        }
        add_children(entity);
    }
    if (outside.bodies.size() > max_particle_pulls) {
        std::ranges::stable_sort(outside.bodies, std::ranges::greater{}, &ParticleRun::Body::gm);
        outside.bodies.resize(max_particle_pulls);
    }
    return outside;
}

/// What is outside at `t` of the way from the run's latest state to `now`.
ParticleStep step_at(const ParticleRun& run, const Outside& now, f64 dt, f64 t) {
    ParticleStep step;
    const dvec3 origin = between(run.origin, now.origin, dt, t);
    step.pulls.reserve(now.bodies.size());
    for (usize i = 0; i < now.bodies.size(); ++i) {
        const ParticleRun::Body& to = now.bodies[i];
        // Usually in the same place in the list; a body new to it is where it is now.
        const ParticleRun::Body* from =
            i < run.bodies.size() && run.bodies[i].entity == to.entity ? &run.bodies[i] : nullptr;
        if (from == nullptr) {
            const auto found = std::ranges::find(run.bodies, to.entity, &ParticleRun::Body::entity);
            from = found != run.bodies.end() ? &*found : nullptr;
        }
        const dvec3 at = from != nullptr ? between(*from, to, dt, t) : to.position;
        step.pulls.push_back({.position = at - origin, .gm = to.gm, .radius = to.radius});
        if (now.origin_falls && to.entity != now.origin.entity) {
            // As its system pulls it: points, softened.
            const dvec3 d = at - origin;
            const f64 r2 = glm::dot(d, d) + now.softening * now.softening;
            if (r2 > 0.0) {
                step.origin_acceleration += to.gm / (r2 * std::sqrt(r2)) * d;
            }
        }
    }
    return step;
}

void take(ParticleRun& run, Outside&& now) {
    run.bodies = std::move(now.bodies);
    run.origin = now.origin;
    run.origin_falls = now.origin_falls;
    run.origin_softening = now.softening;
    run.in_system = now.in_system;
}

/// Whether only how it looks differs: no reason to start again.
bool same_motion(ParticleSystem a, const ParticleSystem& b) {
    a.size = b.size;
    a.brightness = b.brightness;
    return a == b;
}

void start_run(ParticleRun& run, const ParticleSystem& def, u64 id, Outside&& now, f64 time) {
    run = {};
    run.id = id;
    run.def = def;
    run.start_time = time;
    run.time = time;
    if (auto valid = def.validate(); !valid) {
        run.error = valid.error().message;
        return;
    }
    take(run, std::move(now));
    run.first = step_at(run,
                        Outside{.bodies = run.bodies,
                                .origin = run.origin,
                                .origin_falls = run.origin_falls,
                                .softening = run.origin_softening,
                                .in_system = run.in_system},
                        0.0, 1.0);
    run.start = make_particles(def, run.first.pulls);
    run.count = static_cast<u32>(run.start->particles.size());
    run.pulling = run.start->pulling;
}

void advance_run(ParticleRun& run, Outside&& now, f64 time) {
    const f64 step = run.def.step;
    const f64 dt = time - run.time;
    // A hair early counts: ticks and steps that should meet can miss by rounding.
    u64 due = static_cast<u64>(std::max((time - run.start_time) / step + 1e-6, 0.0));
    if (due > run.steps + most_steps_at_once) {
        const f64 skipped = static_cast<f64>(due - run.steps) * step;
        PLATO_LOG_WARN("Particles: {} s passed without them; they go on from where they were",
                       skipped);
        run.start_time += skipped;
        due = run.steps;
    }
    for (u64 n = run.steps + 1; n <= due; ++n) {
        const f64 at = run.start_time + static_cast<f64>(n) * step;
        const f64 t = dt > 0.0 ? std::clamp((at - run.time) / dt, 0.0, 1.0) : 1.0;
        run.pending.push_back(step_at(run, now, dt, t));
    }
    run.steps = std::max(due, run.steps);
    run.last_dt = dt;
    run.time = time;
    take(run, std::move(now));
}

} // namespace

Result<> ParticleHalo::validate() const {
    if (count == 0) {
        return {};
    }
    const InitialCluster sphere{
        .bodies = count, .gm = gm, .scale_radius = scale_radius, .cutoff = cutoff, .seed = 1};
    if (auto valid = sphere.validate(); !valid) {
        return fail(valid.error().code, "halo: {}", valid.error().message);
    }
    if (!color_ok(color)) {
        return fail(ErrorCode::InvalidData, "halo: color must be 0 to 1");
    }
    return {};
}

Result<> ParticleDisk::validate() const {
    if (count == 0) {
        return {};
    }
    if (!(inner >= 0.0 && outer > inner) || !std::isfinite(outer)) {
        return fail(ErrorCode::InvalidData,
                    "disk: inner must be at least 0 and below outer ({}, {})", inner, outer);
    }
    if (!(falloff >= 0.0 && falloff <= 1.9)) {
        return fail(ErrorCode::InvalidData, "disk: falloff must be 0 to 1.9, not {}", falloff);
    }
    if (!(thickness >= 0.0 && dispersion >= 0.0) || !std::isfinite(thickness) ||
        !std::isfinite(dispersion)) {
        return fail(ErrorCode::InvalidData,
                    "disk: thickness and dispersion must be finite and not negative");
    }
    if (!color_ok(inner_color) || !color_ok(outer_color)) {
        return fail(ErrorCode::InvalidData, "disk: colors must be 0 to 1");
    }
    return {};
}

Result<> ParticleCloud::validate() const {
    if (!finite(position) || !finite(velocity) || !finite(normal)) {
        return fail(ErrorCode::InvalidData, "position, velocity and normal must be finite");
    }
    if (!(glm::length(normal) > 1e-9)) {
        return fail(ErrorCode::InvalidData, "normal must not be zero");
    }
    return halo.validate().and_then([this] { return disk.validate(); });
}

Result<> ParticleSystem::validate() const {
    u64 count = 0;
    u64 pulling = 0;
    for (const ParticleCloud& cloud : clouds) {
        if (auto valid = cloud.validate(); !valid) {
            return valid;
        }
        count += u64{cloud.halo.count} + cloud.disk.count;
        pulling += cloud.halo.count;
    }
    if (count == 0 || count > max_particles) {
        return fail(ErrorCode::InvalidData, "a system has 1 to {} particles, not {}", max_particles,
                    count);
    }
    if (const f64 pairs = static_cast<f64>(count) * static_cast<f64>(pulling);
        pairs > max_particle_pairs) {
        return fail(ErrorCode::InvalidData,
                    "{} particles pulled by {} is {:.2g} pairs a step; at most {:.2g}. Give the "
                    "halos fewer",
                    count, pulling, pairs, max_particle_pairs);
    }
    if (!(step > 0.0) || !std::isfinite(step)) {
        return fail(ErrorCode::InvalidData, "step must be above 0 s, not {}", step);
    }
    if (!(softening >= 0.0) || !std::isfinite(softening)) {
        return fail(ErrorCode::InvalidData, "softening must be finite and not negative");
    }
    if (!(size > 0.0F && size <= 64.0F) || !(brightness >= 0.0F && brightness <= 100.0F)) {
        return fail(ErrorCode::InvalidData,
                    "size must be above 0 to 64 pixels, brightness 0 to 100");
    }
    return {};
}

f64 particle_extent(const ParticleSystem& system) noexcept {
    f64 extent = 0.0;
    for (const ParticleCloud& cloud : system.clouds) {
        const f64 halo = cloud.halo.count > 0 ? cloud.halo.scale_radius : 0.0;
        const f64 disk = cloud.disk.count > 0 ? cloud.disk.outer : 0.0;
        extent = std::max(extent, glm::length(cloud.position) + std::max(halo, disk));
    }
    return extent;
}

ParticleStart make_particles(const ParticleSystem& system, const std::vector<ParticlePull>& pulls) {
    ParticleStart start;
    for (const ParticleCloud& cloud : system.clouds) {
        if (cloud.halo.count == 0) {
            continue;
        }
        const ParticleHalo& halo = cloud.halo;
        const u32 color = pack(halo.color);
        for (const StateVector& star : plummer_sphere({.bodies = halo.count,
                                                       .gm = halo.gm,
                                                       .scale_radius = halo.scale_radius,
                                                       .cutoff = halo.cutoff,
                                                       .seed = cloud.seed})) {
            start.particles.push_back({.position = cloud.position + star.position,
                                       .velocity = cloud.velocity + star.velocity,
                                       .gm = halo.gm / halo.count,
                                       .color = color});
        }
    }
    start.pulling = static_cast<u32>(start.particles.size());
    for (const ParticleCloud& cloud : system.clouds) {
        make_disk(cloud, system.softening, pulls, start.particles);
    }
    return start;
}

std::vector<ParticleStep> ParticleRun::take(f64 alpha) {
    const f64 reached = std::floor(steps_ahead(alpha) + 1e-6);
    const usize count_now = std::min(static_cast<usize>(std::max(reached, 0.0)), pending.size());
    const auto end = pending.begin() + static_cast<std::ptrdiff_t>(count_now);
    std::vector<ParticleStep> taken(std::make_move_iterator(pending.begin()),
                                    std::make_move_iterator(end));
    pending.erase(pending.begin(), end);
    return taken;
}

dvec3 pull_of(const ParticleStep& step, const dvec3& position) noexcept {
    dvec3 total = -step.origin_acceleration;
    for (const ParticlePull& pull : step.pulls) {
        const dvec3 d = pull.position - position;
        total += sphere_pull(pull.gm, pull.radius, glm::length(d)) * d;
    }
    return total;
}

namespace {

void update_runs(ecs::World& world, f64 time, bool advance) {
    ecs::Registry& registry = world.registry();
    auto* runs = world.resources().find<ParticleRuns>();
    if (runs == nullptr) {
        runs = &world.resources().emplace<ParticleRuns>();
    }
    std::erase_if(runs->runs, [&](const auto& entry) {
        const auto* id = registry.valid(entry.first) && registry.all_of<ParticleSystem>(entry.first)
                             ? registry.try_get<ParticleRunId>(entry.first)
                             : nullptr;
        return id == nullptr || id->id != entry.second.id;
    });
    std::vector<ecs::Entity> entities;
    for (const ecs::Entity entity : registry.view<ParticleSystem>()) {
        entities.push_back(entity);
    }
    std::ranges::sort(entities);
    for (const ecs::Entity entity : entities) {
        const ParticleSystem& def = registry.get<ParticleSystem>(entity);
        ParticleRun& run = runs->runs[entity];
        const f64 hair = 1e-9 * std::max(1.0, std::abs(time));
        if (run.id == 0 || time < run.time - hair || !same_motion(run.def, def)) {
            const u64 id = runs->next_id++;
            start_run(run, def, id, look_around(registry, entity, time), time);
            registry.emplace_or_replace<ParticleRunId>(entity, id);
            if (!run.error.empty()) {
                PLATO_LOG_ERROR("Particles: {}", run.error);
            }
            continue;
        }
        run.def.size = def.size;
        run.def.brightness = def.brightness;
        if (advance && run.error.empty() && time > run.time + hair) {
            advance_run(run, look_around(registry, entity, time), time);
        }
    }
}

} // namespace

void update_particles(ecs::World& world, f64 time) {
    update_runs(world, time, true);
}

void start_particles(ecs::World& world, f64 time) {
    update_runs(world, time, false);
}

WarpLimit particle_warp_limit(const ecs::World& world) {
    WarpLimit limit;
    const auto* runs = world.resources().find<ParticleRuns>();
    if (runs == nullptr) {
        return limit;
    }
    for (const auto& [entity, run] : runs->runs) {
        if (!run.error.empty()) {
            continue;
        }
        const f64 steps = std::min(particle_tick_budget / std::max(run.work_per_step(), 1.0),
                                   max_particle_steps_per_tick);
        const auto* name = world.registry().try_get<ecs::Name>(entity);
        limit.tighten({.longest_tick = steps * run.def.step,
                       .what = std::format("{}'s particles",
                                           name != nullptr ? name->value : std::string("?"))});
    }
    return limit;
}

Result<> register_particle_types(reflect::TypeRegistry& types) {
    for (auto added : {types.add<ParticleHalo>("plato.ParticleHalo"),
                       types.add<ParticleDisk>("plato.ParticleDisk"),
                       types.add<ParticleCloud>("plato.ParticleCloud"),
                       types.add<ParticleSystem>("plato.ParticleSystem")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> add_particle_components(ecs::ComponentTypes& components) {
    return components.add<ParticleSystem>();
}

void add_particle_systems(ecs::Schedule& schedule) {
    schedule.add(ecs::Phase::PostSim, "Particles",
                 [](ecs::World& world, const ecs::SystemContext& context) {
                     update_particles(world, context.time + context.dt);
                 });
}

} // namespace plato::sim
