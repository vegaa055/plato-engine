// Integrators, checked against known answers: each method's order on a harmonic
// oscillator, a circular orbit after a thousand periods, the energy of an eccentric
// orbit over a thousand more, the figure-8 three-body orbit, and adaptive stepping
// through a close approach.
#include <plato/core/function_ref.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/integrators.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

using namespace plato;
using namespace plato::sim;

namespace {

constexpr f64 two_pi = 2.0 * std::numbers::pi;

Integrator make(IntegratorMethod method, f64 max_step = 0.0) {
    auto integrator =
        Integrator::create({.method = std::string(to_string(method)), .max_step = max_step});
    REQUIRE(integrator);
    return std::move(*integrator);
}

/// Dormand–Prince held to fixed steps of `h`: tolerances it always meets.
Integrator dormand_prince_fixed(f64 h) {
    auto integrator = Integrator::create({.method = "dormand_prince45",
                                          .max_step = h,
                                          .relative_tolerance = 0.0,
                                          .position_tolerance = 1e30,
                                          .velocity_tolerance = 1e30});
    REQUIRE(integrator);
    return std::move(*integrator);
}

/// x'' = -x.
void spring(f64, std::span<const dvec3> x, std::span<const dvec3>, std::span<dvec3> a) {
    for (usize i = 0; i < x.size(); ++i) {
        a[i] = -x[i];
    }
}

/// Point bodies of equal gm attracting each other (direct sum).
struct Gravity {
    f64 gm = 1.0;
    void operator()(f64, std::span<const dvec3> x, std::span<const dvec3>,
                    std::span<dvec3> a) const {
        std::fill(a.begin(), a.end(), dvec3(0.0));
        for (usize i = 0; i < x.size(); ++i) {
            for (usize j = i + 1; j < x.size(); ++j) {
                const dvec3 d = x[j] - x[i];
                const f64 r2 = glm::dot(d, d);
                const dvec3 pull = d * (gm / (r2 * std::sqrt(r2)));
                a[i] += pull;
                a[j] -= pull;
            }
        }
    }
};

/// One body around a fixed point mass at the origin.
struct Central {
    f64 gm = 1.0;
    void operator()(f64, std::span<const dvec3> x, std::span<const dvec3>,
                    std::span<dvec3> a) const {
        for (usize i = 0; i < x.size(); ++i) {
            const f64 r = glm::length(x[i]);
            a[i] = x[i] * (-gm / (r * r * r));
        }
    }
};

/// A body at periapsis of an orbit of semi-major axis 1 and eccentricity e (gm 1):
/// period 2 pi.
ParticleState periapsis(f64 e) {
    ParticleState state;
    state.resize(1);
    state.position[0] = dvec3(1.0 - e, 0.0, 0.0);
    state.velocity[0] = dvec3(0.0, std::sqrt((1.0 + e) / (1.0 - e)), 0.0);
    return state;
}

/// The oscillator's error after `duration` at step h: |x - cos t| + |v + sin t|.
f64 spring_error(Integrator integrator, f64 h, f64 duration) {
    ParticleState state;
    state.resize(1);
    state.position[0] = dvec3(1.0, 0.0, 0.0);
    const auto steps = static_cast<u64>(std::llround(duration / h));
    for (u64 i = 0; i < steps; ++i) {
        integrator.advance(state, h, spring);
    }
    return std::abs(state.position[0].x - std::cos(state.time)) +
           std::abs(state.velocity[0].x + std::sin(state.time));
}

} // namespace

TEST_CASE("function references call what they refer to, without owning it") {
    int calls = 0;
    auto count = [&calls](int by) {
        calls += by;
        return calls;
    };
    const FunctionRef<int(int)> ref = count;
    CHECK(ref(2) == 2);
    CHECK(ref(3) == 5);
    CHECK(calls == 5);
}

TEST_CASE("methods by name, and what each one is") {
    for (const IntegratorMethod method : all_integrator_methods) {
        auto parsed = parse_integrator_method(to_string(method));
        REQUIRE(parsed);
        CHECK(*parsed == method);
    }
    CHECK(!parse_integrator_method("verlet"));
    CHECK(traits(IntegratorMethod::Yoshida4).order == 4);
    CHECK(traits(IntegratorMethod::Yoshida4).symplectic);
    CHECK(!traits(IntegratorMethod::RK4).symplectic);
    CHECK(traits(IntegratorMethod::DormandPrince45).adaptive);
}

TEST_CASE("integrator definitions are data: read from JSON and checked") {
    reflect::TypeRegistry types;
    REQUIRE(register_integrator_types(types));
    auto def = reflect::from_json<IntegratorDef>(
        types, R"({"$type": "plato.IntegratorDef@1", "method": "dormand_prince45",
                  "relative_tolerance": 1e-10, "max_step": 60})");
    REQUIRE(def);
    CHECK(def->method == "dormand_prince45");
    CHECK(def->max_step == 60.0);
    CHECK(def->position_tolerance == 1e-3); // left out: the default

    const auto refused = [&](std::string_view fields) {
        const std::string text =
            std::string(R"({"$type": "plato.IntegratorDef@1", )") + std::string(fields) + "}";
        return !reflect::from_json<IntegratorDef>(types, text);
    };
    CHECK(refused(R"("method": "euler")"));
    CHECK(refused(R"("max_step": -1)"));
    CHECK(refused(R"("max_step": 1, "min_step": 2)"));
    CHECK(refused(R"("method": "dormand_prince45", "position_tolerance": 0)"));
    CHECK(refused(R"("relative_tolerance": -1e-9)"));
    CHECK(!Integrator::create({.method = "rk5"}));
}

TEST_CASE("each method converges at its order") {
    // Halving the step divides the error by 2^order.
    const f64 duration = 2.0;
    for (const IntegratorMethod method : all_integrator_methods) {
        CAPTURE(to_string(method));
        const f64 h = method == IntegratorMethod::DormandPrince45 ? 0.1 : 0.02;
        const auto with = [&](f64 step) {
            return method == IntegratorMethod::DormandPrince45 ? dormand_prince_fixed(step)
                                                               : make(method);
        };
        const f64 coarse = spring_error(with(h), h, duration);
        const f64 fine = spring_error(with(h / 2.0), h / 2.0, duration);
        const f64 order = std::log2(coarse / fine);
        MESSAGE(to_string(method), ": errors ", coarse, " -> ", fine, ", order ", order);
        CHECK(order == doctest::Approx(traits(method).order).epsilon(0.1));
    }
}

TEST_CASE("an advance ends exactly where it was asked to, in equal steps") {
    Integrator integrator = make(IntegratorMethod::Leapfrog, 0.3);
    ParticleState state;
    state.resize(2);
    state.time = 10.0;
    const StepStats stats = integrator.advance(state, 1.0, spring);
    CHECK(stats.steps == 4); // ceil(1 / 0.3)
    CHECK(stats.evaluations == 4);
    CHECK(stats.smallest_step == 0.25);
    CHECK(state.time == 11.0);
    // A step that divides the interval exactly is not rounded up to one more.
    Integrator exact = make(IntegratorMethod::RK4, 0.1);
    CHECK(exact.advance(state, 0.3, spring).steps == 3);
    CHECK(exact.totals().evaluations == 12);
    // Nothing for nothing.
    CHECK(exact.advance(state, 0.0, spring).steps == 0);
    CHECK(exact.advance(state, -1.0, spring).steps == 0);
}

TEST_CASE("symplectic methods bring a circular orbit back after 1000 periods") {
    struct Case {
        IntegratorMethod method;
        u32 steps_per_orbit;
        f64 miss;   // the position after 1000 periods (orbit radius 1): their phase error
        f64 radius; // the radius, all the way: it does not drift
    };
    // Measured: leapfrog 0.083 and 1e-9, Yoshida4 0.0049 and 2e-13.
    for (const Case& c : {Case{IntegratorMethod::Leapfrog, 1000, 0.1, 1e-8},
                          Case{IntegratorMethod::Yoshida4, 200, 0.01, 1e-11}}) {
        CAPTURE(to_string(c.method));
        Integrator integrator = make(c.method, two_pi / c.steps_per_orbit);
        ParticleState state = periapsis(0.0);
        f64 radius_error = 0.0;
        for (u32 orbit = 0; orbit < 1000; ++orbit) {
            integrator.advance(state, two_pi, Central{});
            radius_error = std::max(radius_error, std::abs(glm::length(state.position[0]) - 1.0));
        }
        const f64 miss = glm::length(state.position[0] - dvec3(1.0, 0.0, 0.0));
        MESSAGE(to_string(c.method), ": after 1000 periods, ", miss,
                " from the start; radius within ", radius_error);
        CHECK(miss < c.miss);
        CHECK(radius_error < c.radius);
    }
}

TEST_CASE("symplectic methods keep the energy error bounded; Runge-Kutta's grows") {
    // An orbit of eccentricity 0.5 at 100 steps an orbit, for 1000 orbits: the largest
    // energy error over the first 10 orbits against the last 10.
    for (const IntegratorMethod method :
         {IntegratorMethod::Leapfrog, IntegratorMethod::Yoshida4, IntegratorMethod::RK4}) {
        CAPTURE(to_string(method));
        Integrator integrator = make(method, two_pi / 100.0);
        ParticleState state = periapsis(0.5);
        const f64 start = orbital_energy(state.position[0], state.velocity[0], 1.0);
        f64 early = 0.0;
        f64 late = 0.0;
        for (u32 orbit = 0; orbit < 1000; ++orbit) {
            for (u32 step = 0; step < 10; ++step) {
                integrator.advance(state, two_pi / 10.0, Central{});
                const f64 error = std::abs(
                    orbital_energy(state.position[0], state.velocity[0], 1.0) / start - 1.0);
                (orbit < 10 ? early : late) = std::max(orbit < 10 ? early : late, error);
                if (orbit >= 10 && orbit < 990) {
                    late = 0.0; // only the last 10 count
                }
            }
        }
        MESSAGE(to_string(method), ": energy error ", early, " early, ", late, " late");
        if (traits(method).symplectic) {
            CHECK(late < early * 1.5);
        } else {
            CHECK(late > early * 50.0);
        }
    }
}

TEST_CASE("the figure-8 three-body orbit holds its shape") {
    // Chenciner & Montgomery (2000), as computed by Simó: equal masses (G m = 1) chasing
    // each other around a figure eight, period 6.32591398.
    const f64 period = 6.32591398;
    ParticleState start;
    start.resize(3);
    start.position[0] = dvec3(0.97000436, -0.24308753, 0.0);
    start.position[1] = -start.position[0];
    start.velocity[2] = dvec3(-0.93240737, -0.86473146, 0.0);
    start.velocity[0] = start.velocity[1] = -start.velocity[2] * 0.5;

    for (const IntegratorMethod method : {IntegratorMethod::Yoshida4, IntegratorMethod::RK4}) {
        CAPTURE(to_string(method));
        Integrator integrator = make(method, 1e-3);
        ParticleState state = start;
        f64 worst = 0.0;
        for (u32 orbit = 1; orbit <= 5; ++orbit) {
            integrator.advance(state, period, Gravity{});
            for (usize i = 0; i < 3; ++i) {
                worst = std::max(worst, glm::length(state.position[i] - start.position[i]));
            }
        }
        dvec3 momentum(0.0);
        for (const dvec3& v : state.velocity) {
            momentum += v;
        }
        MESSAGE(to_string(method), ": after each of 5 periods, within ", worst, " of the start");
        CHECK(worst < 1e-5); // measured 2e-7: the initial conditions have 8 digits
        CHECK(glm::length(momentum) < 1e-12);
    }
}

TEST_CASE("Dormand-Prince takes short steps through periapsis and long ones elsewhere") {
    // Eccentricity 0.9: the body moves 19 times faster at periapsis than at apoapsis.
    auto created = Integrator::create({.method = "dormand_prince45",
                                       .relative_tolerance = 1e-11,
                                       .position_tolerance = 1e-12,
                                       .velocity_tolerance = 1e-12});
    REQUIRE(created);
    Integrator integrator = std::move(*created);
    ParticleState state = periapsis(0.9);
    const ParticleState start = state;
    const StepStats stats = integrator.advance(state, two_pi, Central{});
    const f64 miss = glm::length(state.position[0] - start.position[0]);
    MESSAGE("dormand_prince45: ", stats.steps, " steps (", stats.rejected, " rejected, ",
            stats.evaluations, " evaluations), from ", stats.smallest_step, " to ",
            stats.largest_step, " s; back within ", miss);
    CHECK(state.time == two_pi);
    CHECK(miss < 1e-8);
    CHECK(stats.largest_step > stats.smallest_step * 20.0);
    CHECK(!stats.tolerance_missed);

    // RK4 at a fixed step needs far more evaluations to come back as close.
    Integrator rk4 = make(IntegratorMethod::RK4, two_pi / 20000.0);
    ParticleState fixed = start;
    const StepStats rk4_stats = rk4.advance(fixed, two_pi, Central{});
    const f64 rk4_miss = glm::length(fixed.position[0] - start.position[0]);
    MESSAGE("rk4: ", rk4_stats.evaluations, " evaluations; back within ", rk4_miss);
    CHECK(rk4_miss > miss);
    CHECK(rk4_stats.evaluations > stats.evaluations * 5);

    // Tighter tolerances: a smaller error.
    f64 previous = 1.0;
    for (const f64 tolerance : {1e-6, 1e-8, 1e-10}) {
        auto tuned = Integrator::create({.method = "dormand_prince45",
                                         .relative_tolerance = tolerance,
                                         .position_tolerance = tolerance,
                                         .velocity_tolerance = tolerance});
        REQUIRE(tuned);
        ParticleState run = start;
        tuned->advance(run, two_pi, Central{});
        const f64 error = glm::length(run.position[0] - start.position[0]);
        CAPTURE(tolerance);
        CHECK(error < previous);
        previous = error;
    }
}

TEST_CASE("Dormand-Prince carries its step from one advance to the next") {
    auto created = Integrator::create({.method = "dormand_prince45",
                                       .relative_tolerance = 1e-9,
                                       .position_tolerance = 1e-9,
                                       .velocity_tolerance = 1e-9});
    REQUIRE(created);
    Integrator integrator = std::move(*created);
    ParticleState state = periapsis(0.0);
    CHECK(integrator.next_step() == 0.0);
    // Ticks far shorter than its step: one step each, and the step it wants is kept.
    integrator.advance(state, 1.0, Central{});
    const f64 wanted = integrator.next_step();
    CHECK(wanted > 0.0);
    for (int tick = 0; tick < 10; ++tick) {
        CHECK(integrator.advance(state, wanted / 10.0, Central{}).steps == 1);
    }
    CHECK(integrator.next_step() >= wanted * 0.999);
    integrator.reset_step();
    CHECK(integrator.next_step() == 0.0);
}

TEST_CASE("Dormand-Prince at its shortest step says it missed, and still ends on time") {
    auto created = Integrator::create({.method = "dormand_prince45",
                                       .relative_tolerance = 0.0,
                                       .position_tolerance = 1e-15,
                                       .velocity_tolerance = 1e-15,
                                       .min_step = 0.1});
    REQUIRE(created);
    ParticleState state = periapsis(0.9);
    const StepStats stats = created->advance(state, 1.0, Central{});
    CHECK(stats.tolerance_missed);
    CHECK(stats.smallest_step >= 0.1 * 0.999);
    CHECK(state.time == 1.0);
}

TEST_CASE("Runge-Kutta methods follow a velocity-dependent force") {
    // A damped spring, x'' = -x - 0.2 x': x = e^(-0.1 t) cos(w t) + (0.1 / w) e^(-0.1 t)
    // sin(w t), w = sqrt(0.99), from x = 1 at rest.
    const auto damped = [](f64, std::span<const dvec3> x, std::span<const dvec3> v,
                           std::span<dvec3> a) {
        for (usize i = 0; i < x.size(); ++i) {
            a[i] = -x[i] - 0.2 * v[i];
        }
    };
    const f64 w = std::sqrt(0.99);
    const f64 t = 5.0;
    const f64 exact = std::exp(-0.1 * t) * (std::cos(w * t) + 0.1 / w * std::sin(w * t));
    for (const IntegratorMethod method :
         {IntegratorMethod::RK4, IntegratorMethod::DormandPrince45}) {
        CAPTURE(to_string(method));
        auto integrator = Integrator::create({.method = std::string(to_string(method)),
                                              .max_step = 0.01,
                                              .position_tolerance = 1e-12,
                                              .velocity_tolerance = 1e-12});
        REQUIRE(integrator);
        ParticleState state;
        state.resize(1);
        state.position[0].x = 1.0;
        integrator->advance(state, t, damped);
        CHECK(state.position[0].x == doctest::Approx(exact).epsilon(1e-9));
    }
}

TEST_CASE("the same run gives bit-identical results") {
    for (const IntegratorMethod method : all_integrator_methods) {
        CAPTURE(to_string(method));
        const auto run = [&] {
            auto integrator = Integrator::create({.method = std::string(to_string(method)),
                                                  .max_step = 0.01,
                                                  .relative_tolerance = 1e-9,
                                                  .position_tolerance = 1e-9,
                                                  .velocity_tolerance = 1e-9});
            REQUIRE(integrator);
            ParticleState state = periapsis(0.7);
            for (int tick = 0; tick < 100; ++tick) {
                integrator->advance(state, 1.0 / 60.0, Central{});
            }
            return state;
        };
        const ParticleState a = run();
        const ParticleState b = run();
        CHECK(std::memcmp(&a.position[0], &b.position[0], sizeof(dvec3)) == 0);
        CHECK(std::memcmp(&a.velocity[0], &b.velocity[0], sizeof(dvec3)) == 0);
    }
}
