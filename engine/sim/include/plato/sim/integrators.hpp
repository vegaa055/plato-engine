// Integrators: methods that advance a system of point bodies through time, given their
// accelerations. The simulation chooses one through a plato.IntegratorDef (ADR 0020).
//
// The problem is always second order: x' = v, v' = a(t, x, v), for N bodies at once. The
// state is structure-of-arrays (ParticleState: positions, velocities), and the
// acceleration function fills every body's acceleration in one call, so N-body gravity
// (Phase 4.3) can compute all pairs together.
//
// | Method               | Order | Evaluations / step | Kind                          |
// |----------------------|-------|--------------------|-------------------------------|
// | semi_implicit_euler  | 1     | 1                  | symplectic                    |
// | leapfrog             | 2     | 1                  | symplectic, time-reversible   |
// | yoshida4             | 4     | 3                  | symplectic, time-reversible   |
// | rk4                  | 4     | 4                  | explicit Runge–Kutta          |
// | dormand_prince45     | 5 (4) | 6 (7, first same as last) | adaptive Runge–Kutta    |
//
// Symplectic methods keep the energy error of an orbit bounded, oscillating instead of
// growing, over any number of orbits: the right choice for long runs at a fixed step.
// They assume the acceleration depends on position (and time) only; they still accept a
// velocity-dependent one (drag), but lose that property and their order. Runge–Kutta
// methods take any acceleration, at their full order, but their energy error grows
// steadily. Dormand–Prince chooses its own steps to meet its tolerances: small near a
// close approach, large far away.
//
// Everything is plain double arithmetic in a fixed order: the same state, step and
// acceleration function give bit-identical results.
#pragma once

#include <plato/core/function_ref.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::sim {

enum class IntegratorMethod : u8 {
    SemiImplicitEuler,
    Leapfrog,
    Yoshida4,
    RK4,
    DormandPrince45,
};

inline constexpr IntegratorMethod all_integrator_methods[] = {
    IntegratorMethod::SemiImplicitEuler, IntegratorMethod::Leapfrog, IntegratorMethod::Yoshida4,
    IntegratorMethod::RK4, IntegratorMethod::DormandPrince45};

/// "semi_implicit_euler", "leapfrog", "yoshida4", "rk4" or "dormand_prince45".
[[nodiscard]] Result<IntegratorMethod> parse_integrator_method(std::string_view name);
[[nodiscard]] std::string_view to_string(IntegratorMethod method) noexcept;

/// What a method is, for tables and checks.
struct IntegratorTraits {
    u32 order = 0;       ///< the global error shrinks as step^order
    u32 evaluations = 0; ///< acceleration evaluations per step (Dormand–Prince: per
                         ///< accepted step in a run, the first stage being the last's)
    bool symplectic = false;
    bool adaptive = false;
};
[[nodiscard]] IntegratorTraits traits(IntegratorMethod method) noexcept;

/// plato.IntegratorDef@1: which method, and how it may step. An asset
/// ("$id": "sim.integrators.yoshida4"), or part of a scenario.
struct IntegratorDef {
    std::string method = "yoshida4"; ///< see parse_integrator_method
    /// The longest step it may take, s; 0: any. A fixed-step method splits each interval
    /// it is asked to advance into equal steps no longer than this.
    f64 max_step = 0.0;

    // Dormand–Prince only: a step is accepted when each position and velocity error is
    // within its absolute tolerance plus relative_tolerance times the value (on the
    // root-mean-square of all of them). Positions and velocities have their own absolute
    // tolerances because they have their own units.
    f64 relative_tolerance = 1e-9;
    f64 position_tolerance = 1e-3; ///< m
    f64 velocity_tolerance = 1e-6; ///< m/s
    /// The shortest step it may take, s; 0: any. A step this short is accepted even if it
    /// misses the tolerances (StepStats::tolerance_missed says so).
    f64 min_step = 0.0;

    /// A known method; steps and tolerances finite and not negative; min_step not above
    /// max_step; some tolerance above 0 for Dormand–Prince.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const IntegratorDef&) const = default;
};

/// N point bodies: positions (m) and velocities (m/s) in one frame, and the time, s.
struct ParticleState {
    f64 time = 0.0;
    std::vector<dvec3> position;
    std::vector<dvec3> velocity;

    [[nodiscard]] usize size() const noexcept { return position.size(); }
    /// Room for `count` bodies, at rest at the origin.
    void resize(usize count);
};

/// Fills `acceleration` (m/s^2) for every body at time `t`, positions `x` and velocities
/// `v`. The spans all have the state's size. It must not keep them.
using AccelerationFn = FunctionRef<void(f64 t, std::span<const dvec3> x, std::span<const dvec3> v,
                                        std::span<dvec3> acceleration)>;

/// What an integrator did (one advance(), or all of them: Integrator::totals()).
struct StepStats {
    u64 steps = 0;       ///< accepted steps
    u64 rejected = 0;    ///< Dormand–Prince: steps tried again shorter
    u64 evaluations = 0; ///< calls of the acceleration function
    f64 smallest_step = 0.0;
    f64 largest_step = 0.0;
    /// Dormand–Prince took a min_step step (or one too short to shrink further) that
    /// missed its tolerances.
    bool tolerance_missed = false;

    /// Adds `other`'s counts; the smallest and largest steps of both.
    void add(const StepStats& other) noexcept;
};

/// One method, with its settings and its working memory: after the first advance() for a
/// given number of bodies, advancing allocates nothing. Not thread-safe: one per user.
class Integrator {
public:
    /// Yoshida4 with the default settings.
    Integrator();
    /// Checks the definition (validate()).
    [[nodiscard]] static Result<Integrator> create(const IntegratorDef& def);

    [[nodiscard]] IntegratorMethod method() const noexcept { return method_; }
    [[nodiscard]] const IntegratorDef& def() const noexcept { return def_; }

    /// Advances `state` by `dt` seconds (dt > 0), to state.time + dt exactly. A fixed-step
    /// method takes ceil(dt / max_step) equal steps (one, without a max_step);
    /// Dormand–Prince takes as many as its tolerances need, starting from the step it
    /// last chose. Returns what it did, and adds it to totals().
    StepStats advance(ParticleState& state, f64 dt, AccelerationFn acceleration);

    /// The step Dormand–Prince will try first (0 before its first step).
    [[nodiscard]] f64 next_step() const noexcept { return next_step_; }
    /// Forgets the step Dormand–Prince chose, as after a jump in the state.
    void reset_step() noexcept { next_step_ = 0.0; }
    [[nodiscard]] const StepStats& totals() const noexcept { return totals_; }

private:
    void reserve(usize count);
    void fixed_step(ParticleState& state, f64 h, AccelerationFn acceleration, StepStats& stats);
    void adaptive(ParticleState& state, f64 dt, AccelerationFn acceleration, StepStats& stats);

    IntegratorMethod method_ = IntegratorMethod::Yoshida4;
    IntegratorDef def_;
    f64 next_step_ = 0.0;
    StepStats totals_;
    // Working memory: stage positions and velocities, and each stage's derivatives
    // (velocity and acceleration). Seven stages for Dormand–Prince, four for RK4.
    std::vector<dvec3> x_, v_, x_new_, v_new_;
    std::vector<std::vector<dvec3>> kx_, kv_;
};

/// The orbital energy of a body around a point mass, per unit mass: v^2/2 - gm/r (J/kg).
[[nodiscard]] f64 orbital_energy(const dvec3& position, const dvec3& velocity, f64 gm) noexcept;

/// Registers plato.IntegratorDef.
Result<> register_integrator_types(reflect::TypeRegistry& types);

} // namespace plato::sim
