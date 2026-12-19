// Two-body orbits: elements to states and back, Kepler's equation, conics of every kind
// against the integrators, crossings, and the textbook numbers of the Sun, Earth and Moon.
#include <plato/core/random.hpp>
#include <plato/core/units.hpp>
#include <plato/sim/gravity.hpp>
#include <plato/sim/integrators.hpp>
#include <plato/sim/orbit.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

using namespace plato;
using namespace plato::sim;
using namespace plato::literals;

namespace {

constexpr f64 half_turn = std::numbers::pi;
constexpr f64 two_pi = 2.0 * half_turn;

f64 angle_between(f64 a, f64 b) {
    return std::abs(std::remainder(a - b, two_pi));
}

f64 relative(const dvec3& a, const dvec3& b) {
    return glm::length(a - b) / glm::length(b);
}

/// Where `state` is after `time`, by Dormand–Prince at tight tolerances.
StateVector integrated(const StateVector& state, f64 gm, f64 time) {
    auto integrator = Integrator::create({.method = "dormand_prince45",
                                          .relative_tolerance = 1e-13,
                                          .position_tolerance = 1e-12,
                                          .velocity_tolerance = 1e-12});
    REQUIRE(integrator);
    ParticleState run;
    run.position = {state.position};
    run.velocity = {state.velocity};
    const auto pull = [gm](f64, std::span<const dvec3> x, std::span<const dvec3>,
                           std::span<dvec3> a) {
        const f64 r = glm::length(x[0]);
        a[0] = x[0] * (-gm / (r * r * r));
    };
    integrator->advance(run, time, pull);
    return {.position = run.position[0], .velocity = run.velocity[0]};
}

} // namespace

TEST_CASE("orbital elements to a state and back, to 1e-12") {
    Pcg32 random(45);
    f64 worst = 0.0;
    f64 worst_state = 0.0;
    for (u32 i = 0; i < 20'000; ++i) {
        const bool hyperbola = i % 4 == 3;
        const f64 gm = std::pow(10.0, random.uniform(3.0, 20.0));
        const f64 size = std::pow(10.0, random.uniform(2.0, 12.0));
        const OrbitalElements elements{
            .semi_major_axis = hyperbola ? -size : size,
            .eccentricity = hyperbola ? random.uniform(1.1, 5.0) : random.uniform(0.01, 0.95),
            .inclination = random.uniform(0.01, half_turn - 0.01),
            .ascending_node = random.uniform(0.0, two_pi),
            .argument_of_periapsis = random.uniform(0.0, two_pi),
            .mean_anomaly = hyperbola ? random.uniform(-10.0, 10.0) : random.uniform(0.0, two_pi)};
        REQUIRE(elements.validate());
        const StateVector state = state_of(elements, gm);
        const auto back = elements_of(state, gm);
        REQUIRE(back);
        const f64 mean_error = hyperbola
                                   ? std::abs(back->mean_anomaly - elements.mean_anomaly) / 10.0
                                   : angle_between(back->mean_anomaly, elements.mean_anomaly);
        // Periapsis is only as sharply placed as the orbit is eccentric, and the node as
        // it is inclined: those angles are weighed by it.
        const f64 round = std::min(1.0, elements.eccentricity);
        const f64 tilt = std::sin(elements.inclination);
        worst =
            std::max({worst, std::abs(back->semi_major_axis / elements.semi_major_axis - 1.0),
                      std::abs(back->eccentricity - elements.eccentricity),
                      std::abs(back->inclination - elements.inclination),
                      angle_between(back->ascending_node, elements.ascending_node) * tilt,
                      angle_between(back->argument_of_periapsis, elements.argument_of_periapsis) *
                          round * tilt,
                      mean_error * round});
        const StateVector again = state_of(*back, gm);
        worst_state = std::max({worst_state, relative(again.position, state.position),
                                relative(again.velocity, state.velocity)});
    }
    MESSAGE("worst element error ", worst, ", worst state error ", worst_state);
    CHECK(worst < 1e-12);
    CHECK(worst_state < 1e-12);
}

TEST_CASE("elements: axes, and the angles that have no meaning") {
    // Flat: in the x-z plane, periapsis on +x, going toward -z (about +y).
    const StateVector flat = state_of({.semi_major_axis = 10.0, .eccentricity = 0.5}, 1.0);
    CHECK(relative(flat.position, dvec3(5.0, 0.0, 0.0)) < 1e-15);
    CHECK(flat.velocity.z < 0.0);
    CHECK(std::abs(flat.velocity.x) + std::abs(flat.velocity.y) < 1e-15);
    // Inclined: from the ascending node (+x) it climbs toward +y, the north.
    const StateVector up = state_of({.semi_major_axis = 10.0, .inclination = 0.5}, 1.0);
    CHECK(up.velocity.y > 0.0);

    // A circle in the plane: everything is in the mean anomaly.
    const auto circle =
        elements_of(state_of({.semi_major_axis = 10.0, .mean_anomaly = 1.0}, 1.0), 1.0);
    REQUIRE(circle);
    CHECK(circle->ascending_node == 0.0);
    CHECK(circle->inclination == 0.0);
    CHECK(circle->argument_of_periapsis + circle->mean_anomaly == doctest::Approx(1.0));
    // Flat but not round: periapsis counts from +x.
    const auto leaning = elements_of(state_of({.semi_major_axis = 10.0,
                                               .eccentricity = 0.3,
                                               .ascending_node = 1.0,
                                               .argument_of_periapsis = 0.5},
                                              1.0),
                                     1.0);
    REQUIRE(leaning);
    CHECK(leaning->ascending_node == 0.0);
    CHECK(leaning->argument_of_periapsis == doctest::Approx(1.5));
    const auto backward =
        elements_of({.position = {10.0, 0.0, 0.0}, .velocity = {0.0, 0.0, 0.3}}, 1.0);
    REQUIRE(backward);
    CHECK(backward->inclination == doctest::Approx(half_turn));

    // No elements: a straight line, a parabola (v^2 = 2 / r), no pull.
    CHECK_FALSE(elements_of({.position = {1.0, 0.0, 0.0}, .velocity = {0.5, 0.0, 0.0}}, 1.0));
    CHECK_FALSE(elements_of({.position = {2.0, 0.0, 0.0}, .velocity = {0.0, 0.0, 1.0}}, 1.0));
    CHECK_FALSE(elements_of({.position = {1.0, 0.0, 0.0}, .velocity = {0.0, 0.0, 1.0}}, 0.0));

    CHECK_FALSE(OrbitalElements{.semi_major_axis = -1.0}.validate());
    CHECK_FALSE(OrbitalElements{.eccentricity = 1.0}.validate());
    CHECK_FALSE(OrbitalElements{.semi_major_axis = 5.0, .eccentricity = 2.0}.validate());
    CHECK_FALSE(OrbitalElements{.inclination = std::nan("")}.validate());
    CHECK(OrbitalElements{.semi_major_axis = -5.0, .eccentricity = 2.0}.validate());
}

TEST_CASE("Kepler's equation, from a circle to all but a parabola") {
    // The error is measured in M: near a parabola's periapsis a rounding error in M moves
    // E a long way.
    f64 worst = 0.0;
    for (const f64 e : {0.0, 1e-9, 0.0167, 0.3, 0.7, 0.95, 0.999, 0.999999}) {
        for (i32 i = -200; i <= 200; ++i) {
            const f64 anomaly = 0.05 * i;
            const f64 mean = anomaly - e * std::sin(anomaly);
            const f64 solved = eccentric_anomaly(mean, e);
            worst = std::max(worst, std::abs(solved - e * std::sin(solved) - mean));
        }
    }
    CHECK(worst < 1e-14);
    CHECK(eccentric_anomaly(0.0, 0.5) == 0.0);
    CHECK(eccentric_anomaly(half_turn, 0.5) == doctest::Approx(half_turn));
    CHECK(eccentric_anomaly(20.0 * half_turn + 1.0, 0.5) ==
          doctest::Approx(20.0 * half_turn + eccentric_anomaly(1.0, 0.5)));
    worst = 0.0;
    for (const f64 e : {1.000001, 1.001, 1.2, 3.0, 50.0}) {
        for (i32 i = -200; i <= 200; ++i) {
            const f64 anomaly = 0.05 * i;
            const f64 mean = e * std::sinh(anomaly) - anomaly;
            const f64 solved = hyperbolic_anomaly(mean, e);
            worst = std::max(worst, std::abs(e * std::sinh(solved) - solved - mean) /
                                        std::max(1.0, std::abs(mean)));
        }
    }
    CHECK(worst < 1e-13);
}

TEST_CASE("conics match the integrated path, whatever their shape") {
    const f64 gm = 1000.0;
    const f64 escape = std::sqrt(2.0 * gm / 10.0); // at r = 10
    struct Case {
        const char* what;
        dvec3 velocity;
        f64 time;
    };
    for (const Case& c :
         {Case{"circle", {0.0, 10.0, 0.0}, 5.0}, Case{"ellipse, outbound", {4.0, 8.0, -3.0}, 5.0},
          Case{"ellipse, inbound", {-6.0, 4.0, 3.0}, 5.0},
          Case{"nearly a parabola", {0.0, escape * (1.0 - 1e-9), 0.0}, 50.0},
          Case{"parabola", {0.0, escape, 0.0}, 50.0},
          Case{"just past a parabola", {0.0, escape * (1.0 + 1e-9), 0.0}, 50.0},
          Case{"hyperbola, inbound", {-15.0, 5.0, 2.0}, 5.0},
          Case{"fast hyperbola", {-60.0, 30.0, 0.0}, 50.0},
          Case{"straight up", {20.0, 0.0, 0.0}, 5.0}}) {
        CAPTURE(c.what);
        const StateVector state{.position = {10.0, 0.0, 0.0}, .velocity = c.velocity};
        const Conic conic(state, gm);
        const StateVector expected = integrated(state, gm, c.time);
        const StateVector got = conic.at(c.time);
        CHECK(relative(got.position, expected.position) < 1e-9);
        CHECK(relative(got.velocity, expected.velocity) < 1e-9);
        // And back: from there, the same time backward.
        const StateVector back = Conic(got, gm).at(-c.time);
        CHECK(relative(back.position, state.position) < 1e-9);
        CHECK(conic.at(0.0).position == state.position);
    }
}

TEST_CASE("a conic's shape, and where it is after thousands of orbits") {
    const f64 gm = constants::gm_earth;
    const OrbitalElements elements{.semi_major_axis = 26'600.0_km, // Molniya
                                   .eccentricity = 0.74,
                                   .inclination = 63.4_deg,
                                   .ascending_node = 1.0,
                                   .argument_of_periapsis = 270.0_deg,
                                   .mean_anomaly = 0.3};
    const Conic conic(state_of(elements, gm), gm);
    CHECK(conic.closed());
    CHECK(conic.period() == doctest::Approx(two_pi / mean_motion(26'600.0_km, gm)));
    CHECK(conic.period() == doctest::Approx(0.5 * constants::sidereal_day).epsilon(0.01));
    CHECK(conic.periapsis() == doctest::Approx(26'600.0_km * 0.26));
    CHECK(conic.apoapsis() == doctest::Approx(26'600.0_km * 1.74));
    CHECK(conic.eccentricity() == doctest::Approx(0.74));
    CHECK(conic.energy() ==
          doctest::Approx(orbital_energy(conic.start().position, conic.start().velocity, gm)));
    for (const f64 t : {-5.0 * conic.period() + 100.0, 777.0, 12'345.0 * conic.period() + 5000.0}) {
        // Two ways there: the elements and the universal variables.
        const StateVector a = conic.at(t);
        const StateVector b = state_of(elements, gm, t);
        CHECK(relative(a.position, b.position) < 1e-9);
        CHECK(relative(a.velocity, b.velocity) < 1e-9);
    }
    // By anomaly: an orbit comes round to its start, a period later.
    const Conic::Point round = conic.at_anomaly(conic.anomaly_per_orbit());
    CHECK(round.time == doctest::Approx(conic.period()));
    CHECK(relative(round.state.position, conic.start().position) < 1e-12);
    CHECK(conic.at_anomaly(conic.anomaly_at(5000.0)).time == doctest::Approx(5000.0));
}

TEST_CASE("crossings: when a conic passes a distance") {
    const f64 gm = 1000.0;
    Pcg32 random(7);
    for (u32 i = 0; i < 500; ++i) {
        const StateVector state{.position = {10.0, 0.0, 0.0},
                                .velocity = {random.uniform(-12.0, 12.0), random.uniform(1.0, 12.0),
                                             random.uniform(-5.0, 5.0)}};
        const Conic conic(state, gm);
        const f64 far = std::min(conic.apoapsis(), conic.periapsis() + 100.0);
        const f64 radius =
            conic.periapsis() + random.uniform(0.01, 0.99) * (far - conic.periapsis());
        for (const auto direction : {Conic::Crossing::Outbound, Conic::Crossing::Inbound}) {
            const f64 from = conic.closed() ? random.uniform(-3.0, 3.0) * conic.period() : -1e6;
            const auto time = conic.next_crossing(radius, direction, from);
            REQUIRE(time);
            CHECK(*time >= from);
            if (conic.closed()) {
                CHECK(*time <= from + conic.period() * (1.0 + 1e-9));
            }
            const StateVector there = conic.at(*time);
            CHECK(glm::length(there.position) == doctest::Approx(radius).epsilon(1e-9));
            CHECK((glm::dot(there.position, there.velocity) > 0.0) ==
                  (direction == Conic::Crossing::Outbound));
        }
        CHECK_FALSE(conic.next_crossing(0.99 * conic.periapsis(), Conic::Crossing::Inbound, 0.0));
        if (conic.closed()) {
            CHECK_FALSE(
                conic.next_crossing(1.01 * conic.apoapsis(), Conic::Crossing::Outbound, 0.0));
        }
    }
    // An open orbit passes each way once.
    const Conic open({.position = {10.0, 0.0, 0.0}, .velocity = {20.0, 10.0, 0.0}}, gm);
    CHECK(open.next_crossing(20.0, Conic::Crossing::Outbound, 0.0));
    CHECK_FALSE(open.next_crossing(20.0, Conic::Crossing::Inbound, 0.0));
    CHECK_FALSE(open.next_crossing(9.0, Conic::Crossing::Outbound, 0.0));
}

TEST_CASE("spheres of influence and Hill radii: the textbook numbers") {
    const f64 earth = constants::gm_earth;
    const f64 sun = constants::gm_sun;
    CHECK(sphere_of_influence(1.0_AU, earth, sun) == doctest::Approx(9.24e8).epsilon(0.002));
    CHECK(sphere_of_influence(constants::moon_semi_major_axis, constants::gm_moon, earth) ==
          doctest::Approx(6.62e7).epsilon(0.003));
    CHECK(hill_radius(1.0_AU, 0.0167, earth, sun) == doctest::Approx(1.471e9).epsilon(0.002));
}

TEST_CASE("Lagrange points: where the pulls and the turning balance") {
    for (const f64 ratio : {3.0e-6, 0.0123, 0.3, 1.0}) {
        CAPTURE(ratio);
        const f64 m1 = 1000.0;
        const f64 m2 = ratio * m1;
        const f64 total = m1 + m2;
        // A circular pair, 50 apart, tilted.
        const StateVector pair =
            state_of({.semi_major_axis = 50.0, .inclination = 0.4, .mean_anomaly = 2.0}, total);
        const f64 rate = mean_motion(50.0, total);
        const auto points = lagrange_points(pair, m1, m2);
        for (const StateVector& point : points) {
            // Seen from the barycentre, each must fall inward just as fast as it turns.
            const dvec3 barycentre = pair.position * (m2 / total);
            const dvec3 from_1 = point.position;
            const dvec3 from_2 = point.position - pair.position;
            const dvec3 pull = -from_1 * (m1 / std::pow(glm::length(from_1), 3.0)) -
                               from_2 * (m2 / std::pow(glm::length(from_2), 3.0));
            const dvec3 turning = (point.position - barycentre) * (-rate * rate);
            CHECK(glm::length(pull - turning) < 1e-10 * rate * rate * 50.0);
            CHECK(glm::length(point.velocity) ==
                  doctest::Approx(rate * glm::length(point.position)));
        }
        const auto distance = [&](usize i) { return glm::length(points[i].position); };
        CHECK(distance(0) < 50.0);
        CHECK(distance(1) > 50.0);
        CHECK(glm::dot(points[2].position, pair.position) < 0.0);
        CHECK(distance(3) == doctest::Approx(50.0));
        CHECK(glm::length(points[3].position - pair.position) == doctest::Approx(50.0));
        CHECK(glm::dot(points[3].position, pair.velocity) > 0.0); // L4 leads
        CHECK(glm::dot(points[4].position, pair.velocity) < 0.0);
    }
    // The Sun and the Earth: L1 and L2 about 1.5 million km either side.
    const auto earth = lagrange_points(
        state_of({.semi_major_axis = 1.0_AU}, constants::gm_sun + constants::gm_earth),
        constants::gm_sun, constants::gm_earth);
    CHECK(1.0_AU - glm::length(earth[0].position) == doctest::Approx(1.491e9).epsilon(0.002));
    CHECK(glm::length(earth[1].position) - 1.0_AU == doctest::Approx(1.501e9).epsilon(0.002));

    CHECK(triangular_points_stable(constants::gm_earth, constants::gm_moon));
    CHECK(triangular_points_stable(25.0, 1.0)); // Routh: 24.96 to 1 is the limit
    CHECK(triangular_points_stable(1.0, 25.0));
    CHECK_FALSE(triangular_points_stable(24.9, 1.0));
}

TEST_CASE("a body at the Sun-Earth L4 point stays nearby; at L1 it does not") {
    const f64 sun = constants::gm_sun;
    const f64 earth = constants::gm_earth;
    const StateVector pair = state_of({.semi_major_axis = 1.0_AU}, sun + earth);
    const auto points = lagrange_points(pair, sun, earth);

    // Four bodies about the barycentre: the Sun, the Earth, and nothings at L4 and L1.
    const f64 share = earth / (sun + earth);
    ParticleState state;
    for (const StateVector& s : {StateVector{}, pair, points[3], points[0]}) {
        state.position.push_back(s.position - pair.position * share);
        state.velocity.push_back(s.velocity - pair.velocity * share);
    }
    // Each starts a little off its point: L4 10 000 km out, L1 only 100 km. (Off L4 it
    // swings slowly along the Earth's orbit, many times further than it was moved.)
    state.position[2] += pair.position * (10'000.0_km / 1.0_AU);
    state.position[3] += pair.position * (100.0_km / 1.0_AU);
    GravitySources sources;
    sources.resize(2);
    const auto pull = [&](f64, std::span<const dvec3> x, std::span<const dvec3>,
                          std::span<dvec3> a) {
        sources.set(0, x[0], sun);
        sources.set(1, x[1], earth);
        gravity_accelerations(sources, x, a, 0.0);
    };
    auto integrator = Integrator::create({.method = "yoshida4", .max_step = 1.0_day});
    REQUIRE(integrator);
    f64 from_l4 = 0.0; // the furthest, over a century
    f64 from_l1 = 0.0; // the same, over two years
    for (u32 month = 0; month < 12 * 100; ++month) {
        integrator->advance(state, 30.4375_day, pull);
        const dvec3 sun_at = state.position[0];
        const StateVector now{.position = state.position[1] - sun_at,
                              .velocity = state.velocity[1] - state.velocity[0]};
        const auto moving = lagrange_points(now, sun, earth);
        from_l4 = std::max(from_l4, glm::length(state.position[2] - sun_at - moving[3].position));
        if (month < 24) {
            from_l1 =
                std::max(from_l1, glm::length(state.position[3] - sun_at - moving[0].position));
        }
    }
    MESSAGE("furthest from L4 in a century: ", from_l4 / 1.0_AU,
            " AU; from L1 in two years: ", from_l1 / 1.0_AU, " AU");
    CHECK(from_l4 < 0.05 * 1.0_AU);
    CHECK(from_l1 > 1e-2 * 1.0_AU);
}
