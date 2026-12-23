// Scenarios: a world, and how to run it (ADR 0025).
//
// A plato.Scenario holds a world file (ecs/world_file.hpp) and what to do with it: how
// long to run it, in ticks of what length, and what to record. The sandbox opens one as
// its scene (`sandbox --scenario FILE`); simrun runs one without a window and writes what
// it records as CSV (`simrun FILE --out run.csv`). The same file, the same simulation:
//
//   {
//     "$type": "plato.Scenario@1",
//     "$id": "scenarios.sun_earth_moon",
//     "duration": 31557600,                    // s
//     "tick": 3600,                            // s; 0 or left out: the normal tick
//     "record": { "every": 86400, "bodies": ["Earth", "Moon"], "relative_to": "Sun",
//                 "systems": ["solar system"] },
//     "world": { "entities": [ ... ] }         // a plato.World, without "$type"
//   }
//
// Bodies come from prefabs (`"prefab": "body.earth"`) and start where plato.InitialOrbit
// puts them: on an orbit, given by its elements, about the parent or a sibling. A star
// cluster is one entity with a plato.InitialCluster (cluster.hpp). A run
// spends a tick as the sandbox would at that time warp (ADR 0024): gravity takes the
// steps its integrators say, orbits and coasting craft are exact.
//
// A run that records writes one row each `every` seconds: the time, each body's position
// and velocity (in the world's axes, from `relative_to` or the world's origin), and each
// gravity system's energy and momentum drift since the start. Numbers are written in
// full, so reading them back gives the same doubles. The same scenario gives the same
// rows and the same state hash, bit for bit, with jobs or without.
//
// Components of types a program does not know (the sandbox's models, in simrun) can be
// skipped on loading: rendering only observes the simulation. Unknown plato.* types are
// still an error (a typo, a newer file, or something the program would have to simulate),
// but for those it names as harmless to leave out.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/sim/diagnostics.hpp>
#include <plato/sim/gravity_tree.hpp>
#include <plato/sim/orbit.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace plato {
class JobSystem;
}

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::assets {
class AssetRegistry;
}

namespace plato::sim {

/// plato.InitialOrbit: where an entity starts, given as an orbit. Applied once, when a
/// world is loaded (apply_initial_orbits), and then removed: from there on the entity
/// moves as its other components say.
///
/// The orbit is about `around`, a sibling's name (its parent's child), or the parent
/// itself if empty. The elements are those at the world's time, in the parent's axes. It
/// sets the entity's position, and its plato.GravityAffected or plato.Coast velocity.
///
/// The elements are those of the centre of mass of the entity and its satellites (the
/// siblings whose initial orbits go round it, and theirs), as an ephemeris gives the
/// Earth-Moon barycentre's orbit; the gm is that of what it goes round plus all of theirs
/// (plato.GravitySource). A satellite goes round the entity itself, and moves it back by
/// its share of the mass, so the centre of mass keeps its orbit. A sibling with no initial
/// orbit stays where it is, whatever goes round it (ADR 0025).
struct InitialOrbit {
    std::string around;
    OrbitalElements elements{};

    [[nodiscard]] Result<> validate() const;
    bool operator==(const InitialOrbit&) const = default;
};

/// What a run records, once each `every` seconds.
struct RecordDef {
    f64 every = 0.0;                  ///< s; a whole number of ticks; 0: every tick
    std::vector<std::string> bodies;  ///< entities, by name: their position and velocity
    std::string relative_to;          ///< an entity by name; empty: the world's origin
    std::vector<std::string> systems; ///< plato.GravitySystem entities: their drift
    bool operator==(const RecordDef&) const = default;
};

/// plato.Scenario: a world, and how to run it.
struct ScenarioDef {
    f64 duration = 0.0; ///< s, from the world's time; a whole number of ticks
    f64 tick = 0.0;     ///< s; 0: the normal tick (normal_tick)
    RecordDef record;
    ecs::WorldDef world;

    /// The tick it runs in, s.
    [[nodiscard]] f64 tick_length() const noexcept;
    /// Duration positive and finite; tick not negative; duration and `every` whole
    /// numbers of ticks; names not empty; the world valid.
    [[nodiscard]] Result<> validate() const;
};

/// The normal tick, s: the sandbox's at x1.
inline constexpr f64 normal_tick = 1.0 / 60.0;

/// Registers plato.InitialOrbit, plato.InitialCluster (cluster.hpp) and plato.Scenario
/// (ecs::register_types and sim::register_types first).
[[nodiscard]] Result<> register_scenario_types(reflect::TypeRegistry& types);
/// Lets world files hold plato.InitialOrbit and plato.InitialCluster.
[[nodiscard]] Result<> add_scenario_components(ecs::ComponentTypes& components);

/// Places every entity with a plato.InitialOrbit, all worked out before any is moved, and
/// removes the component. Fails, placing nothing, if a sibling is missing or not unique, the
/// orbits go round in a circle, there is no gm to go round, or an entity has nothing to
/// hold its velocity.
[[nodiscard]] Result<> apply_initial_orbits(ecs::World& world);

/// An entity's position and velocity in the world's axes, from its origin: its own, and
/// its frames' motion. Velocity from plato.GravityAffected, plato.Coast, plato.Orbit or
/// plato.ReferenceFrame; none: at rest in its parent. Needs the world's Frames up to date
/// (PostSim). Exact for entities in frames; a turning parent that is not a frame is taken
/// as still.
[[nodiscard]] StateVector world_state(const ecs::World& world, ecs::Entity entity, f64 time);

/// The one entity named `name` (ecs::Name), or why there is none.
[[nodiscard]] Result<ecs::Entity> find_named(const ecs::World& world, std::string_view name);

/// A hash of a world's whole saved state at `time` (ecs::save_world): equal hashes, the
/// same state, bit for bit.
[[nodiscard]] Result<u64> state_hash(const ecs::World& world, const ecs::ComponentTypes& components,
                                     f64 time);

/// What a run needs.
struct RunContext {
    const ecs::ComponentTypes* components = nullptr; ///< what the world may hold
    assets::AssetRegistry* assets = nullptr;         ///< where prefabs are found; may be null
    JobSystem* jobs = nullptr;                       ///< null: everything on this thread
    /// Called with the world as it was read and its time, before orbits are placed: for
    /// places that come from elsewhere (astro::apply_initial_ephemerides). May be empty.
    std::function<Result<>(ecs::World& world, f64 time)> prepare = {};
    /// Skip components of unknown types other than plato.*, naming them in skipped().
    bool skip_unknown = false;
    /// The plato.* types that may be skipped too: ones that change nothing this program
    /// simulates. Any other is refused, since leaving it out would change the result.
    std::vector<std::string> harmless = {};
};

/// A scenario being run, a tick at a time.
class ScenarioRun {
public:
    /// Loads the scenario's world and sets it going.
    [[nodiscard]] static Result<std::unique_ptr<ScenarioRun>> start(const ScenarioDef& scenario,
                                                                    const RunContext& context);

    ScenarioRun(const ScenarioRun&) = delete;
    ScenarioRun& operator=(const ScenarioRun&) = delete;
    ~ScenarioRun();

    /// Runs the next tick. Does nothing once done().
    void step();
    [[nodiscard]] bool done() const noexcept { return ticks_run_ == ticks_; }
    /// Whether to record a row now: at the start, then each `every`.
    [[nodiscard]] bool due() const noexcept;

    [[nodiscard]] u64 ticks() const noexcept { return ticks_; }
    [[nodiscard]] u64 ticks_run() const noexcept { return ticks_run_; }
    /// Simulated time now, s.
    [[nodiscard]] f64 time() const noexcept;
    [[nodiscard]] ecs::World& world() noexcept { return world_; }
    [[nodiscard]] const ecs::World& world() const noexcept { return world_; }
    /// Unknown component types skipped while loading (RunContext::skip_unknown), each once.
    [[nodiscard]] const std::vector<std::string>& skipped() const noexcept { return skipped_; }

    /// The CSV's first line: the columns' names, with units.
    [[nodiscard]] std::string csv_header() const;
    /// A row of what is recorded, now (ending in a newline).
    [[nodiscard]] Result<std::string> csv_row();
    /// The drift of each recorded system since the start, now, in `record.systems` order.
    [[nodiscard]] Result<std::vector<Drift>> drifts();
    /// How far each recorded system's Barnes-Hut tree is from the direct sum, now
    /// (tree_error()); no samples for one that uses the direct sum.
    [[nodiscard]] std::vector<TreeError> tree_errors(usize samples = 512);
    /// state_hash() now.
    [[nodiscard]] Result<u64> hash() const;

private:
    ScenarioRun() = default;

    ecs::World world_;
    ecs::Schedule schedule_;
    const ecs::ComponentTypes* components_ = nullptr;
    JobSystem* jobs_ = nullptr;
    f64 start_time_ = 0.0;
    f64 tick_ = 0.0;
    u64 ticks_ = 0;
    u64 every_ = 1; ///< ticks
    u64 ticks_run_ = 0;
    std::vector<ecs::Entity> bodies_;
    ecs::Entity relative_to_ = ecs::null_entity;
    std::vector<ecs::Entity> systems_;
    std::vector<SystemTotals> start_totals_; ///< by recorded system
    std::vector<std::string> body_names_, system_names_;
    std::vector<std::string> skipped_;
};

} // namespace plato::sim
