// Time warp: long ticks give what normal ones would, the integrator switches by the tick's
// length alone, and a system says how long a tick it can take.
#include <plato/core/fixed_step.hpp>
#include <plato/core/units.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/orbit.hpp>
#include <plato/sim/rails.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace plato;
using namespace plato::literals;
using namespace plato::sim;

namespace {

constexpr f64 normal = 1.0 / 60.0;

struct System {
    ecs::World world;
    ecs::Entity entity = world.create();
    u64 elapsed = 0; ///< in normal ticks

    explicit System(const GravitySystem& settings) {
        world.registry().emplace<ecs::Transform>(entity);
        world.registry().emplace<ecs::Name>(entity, ecs::Name{.value = "the system"});
        world.registry().emplace<GravitySystem>(entity, settings);
    }

    ecs::Entity add(const dvec3& position, const dvec3& velocity, f64 gm, bool moves) {
        const ecs::Entity body = world.create();
        world.registry().emplace<ecs::Transform>(body, ecs::Transform{.position = position});
        if (gm > 0.0) {
            world.registry().emplace<GravitySource>(body, GravitySource{.gm = gm});
        }
        if (moves) {
            world.registry().emplace<GravityAffected>(body, GravityAffected{.velocity = velocity});
        }
        REQUIRE(ecs::set_parent(world, body, entity));
        return body;
    }

    /// One tick, `stride` normal ones long.
    void tick(u64 stride) {
        step_gravity(world, static_cast<f64>(elapsed) * normal, static_cast<f64>(stride) * normal,
                     nullptr, normal);
        elapsed += stride;
    }

    [[nodiscard]] StateVector state(ecs::Entity body) const {
        return {.position = world.registry().get<ecs::Transform>(body).position,
                .velocity = world.registry().get<GravityAffected>(body).velocity};
    }
    [[nodiscard]] const GravityRun& run() const {
        return world.resources().get<GravityRuns>().runs.at(entity);
    }
    [[nodiscard]] WarpLimit limit() const { return gravity_warp_limit(world, normal); }
};

/// A satellite 630 km up, and where it must be after `time`.
constexpr f64 satellite_radius = 7.0e6;
StateVector satellite_start() {
    return {.position = {satellite_radius, 0.0, 0.0},
            .velocity = {0.0, 0.0, -1.1 * std::sqrt(constants::gm_earth / satellite_radius)}};
}

} // namespace

TEST_CASE("up to warp_after steps, a long tick is the normal ones it spans, bit for bit") {
    const auto run = [](const std::string& method, f64 max_step, std::vector<u64> strides) {
        System system({.integrator = {.method = method, .max_step = max_step}});
        system.add(dvec3(0.0), dvec3(0.0), 33'000.0, false);
        // A moon on rails: the source's place depends on the exact time of each step.
        const ecs::Entity moon = system.add(dvec3(0.0), dvec3(0.0), 660.0, false);
        system.world.registry().emplace<Orbit>(
            moon,
            Orbit{.elements = {.semi_major_axis = 90.0, .eccentricity = 0.3}, .gm = 33'660.0});
        const ecs::Entity a = system.add({60, 0, 0}, {0, 3, -22}, 0.0, true);
        const ecs::Entity b = system.add({0, 5, 45}, {25, 0, 4}, 5.0, true);
        for (u64 i = 0; system.elapsed < 840; ++i) {
            system.tick(strides[i % strides.size()]);
            CHECK_FALSE(system.run().warping);
        }
        REQUIRE(system.elapsed == 840);
        const StateVector first = system.state(a);
        const StateVector second = system.state(b);
        return std::vector{first.position, first.velocity, second.position, second.velocity};
    };
    for (const f64 max_step : {0.0, 0.007}) { // one step a tick, and three
        const std::string method = max_step > 0.0 ? "yoshida4" : "leapfrog";
        CAPTURE(method);
        const auto one_by_one = run(method, max_step, {1});
        CHECK(run(method, max_step, {7}) == one_by_one);
        CHECK(run(method, max_step, {3, 1, 5, 6}) == one_by_one); // as warp is changed
        CHECK(run(method, max_step, {8}) == one_by_one);
    }
}

TEST_CASE("the integrator switches by the tick's length, there and back") {
    System system({.integrator = {.method = "leapfrog"},
                   .warp_integrator = {.method = "yoshida4", .max_step = 0.5},
                   .warp_after = 4});
    system.add(dvec3(0.0), dvec3(0.0), 1000.0, false);
    system.add({100, 0, 0}, {0, 0, -3}, 0.0, true);
    const auto tick = [&system](u64 stride) {
        system.tick(stride);
        return system.run().active().method();
    };
    CHECK(tick(1) == IntegratorMethod::Leapfrog);
    CHECK(tick(4) == IntegratorMethod::Leapfrog);
    CHECK(system.run().last.steps == 4);
    CHECK(tick(5) == IntegratorMethod::Yoshida4);
    CHECK(system.run().last.steps == 1);
    CHECK(tick(120) == IntegratorMethod::Yoshida4); // 2 s in steps of 0.5
    CHECK(system.run().last.steps == 4);
    CHECK(tick(1) == IntegratorMethod::Leapfrog);
    CHECK(system.run().epoch == 1); // gravity's own doing, all of it: a probe runs on

    // A max_step above a normal tick is leave to take steps that long.
    System slow({.integrator = {.method = "leapfrog", .max_step = 1.0}, .warp_after = 4});
    slow.add(dvec3(0.0), dvec3(0.0), 1000.0, false);
    slow.add({100, 0, 0}, {0, 0, -3}, 0.0, true);
    slow.tick(240);
    CHECK_FALSE(slow.run().warping);
    CHECK(slow.run().last.steps == 4);
    slow.tick(241);
    CHECK(slow.run().warping);

    // An adaptive integrator needs no other.
    System adaptive({.integrator = {.method = "dormand_prince45"}});
    adaptive.add(dvec3(0.0), dvec3(0.0), 1000.0, false);
    adaptive.add({100, 0, 0}, {0, 0, -3}, 0.0, true);
    adaptive.tick(10'000);
    CHECK_FALSE(adaptive.run().warping);
}

TEST_CASE("ten days of a satellite at ever higher warp, against the exact orbit") {
    // The default settings: leapfrog at 1/60 s, then Dormand–Prince.
    System system({});
    system.add(dvec3(0.0), dvec3(0.0), constants::gm_earth, false);
    const ecs::Entity satellite =
        system.add(satellite_start().position, satellite_start().velocity, 0.0, true);

    // As a program would run it: a clock asked for a million times real time, at 60 fps,
    // and held to what gravity can take.
    FixedStepClock clock;
    clock.set_time_scale(1.0e6);
    u64 ticks = 0;
    u64 frames = 0;
    u64 most_evaluations = 0;
    f64 longest = 0.0;
    while (clock.sim_time() < 10.0_day) {
        clock.limit_tick(std::min(system.limit().longest_tick, 10.0_day - clock.sim_time()));
        const FrameTicks frame = clock.advance(1.0 / 60.0);
        ++frames;
        for (u32 i = 0; i < frame.count; ++i) {
            system.tick(frame.stride);
            ++ticks;
            most_evaluations = std::max(most_evaluations, system.run().last.evaluations);
            longest = std::max(longest, frame.dt());
        }
    }
    const f64 time = static_cast<f64>(system.elapsed) * normal;
    CHECK(time == clock.sim_time());
    const Conic exact(satellite_start(), constants::gm_earth);
    const f64 error = glm::length(system.state(satellite).position - exact.at(time).position);
    MESSAGE(frames, " frames, ", ticks, " ticks up to ", longest, " s long, at most ",
            most_evaluations, " evaluations each; ", error, " m off after ", time / 1.0_day,
            " days");
    CHECK(longest > 1000.0);
    CHECK(frames < 120); // under two seconds of real time
    CHECK(error < 1000.0);
}

TEST_CASE("a system's limit keeps its work in a tick within the budget") {
    const auto cluster = [](const GravitySystem& settings) {
        System system(settings);
        for (int i = 0; i < 400; ++i) { // a ring of stars turning about its centre
            const f64 angle = tau * i / 400.0;
            const dvec3 out(std::cos(angle), 0.0, -std::sin(angle));
            system.add(out * 50.0, dvec3(out.z, 0.0, -out.x) * 0.8, 0.1, true);
        }
        return system;
    };
    const f64 pulls = 400.0 * 400.0;

    System fixed = cluster({.integrator = {.method = "leapfrog"},
                            .softening = 1.0,
                            .warp_integrator = {.method = "leapfrog", .max_step = 0.2}});
    CHECK(fixed.limit().longest_tick == normal); // its work is not known before it has run
    fixed.tick(1);
    const WarpLimit limit = fixed.limit();
    CHECK(limit.what == "the system");
    CHECK(limit.longest_tick == doctest::Approx(12 * 0.2)); // 2 M / 160 k, less a little
    fixed.tick(static_cast<u64>(limit.longest_tick / normal + 1e-9));
    CHECK(static_cast<f64>(fixed.run().last.evaluations) * pulls <= gravity_tick_budget);
    CHECK(fixed.limit().longest_tick == limit.longest_tick); // fixed steps: known for good

    // Adaptive: felt out from tick to tick, at most doubling.
    System adaptive = cluster({.integrator = {.method = "leapfrog"}, .softening = 1.0});
    adaptive.tick(1);
    f64 before = adaptive.limit().longest_tick;
    CHECK(before == doctest::Approx(16 * normal));
    f64 worst = 0.0;
    int overruns = 0; // the ring holds for a while, then falls into clumps
    for (int i = 0; i < 30; ++i) {
        adaptive.tick(std::max<u64>(1, static_cast<u64>(before / normal + 1e-9)));
        const f64 work = static_cast<f64>(adaptive.run().last.evaluations) * pulls;
        worst = std::max(worst, work);
        overruns += work > 2.0 * gravity_tick_budget ? 1 : 0;
        const f64 now = adaptive.limit().longest_tick;
        CHECK(now <= 2.0 * before * (1.0 + 1e-12));
        before = now;
    }
    MESSAGE("adaptive: ", before, " s a tick, at worst ", worst / gravity_tick_budget,
            " times the budget, over twice it in ", overruns, " ticks");
    CHECK(overruns <= 2); // not foreseen, and soon over

    // Nothing to move: no limit.
    System empty({});
    empty.tick(1);
    CHECK(empty.limit().longest_tick == std::numeric_limits<f64>::infinity());
    CHECK(empty.limit().what.empty());
}

TEST_CASE("a system's warp settings are checked") {
    CHECK(GravitySystem{}.validate());
    GravitySystem system;
    system.warp_integrator = {.method = "leapfrog"}; // how long a step?
    CHECK_FALSE(system.validate());
    system.warp_integrator.max_step = 10.0;
    CHECK(system.validate());
    system.warp_after = 0;
    CHECK_FALSE(system.validate());
}
