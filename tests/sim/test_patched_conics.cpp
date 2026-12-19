// Patched conics: celestial systems, entering and leaving spheres of influence, impacts,
// and paths that come out the same however they are asked for.
#include <plato/core/random.hpp>
#include <plato/core/units.hpp>
#include <plato/sim/gravity.hpp>
#include <plato/sim/integrators.hpp>
#include <plato/sim/patched_conics.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using namespace plato;
using namespace plato::sim;
using namespace plato::literals;

namespace {

/// The Earth (0) and the Moon (1), the Moon's axes turned so nothing may assume they are not.
struct EarthMoon {
    CelestialSystem system;
    i32 earth = -1;
    i32 moon = -1;
    f64 extent = 0.0;

    EarthMoon() {
        const f64 gm_earth = constants::gm_earth;
        const f64 gm_moon = constants::gm_moon;
        extent = sphere_of_influence(constants::moon_semi_major_axis, gm_moon, gm_earth);
        earth = system.add({.gm = gm_earth, .radius = constants::earth_equatorial_radius}).value();
        moon = system
                   .add({.parent = earth,
                         .gm = gm_moon,
                         .radius = 1737.4_km,
                         .extent = extent,
                         .orientation = glm::angleAxis(0.7, glm::normalize(dvec3(1.0, 2.0, 3.0))),
                         .orbit = {.semi_major_axis = constants::moon_semi_major_axis,
                                   .eccentricity = 0.0549,
                                   .inclination = 5.1_deg},
                         .orbit_gm = gm_earth + gm_moon,
                         .epoch = 1000.0})
                   .value();
    }

    /// From a low orbit, off along it fast enough to reach the Moon, aimed to get there
    /// when it does: `lead` radians ahead of the point opposite the start.
    [[nodiscard]] StateVector departure(f64 time, f64 lead) const {
        const f64 low = 6700.0_km;
        const f64 far = constants::moon_semi_major_axis;
        const f64 a = 0.5 * (low + far);
        const f64 coast = std::numbers::pi / mean_motion(a, constants::gm_earth);
        const StateVector then = system.state(moon, time + coast);
        const dvec3 normal = glm::normalize(glm::cross(then.position, then.velocity));
        const dvec3 out = glm::angleAxis(lead, normal) * glm::normalize(then.position) * -1.0;
        const f64 speed = std::sqrt(constants::gm_earth * (2.0 / low - 1.0 / a));
        return {.position = out * low, .velocity = glm::cross(normal, out) * speed};
    }
};

} // namespace

TEST_CASE("celestial systems: what they refuse, and converting between bodies") {
    EarthMoon s;
    CHECK_FALSE(s.system.add({.parent = 5, .gm = 1.0}));
    CHECK_FALSE(s.system.add({.gm = 0.0}));
    CHECK_FALSE(s.system.add({.gm = 1.0, .extent = -1.0}));
    CHECK_FALSE(s.system.add({.parent = 0, .gm = 1.0, .orbit = {.eccentricity = 1.0}}));
    CHECK_FALSE(s.system.add({.parent = 0, .gm = 1.0, .orbit_gm = 0.0}));
    const i32 orbiter = s.system
                            .add({.parent = s.moon,
                                  .gm = 1.0,
                                  .orbit = {.semi_major_axis = 2000.0_km},
                                  .orbit_gm = constants::gm_moon})
                            .value();
    CHECK(s.system.bodies().size() == 3);
    CHECK(s.system.root_of(orbiter) == s.earth);

    const StateVector state{.position = {1.0e6, -2.0e6, 3.0e5}, .velocity = {10.0, 20.0, -5.0}};
    const f64 time = 123'456.0;
    for (const i32 from : {s.earth, s.moon, orbiter}) {
        for (const i32 to : {s.earth, s.moon, orbiter}) {
            const StateVector there = s.system.convert(state, from, to, time);
            const StateVector back = s.system.convert(there, to, from, time);
            CHECK(glm::length(back.position - state.position) < 1e-6);
            CHECK(glm::length(back.velocity - state.velocity) < 1e-9);
        }
    }
    // The Moon's centre, from the Earth; and the axes.
    const StateVector centre = s.system.convert({}, s.moon, s.earth, time);
    CHECK(glm::length(centre.position - s.system.state(s.moon, time).position) < 1e-6);
    const dquat turn = s.system.orientation(s.moon, s.earth);
    CHECK(glm::length(turn * dvec3(1.0, 0.0, 0.0) -
                      s.system.body(s.moon).orientation * dvec3(1.0, 0.0, 0.0)) < 1e-15);
}

TEST_CASE("a flight to the Moon: in at its sphere, past it, and out again") {
    const EarthMoon s;
    const f64 start = 5000.0;
    ConicPath path = begin_path(s.system, s.earth, s.departure(start, 0.0), start);
    extend_path(s.system, path, start + 30.0_day);
    REQUIRE(path.segments.size() >= 3);
    const ConicSegment& there = path.segments[0];
    const ConicSegment& past = path.segments[1];
    const ConicSegment& away = path.segments[2];
    CHECK(there.body == s.earth);
    CHECK(there.ending == SegmentEnd::Enters);
    CHECK(there.next == s.moon);
    CHECK(past.body == s.moon);
    CHECK(past.ending == SegmentEnd::Leaves);
    CHECK(away.body == s.earth);
    CHECK(there.end - there.start > 3.0_day);
    CHECK(there.end - there.start < 6.0_day);
    CHECK_FALSE(past.orbit.closed()); // it comes in faster than the Moon could hold
    MESSAGE("in after ", (there.end - start) / 1.0_day, " days, out after ",
            (past.end - start) / 1.0_day, ", periapsis ", past.orbit.periapsis() / 1.0_km, " km");

    // In at the extent, out at leave_factor of it.
    CHECK(glm::length(past.at(past.start).position) == doctest::Approx(s.extent));
    CHECK(glm::length(past.at(past.end).position) ==
          doctest::Approx(s.extent * FrameTree::leave_factor));
    // Not a moment before: until then it was outside.
    for (u32 i = 0; i < 1000; ++i) {
        const f64 time = there.start + (there.end - there.start) * 0.001 * i;
        const StateVector seen = s.system.convert(there.at(time), s.earth, s.moon, time);
        CHECK(glm::length(seen.position) > s.extent);
    }
    // No jump where the segments join.
    for (usize i = 1; i < path.segments.size(); ++i) {
        const ConicSegment& before = path.segments[i - 1];
        const ConicSegment& after = path.segments[i];
        CHECK(before.end == after.start);
        const StateVector a =
            s.system.convert(before.at(before.end), before.body, s.earth, before.end);
        const StateVector b =
            s.system.convert(after.at(after.start), after.body, s.earth, after.start);
        CHECK(glm::length(a.position - b.position) < 1e-5);
        CHECK(glm::length(a.velocity - b.velocity) < 1e-9);
    }
    // The Moon's pull changed its energy about the Earth: the point of a fly-by.
    CHECK(std::abs(away.orbit.energy() / there.orbit.energy() - 1.0) > 0.01);

    CHECK(path.at(start - 1.0).body == s.earth);
    CHECK(path.at(past.start).body == s.moon);
    CHECK(&path.at(path.end() + 1.0) == &path.segments.back());
    const usize count = path.segments.size();
    path.forget_before(past.start + 1.0);
    CHECK(path.segments.size() == count - 1);
    CHECK(path.segments.front().body == s.moon);
    path.forget_before(1.0e12);
    CHECK(path.segments.size() == 1);
}

TEST_CASE("on the way to the Moon, patched conics are within 1.5% of N-body gravity") {
    const EarthMoon s;
    const f64 share = constants::gm_moon / (constants::gm_earth + constants::gm_moon);
    const StateVector craft = s.departure(0.0, 0.0);
    const StateVector moon = s.system.state(s.moon, 0.0);
    ConicPath path = begin_path(s.system, s.earth, craft, 0.0);
    extend_path(s.system, path, 10.0_day);
    REQUIRE(path.segments.front().ending == SegmentEnd::Enters);

    // The Earth, the Moon and the craft about their barycentre, all integrated.
    ParticleState state;
    for (const StateVector& each : {StateVector{}, moon, craft}) {
        state.position.push_back(each.position - moon.position * share);
        state.velocity.push_back(each.velocity - moon.velocity * share);
    }
    GravitySources sources;
    sources.resize(2);
    const auto pull = [&](f64, std::span<const dvec3> x, std::span<const dvec3>,
                          std::span<dvec3> a) {
        sources.set(0, x[0], constants::gm_earth);
        sources.set(1, x[1], constants::gm_moon);
        gravity_accelerations(sources, x, a, 0.0);
    };
    auto integrator =
        Integrator::create({.method = "dormand_prince45", .relative_tolerance = 1e-12});
    REQUIRE(integrator);
    f64 worst = 0.0;
    while (state.time + 1.0_h < path.segments.front().end) {
        integrator->advance(state, 1.0_h, pull);
        const dvec3 truth = state.position[2] - state.position[0];
        worst = std::max(worst, glm::length(path.at(state.time).at(state.time).position - truth) /
                                    glm::length(truth));
    }
    MESSAGE("worst before the Moon's sphere: ", 100.0 * worst, "% of its distance");
    CHECK(worst < 0.015);
}

TEST_CASE("a path is the same however it is asked for") {
    const EarthMoon s;
    const StateVector state = s.departure(0.0, 0.0);
    ConicPath once = begin_path(s.system, s.earth, state, 0.0);
    extend_path(s.system, once, 60.0_day);
    ConicPath often = begin_path(s.system, s.earth, state, 0.0);
    for (u32 hour = 1; hour <= 60 * 24; ++hour) {
        extend_path(s.system, often, hour * 1.0_h);
    }
    ConicPath narrow = begin_path(s.system, s.earth, state, 0.0);
    extend_path(s.system, narrow, 60.0_day, 2); // full after two; then given room
    CHECK(narrow.segments.size() == 2);
    extend_path(s.system, narrow, 60.0_day);

    REQUIRE(once.segments.size() >= 3);
    for (const ConicPath* other : {&often, &narrow}) {
        REQUIRE(other->segments.size() == once.segments.size());
        for (usize i = 0; i < once.segments.size(); ++i) {
            CHECK(other->segments[i].body == once.segments[i].body);
            CHECK(other->segments[i].ending == once.segments[i].ending);
            // Bit for bit: a close fly-by would blow any difference up.
            CHECK(other->segments[i].start == once.segments[i].start);
            CHECK(other->segments[i].end == once.segments[i].end);
            const f64 middle = 0.5 * (once.segments[i].start + once.segments[i].end);
            CHECK(other->segments[i].at(middle).position == once.segments[i].at(middle).position);
        }
    }
}

TEST_CASE("impacts end a path, and starting inside a sphere goes straight into it") {
    const EarthMoon s;
    // Down from 10 000 km, too slow to miss.
    ConicPath falling =
        begin_path(s.system, s.earth,
                   {.position = {10'000.0_km, 0.0, 0.0}, .velocity = {0.0, 0.0, 2000.0}}, 100.0);
    extend_path(s.system, falling, 10.0_day);
    REQUIRE(falling.impacts());
    CHECK(falling.segments.size() == 1);
    CHECK(glm::length(falling.segments[0].at(falling.end()).position) ==
          doctest::Approx(constants::earth_equatorial_radius));
    const f64 end = falling.end();
    extend_path(s.system, falling, 20.0_day); // nothing more to find
    CHECK(falling.end() == end);

    // Aimed at the Moon's middle: down on it, not on the Earth.
    ConicPath hit = begin_path(s.system, s.earth, s.departure(5000.0, 0.12), 5000.0);
    extend_path(s.system, hit, 30.0_day);
    REQUIRE(hit.impacts());
    CHECK(hit.segments.back().body == s.moon);

    // Launched from the surface: up, then down where the ellipse meets it again.
    ConicPath lobbed = begin_path(s.system, s.earth,
                                  {.position = {constants::earth_equatorial_radius, 0.0, 0.0},
                                   .velocity = {3000.0, 0.0, 3000.0}},
                                  0.0);
    extend_path(s.system, lobbed, 1.0_day);
    REQUIRE(lobbed.impacts());
    CHECK(lobbed.end() > 100.0);
    CHECK(lobbed.end() < 3000.0);
    // At rest on it: down at once.
    ConicPath resting = begin_path(
        s.system, s.earth, {.position = {constants::earth_equatorial_radius, 0.0, 0.0}}, 5.0);
    extend_path(s.system, resting, 1.0_day);
    CHECK(resting.impacts());
    CHECK(resting.end() == 5.0);

    // Beside the Moon, but told as of the Earth: about the Moon from the start.
    const StateVector beside = s.system.convert(
        {.position = {5000.0_km, 0.0, 0.0}, .velocity = {0.0, 900.0, 0.0}}, s.moon, s.earth, 7.0);
    ConicPath handed = begin_path(s.system, s.earth, beside, 7.0);
    extend_path(s.system, handed, 1.0_day);
    REQUIRE(handed.segments.size() == 1);
    CHECK(handed.segments[0].body == s.moon);
    CHECK(handed.segments[0].orbit.closed());
}

TEST_CASE("no entry is missed: random paths against a fine search") {
    // A toy planet with two moons, close together and quick, so paths meet them often.
    CelestialSystem system;
    const i32 planet = system.add({.gm = 30'000.0}).value();
    for (const auto& [a, gm] : {std::pair(150.0, 100.0), std::pair(300.0, 600.0)}) {
        REQUIRE(system.add({.parent = planet,
                            .gm = gm,
                            .extent = sphere_of_influence(a, gm, 30'000.0),
                            .orbit = {.semi_major_axis = a, .eccentricity = 0.1},
                            .orbit_gm = 30'000.0 + gm}));
    }
    Pcg32 random(99);
    u32 entries = 0;
    for (u32 i = 0; i < 300; ++i) {
        const dquat way = glm::angleAxis(random.uniform(0.0, tau), dvec3(0.0, 1.0, 0.0));
        const f64 low = random.uniform(30.0, 60.0);
        const f64 speed = std::sqrt(2.0 * 30'000.0 / low) * random.uniform(0.88, 0.99);
        const StateVector state{
            .position = way * dvec3(low, 0.0, 0.0),
            .velocity = way * dvec3(random.uniform(-5.0, 5.0), random.uniform(-3.0, 3.0), -speed)};
        ConicPath path = begin_path(system, planet, state, 0.0);
        extend_path(system, path, 120.0, 2);
        // The first time a search at fixed times finds it inside either moon's sphere.
        const Conic orbit(state, 30'000.0);
        const auto gap = [&](i32 moon, f64 time) {
            return glm::length(orbit.at(time).position - system.state(moon, time).position) -
                   system.body(moon).extent;
        };
        f64 found = 120.0;
        for (f64 time = 0.0; time < found; time += 0.05) {
            if (gap(1, time) < 0.0 || gap(2, time) < 0.0) {
                found = time;
            }
        }
        const ConicSegment& first = path.segments.front();
        if (found < 120.0) {
            REQUIRE(first.ending == SegmentEnd::Enters);
        }
        if (first.ending == SegmentEnd::Enters) { // perhaps a graze too short for the search
            ++entries;
            CHECK(first.end <= found);
            CHECK(std::abs(gap(first.next, first.end)) < 1e-6);
        }
    }
    MESSAGE(entries, " of 300 paths met a moon");
    CHECK(entries > 30); // enough to have tested something
}
