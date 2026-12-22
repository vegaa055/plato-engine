// Diagnostics: is the simulation still right? (ADR 0022)
//
// Gravity alone keeps an isolated system's total energy, momentum and angular momentum.
// Whatever they do in a run is error: the integrator's, its step's, a Barnes-Hut tree's
// (which is measured with the exact, direct potential), or a bug's. A probe
// (plato.GravityProbe beside a plato.GravitySystem) measures them as the system runs,
// keeps their history, and says how far they have drifted from where they started.
//
// Masses are gm / G, so the totals are in SI: J, kg m/s, kg m^2/s.
//   - Test particles (affected bodies that do not pull) have no mass here and count for
//     nothing, unless no moving body has any: then each counts as 1 kg (per_unit_mass).
//   - Held bodies (sources that are not affected) have no kinetic energy. What the moving
//     bodies have in their field is counted; what the held ones have among themselves
//     never changes and is not. Something holds them, and takes momentum doing it: see
//     momentum_kept and angular_momentum_kept.
#pragma once

#include <plato/core/containers/thinned_history.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/sim/gravity.hpp>
#include <plato/sim/integrators.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace plato {
class JobSystem;
}
namespace plato::reflect {
class TypeRegistry;
}

namespace plato::sim {

/// A gravity system's conserved quantities at one time, in its own coordinates.
struct SystemTotals {
    f64 time = 0.0;              ///< s
    f64 mass = 0.0;              ///< kg, of the moving bodies
    f64 kinetic = 0.0;           ///< J
    f64 potential = 0.0;         ///< J, softened as the pull is
    dvec3 momentum{0.0};         ///< kg m/s
    dvec3 angular_momentum{0.0}; ///< kg m^2/s, about the system's origin
    dvec3 centre{0.0};           ///< m: the moving bodies' centre of mass

    // What the momenta are measured against: their sums would be this large if nothing
    // cancelled.
    f64 momentum_scale = 0.0;         ///< kg m/s: the sum of m |v|
    f64 angular_momentum_scale = 0.0; ///< kg m^2/s: the sum of m |x| |v|

    bool per_unit_mass = false; ///< no moving body has mass: each counts as 1 kg
    /// Gravity keeps the momentum: no body is held in place.
    bool momentum_kept = true;
    /// Gravity keeps the angular momentum: no body is held anywhere but at the origin.
    bool angular_momentum_kept = true;

    [[nodiscard]] f64 energy() const noexcept { return kinetic + potential; }
};

/// How far the totals have moved, relative to their size: 0 is perfect, 1e-16 rounding.
struct Drift {
    /// (E - E0) / |E0|, signed. Where kinetic and potential all but cancel at the start
    /// (a nearly unbound system), relative to their sizes' sum instead.
    f64 energy = 0.0;
    /// |P - P0| over the start's momentum_scale (or now's, from rest).
    f64 momentum = 0.0;
    f64 angular_momentum = 0.0; ///< likewise, over angular_momentum_scale
};
[[nodiscard]] Drift drift_between(const SystemTotals& start, const SystemTotals& now) noexcept;

/// measure_system()'s working memory: kept, it allocates nothing once warm.
struct MeasureMemory {
    std::vector<f64> gm;
    std::vector<i64> self;
    std::vector<f64> potential, held_potential;
    GravitySources held;
};

/// Measures a system: the moving bodies of `state`, and `sources` at their positions now.
/// `source_body[k]` is source k's index in `state`, or -1 if it is held in place. O(N M),
/// as one evaluation of the pull is, and split across `jobs` like it: the totals are the
/// same, bit for bit, with jobs or without.
[[nodiscard]] SystemTotals measure_system(const ParticleState& state, const GravitySources& sources,
                                          std::span<const i64> source_body, f64 softening,
                                          MeasureMemory& memory, JobSystem* jobs = nullptr);

/// plato.GravityProbe: measures the gravity system of the same entity as it runs.
struct GravityProbe {
    /// Simulated seconds between samples; 0: every tick. Samples are taken at the ends of
    /// ticks: the first at or after each is due.
    f64 every_s = 0.0;
    /// The most samples to keep. A longer run keeps fewer of them, evenly spread from its
    /// start (ThinnedHistory).
    u32 samples = 4096;

    /// every_s finite and not negative; 16 to 1 000 000 samples.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const GravityProbe&) const = default;
};

struct ProbeSample {
    SystemTotals totals;
    Drift drift; ///< from the run's start
};

/// A probe's measurements since the system last started afresh. Derived, never saved.
struct ProbeRun {
    GravityProbe settings;
    u64 epoch = 0;      ///< the GravityRun::epoch it started in
    SystemTotals start; ///< what drift is measured from
    ProbeSample latest;
    Drift worst;      ///< each drift's largest size so far (all positive)
    u64 measured = 0; ///< samples taken, kept or not, the start included
    ThinnedHistory<ProbeSample> history;

    /// Takes `totals` as the start: the first sample, with no drift.
    void begin(const GravityProbe& probe, u64 system_epoch, const SystemTotals& totals);
    /// Whether a sample is due at `time`, in a run of ticks `dt` long.
    [[nodiscard]] bool due(f64 time, f64 dt) const noexcept;
    void add(const SystemTotals& totals);
};

/// The first line of a probe's CSV: the columns' names, with their units.
[[nodiscard]] std::string probe_csv_header();
/// A line for each sample `run` kept, the first column being `system`, its name. Numbers
/// are written in full: reading them back gives the same doubles.
[[nodiscard]] std::string probe_csv_rows(std::string_view system, const ProbeRun& run);

/// Registers plato.GravityProbe.
[[nodiscard]] Result<> register_diagnostic_types(reflect::TypeRegistry& types);

} // namespace plato::sim
