// Particle systems: rings, debris disks and galaxies of 10^5 to 10^6 particles (ADR 0034).
//
// Too many to be entities, and too many for the CPU: the GPU moves them
// (plato/particles/solver.hpp). This is the part that needs no GPU: what a
// plato.ParticleSystem is, where its particles start, and which steps are due when.
//
//   { "name": "galaxies", "components": {
//       "plato.Transform": {},
//       "plato.ParticleSystem": { "step": 0.05, "softening": 1, "clouds": [
//           { "halo": { "count": 8192, "gm": 4000, "scale_radius": 20 },
//             "disk": { "count": 60000, "inner": 2, "outer": 45 } } ] } } }
//
// Two kinds of particle. Those of a halo pull every particle, themselves included. Those of
// a disk are tracers: they are pulled, and pull nothing. So a step costs (particles) x
// (pulling ones + bodies), which is what makes a million of them possible: a galaxy's
// mass is sampled by thousands, and its looks by hundreds of thousands.
//
// The world's bodies pull the particles too, and are not pulled back:
//   - on a body of an N-body system (a child of a plato.GravitySystem): the system's
//     sources do. The particles are measured from the body, in its system's axes, and
//     fall with it: what the others do to them is the tide.
//   - on any other entity: its own plato.GravitySource, at its origin, and its children's.
//     The particles are in its coordinates, as its children are.
// Bodies pull as uniform spheres of their GravitySource's radius (points, if it is 0).
//
// Time: particles take steps of `step` seconds, whatever the ticks' length, so time warp
// does not change their paths. "Particles" (PostSim) works out the steps the latest tick
// has reached, and where the bodies are at each. A picture is of a time within the latest
// tick, so it takes only the steps up to there (ParticleRun::take()), and shows each
// particle where its velocity and acceleration take it from the last one, which meets the
// next step's position exactly (leapfrog).
//
// The particles are for looking at: they are not saved, not in the state hash, and start
// afresh when a world is loaded.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/world.hpp>
#include <plato/sim/time_warp.hpp>

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}
namespace plato::ecs {
class ComponentTypes;
class Schedule;
} // namespace plato::ecs

namespace plato::sim {

/// The particles that pull: a Plummer sphere in balance (plummer_sphere()).
struct ParticleHalo {
    u32 count = 0;
    f64 gm = 0.0;           ///< of all of them together, m^3/s^2
    f64 scale_radius = 1.0; ///< m
    f64 cutoff = 5.0;       ///< in scale radii
    vec3 color{0.0F};       ///< black: not drawn (dark matter)

    [[nodiscard]] Result<> validate() const;
    bool operator==(const ParticleHalo&) const = default;
};

/// Tracers on circular orbits about the cloud's centre, in the pull of its halo and of the
/// body there, if there is one.
struct ParticleDisk {
    u32 count = 0;
    f64 inner = 0.0; ///< m
    f64 outer = 1.0; ///< m
    /// How the particles thin out: their number per area goes as radius^-falloff. 0: even
    /// (a ring); 1: a galaxy's disk. Below 2.
    f64 falloff = 0.0;
    f64 thickness = 0.0;  ///< the spread above and below the plane (one sigma), m
    f64 dispersion = 0.0; ///< random speed (one sigma), as a part of the circular speed
    vec3 inner_color{1.0F, 0.85F, 0.6F};
    vec3 outer_color{0.5F, 0.7F, 1.0F};

    [[nodiscard]] Result<> validate() const;
    bool operator==(const ParticleDisk&) const = default;
};

/// A halo and a disk that start out together: a galaxy; or one of them.
struct ParticleCloud {
    dvec3 position{0.0};         ///< m
    dvec3 velocity{0.0};         ///< m/s
    dvec3 normal{0.0, 1.0, 0.0}; ///< the disk turns counter-clockwise seen from here
    ParticleHalo halo;
    ParticleDisk disk;
    u32 seed = 1;

    [[nodiscard]] Result<> validate() const;
    bool operator==(const ParticleCloud&) const = default;
};

/// plato.ParticleSystem.
struct ParticleSystem {
    std::vector<ParticleCloud> clouds;
    f64 step = 0.0;         ///< s
    f64 softening = 0.0;    ///< of the particles' pull, m (Plummer)
    f32 size = 1.5F;        ///< of a particle on the screen, pixels
    f32 brightness = 0.25F; ///< of a particle's middle; overlapping ones add up
    bool sunlit = false;    ///< they shine by the sun's light, and go out in a planet's shadow

    /// At least one particle and at most max_particles, and no more pairs in a step than
    /// max_particle_pairs; every number finite and in its range.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const ParticleSystem&) const = default;
};
inline constexpr u64 max_particles = 2'000'000;
/// Pairs in one step: a tenth of a second of work for a large GPU.
inline constexpr f64 max_particle_pairs = 2e10;
/// Bodies that pull a system's particles, at most; the strongest are kept.
inline constexpr usize max_particle_pulls = 32;
/// Reading and writing a particle takes a GPU as long as this many pairs (measured).
inline constexpr f64 particle_overhead = 200.0;

/// How far from the system's origin its particles start, at most (a halo's stray ones
/// aside), m.
[[nodiscard]] f64 particle_extent(const ParticleSystem& system) noexcept;

/// A particle at the start.
struct Particle {
    dvec3 position{0.0};
    dvec3 velocity{0.0};
    f64 gm = 0.0;  ///< 0: a tracer
    u32 color = 0; ///< linear RGBA, 8 bits each, red lowest; 0: not drawn
};

/// A body that pulls the particles.
struct ParticlePull {
    dvec3 position{0.0}; ///< in the particles' coordinates
    f64 gm = 0.0;
    f64 radius = 0.0; ///< inside it, the pull falls off to nothing at its centre
};

/// One step: what is outside the particles at its end.
struct ParticleStep {
    std::vector<ParticlePull> pulls;
    dvec3 origin_acceleration{0.0}; ///< of the particles' origin, which they do not feel
};

struct ParticleStart {
    std::vector<Particle> particles; ///< the pulling ones first
    u32 pulling = 0;
};
/// Where a system's particles start: the same ones each time. `pulls`: the bodies then,
/// for a disk's speed about one at its centre.
[[nodiscard]] ParticleStart make_particles(const ParticleSystem& system,
                                           const std::vector<ParticlePull>& pulls);

/// The acceleration a particle at `position` gets from the step's bodies, less the
/// origin's: what the GPU works out, here in double precision.
[[nodiscard]] dvec3 pull_of(const ParticleStep& step, const dvec3& position) noexcept;

/// A particle system's run: what the GPU is to do. Derived, never saved.
struct ParticleRun {
    u64 id = 0;         ///< never used twice
    ParticleSystem def; ///< what it was started from
    std::string error;  ///< why it does not run, if it does not
    /// Until something (the GPU's side) takes them.
    std::optional<ParticleStart> start;
    ParticleStep first; ///< what is outside at the start
    /// Due and not yet taken, in order.
    std::vector<ParticleStep> pending;
    u32 count = 0;
    u32 pulling = 0;
    f64 start_time = 0.0;
    u64 steps = 0;          ///< due so far, the pending ones included
    f64 time = 0.0;         ///< of the latest tick's end
    f64 last_dt = 0.0;      ///< the latest tick's length
    bool in_system = false; ///< on a body of an N-body system (see above)

    /// A body's place and motion at the latest tick's end, to know them in between.
    struct Body {
        ecs::Entity entity = ecs::null_entity;
        dvec3 position{0.0};
        dvec3 velocity{0.0};
        f64 gm = 0.0;
        f64 radius = 0.0;
    };
    std::vector<Body> bodies;
    Body origin;
    bool origin_falls = false;
    f64 origin_softening = 0.0;

    /// The steps up to `alpha` of the way through the latest tick, no longer pending.
    [[nodiscard]] std::vector<ParticleStep> take(f64 alpha);
    /// The time the particles are at, with the steps taken so far.
    [[nodiscard]] f64 state_time() const noexcept {
        return start_time + static_cast<f64>(steps - pending.size()) * def.step;
    }
    /// How far past that `alpha` of the way through the latest tick is, in steps: 0 to 1
    /// after take(alpha).
    [[nodiscard]] f64 steps_ahead(f64 alpha) const noexcept {
        return (time - (1.0 - alpha) * last_dt - state_time()) / def.step;
    }
    [[nodiscard]] f64 pairs_per_step() const noexcept {
        return static_cast<f64>(count) * static_cast<f64>(pulling + bodies.size());
    }
    /// What a step costs, in pairs: moving a particle takes as long as particle_overhead.
    [[nodiscard]] f64 work_per_step() const noexcept {
        return pairs_per_step() + static_cast<f64>(count) * particle_overhead;
    }
};

/// Every particle system's run, by entity (a resource).
struct ParticleRuns {
    std::unordered_map<ecs::Entity, ParticleRun> runs;
    u64 next_id = 1;
};

/// Brings every run to `time`: starts the new ones (and those whose definition changed)
/// there, and adds the steps due to the others. Does nothing for a run already there.
/// Adds ParticleRuns if it is missing.
void update_particles(ecs::World& world, f64 time);
/// Only starts the new runs (and those whose definition changed): what a picture needs
/// before the first tick, or while the simulation is paused.
void start_particles(ecs::World& world, f64 time);
/// The longest tick that keeps every system's work in a tick within particle_tick_budget,
/// taking one tick with another (it can be shorter than a step), and which system says so.
[[nodiscard]] WarpLimit particle_warp_limit(const ecs::World& world);
/// Work per system and tick, in pairs: under 2 ms of a large GPU, and a warped clock runs
/// up to four ticks a frame.
inline constexpr f64 particle_tick_budget = 6e8;
/// Steps per system and tick, however few their pairs.
inline constexpr f64 max_particle_steps_per_tick = 64.0;

/// Registers plato.ParticleSystem.
[[nodiscard]] Result<> register_particle_types(reflect::TypeRegistry& types);
/// Lets world files hold it.
[[nodiscard]] Result<> add_particle_components(ecs::ComponentTypes& components);
/// PostSim "Particles": update_particles(). Only for a program that takes the steps.
void add_particle_systems(ecs::Schedule& schedule);

} // namespace plato::sim
