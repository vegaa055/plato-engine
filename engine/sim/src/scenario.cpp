#include <plato/core/id.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/cluster.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/rails.hpp>
#include <plato/sim/scenario.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <utility>
#include <vector>

namespace plato::sim {

namespace {

/// Whether `value` is a whole number of `tick`s (to a part in a billion).
bool whole_ticks(f64 value, f64 tick) {
    const f64 count = std::round(value / tick);
    return count >= 1.0 && std::abs(count * tick - value) <= 1e-9 * value;
}

std::string describe(const ecs::Registry& registry, ecs::Entity entity) {
    if (const auto* name = registry.try_get<ecs::Name>(entity)) {
        return std::format("'{}'", name->value);
    }
    return std::format("entity {}", static_cast<u32>(entity));
}

f64 gm_of(const ecs::Registry& registry, ecs::Entity entity) {
    const auto* source = registry.try_get<GravitySource>(entity);
    return source != nullptr ? source->gm : 0.0;
}

/// The velocity an entity's components give it, in its parent's axes.
dvec3 own_velocity(const ecs::Registry& registry, ecs::Entity entity, f64 time) {
    if (const auto* affected = registry.try_get<GravityAffected>(entity)) {
        return affected->velocity;
    }
    if (const auto* coast = registry.try_get<Coast>(entity)) {
        return coast->velocity;
    }
    if (const auto* frame = registry.try_get<ReferenceFrame>(entity)) {
        return frame->velocity;
    }
    if (const auto* orbit = registry.try_get<Orbit>(entity)) {
        const f64 gm = orbit_gm(registry, entity);
        if (gm > 0.0) {
            return state_of(orbit->elements, gm, time - orbit->epoch).velocity;
        }
    }
    return dvec3(0.0);
}

/// A field of a CSV line: quoted if it has to be.
std::string csv_field(std::string_view text) {
    if (text.find_first_of(",\"\n\r") == std::string_view::npos) {
        return std::string(text);
    }
    std::string quoted = "\"";
    for (const char c : text) {
        quoted += c;
        if (c == '"') {
            quoted += '"';
        }
    }
    return quoted + "\"";
}

/// Places the initial orbits (apply_initial_orbits), all worked out before any is applied.
///
/// A body's elements give the orbit of the centre of mass of it and its satellites (the
/// siblings whose initial orbits go round it, and theirs): as an ephemeris gives the
/// Earth-Moon barycentre's orbit about the Sun, not the Earth's. Each satellite's
/// elements give its orbit about the body, and the body is moved back by the satellite's
/// share of the mass, so the centre of mass keeps its orbit. A body with no initial orbit
/// stays where its file puts it, whatever goes round it.
class OrbitPlacer {
public:
    explicit OrbitPlacer(ecs::Registry& registry)
        : registry_(registry) {}

    Result<> place_all() {
        for (const ecs::Entity entity : registry_.view<InitialOrbit>()) {
            auto link = link_of(entity);
            if (!link) {
                return std::unexpected(std::move(link.error()));
            }
            links_.emplace(entity, *link);
        }
        for (const auto& [entity, link] : links_) {
            if (link.sibling) {
                satellites_[link.about].push_back(entity);
            }
        }
        for (const auto& [entity, link] : links_) {
            // Up through the siblings each goes round: a circle never ends.
            ecs::Entity at = entity;
            for (usize climbed = 0; at != ecs::null_entity; ++climbed) {
                const auto next = links_.find(at);
                if (next == links_.end() || !next->second.sibling) {
                    break;
                }
                if (climbed > links_.size()) {
                    return fail(ErrorCode::InvalidData,
                                "{}: its initial orbit goes round in a circle of siblings",
                                describe(registry_, entity));
                }
                at = next->second.about;
            }
        }
        for (auto& [entity, link] : links_) {
            const f64 gm = gm_of(registry_, link.about) + mass_of(entity);
            if (!(gm > 0.0)) {
                return fail(ErrorCode::InvalidData,
                            "{}: nothing to go round: neither it nor {} has a "
                            "plato.GravitySource gm",
                            describe(registry_, entity), describe(registry_, link.about));
            }
            link.relative = state_of(registry_.get<InitialOrbit>(entity).elements, gm);
        }
        std::vector<std::pair<ecs::Entity, StateVector>> placed;
        for (const auto& [entity, link] : links_) {
            placed.emplace_back(entity, state_of_body(entity));
        }
        for (const auto& [entity, state] : placed) {
            registry_.get<ecs::Transform>(entity).position = state.position;
            if (auto* affected = registry_.try_get<GravityAffected>(entity)) {
                affected->velocity = state.velocity;
            } else {
                registry_.get<Coast>(entity).velocity = state.velocity;
            }
            registry_.remove<InitialOrbit>(entity);
        }
        return {};
    }

private:
    struct Link {
        ecs::Entity about = ecs::null_entity; ///< what it goes round
        bool sibling = false;                 ///< about is a sibling, not the parent
        StateVector relative = {};            ///< its centre of mass, from about
    };

    Result<Link> link_of(ecs::Entity entity) const {
        if (!registry_.all_of<ecs::Transform>(entity) ||
            !registry_.any_of<GravityAffected, Coast>(entity)) {
            return fail(ErrorCode::InvalidData,
                        "{}: an initial orbit needs plato.Transform, and plato.GravityAffected "
                        "or plato.Coast for its velocity",
                        describe(registry_, entity));
        }
        const ecs::Entity parent = ecs::parent_of(registry_, entity);
        const std::string& around = registry_.get<InitialOrbit>(entity).around;
        if (around.empty()) {
            if (parent == ecs::null_entity) {
                return fail(ErrorCode::InvalidData,
                            "{}: an initial orbit about its parent, but it has none (name a "
                            "sibling in \"around\")",
                            describe(registry_, entity));
            }
            return Link{.about = parent};
        }
        ecs::Entity found = ecs::null_entity;
        u32 count = 0;
        for (auto [each, name] : registry_.view<ecs::Name>().each()) {
            if (each != entity && name.value == around &&
                ecs::parent_of(registry_, each) == parent) {
                found = each;
                ++count;
            }
        }
        if (count != 1) {
            return fail(ErrorCode::InvalidData, "{}: {} siblings named '{}' to go round, not 1",
                        describe(registry_, entity), count, around);
        }
        return Link{.about = found, .sibling = true};
    }

    /// The gm of a body and all that goes round it.
    f64 mass_of(ecs::Entity entity) {
        if (const auto found = masses_.find(entity); found != masses_.end()) {
            return found->second;
        }
        f64 gm = gm_of(registry_, entity);
        if (const auto found = satellites_.find(entity); found != satellites_.end()) {
            for (const ecs::Entity satellite : found->second) {
                gm += mass_of(satellite);
            }
        }
        masses_.emplace(entity, gm);
        return gm;
    }

    /// Where a body itself is, and how it moves, in its parent's axes.
    StateVector state_of_body(ecs::Entity entity) {
        if (const auto found = states_.find(entity); found != states_.end()) {
            return found->second;
        }
        StateVector state;
        if (const auto link = links_.find(entity); link == links_.end()) {
            state.position = registry_.get<ecs::Transform>(entity).position;
            state.velocity = own_velocity(registry_, entity, 0.0);
        } else {
            const StateVector centre =
                link->second.sibling ? state_of_body(link->second.about) : StateVector{};
            state.position = centre.position + link->second.relative.position;
            state.velocity = centre.velocity + link->second.relative.velocity;
            const f64 total = mass_of(entity);
            const auto satellites = satellites_.find(entity);
            if (total > 0.0 && satellites != satellites_.end()) {
                for (const ecs::Entity satellite : satellites->second) {
                    const f64 share = mass_of(satellite) / total;
                    const StateVector& away = links_.at(satellite).relative;
                    state.position -= share * away.position;
                    state.velocity -= share * away.velocity;
                }
            }
        }
        states_.emplace(entity, state);
        return state;
    }

    ecs::Registry& registry_;
    std::map<ecs::Entity, Link> links_;
    std::map<ecs::Entity, std::vector<ecs::Entity>> satellites_;
    std::map<ecs::Entity, f64> masses_;
    std::map<ecs::Entity, StateVector> states_;
};

} // namespace

// --- Definitions ---------------------------------------------------------------------

Result<> InitialOrbit::validate() const {
    if (auto valid = elements.validate(); !valid) {
        return fail(valid.error().code, "elements: {}", valid.error().message);
    }
    return {};
}

f64 ScenarioDef::tick_length() const noexcept {
    return tick > 0.0 ? tick : normal_tick;
}

Result<> ScenarioDef::validate() const {
    if (!(duration > 0.0) || !std::isfinite(duration)) {
        return fail(ErrorCode::InvalidData, "duration must be above 0 s, not {}", duration);
    }
    if (!(tick >= 0.0) || !std::isfinite(tick)) {
        return fail(ErrorCode::InvalidData, "tick must be 0 (normal) or more s, not {}", tick);
    }
    const f64 length = tick_length();
    if (!whole_ticks(duration, length)) {
        return fail(ErrorCode::InvalidData, "duration {} s is not a whole number of {} s ticks",
                    duration, length);
    }
    if (!(record.every >= 0.0) || !std::isfinite(record.every)) {
        return fail(ErrorCode::InvalidData, "record.every must be 0 or more s, not {}",
                    record.every);
    }
    if (record.every > 0.0 && !whole_ticks(record.every, length)) {
        return fail(ErrorCode::InvalidData, "record.every {} s is not a whole number of {} s ticks",
                    record.every, length);
    }
    for (const auto& list : {record.bodies, record.systems}) {
        for (const std::string& name : list) {
            if (name.empty()) {
                return fail(ErrorCode::InvalidData, "record: an empty name");
            }
        }
    }
    if (auto valid = world.validate(); !valid) {
        return fail(valid.error().code, "world: {}", valid.error().message);
    }
    return {};
}

Result<> register_scenario_types(reflect::TypeRegistry& types) {
    for (auto added : {types.add<InitialOrbit>("plato.InitialOrbit"),
                       types.add<ScenarioDef>("plato.Scenario")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return register_cluster_types(types);
}

Result<> add_scenario_components(ecs::ComponentTypes& components) {
    return components.add<InitialOrbit>().and_then(
        [&components] { return components.add<InitialCluster>(); });
}

// --- Worlds --------------------------------------------------------------------------

Result<> apply_initial_orbits(ecs::World& world) {
    std::vector<ecs::Entity> placed;
    for (const ecs::Entity entity : world.registry().view<InitialOrbit>()) {
        placed.push_back(entity);
    }
    OrbitPlacer placer(world.registry());
    if (auto done = placer.place_all(); !done) {
        return done;
    }
    for (const ecs::Entity entity : placed) {
        // No streak from where the file had it.
        const ecs::Transform local = world.registry().get<ecs::Transform>(entity);
        ecs::teleport(world, entity, local);
    }
    return {};
}

StateVector world_state(const ecs::World& world, ecs::Entity entity, f64 time) {
    const ecs::Registry& registry = world.registry();
    StateVector state{.position = registry.get<ecs::Transform>(entity).position,
                      .velocity = own_velocity(registry, entity, time)};
    ecs::Entity parent = ecs::parent_of(registry, entity);
    // Up to the nearest frame, through any parents that are not frames.
    while (parent != ecs::null_entity && !registry.all_of<ReferenceFrame>(parent)) {
        const ecs::Transform& local = registry.get<ecs::Transform>(parent);
        state.position = ecs::transform_point(local, state.position);
        state.velocity = local.rotation * (local.scale * state.velocity);
        parent = ecs::parent_of(registry, parent);
    }
    return world.resources().get<Frames>().state(state, parent, ecs::null_entity);
}

Result<ecs::Entity> find_named(const ecs::World& world, std::string_view name) {
    ecs::Entity found = ecs::null_entity;
    u32 count = 0;
    for (auto [entity, each] : world.registry().view<ecs::Name>().each()) {
        if (each.value == name) {
            found = entity;
            ++count;
        }
    }
    if (count != 1) {
        return fail(ErrorCode::NotFound, "{} entities named '{}', not 1", count, name);
    }
    return found;
}

Result<u64> state_hash(const ecs::World& world, const ecs::ComponentTypes& components, f64 time) {
    auto saved = ecs::save_world(world, components);
    if (!saved) {
        return std::unexpected(std::move(saved.error()));
    }
    saved->time = time;
    auto text = reflect::to_json(components.types(), *saved);
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    return hash_fnv1a_64(*text);
}

// --- Runs ----------------------------------------------------------------------------

ScenarioRun::~ScenarioRun() = default;

Result<std::unique_ptr<ScenarioRun>> ScenarioRun::start(const ScenarioDef& scenario,
                                                        const RunContext& context) {
    if (context.components == nullptr) {
        return fail(ErrorCode::InvalidArgument, "a run needs the component types");
    }
    if (auto valid = scenario.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    std::unique_ptr<ScenarioRun> run(new ScenarioRun());
    run->components_ = context.components;
    run->jobs_ = context.jobs;
    run->start_time_ = scenario.world.time;
    run->tick_ = scenario.tick_length();
    run->ticks_ = static_cast<u64>(std::llround(scenario.duration / run->tick_));
    run->every_ = scenario.record.every > 0.0
                      ? static_cast<u64>(std::llround(scenario.record.every / run->tick_))
                      : 1;

    ecs::World& world = run->world_;
    init_frames(world);
    init_gravity(world);
    ecs::Schedule& schedule = run->schedule_;
    ecs::add_transform_systems(schedule);
    add_frame_systems(schedule);
    add_rail_systems(schedule);
    add_gravity_systems(schedule);
    schedule.set_jobs(context.jobs);

    std::vector<std::string>& skipped = run->skipped_;
    ecs::SpawnContext spawning{.components = context.components, .assets = context.assets};
    if (context.skip_unknown) {
        spawning.skip_unknown = [&skipped, &context](std::string_view type) {
            if (type.starts_with("plato.") &&
                std::ranges::find(context.harmless, type) == context.harmless.end()) {
                return false;
            }
            if (std::find(skipped.begin(), skipped.end(), type) == skipped.end()) {
                skipped.emplace_back(type);
            }
            return true;
        };
    }
    if (auto spawned = ecs::spawn_world(world, scenario.world, spawning); !spawned) {
        return std::unexpected(std::move(spawned.error()));
    }
    if (auto made = apply_initial_clusters(world, *context.components); !made) {
        return std::unexpected(std::move(made.error()));
    }
    if (context.prepare) {
        if (auto prepared = context.prepare(world, run->start_time_); !prepared) {
            return std::unexpected(std::move(prepared.error()));
        }
    }
    place_on_rails(world, run->start_time_);
    if (auto placed = apply_initial_orbits(world); !placed) {
        return std::unexpected(std::move(placed.error()));
    }
    // The frames and world transforms of the start, for the first row.
    const ecs::SystemContext settle{.normal_dt = normal_tick, .time = run->start_time_};
    schedule.run(ecs::Phase::PostSim, world, settle);
    start_gravity(world, run->start_time_, context.jobs);

    for (const std::string& name : scenario.record.bodies) {
        auto body = find_named(world, name);
        if (!body) {
            return fail(body.error().code, "record.bodies: {}", body.error().message);
        }
        run->bodies_.push_back(*body);
        run->body_names_.push_back(name);
    }
    if (!scenario.record.relative_to.empty()) {
        auto origin = find_named(world, scenario.record.relative_to);
        if (!origin) {
            return fail(origin.error().code, "record.relative_to: {}", origin.error().message);
        }
        run->relative_to_ = *origin;
    }
    auto& runs = world.resources().get<GravityRuns>().runs;
    for (const std::string& name : scenario.record.systems) {
        auto system = find_named(world, name);
        if (!system) {
            return fail(system.error().code, "record.systems: {}", system.error().message);
        }
        const auto found = runs.find(*system);
        if (found == runs.end() || found->second.affected.empty() || !found->second.error.empty()) {
            return fail(ErrorCode::InvalidData,
                        "record.systems: '{}' is not a gravity system with bodies that move{}",
                        name,
                        found != runs.end() && !found->second.error.empty()
                            ? std::format(" ({})", found->second.error)
                            : std::string());
        }
        run->systems_.push_back(*system);
        run->system_names_.push_back(name);
        run->start_totals_.push_back(measure_gravity(found->second, context.jobs));
    }
    return run;
}

void ScenarioRun::step() {
    if (done()) {
        return;
    }
    const ecs::SystemContext context{
        .dt = tick_, .normal_dt = normal_tick, .time = time(), .tick = ticks_run_};
    schedule_.run(ecs::Phase::Sim, world_, context);
    schedule_.run(ecs::Phase::PostSim, world_, context);
    ++ticks_run_;
}

bool ScenarioRun::due() const noexcept {
    return ticks_run_ % every_ == 0;
}

f64 ScenarioRun::time() const noexcept {
    // A count of ticks, not a sum: no drift however long the run.
    return start_time_ + static_cast<f64>(ticks_run_) * tick_;
}

std::string ScenarioRun::csv_header() const {
    std::string header = "time_s";
    for (const std::string& name : body_names_) {
        for (const char* column : {"x_m", "y_m", "z_m", "vx_mps", "vy_mps", "vz_mps"}) {
            header += ',' + csv_field(std::format("{}.{}", name, column));
        }
    }
    for (const std::string& name : system_names_) {
        for (const char* column : {"energy_drift", "momentum_drift", "angular_momentum_drift"}) {
            header += ',' + csv_field(std::format("{}.{}", name, column));
        }
    }
    return header + '\n';
}

Result<std::vector<Drift>> ScenarioRun::drifts() {
    std::vector<Drift> result;
    auto& runs = world_.resources().get<GravityRuns>().runs;
    for (usize i = 0; i < systems_.size(); ++i) {
        const auto found = runs.find(systems_[i]);
        if (found == runs.end() || !found->second.error.empty()) {
            return fail(ErrorCode::InvalidData, "'{}' has stopped{}", system_names_[i],
                        found != runs.end() ? std::format(": {}", found->second.error)
                                            : std::string());
        }
        result.push_back(drift_between(start_totals_[i], measure_gravity(found->second, jobs_)));
    }
    return result;
}

std::vector<TreeError> ScenarioRun::tree_errors(usize samples) {
    std::vector<TreeError> result;
    auto& runs = world_.resources().get<GravityRuns>().runs;
    for (const ecs::Entity system : systems_) {
        const auto found = runs.find(system);
        result.push_back(found != runs.end() ? tree_error(found->second, samples, jobs_)
                                             : TreeError{});
    }
    return result;
}

Result<std::string> ScenarioRun::csv_row() {
    const f64 now = time();
    std::string row = std::format("{}", now);
    const StateVector origin =
        relative_to_ != ecs::null_entity ? world_state(world_, relative_to_, now) : StateVector{};
    for (const ecs::Entity body : bodies_) {
        if (!world_.registry().valid(body)) {
            return fail(ErrorCode::NotFound, "a recorded body is gone");
        }
        const StateVector state = world_state(world_, body, now);
        const dvec3 x = state.position - origin.position;
        const dvec3 v = state.velocity - origin.velocity;
        row += std::format(",{},{},{},{},{},{}", x.x, x.y, x.z, v.x, v.y, v.z);
    }
    auto drift = drifts();
    if (!drift) {
        return std::unexpected(std::move(drift.error()));
    }
    for (const Drift& each : *drift) {
        row += std::format(",{},{},{}", each.energy, each.momentum, each.angular_momentum);
    }
    return row + '\n';
}

Result<u64> ScenarioRun::hash() const {
    return state_hash(world_, *components_, time());
}

} // namespace plato::sim
