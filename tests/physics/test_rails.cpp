// On rails and off (ADR 0030): bodies far from every focus go on their rails, near one
// they are simulated in full, and they switch back and forth without losing their state.
#include <plato/sim/orbit.hpp>

#include <cmath>
#include <format>
#include <string>

#include "physics_fixture.hpp"

using namespace physics_tests;

namespace {

constexpr f64 gm = 1e6;        ///< the planet's, m^3/s^2
constexpr f64 radius = 1000.0; ///< of the orbits, m
const f64 speed = std::sqrt(gm / radius);
const dvec3 planet_at(5000, 0, 0); ///< from the world's origin, where the focus is placed

/// A planet, and `bodies` (JSON entities) round it.
std::string planet(std::string_view bodies) {
    return std::format(R"({{"name": "planet", "components": {{
        "plato.Transform": {{"position": [{}, {}, {}]}},
        "plato.ReferenceFrame": {{"extent": 1e7}},
        "plato.GravitySource": {{"gm": {}, "radius": 100}}}},
        "children": [{}]}})",
                       planet_at.x, planet_at.y, planet_at.z, gm, bodies);
}

/// A probe coasting on a circular orbit through (radius, 0, 0), heading for -z.
std::string coaster(std::string_view name, std::string_view def = "test.probe",
                    const dvec3& spin = dvec3(0.0)) {
    return std::format(R"({{"name": "{}", "components": {{
        "plato.Transform": {{"position": [{}, 0, 0]}},
        "plato.RigidBody": {{"def": "{}", "angular_velocity": [{}, {}, {}]}},
        "plato.Coast": {{"velocity": [0, 0, {}]}},
        "plato.RailSwitch": {{"promote": 50, "demote": 80}}}}}})",
                       name, radius, def, spin.x, spin.y, spin.z, -speed);
}

/// A focus at the world's origin (not in the planet's frame), far from everything.
std::string watcher() {
    return R"({"name": "watcher", "components": {"plato.Transform": {}, "plato.Focus": {}}})";
}

/// Puts the watcher `offset` from `name`, in world terms.
void watch(Fixture& f, std::string_view name, const dvec3& offset) {
    f.transform("watcher").position = planet_at + f.transform(name).position + offset;
}

const RailStats& rail_stats(Fixture& f) {
    return f.world.resources().get<RailStats>();
}

bool is_off(Fixture& f, std::string_view name) {
    return f.world.registry().get<sim::RailSwitch>(f.named(name)).off_rails;
}

/// Where a body on the circular orbit is at time t.
dvec3 circular(f64 t) {
    const f64 angle = speed / radius * t;
    return radius * dvec3(std::cos(angle), 0.0, -std::sin(angle));
}

} // namespace

TEST_CASE("rail switches: on rails far from every focus, physics near one, and between") {
    Fixture f;
    f.load(planet(coaster("probe")) + "," + watcher());
    f.step();
    CHECK(f.physics().refusal(f.named("probe")).contains("on its rails"));
    CHECK(f.physics().stats().bodies == 0);
    CHECK(rail_stats(f).on_rails == 1);
    CHECK(f.transform("probe").position != dvec3(radius, 0, 0)); // its coast moves it

    // 30 m away: promoted at the end of the tick, a rigid body the next.
    watch(f, "probe", dvec3(30, 0, 0));
    f.step();
    CHECK(is_off(f, "probe"));
    const dvec3 coasting = f.world.registry().get<sim::Coast>(f.named("probe")).velocity;
    CHECK(f.rigid("probe").velocity == coasting);
    f.step();
    CHECK(f.physics().refusal(f.named("probe")) == "");
    CHECK(f.physics().stats().bodies == 1);
    CHECK(rail_stats(f).off_rails == 1);

    // Between the two distances it stays as it is.
    for (int i = 0; i < 30; ++i) {
        watch(f, "probe", dvec3(0, 65, 0));
        f.step();
    }
    CHECK(is_off(f, "probe"));
    // Beyond 80 m: back on its rails, as it was moving.
    watch(f, "probe", dvec3(0, 0, 120));
    f.step();
    CHECK_FALSE(is_off(f, "probe"));
    const auto& coast = f.world.registry().get<sim::Coast>(f.named("probe"));
    CHECK(coast.velocity == f.rigid("probe").velocity);
    f.step();
    CHECK(f.physics().stats().bodies == 0);
    for (int i = 0; i < 30; ++i) {
        watch(f, "probe", dvec3(0, 65, 0));
        f.step();
    }
    CHECK_FALSE(is_off(f, "probe"));
    CHECK(rail_stats(f).promotions == 1);
    CHECK(rail_stats(f).demotions == 1);
}

TEST_CASE("off rails and on again, a coasting body keeps to its orbit") {
    // Near the focus for `ticks` ticks from the 20 s mark, of a minute.
    const auto run = [](int ticks) {
        Fixture f;
        f.load(planet(coaster("probe")) + "," + watcher());
        for (int i = 0; i < 3600; ++i) {
            if (i >= 1200 && i < 1200 + ticks) {
                watch(f, "probe", dvec3(20, 0, 0));
            } else {
                f.transform("watcher").position = dvec3(0.0);
            }
            f.step();
        }
        CHECK(rail_stats(f).promotions == (ticks > 0 ? 1 : 0));
        CHECK(rail_stats(f).demotions == (ticks > 0 ? 1 : 0));
        return f.transform("probe").position;
    };
    const dvec3 exact = circular(60.0);
    // On rails throughout: Kepler's solution, exact.
    CHECK(glm::length(run(0) - exact) < 1e-6);
    // One tick off rails, one physics step: the hand-over itself loses nothing beyond
    // that step's own error (a dt^2 / 2 = 1.4e-4 m) and Jolt's single-precision velocity.
    const f64 brief = glm::length(run(1) - exact);
    // Ten seconds off rails: physics' own error. Jolt's symplectic Euler at 60 Hz follows
    // an orbit a little off the true one, by about (w dt) = 5e-4 of its radius at most;
    // back on rails, the body keeps the slightly different period it was given.
    const dvec3 visited = run(600);
    const f64 off = glm::length(visited - exact);
    MESSAGE("after a minute: one tick off rails ", brief,
            " m from the exact orbit; ten "
            "seconds off them ",
            off, " m, its radius ", glm::length(visited));
    CHECK(brief < 1e-3);
    CHECK(off < 0.5);
    CHECK(glm::length(visited) == doctest::Approx(radius).epsilon(5e-4 / 4));
}

TEST_CASE("an orbit off rails is pushed onto another, and goes on along it") {
    Fixture f;
    f.load(planet(std::format(R"({{"name": "station", "components": {{
        "plato.Transform": {{}},
        "plato.RigidBody": {{"def": "test.probe"}},
        "plato.Orbit": {{"elements": {{"semi_major_axis": {}}}}},
        "plato.RailSwitch": {{"promote": 50, "demote": 80}}}}}})",
                              radius)) +
           "," + watcher());
    f.step();
    watch(f, "station", dvec3(30, 0, 0));
    f.step(2);
    REQUIRE(f.physics().stats().bodies == 1);
    // Its velocity is its orbit's, prograde: speed it up by 5 m/s.
    const dvec3 v = f.rigid("station").velocity;
    CHECK(glm::length(v) == doctest::Approx(speed).epsilon(1e-6));
    f.rigid("station").velocity = v * ((speed + 5.0) / speed);
    f.step();
    watch(f, "station", dvec3(0, 500, 0));
    f.step();
    REQUIRE_FALSE(is_off(f, "station"));
    const dvec3 r = f.transform("station").position;
    const dvec3 u = f.rigid("station").velocity;
    const auto& orbit = f.world.registry().get<sim::Orbit>(f.named("station"));
    // Vis-viva: 1/a = 2/r - v^2/gm.
    const f64 expected = 1.0 / (2.0 / glm::length(r) - glm::dot(u, u) / gm);
    CHECK(orbit.elements.semi_major_axis == doctest::Approx(expected).epsilon(1e-9));
    CHECK(orbit.elements.semi_major_axis > 1.4 * radius);
    CHECK(orbit.epoch == doctest::Approx(f.time));
    // Next tick its rails go on from there, without a jump.
    f.step();
    const f64 moved = glm::length(f.transform("station").position - r);
    CHECK(moved == doctest::Approx(glm::length(u) * tick).epsilon(1e-3));
}

TEST_CASE("on rails, a body turns as it was turning; off them, physics keeps it turning") {
    Fixture f;
    f.load(planet(coaster("spinner", "test.probe", dvec3(0, 0.5, 0))) + "," + watcher());
    f.step(120); // 2 s
    const dquat turned = f.transform("spinner").rotation;
    CHECK(glm::angle(turned) == doctest::Approx(1.0).epsilon(1e-9));
    CHECK(glm::axis(turned).y == doctest::Approx(1.0).epsilon(1e-9));
    watch(f, "spinner", dvec3(30, 0, 0));
    f.step(60);
    CHECK(is_off(f, "spinner"));
    CHECK(f.rigid("spinner").angular_velocity.y == doctest::Approx(0.5).epsilon(1e-5));
}

TEST_CASE("a body physics will not take goes back on its rails, and stays there") {
    Fixture f;
    f.load(planet(coaster("broken", "test.broken")) + "," + watcher());
    f.step();
    watch(f, "broken", dvec3(30, 0, 0));
    f.step(3);
    CHECK_FALSE(is_off(f, "broken"));
    CHECK(rail_stats(f).held.contains(f.named("broken")));
    const dvec3 before = f.transform("broken").position;
    for (int i = 0; i < 10; ++i) {
        watch(f, "broken", dvec3(30, 0, 0));
        f.step();
    }
    CHECK_FALSE(is_off(f, "broken"));
    CHECK(glm::length(f.transform("broken").position - before) ==
          doctest::Approx(10 * speed * tick).epsilon(1e-3)); // still coasting
    CHECK(rail_stats(f).promotions == 1);
}

TEST_CASE("rail switches: what they need, and their checks") {
    CHECK(sim::RailSwitch{}.validate());
    CHECK_FALSE(sim::RailSwitch{.promote = 0.0, .demote = 10.0, .off_rails = false}.validate());
    CHECK_FALSE(sim::RailSwitch{.promote = 20.0, .demote = 10.0, .off_rails = false}.validate());
    CHECK(sim::Focus{}.validate());
    CHECK_FALSE(sim::Focus{.reach = 0.0}.validate());

    Fixture f;
    f.load(planet(R"({"name": "loose", "components": {"plato.Transform": {"position": [900, 0, 0]},
        "plato.RigidBody": {"def": "test.probe"}, "plato.RailSwitch": {}}})"));
    f.step();
    CHECK(f.physics().refusal(f.named("loose")).contains("no rails to go back on"));
}
