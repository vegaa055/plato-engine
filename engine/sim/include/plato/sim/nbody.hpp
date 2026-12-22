// N-body systems in a world (ADR 0021).
//
// An entity with plato.GravitySystem holds an N-body system: its direct children are
// the bodies, in its coordinates (their Transform positions). A child with
// plato.GravitySource pulls the others; one with plato.GravityAffected is moved by them,
// carrying its velocity there. A body with both is a full member (stars in a cluster);
// a source alone is held where it is, or goes round on rails if it has a plato.Orbit
// (rails.hpp); an affected body alone is a test particle (a spacecraft, a ring particle)
// that feels but does not pull.
//
// Each tick, "Gravity" (Sim) gathers each system's bodies, advances them with the
// system's integrator (plato.IntegratorDef, inline) and writes their positions and
// velocities back. Sources pull each other and the test particles directly (O(N M),
// gravity.hpp), or through a Barnes-Hut tree if the system has a `theta` (O(N log N),
// gravity_tree.hpp), across the job system when there is enough work. Systems do not pull
// each other: a system is the whole of what its bodies feel.
//
// With a plato.GravityProbe beside it, "Gravity" also measures the system as it runs: its
// energy and momenta, and how far they drift (diagnostics.hpp). Measuring changes nothing
// in the run.
//
// Time warp (ADR 0024): a tick may span many normal ones. The steps do not grow with it.
// Up to `warp_after` steps a tick, `integrator` takes the very steps it would have taken
// in normal ticks, with the same result, bit for bit. Beyond that `warp_integrator` takes
// over, with longer steps at a known cost in accuracy, or adaptive ones. The choice
// depends on the tick's length alone. gravity_warp_limit() says how long a tick the
// systems can take.
//
// Do not give a body another way to move (a velocity some other system integrates): the
// two would both move it.
#pragma once

#include <plato/core/result.hpp>
#include <plato/ecs/world.hpp>
#include <plato/sim/diagnostics.hpp>
#include <plato/sim/gravity.hpp>
#include <plato/sim/gravity_tree.hpp>
#include <plato/sim/integrators.hpp>
#include <plato/sim/orbit.hpp>
#include <plato/sim/time_warp.hpp>

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace plato {
class JobSystem;
}

namespace plato::ecs {
class ComponentTypes;
class Schedule;
} // namespace plato::ecs

namespace plato::sim {

/// plato.GravitySystem: an N-body system of this entity's children.
struct GravitySystem {
    IntegratorDef integrator{.method = "leapfrog"};
    /// Plummer softening, m: no pull grows past what it is at this distance. 0: none
    /// (point masses; close passes need small steps).
    f64 softening = 0.0;
    /// The Barnes-Hut opening angle, 0 to max_theta. 0: the direct sum, exact and O(N^2).
    /// 0.5 is a few parts in 10^4 off it. Systems of fewer sources than tree_sources use
    /// the direct sum anyway: it is faster there.
    f64 theta = 0.0;
    /// Used instead of `integrator` in ticks that would take more than `warp_after` of its
    /// steps (time warp). Adaptive, or with a max_step: how long its steps may get. Not
    /// used if `integrator` is itself adaptive.
    IntegratorDef warp_integrator{.method = "dormand_prince45"};
    u32 warp_after = 8; ///< steps; at least 1

    /// The integrators valid, the warp one adaptive or with a max_step; softening finite
    /// and not negative; theta 0 to max_theta; warp_after at least 1.
    [[nodiscard]] Result<> validate() const;
};

/// The fewest sources a tree is used for: about where it starts to be faster (ADR 0033).
inline constexpr usize tree_sources = 1000;

/// plato.GravitySource: pulls its system's other bodies.
struct GravitySource {
    f64 gm = 0.0; ///< m^3/s^2 (G times the mass): constants::gm_earth, say
    /// Of its surface, m: where the path of something coasting (plato.Coast) ends. 0: a
    /// point. Gravity itself takes every source as a point.
    f64 radius = 0.0;

    /// Both finite and not negative.
    [[nodiscard]] Result<> validate() const;
};

/// plato.GravityAffected: moved by its system's gravity. Its position is its Transform's.
struct GravityAffected {
    dvec3 velocity{0.0}; ///< m/s, in its system's axes

    /// Finite.
    [[nodiscard]] Result<> validate() const;
};

/// A system's run: its integrator (keeping Dormand–Prince's step) and its working
/// memory. Derived, never saved.
struct GravityRun {
    Integrator integrator;
    IntegratorDef def; ///< what `integrator` was made from
    Integrator warp_integrator;
    IntegratorDef warp_def;
    bool warping = false;              ///< the latest tick used warp_integrator
    f64 last_dt = 0.0;                 ///< the latest tick's length, s (0: none yet)
    std::string error;                 ///< why the system does not move, if it does not
    std::vector<ecs::Entity> affected; ///< the state's bodies, in child order
    std::vector<ecs::Entity> sources;  ///< the field's sources, in child order
    std::vector<i64> source_body;      ///< each source's index in the state, or -1 (held)
    /// A held source on rails: its orbit is evaluated at each stage of a step, so the bodies
    /// feel it where it is then.
    struct Rail {
        usize source = 0;
        OrbitalElements elements;
        f64 gm = 0.0;
        f64 epoch = 0.0;

        bool operator==(const Rail&) const = default;
    };
    std::vector<Rail> rails;
    ParticleState state;
    GravitySources field;
    StepStats last; ///< the latest tick's steps
    f64 softening = 0.0;
    f64 theta = 0.0; ///< 0 when the sources are too few for a tree
    GravityTree tree;
    u64 pulls = 0; ///< of a source on a body, or as much work, in the latest evaluation
    std::optional<TreeError> compared; ///< the latest tree_error(), for a tool to show
    /// Counts the times something other than gravity changed the system: a body joining,
    /// leaving or moved by hand, a gm, a rail or the softening edited. What gravity keeps is only
    /// kept within one epoch. (Another integrator or theta is not a change: its error is.)
    u64 epoch = 0;
    std::optional<ProbeRun> probe; ///< if the system has a plato.GravityProbe
    MeasureMemory measuring;
    std::vector<ecs::Entity> scratch_affected, scratch_sources;
    std::vector<Rail> scratch_rails;

    /// What moved the bodies in the latest tick.
    [[nodiscard]] const Integrator& active() const noexcept {
        return warping ? warp_integrator : integrator;
    }
};

/// Every system's run, by system entity (a resource).
struct GravityRuns {
    std::unordered_map<ecs::Entity, GravityRun> runs;
};

/// Registers plato.GravitySystem, plato.GravitySource and plato.GravityAffected
/// (plato.GravityProbe: register_diagnostic_types()).
[[nodiscard]] Result<> register_gravity_types(reflect::TypeRegistry& types);
/// Lets world files hold them, and plato.GravityProbe.
[[nodiscard]] Result<> add_gravity_components(ecs::ComponentTypes& components);
/// Adds the GravityRuns resource.
void init_gravity(ecs::World& world);
/// Brings every system's run up to date with its components at `time`, without moving
/// anything: what step_gravity() does first. For measuring a world just loaded.
void start_gravity(ecs::World& world, f64 time, JobSystem* jobs = nullptr);
/// A system's energy and momenta now (start_gravity() or step_gravity() first), as its
/// probe would measure them.
[[nodiscard]] SystemTotals measure_gravity(GravityRun& run, JobSystem* jobs = nullptr);
/// How far the system's tree is from the direct sum where its bodies are now, compared on
/// about `samples` of them (start_gravity() or step_gravity() first). No error for a
/// system that uses the direct sum. Changes nothing in the run but `compared`.
[[nodiscard]] TreeError tree_error(GravityRun& run, usize samples = 512, JobSystem* jobs = nullptr);
/// Advances every system by `dt` from `time` (the tick's start), as "Gravity" does.
/// Adds GravityRuns if it is missing. `normal_dt`: the normal tick length, of which `dt`
/// is a whole multiple at high time warp; 0: `dt` is normal.
void step_gravity(ecs::World& world, f64 time, f64 dt, JobSystem* jobs = nullptr,
                  f64 normal_dt = 0.0);
/// The longest tick that keeps every system's work in a tick within gravity_tick_budget,
/// and which system says so. An adaptive integrator's work is only known from the tick
/// before, so its ticks at most double from one to the next; if its bodies suddenly need
/// far shorter steps (a close encounter), a tick or two overrun before the next ones are short
/// enough.
[[nodiscard]] WarpLimit gravity_warp_limit(const ecs::World& world, f64 normal_dt);
/// Work per system and tick, in pulls of one body on another: about a millisecond with
/// jobs, three without.
inline constexpr f64 gravity_tick_budget = 2'000'000.0;
/// Sim "Gravity". Call init_gravity() first.
void add_gravity_systems(ecs::Schedule& schedule);

} // namespace plato::sim
