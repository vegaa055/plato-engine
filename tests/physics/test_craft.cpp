// Craft (ADR 0028), checked against what mechanics says: a burn against Tsiolkovsky,
// thrusters that push without turning and turn without pushing, assist that holds a rate
// and a velocity (and a craft still against gravity), and reaction wheels that keep the
// angular momentum they take.
#include <cmath>
#include <format>
#include <numeric>
#include <string>

#include "physics_fixture.hpp"

using namespace physics_tests;

namespace {

/// A craft of definition `def` at `position`, with controls `controls` (JSON fields).
std::string craft(std::string_view name, std::string_view def, const dvec3& position,
                  std::string_view controls, const dvec3& spin = dvec3(0.0)) {
    return entity(name, "test.hull", position, dvec3(0.0), spin,
                  std::format(R"(, "plato.Craft": {{"def": "{}"}},
                                 "plato.CraftControls": {{{}}})",
                              def, controls));
}

/// A point mass `gm` at `position`.
std::string point_mass(const dvec3& position, f64 gm) {
    return std::format(R"({{"name": "sun", "components": {{
        "plato.Transform": {{"position": [{}, {}, {}]}},
        "plato.GravitySource": {{"gm": {}}}}}}})",
                       position.x, position.y, position.z, gm);
}

CraftStatus status_of(Fixture& f, std::string_view name) {
    const auto status = f.physics().craft_of(f.named(name));
    REQUIRE(status);
    return *status;
}

CraftControls& controls_of(Fixture& f, std::string_view name) {
    return f.world.registry().get<CraftControls>(f.named(name));
}

/// The total of the thrusters' thrusts at their throttles, N.
f64 thrust_used(const CraftStatus& status, f64 each) {
    return each * std::accumulate(status.throttles.begin(), status.throttles.end(), 0.0);
}

} // namespace

TEST_CASE("a burn to the last drop gives the delta-v Tsiolkovsky says") {
    Fixture f;
    f.load(craft("rocket", "test.crafts.rocket", dvec3(0.0), R"("translate": [0, 0, -1])"));
    const f64 exhaust = 300.0 * standard_gravity;
    const f64 expected = exhaust * std::log(200.0 / 100.0);
    CHECK(status_of(f, "rocket").delta_v == doctest::Approx(expected).epsilon(1e-12));
    CHECK(f.physics().mass_of(f.named("rocket"))->mass == doctest::Approx(200.0));
    u32 ticks = 0;
    while (status_of(f, "rocket").fuel > 0.0 && ticks < 2000) {
        f.step();
        ++ticks;
    }
    f.step(10); // coasting, dry
    const dvec3 v = f.rigid("rocket").velocity;
    const f64 burn = 100.0 / (20000.0 / exhaust);
    MESSAGE(std::format("{:.6f} m/s after a {:.2f} s burn ({:.4f} s expected); Tsiolkovsky "
                        "says {:.6f}: off by {:.1e}",
                        -v.z, static_cast<f64>(ticks) * tick, burn, expected,
                        -v.z / expected - 1.0));
    CHECK(-v.z == doctest::Approx(expected).epsilon(2e-5));
    CHECK(std::abs(v.x) + std::abs(v.y) < 1e-6);
    CHECK(glm::length(f.rigid("rocket").angular_velocity) < 1e-6);
    CHECK(static_cast<f64>(ticks) * tick == doctest::Approx(burn).epsilon(tick / burn));
    const CraftStatus dry = status_of(f, "rocket");
    CHECK(dry.fuel == 0.0);
    CHECK(dry.delta_v == 0.0);
    CHECK(f.physics().mass_of(f.named("rocket"))->mass == doctest::Approx(100.0));
    CHECK(f.world.registry().get<Craft>(f.named("rocket")).fuel == 0.0); // written back

    // Refuelled from outside (negative: a full tank), it is heavy again.
    f.world.registry().get<Craft>(f.named("rocket")).fuel = -1.0;
    controls_of(f, "rocket").translate = dvec3(0.0);
    f.step();
    CHECK(status_of(f, "rocket").fuel == 100.0);
    CHECK(f.physics().mass_of(f.named("rocket"))->mass == doctest::Approx(200.0));
}

TEST_CASE("thrusters push without turning, and turn without pushing, firing none in vain") {
    Fixture f;
    f.load(craft("craft", "test.crafts.rcs", dvec3(0.0),
                 R"("translate": [1, 0, 0], "assist_rotation": false)"));
    f.step(60);
    // Four 200 N thrusters push along +x.
    const CraftStatus pushing = status_of(f, "craft");
    CHECK(pushing.force.x == doctest::Approx(800.0));
    CHECK(glm::length(pushing.torque) < 1e-9);
    CHECK(thrust_used(pushing, 200.0) == doctest::Approx(800.0)); // nothing pushes back
    const f64 burned = 100.0 - pushing.fuel;
    CHECK(burned == doctest::Approx(800.0 / (220.0 * standard_gravity)).epsilon(1e-9));
    const dvec3 v = f.rigid("craft").velocity;
    MESSAGE(std::format("pushing: v ({:.6f}, {:.1e}, {:.1e}), spin {:.1e}", v.x, v.y, v.z,
                        glm::length(f.rigid("craft").angular_velocity)));
    CHECK(v.x == doctest::Approx(800.0 / 1100.0).epsilon(1e-4));
    CHECK(std::abs(v.y) + std::abs(v.z) < 1e-9);
    CHECK(glm::length(f.rigid("craft").angular_velocity) < 1e-9);

    controls_of(f, "craft") = {
        .translate = dvec3(0.0), .rotate = dvec3(0.0, 1.0, 0.0), .assist_rotation = false};
    f.step(60);
    const CraftStatus turning = status_of(f, "craft");
    CHECK(glm::length(turning.force) < 1e-9);
    CHECK(turning.torque.y == doctest::Approx(800.0)); // four, 1 m out
    CHECK(thrust_used(turning, 200.0) == doctest::Approx(800.0));
    CHECK(glm::length(f.rigid("craft").velocity - v) < 1e-6);
    CHECK(f.rigid("craft").angular_velocity.y > 0.4);
}

TEST_CASE("rotation assist holds a rate of turn, and stops the turn when let go") {
    Fixture f;
    f.load(craft("craft", "test.crafts.rcs", dvec3(0.0), R"("rotate": [0, 0.25, 0])"));
    f.step(300);
    const dvec3 turning = f.rigid("craft").angular_velocity;
    MESSAGE(std::format("after 5 s: ({:.2e}, {:.6f}, {:.2e}) rad/s, 0.5 asked", turning.x,
                        turning.y, turning.z));
    CHECK(turning.y == doctest::Approx(0.5).epsilon(1e-3));
    CHECK(std::abs(turning.x) + std::abs(turning.z) < 1e-4);
    controls_of(f, "craft").rotate = dvec3(0.0);
    f.step(300);
    const dvec3 still = f.rigid("craft").angular_velocity;
    MESSAGE(std::format("let go, after 5 s: {:.2e} rad/s", glm::length(still)));
    CHECK(glm::length(still) < 1e-3);
    CHECK(glm::length(f.rigid("craft").velocity) < 1e-6); // turned by couples only
}

TEST_CASE("reaction wheels stop a tumble without fuel, keeping the angular momentum") {
    // A cube, so that Jolt's own handling of a tumble (first order, its gyroscopic step)
    // plays no part: the angular momentum is the wheels' doing alone.
    // Jolt keeps spin and rotation in single precision: over 600 steps of a craft that
    // turns its wheels' momentum round, that comes to some parts in 10^5.
    const auto check = [](std::string_view controls, const dvec3& spin, const dvec3& wheels,
                          std::string_view what, f64 within) {
        Fixture f;
        f.load(entity("craft", "test.crate", dvec3(0.0), dvec3(0.0), spin,
                      std::format(R"(, "plato.Craft": {{"def": "test.crafts.wheeled",
                                     "wheel_momentum": [{}, {}, {}]}},
                                     "plato.CraftControls": {{{}}})",
                                  wheels.x, wheels.y, wheels.z, controls)));
        const auto total = [&] {
            const auto status = f.physics().craft_of(f.named("craft"));
            REQUIRE(status);
            return f.physics().totals(ecs::null_entity).angular_momentum +
                   f.transform("craft").rotation * status->wheel_momentum;
        };
        const dvec3 before = total();
        f.step(600);
        const dvec3 after = total();
        MESSAGE(std::format("{}: spin {:.3e} rad/s, wheels hold {:.4f} N m s; the total is off "
                            "by {:.1e} of {:.4f}",
                            what, glm::length(f.rigid("craft").angular_velocity),
                            glm::length(status_of(f, "craft").wheel_momentum),
                            glm::length(after - before), glm::length(before)));
        CHECK(glm::length(after - before) < within * glm::length(before));
        CHECK(status_of(f, "craft").fuel == 0.0);
        return glm::length(f.rigid("craft").angular_velocity);
    };
    CHECK(check("", dvec3(0.3, 0.2, -0.1), dvec3(0.0), "stopped", 1e-6) < 1e-6);
    // Held off the spin's axis, the wheels' momentum turns with the craft, and the craft
    // turns as it must to keep the total: the craft's spin swings round.
    CHECK(check(R"("assist_rotation": false)", dvec3(0.0, 0.5, 0.0), dvec3(40.0, 0.0, 0.0),
                "precessing", 1e-4) > 0.1);
}

TEST_CASE("reaction wheels, once they hold all they can, turn a craft no faster") {
    Fixture f;
    f.load(craft("craft", "test.crafts.wheeled", dvec3(0.0), R"("rotate": [0, 1, 0])"));
    f.step(1200); // 2 rad/s asked: more than the wheels can hold
    const CraftStatus saturated = status_of(f, "craft");
    const dvec3 spin = f.rigid("craft").angular_velocity;
    const f64 held = glm::length(f.physics().mass_of(f.named("craft"))->inertia * spin);
    MESSAGE(std::format("saturated: wheels {:.3f} N m s, the craft {:.3f} at {:.6f} rad/s",
                        saturated.wheel_momentum.y, held, glm::length(spin)));
    CHECK(saturated.wheel_momentum.y == doctest::Approx(-2000.0));
    CHECK(held == doctest::Approx(2000.0).epsilon(1e-4));
    CHECK(glm::length(spin) == doctest::Approx(1.2).epsilon(1e-4)); // 2000 / I, short of 2
    f.step(60);
    CHECK(glm::length(f.rigid("craft").angular_velocity) == doctest::Approx(1.2).epsilon(1e-4));
}

TEST_CASE("translation assist holds a craft still against gravity, and at a set velocity") {
    Fixture f;
    const f64 gm = 5000.0; // 0.5 m/s^2 at 100 m
    f.load(point_mass(dvec3(0.0, -100.0, 0.0), gm) + "," +
           craft("craft", "test.crafts.rcs", dvec3(0.0), R"("assist_translation": true)"));
    f.step(600);
    const CraftStatus status = status_of(f, "craft");
    const f64 drift = glm::length(f.transform("craft").position);
    const f64 burned = 100.0 - status.fuel;
    const f64 mean_mass = 1000.0 + status.fuel + 0.5 * burned;
    const f64 expected = mean_mass * (gm / 1e4) * 10.0 / (220.0 * standard_gravity);
    MESSAGE(std::format("drifted {:.4f} m in 10 s; burned {:.4f} kg ({:.4f} to hold 0.5 m/s^2)",
                        drift, burned, expected));
    CHECK(drift < 0.05);
    CHECK(burned == doctest::Approx(expected).epsilon(0.01));

    // Without assist it falls.
    controls_of(f, "craft").assist_translation = false;
    f.step(60);
    CHECK(f.rigid("craft").velocity.y < -0.4);

    // Asked for a quarter of max_speed forward, it gets there and stays.
    controls_of(f, "craft") = {.translate = dvec3(0.0, 0.0, -0.25), .assist_translation = true};
    f.step(900);
    const dvec3 v = f.rigid("craft").velocity;
    MESSAGE(std::format("asked for 5 m/s forward: ({:.4f}, {:.4f}, {:.4f})", v.x, v.y, v.z));
    CHECK(v.z == doctest::Approx(-5.0).epsilon(0.01));
    CHECK(std::abs(v.x) + std::abs(v.y) < 0.05);
}

TEST_CASE("an engine off the centre of mass is balanced by the thrusters, so it flies straight") {
    Fixture f;
    f.load(craft("craft", "test.crafts.lopsided", dvec3(0.0),
                 R"("translate": [0, 0, -1], "assist_rotation": false)"));
    f.step(120);
    const CraftStatus status = status_of(f, "craft");
    MESSAGE(std::format("main at {:.4f}; force ({:.3f}, {:.3f}, {:.3f}) N, torque {:.2e} N m, "
                        "spin {:.2e} rad/s",
                        status.throttles.back(), status.force.x, status.force.y, status.force.z,
                        glm::length(status.torque),
                        glm::length(f.rigid("craft").angular_velocity)));
    // The main engine's 600 N m are taken out by the thrusters, to within a thousandth.
    CHECK(status.throttles.back() == doctest::Approx(1.0));
    CHECK(glm::length(status.torque) < 0.6);
    CHECK(glm::length(f.rigid("craft").angular_velocity) < 1e-3);
    CHECK(-status.force.z > 2000.0); // the main engine, and the thrusters that balance it
}

TEST_CASE("a craft must be dynamic, and its definitions must load") {
    Fixture f;
    f.load(entity("static craft", "test.wall", dvec3(0.0), dvec3(0.0), dvec3(0.0),
                  R"(, "plato.Craft": {"def": "test.crafts.rocket"})") +
           "," + craft("broken", "test.crafts.broken", dvec3(10.0, 0.0, 0.0), "") + "," +
           craft("unknown", "test.crafts.nothing", dvec3(20.0, 0.0, 0.0), ""));
    f.step();
    CHECK(f.physics().refusal(f.named("static craft")).contains("must be dynamic"));
    CHECK(f.physics().refusal(f.named("broken")).contains("thrusters[0] 'test.thrusters.nothing'"));
    CHECK(f.physics().refusal(f.named("unknown")).contains("'test.crafts.nothing'"));
    CHECK(f.physics().stats().bodies == 0);
}

TEST_CASE("craft give the same bits with jobs and in long ticks") {
    const auto run = [](JobSystem* jobs, u32 ticks_per_step) {
        Fixture f;
        f.jobs = jobs;
        f.load(point_mass(dvec3(0.0, -100.0, 0.0), 5000.0) + "," +
               craft("hover", "test.crafts.rcs", dvec3(0.0),
                     R"("assist_translation": true, "rotate": [0.1, 0.2, 0])") +
               "," +
               craft("burn", "test.crafts.lopsided", dvec3(8.0, 0.0, 0.0),
                     R"("translate": [0.2, 0, -1], "rotate": [0, 0, 0.3])") +
               "," +
               craft("tumble", "test.crafts.wheeled", dvec3(-8.0, 0.0, 0.0), "",
                     dvec3(0.3, 0.2, -0.1)));
        f.step(240 / ticks_per_step, tick * ticks_per_step);
        State state = state_of(f.world);
        for (const char* name : {"hover", "burn", "tumble"}) {
            const CraftStatus status = status_of(f, name);
            state.velocities.push_back(status.wheel_momentum);
            state.velocities.push_back(dvec3(status.fuel));
        }
        return state;
    };
    const State once = run(nullptr, 1);
    CHECK(run(nullptr, 1) == once);
    JobSystem jobs({.worker_threads = 3});
    CHECK(run(&jobs, 1) == once);
    CHECK(run(nullptr, 6) == once);
    CHECK(run(&jobs, 12) == once);
}
