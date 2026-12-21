// Gravity on rigid bodies (ADR 0027), checked against what mechanics says: a Kepler
// orbit, the field inside a body, tides in a falling frame against two exact orbits,
// motion seen from a turning frame, a synchronous orbit that stays put above a turning
// surface, and bodies coming to rest on a small world.
#include <plato/sim/orbit.hpp>

#include <cmath>
#include <format>
#include <numbers>
#include <string>

#include "physics_fixture.hpp"

using namespace physics_tests;

namespace {

/// A probe: a small ball that nothing slows and that never sleeps.
std::string probe(std::string_view name, const dvec3& position, const dvec3& velocity) {
    return entity(name, "test.probe", position, velocity);
}

/// A point mass `gm` at `position`, not a frame.
std::string point_mass(std::string_view name, const dvec3& position, f64 gm, f64 radius = 0.0) {
    return std::format(R"({{"name": "{}", "components": {{
        "plato.Transform": {{"position": [{}, {}, {}]}},
        "plato.GravitySource": {{"gm": {}, "radius": {}}}}}}})",
                       name, position.x, position.y, position.z, gm, radius);
}

/// A frame at `position`, turning at `spin`, with `extra` components and `children`.
std::string frame(std::string_view name, const dvec3& position, const dvec3& spin,
                  std::string_view extra, std::string_view children) {
    return std::format(R"({{"name": "{}", "components": {{
        "plato.Transform": {{"position": [{}, {}, {}]}},
        "plato.ReferenceFrame": {{"angular_velocity": [{}, {}, {}]}}{}}},
        "children": [{}]}})",
                       name, position.x, position.y, position.z, spin.x, spin.y, spin.z, extra,
                       children);
}

std::string source(f64 gm, f64 radius = 0.0) {
    return std::format(R"(, "plato.GravitySource": {{"gm": {}, "radius": {}}})", gm, radius);
}

/// A small world of `gm` and `radius` at `position`, solid (a static sphere), and crates
/// let go above it.
std::string rock(const dvec3& position, f64 gm, f64 radius) {
    std::string children = std::format(R"({{"name": "ground", "components": {{
        "plato.Transform": {{"scale": [{}, {}, {}]}},
        "plato.RigidBody": {{"def": "test.ground"}}}}}})",
                                       2.0 * radius, 2.0 * radius, 2.0 * radius);
    const dvec3 drops[] = {
        {0.0, 1.3, 0.0}, {0.3, 1.2, 0.1}, {-0.2, 1.25, 0.25}, {0.1, -1.3, 0.0}, {1.25, 0.2, -0.3}};
    for (usize i = 0; i < std::size(drops); ++i) {
        children += "," + entity(std::format("crate {}", i), "test.crate", radius * drops[i],
                                 dvec3(0.0), dvec3(0.1 * static_cast<f64>(i), 0.0, 0.2));
    }
    return frame("rock", position, dvec3(0.0), source(gm, radius), children);
}

} // namespace

TEST_CASE("a probe goes round a point mass on a Kepler orbit") {
    Fixture f;
    const f64 gm = 1e6;
    const f64 r = 100.0;
    const f64 v = std::sqrt(gm / r);
    f.load(point_mass("sun", dvec3(0.0), gm) + "," +
           probe("probe", dvec3(r, 0.0, 0.0), dvec3(0.0, 0.0, v)));
    const f64 period = 2.0 * std::numbers::pi * r / v;
    const auto ticks = static_cast<u32>(std::llround(period / tick));
    f64 lowest = r;
    f64 highest = r;
    f64 worst_energy = 0.0;
    const f64 energy = 0.5 * v * v - gm / r;
    for (u32 i = 0; i < ticks; ++i) {
        f.step();
        const dvec3 x = f.transform("probe").position;
        const dvec3 u = f.rigid("probe").velocity;
        lowest = std::min(lowest, glm::length(x));
        highest = std::max(highest, glm::length(x));
        worst_energy = std::max(
            worst_energy, std::abs((0.5 * glm::dot(u, u) - gm / glm::length(x)) / energy - 1.0));
    }
    const dvec3 back = f.transform("probe").position;
    MESSAGE(std::format("radius {:.4f} to {:.4f} m; after a period {:.3f} m from the start; "
                        "energy within {:.1e}",
                        lowest, highest, glm::distance(back, dvec3(r, 0.0, 0.0)), worst_energy));
    // Jolt's integrator is first order (symplectic Euler): it keeps the energy, and the
    // radius swings by about n dt / 2 = 0.8% here, at 60 steps a radian.
    CHECK(lowest > 0.99 * r);
    CHECK(highest < 1.01 * r);
    CHECK(glm::distance(back, dvec3(r, 0.0, 0.0)) < 0.01 * r);
    CHECK(worst_energy < 1e-3);
    const auto pull = f.physics().gravity_of(f.named("probe"));
    REQUIRE(pull);
    CHECK(glm::length(*pull) == doctest::Approx(gm / (r * r)).epsilon(0.01));
}

TEST_CASE("inside a body, the pull falls off as for a uniform sphere") {
    // Through a tunnel in a uniform sphere, a body swings harmonically: period
    // 2 pi sqrt(R^3 / gm), whatever the amplitude.
    Fixture f;
    const f64 gm = 1e5;
    const f64 radius = 50.0;
    f.load(point_mass("planet", dvec3(0.0), gm, radius) + "," +
           probe("probe", dvec3(25.0, 0.0, 0.0), dvec3(0.0)));
    const f64 omega = std::sqrt(gm / (radius * radius * radius));
    f64 worst = 0.0;
    for (u32 i = 1; i <= 600; ++i) {
        f.step();
        const f64 expected = 25.0 * std::cos(omega * static_cast<f64>(i) * tick);
        worst = std::max(worst, std::abs(f.transform("probe").position.x - expected));
    }
    MESSAGE(std::format("within {:.3f} m of 25 cos(wt) for 10 s", worst));
    CHECK(worst < 0.25);
}

TEST_CASE("in a frame falling round a planet, a body feels the planet's tide") {
    // A station on a circular orbit, and a body let go some metres out from it at the
    // station's speed. Exact: two Kepler orbits about the planet, the body's less the
    // station's. The tide is taken to first order, so its error is of second order: half
    // as far out, half the error relative to how far the body drifts.
    const auto relative_error = [](f64 out) {
        Fixture f;
        const f64 gm = 4e5;
        const f64 a = 200.0;
        const dvec3 offset(out, 0.0, 0.0);
        const std::string station =
            frame("station", dvec3(a, 0.0, 0.0), dvec3(0.0),
                  std::format(R"(, "plato.Orbit": {{"elements": {{"semi_major_axis": {}}}}})", a),
                  probe("probe", offset, dvec3(0.0)));
        f.load(frame("planet", dvec3(0.0), dvec3(0.0), source(gm), station));
        const sim::StateVector start = sim::state_of({.semi_major_axis = a}, gm);
        const sim::Conic station_path(start, gm);
        const sim::Conic probe_path(
            {.position = start.position + offset, .velocity = start.velocity}, gm);
        f.step(180); // 3 s: an orbit takes 28
        const f64 t = 180.0 * tick;
        const dvec3 exact = probe_path.at(t).position - station_path.at(t).position;
        const dvec3 got = f.transform("probe").position;
        MESSAGE(std::format("{} m out: drifted {:.4f} m; off the exact by {:.4f} m", out,
                            glm::distance(exact, offset), glm::distance(got, exact)));
        CHECK(glm::distance(exact, offset) > 0.1 * out); // the tide moved it
        return glm::distance(got, exact) / glm::distance(exact, offset);
    };
    const f64 far = relative_error(5.0);
    const f64 near = relative_error(2.5);
    CHECK(far < 0.06);
    CHECK(near / far == doctest::Approx(0.5).epsilon(0.15));
}

TEST_CASE("seen from a turning frame, a body at rest in the world goes round") {
    // Let go at rest in a frame turning at w, it moves in a straight line at w x r in
    // the world: in the frame, that line turned back by w t.
    Fixture f;
    const dvec3 spin(0.0, 0.5, 0.0);
    const dvec3 start(10.0, 0.0, 0.0);
    f.load(frame("carousel", dvec3(0.0), spin, "", probe("probe", start, dvec3(0.0))));
    f.step(300);
    const f64 t = 300.0 * tick;
    const dvec3 in_world = start + glm::cross(spin, start) * t;
    const dvec3 exact = glm::angleAxis(-0.5 * t, dvec3(0.0, 1.0, 0.0)) * in_world;
    const dvec3 got = f.transform("probe").position;
    MESSAGE(std::format("{:.3f} m from the start; off by {:.4f} m", glm::distance(got, start),
                        glm::distance(got, exact)));
    CHECK(glm::distance(got, start) > 5.0);
    // First order, as Jolt's integrator is: well under 1% of the way it went. (With the
    // Coriolis term taken explicitly it was four times as far off, and growing.)
    CHECK(glm::distance(got, exact) < 0.006 * glm::distance(got, start));
}

TEST_CASE("a synchronous orbit stays put above a turning surface") {
    // A moon, its surface turning at w, and a probe at rest in the surface's frame at
    // the radius where gravity is just the centripetal pull: (gm / w^2)^(1/3).
    Fixture f;
    const f64 gm = 1e5;
    const f64 w = 0.1;
    const f64 r = std::cbrt(gm / (w * w));
    const std::string surface = frame("surface", dvec3(0.0), dvec3(0.0, w, 0.0), "",
                                      probe("probe", dvec3(r, 0.0, 0.0), dvec3(0.0)) + "," +
                                          frame("cabin", dvec3(r, 0.0, 0.0), dvec3(0.0), "",
                                                entity("rider", "test.crate", dvec3(0.0))));
    f.load(frame("moon", dvec3(1000.0, 0.0, 0.0), dvec3(0.0), source(gm), surface));
    f64 worst = 0.0;
    const auto turn = static_cast<u32>(std::llround(2.0 * std::numbers::pi / w / tick));
    for (u32 i = 0; i < turn; ++i) {
        f.step();
        worst = std::max(worst, glm::distance(f.transform("probe").position, dvec3(r, 0.0, 0.0)));
    }
    MESSAGE(std::format("at {:.2f} m, it stays within {:.4f} m over a turn", r, worst));
    CHECK(worst < 0.01 * r);
    // A frame carried round by the surface, away from its origin, does not fall freely.
    CHECK(f.physics().refusal(f.named("rider")).contains("carried round by 'surface'"));
}

TEST_CASE("crates let go above a small world fall onto it and come to rest") {
    Fixture f;
    const f64 radius = 10.0;
    const f64 gm = 200.0; // 2 m/s^2 at the surface
    f.load(rock(dvec3(300.0, 0.0, 0.0), gm, radius));
    f.step();
    const auto pull = f.physics().gravity_of(f.named("crate 0"));
    REQUIRE(pull);
    CHECK(glm::length(*pull) == doctest::Approx(gm / (13.0 * 13.0)).epsilon(0.01));
    CHECK(pull->y < 0.0); // towards the middle
    u32 ticks = 1;
    while (ticks < 3600 && f.physics().stats().awake > 0) {
        f.step();
        ++ticks;
    }
    MESSAGE(std::format("all asleep after {:.1f} s", static_cast<f64>(ticks) * tick));
    CHECK(f.physics().stats().awake == 0);
    for (int i = 0; i < 5; ++i) {
        const f64 height = glm::length(f.transform(std::format("crate {}", i)).position);
        CHECK(height > radius + 0.45);            // on the ground, not in it
        CHECK(height < radius + 0.5 * 1.8 + 0.5); // not on another crate's top, at most
    }
    // Asleep, they stay asleep: gravity does not wake them.
    f.step(60);
    CHECK(f.physics().stats().awake == 0);
}

TEST_CASE("with gravity, the same run gives the same bits: with jobs and in long ticks") {
    const auto run = [](JobSystem* jobs, u32 ticks_per_step) {
        Fixture f;
        f.jobs = jobs;
        f.load(rock(dvec3(0.0, 0.0, 500.0), 200.0, 10.0) + "," +
               point_mass("far sun", dvec3(4000.0, 0.0, 0.0), 1e9));
        f.step(240 / ticks_per_step, tick * ticks_per_step);
        return state_of(f.world);
    };
    const State once = run(nullptr, 1);
    CHECK(run(nullptr, 1) == once);
    JobSystem jobs({.worker_threads = 3});
    CHECK(run(&jobs, 1) == once);
    CHECK(run(nullptr, 6) == once);
    CHECK(run(&jobs, 12) == once);
}

TEST_CASE("a rigid body that is also a gravity source is refused") {
    Fixture f;
    f.load(entity("pulling", "test.crate", dvec3(0.0), dvec3(0.0), dvec3(0.0),
                  R"(, "plato.GravitySource": {"gm": 10})"));
    f.step();
    CHECK(f.physics().refusal(f.named("pulling")).contains("gravity source"));
    CHECK(f.physics().stats().bodies == 0);
}
