#include <plato/core/assert.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/integrators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace plato::sim {

namespace {

constexpr std::array<std::pair<std::string_view, IntegratorMethod>, 5> method_names{{
    {"semi_implicit_euler", IntegratorMethod::SemiImplicitEuler},
    {"leapfrog", IntegratorMethod::Leapfrog},
    {"yoshida4", IntegratorMethod::Yoshida4},
    {"rk4", IntegratorMethod::RK4},
    {"dormand_prince45", IntegratorMethod::DormandPrince45},
}};

bool finite_and_not_negative(f64 value) {
    return std::isfinite(value) && value >= 0.0;
}

// --- Yoshida's fourth-order composition of leapfrog (Yoshida 1990) -------------------
//
// Three leapfrog steps of h w1, h w0, h w1, with w0 < 0: the middle one goes backwards
// in time, cancelling the third-order error. Written as four drifts and three kicks.

struct YoshidaCoefficients {
    std::array<f64, 4> drift{};
    std::array<f64, 3> kick{};
};

YoshidaCoefficients make_yoshida() {
    const f64 cube_root_2 = std::cbrt(2.0);
    const f64 w1 = 1.0 / (2.0 - cube_root_2);
    const f64 w0 = -cube_root_2 / (2.0 - cube_root_2);
    return {.drift = {w1 / 2.0, (w0 + w1) / 2.0, (w0 + w1) / 2.0, w1 / 2.0}, .kick = {w1, w0, w1}};
}

const YoshidaCoefficients yoshida = make_yoshida();

// --- Butcher tableaux -----------------------------------------------------------------

constexpr usize max_stages = 7;

struct Tableau {
    usize stages = 0;
    std::array<f64, max_stages> c{};
    std::array<std::array<f64, max_stages>, max_stages> a{};
    std::array<f64, max_stages> b{};
    std::array<f64, max_stages> error{}; ///< b - b*: the embedded solution's difference
};

constexpr Tableau rk4_tableau{
    .stages = 4,
    .c = {0.0, 0.5, 0.5, 1.0},
    .a = {{{}, {0.5}, {0.0, 0.5}, {0.0, 0.0, 1.0}}},
    .b = {1.0 / 6.0, 1.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0},
    .error = {},
};

// Dormand & Prince (1980), RK5(4)7M. The seventh stage is at the new state (its row of
// a is b), so it is the next step's first: "first same as last".
constexpr Tableau dormand_prince_tableau{
    .stages = 7,
    .c = {0.0, 1.0 / 5.0, 3.0 / 10.0, 4.0 / 5.0, 8.0 / 9.0, 1.0, 1.0},
    .a = {{
        {},
        {1.0 / 5.0},
        {3.0 / 40.0, 9.0 / 40.0},
        {44.0 / 45.0, -56.0 / 15.0, 32.0 / 9.0},
        {19372.0 / 6561.0, -25360.0 / 2187.0, 64448.0 / 6561.0, -212.0 / 729.0},
        {9017.0 / 3168.0, -355.0 / 33.0, 46732.0 / 5247.0, 49.0 / 176.0, -5103.0 / 18656.0},
        {35.0 / 384.0, 0.0, 500.0 / 1113.0, 125.0 / 192.0, -2187.0 / 6784.0, 11.0 / 84.0},
    }},
    .b = {35.0 / 384.0, 0.0, 500.0 / 1113.0, 125.0 / 192.0, -2187.0 / 6784.0, 11.0 / 84.0, 0.0},
    .error = {35.0 / 384.0 - 5179.0 / 57600.0, 0.0, 500.0 / 1113.0 - 7571.0 / 16695.0,
              125.0 / 192.0 - 393.0 / 640.0, -2187.0 / 6784.0 + 92097.0 / 339200.0,
              11.0 / 84.0 - 187.0 / 2100.0, -1.0 / 40.0},
};

// Step-size control (Hairer, Nørsett & Wanner, II.4): the error scales as h^5 for the
// fourth-order estimate, so the step that would just meet the tolerance is
// h err^(-1/5); aim a little under it, and never change it by more than these factors.
constexpr f64 safety = 0.9;
constexpr f64 shrink_limit = 0.2;
constexpr f64 grow_limit = 5.0;

f64 step_factor(f64 error) {
    if (!(error > 0.0)) {
        return std::isnan(error) ? shrink_limit : grow_limit;
    }
    return std::clamp(safety * std::pow(error, -0.2), shrink_limit, grow_limit);
}

void record_step(StepStats& stats, f64 h) {
    stats.smallest_step = stats.steps == 0 ? h : std::min(stats.smallest_step, h);
    stats.largest_step = stats.steps == 0 ? h : std::max(stats.largest_step, h);
    ++stats.steps;
}

} // namespace

Result<IntegratorMethod> parse_integrator_method(std::string_view name) {
    for (const auto& [text, method] : method_names) {
        if (text == name) {
            return method;
        }
    }
    return fail(ErrorCode::InvalidData,
                "unknown integrator '{}': semi_implicit_euler, leapfrog, yoshida4, rk4 or "
                "dormand_prince45",
                name);
}

std::string_view to_string(IntegratorMethod method) noexcept {
    for (const auto& [text, known] : method_names) {
        if (known == method) {
            return text;
        }
    }
    return "unknown";
}

IntegratorTraits traits(IntegratorMethod method) noexcept {
    switch (method) {
    case IntegratorMethod::SemiImplicitEuler:
        return {.order = 1, .evaluations = 1, .symplectic = true, .adaptive = false};
    case IntegratorMethod::Leapfrog:
        return {.order = 2, .evaluations = 1, .symplectic = true, .adaptive = false};
    case IntegratorMethod::Yoshida4:
        return {.order = 4, .evaluations = 3, .symplectic = true, .adaptive = false};
    case IntegratorMethod::RK4:
        return {.order = 4, .evaluations = 4, .symplectic = false, .adaptive = false};
    case IntegratorMethod::DormandPrince45:
        return {.order = 5, .evaluations = 6, .symplectic = false, .adaptive = true};
    }
    return {};
}

Result<> IntegratorDef::validate() const {
    auto parsed = parse_integrator_method(method);
    if (!parsed) {
        return std::unexpected(std::move(parsed.error()));
    }
    if (!finite_and_not_negative(max_step) || !finite_and_not_negative(min_step)) {
        return fail(ErrorCode::InvalidData,
                    "max_step and min_step must be 0 or more seconds, not {} and {}", max_step,
                    min_step);
    }
    if (max_step > 0.0 && min_step > max_step) {
        return fail(ErrorCode::InvalidData, "min_step ({} s) must not be above max_step ({} s)",
                    min_step, max_step);
    }
    if (!finite_and_not_negative(relative_tolerance) ||
        !finite_and_not_negative(position_tolerance) ||
        !finite_and_not_negative(velocity_tolerance)) {
        return fail(ErrorCode::InvalidData, "tolerances must be finite and not negative");
    }
    if (*parsed == IntegratorMethod::DormandPrince45 &&
        !(position_tolerance > 0.0 && velocity_tolerance > 0.0)) {
        return fail(ErrorCode::InvalidData,
                    "dormand_prince45 needs position_tolerance and velocity_tolerance above 0 "
                    "(the error of a value at 0 is measured against them)");
    }
    return {};
}

void ParticleState::resize(usize count) {
    position.resize(count, dvec3(0.0));
    velocity.resize(count, dvec3(0.0));
}

void StepStats::add(const StepStats& other) noexcept {
    if (other.steps > 0) {
        smallest_step =
            steps == 0 ? other.smallest_step : std::min(smallest_step, other.smallest_step);
        largest_step = steps == 0 ? other.largest_step : std::max(largest_step, other.largest_step);
    }
    steps += other.steps;
    rejected += other.rejected;
    evaluations += other.evaluations;
    tolerance_missed = tolerance_missed || other.tolerance_missed;
}

Integrator::Integrator() = default;

Result<Integrator> Integrator::create(const IntegratorDef& def) {
    if (auto valid = def.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    Integrator integrator;
    integrator.method_ = *parse_integrator_method(def.method);
    integrator.def_ = def;
    return integrator;
}

void Integrator::reserve(usize count) {
    if (x_.size() == count && kx_.size() == max_stages) {
        return;
    }
    for (auto* buffer : {&x_, &v_, &x_new_, &v_new_}) {
        buffer->assign(count, dvec3(0.0));
    }
    kx_.assign(max_stages, std::vector<dvec3>(count, dvec3(0.0)));
    kv_.assign(max_stages, std::vector<dvec3>(count, dvec3(0.0)));
}

StepStats Integrator::advance(ParticleState& state, f64 dt, AccelerationFn acceleration) {
    StepStats stats;
    if (!(dt > 0.0) || !std::isfinite(dt)) {
        return stats;
    }
    PLATO_ASSERT(state.velocity.size() == state.position.size());
    reserve(state.size());
    const f64 start = state.time;
    if (method_ == IntegratorMethod::DormandPrince45) {
        adaptive(state, dt, acceleration, stats);
    } else {
        // Equal steps, each starting at a time computed afresh (not summed), so many
        // steps do not drift from start + dt.
        u64 count = 1;
        if (def_.max_step > 0.0) {
            count =
                std::max<u64>(1, static_cast<u64>(std::ceil(dt / def_.max_step * (1.0 - 1e-12))));
        }
        const f64 h = dt / static_cast<f64>(count);
        for (u64 i = 0; i < count; ++i) {
            state.time = start + h * static_cast<f64>(i);
            fixed_step(state, h, acceleration, stats);
            record_step(stats, h);
        }
    }
    state.time = start + dt;
    totals_.add(stats);
    return stats;
}

void Integrator::fixed_step(ParticleState& state, f64 h, AccelerationFn acceleration,
                            StepStats& stats) {
    std::vector<dvec3>& x = state.position;
    std::vector<dvec3>& v = state.velocity;
    std::vector<dvec3>& a = kv_[0];
    const usize n = x.size();
    const f64 t = state.time;
    switch (method_) {
    case IntegratorMethod::SemiImplicitEuler:
        // Kick, then drift with the new velocity.
        acceleration(t, x, v, a);
        ++stats.evaluations;
        for (usize i = 0; i < n; ++i) {
            v[i] += a[i] * h;
            x[i] += v[i] * h;
        }
        return;
    case IntegratorMethod::Leapfrog:
        // Drift half, kick, drift half: the position (drift-kick-drift) form of velocity
        // Verlet. One evaluation per step, and none kept between steps to go stale.
        for (usize i = 0; i < n; ++i) {
            x[i] += v[i] * (h * 0.5);
        }
        acceleration(t + h * 0.5, x, v, a);
        ++stats.evaluations;
        for (usize i = 0; i < n; ++i) {
            v[i] += a[i] * h;
            x[i] += v[i] * (h * 0.5);
        }
        return;
    case IntegratorMethod::Yoshida4: {
        f64 stage_time = t;
        for (usize stage = 0; stage < 3; ++stage) {
            const f64 drift = yoshida.drift[stage] * h;
            for (usize i = 0; i < n; ++i) {
                x[i] += v[i] * drift;
            }
            stage_time += drift;
            acceleration(stage_time, x, v, a);
            ++stats.evaluations;
            const f64 kick = yoshida.kick[stage] * h;
            for (usize i = 0; i < n; ++i) {
                v[i] += a[i] * kick;
            }
        }
        const f64 drift = yoshida.drift[3] * h;
        for (usize i = 0; i < n; ++i) {
            x[i] += v[i] * drift;
        }
        return;
    }
    case IntegratorMethod::DormandPrince45:
        PLATO_ASSERT(false); // it steps in adaptive()
        return;
    case IntegratorMethod::RK4: {
        const Tableau& tableau = rk4_tableau;
        for (usize s = 0; s < tableau.stages; ++s) {
            for (usize i = 0; i < n; ++i) {
                dvec3 xs = x[i];
                dvec3 vs = v[i];
                for (usize j = 0; j < s; ++j) {
                    if (const f64 coefficient = tableau.a[s][j]; coefficient != 0.0) {
                        xs += kx_[j][i] * (h * coefficient);
                        vs += kv_[j][i] * (h * coefficient);
                    }
                }
                x_[i] = xs;
                kx_[s][i] = vs;
            }
            acceleration(t + tableau.c[s] * h, x_, kx_[s], kv_[s]);
            ++stats.evaluations;
        }
        for (usize i = 0; i < n; ++i) {
            dvec3 dx(0.0);
            dvec3 dv(0.0);
            for (usize s = 0; s < tableau.stages; ++s) {
                if (const f64 coefficient = tableau.b[s]; coefficient != 0.0) {
                    dx += kx_[s][i] * coefficient;
                    dv += kv_[s][i] * coefficient;
                }
            }
            x[i] += dx * h;
            v[i] += dv * h;
        }
        return;
    }
    }
}

void Integrator::adaptive(ParticleState& state, f64 dt, AccelerationFn acceleration,
                          StepStats& stats) {
    const Tableau& tableau = dormand_prince_tableau;
    const usize n = state.size();
    const f64 end = state.time + dt;
    f64 t = state.time;
    f64 h = next_step_ > 0.0 ? next_step_ : dt;
    bool first_known = false; // stage 1 (at t) already evaluated: kx_[0], kv_[0]
    bool rejected_last = false;

    while (t < end) {
        if (def_.max_step > 0.0) {
            h = std::min(h, def_.max_step);
        }
        h = std::max(h, def_.min_step);
        // Land on the end exactly; a step within 1% of it takes the rest, not a sliver.
        const f64 remaining = end - t;
        const f64 wanted = h;
        const bool last = h * 1.01 >= remaining;
        if (last) {
            h = remaining;
        }

        // The stages. Stage 7 is at the new state: its position is the step's result.
        for (usize s = first_known ? 1 : 0; s < tableau.stages; ++s) {
            std::vector<dvec3>& xs_out = s == tableau.stages - 1 ? x_new_ : x_;
            for (usize i = 0; i < n; ++i) {
                dvec3 xs = state.position[i];
                dvec3 vs = state.velocity[i];
                for (usize j = 0; j < s; ++j) {
                    if (const f64 coefficient = tableau.a[s][j]; coefficient != 0.0) {
                        xs += kx_[j][i] * (h * coefficient);
                        vs += kv_[j][i] * (h * coefficient);
                    }
                }
                xs_out[i] = xs;
                kx_[s][i] = vs;
            }
            acceleration(t + tableau.c[s] * h, xs_out, kx_[s], kv_[s]);
            ++stats.evaluations;
        }
        first_known = true;

        // The error: the fifth- and fourth-order results' difference, against the
        // tolerances, as a root mean square over every position and velocity component.
        f64 sum = 0.0;
        for (usize i = 0; i < n; ++i) {
            dvec3 ex(0.0);
            dvec3 ev(0.0);
            for (usize s = 0; s < tableau.stages; ++s) {
                if (const f64 coefficient = tableau.error[s]; coefficient != 0.0) {
                    ex += kx_[s][i] * coefficient;
                    ev += kv_[s][i] * coefficient;
                }
            }
            ex *= h;
            ev *= h;
            const dvec3& x0 = state.position[i];
            const dvec3& x1 = x_new_[i];
            const dvec3& v0 = state.velocity[i];
            const dvec3& v1 = kx_[tableau.stages - 1][i];
            for (glm::length_t c = 0; c < 3; ++c) {
                const f64 x_scale =
                    def_.position_tolerance +
                    def_.relative_tolerance * std::max(std::abs(x0[c]), std::abs(x1[c]));
                const f64 v_scale =
                    def_.velocity_tolerance +
                    def_.relative_tolerance * std::max(std::abs(v0[c]), std::abs(v1[c]));
                const f64 ex_scaled = ex[c] / x_scale;
                const f64 ev_scaled = ev[c] / v_scale;
                sum += ex_scaled * ex_scaled + ev_scaled * ev_scaled;
            }
        }
        const f64 error = n == 0 ? 0.0 : std::sqrt(sum / static_cast<f64>(6 * n));

        // At the floor: min_step (judged before landing on the end, which can make the
        // step a rounding error longer), or a step too short to change the time.
        const bool at_floor =
            (def_.min_step > 0.0 && std::min(h, wanted) <= def_.min_step) || t + h == t;
        if (error <= 1.0 || at_floor) {
            if (!(error <= 1.0)) {
                stats.tolerance_missed = true;
            }
            state.position.swap(x_new_);
            std::copy(kx_[tableau.stages - 1].begin(), kx_[tableau.stages - 1].end(),
                      state.velocity.begin());
            std::swap(kx_[0], kx_[tableau.stages - 1]); // first same as last
            std::swap(kv_[0], kv_[tableau.stages - 1]);
            record_step(stats, h);
            const bool stalled = t + h == t;
            t = last || stalled ? end : t + h;
            f64 factor = step_factor(error);
            if (rejected_last) {
                factor = std::min(factor, 1.0); // just shrunk: do not grow at once
            }
            const f64 proposed = h * factor;
            // A last step cut short says little about the step to come: keep the one it
            // was cut from, unless the error asked for less.
            h = last && factor >= 1.0 ? std::max(proposed, wanted) : proposed;
            rejected_last = false;
        } else {
            ++stats.rejected;
            h *= std::max(step_factor(error), shrink_limit);
            h = std::min(h, wanted); // never longer after a rejection
            rejected_last = true;
        }
    }
    next_step_ = h;
}

f64 orbital_energy(const dvec3& position, const dvec3& velocity, f64 gm) noexcept {
    return 0.5 * glm::dot(velocity, velocity) - gm / glm::length(position);
}

Result<> register_integrator_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<IntegratorDef>("plato.IntegratorDef"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

} // namespace plato::sim
