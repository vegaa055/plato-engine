// N-body gravity: the kernel against a plain sum, SIMD against scalar and jobs against
// none (bit for bit), softening, and systems in a world: orbits, momentum, the figure-8,
// bodies coming and going, determinism and world files.
#include <plato/core/jobs.hpp>
#include <plato/core/random.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/gravity.hpp>
#include <plato/sim/nbody.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <numbers>
#include <vector>

using namespace plato;
using namespace plato::sim;

namespace {

constexpr f64 two_pi = 2.0 * std::numbers::pi;

bool same_bits(std::span<const dvec3> a, std::span<const dvec3> b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size_bytes()) == 0;
}

/// A cloud of sources and targets, some targets on top of sources.
struct Cloud {
    GravitySources sources;
    std::vector<dvec3> source_positions;
    std::vector<f64> gms;
    std::vector<dvec3> targets;

    Cloud(usize source_count, usize target_count, u64 seed) {
        Pcg32 rng(seed);
        const auto coordinate = [&rng] { return rng.uniform(-50.0, 50.0); };
        sources.resize(source_count);
        for (usize k = 0; k < source_count; ++k) {
            source_positions.emplace_back(coordinate(), coordinate(), coordinate());
            gms.push_back(rng.uniform(0.1, 10.0));
            sources.set(k, source_positions.back(), gms.back());
        }
        for (usize i = 0; i < target_count; ++i) {
            targets.push_back(i % 5 == 0 && i / 5 < source_count
                                  ? source_positions[i / 5] // a body that is also a source
                                  : dvec3(coordinate(), coordinate(), coordinate()));
        }
    }
};

/// The textbook sum, for comparison.
dvec3 plain_sum(const Cloud& cloud, const dvec3& at, f64 softening) {
    dvec3 a(0.0);
    for (usize k = 0; k < cloud.gms.size(); ++k) {
        const dvec3 d = cloud.source_positions[k] - at;
        const f64 r2 = glm::dot(d, d) + softening * softening;
        if (r2 > 0.0) {
            a += d * (cloud.gms[k] / std::pow(r2, 1.5));
        }
    }
    return a;
}

struct Fixture {
    reflect::TypeRegistry types;
    ecs::ComponentTypes components{types};
    ecs::World world;

    Fixture() {
        REQUIRE(ecs::register_types(types));
        REQUIRE(register_types(types));
        REQUIRE(components.add<ecs::Transform>());
        REQUIRE(add_components(components));
        init_frames(world);
        init_gravity(world);
    }

    ecs::Entity system(const GravitySystem& settings) {
        const ecs::Entity entity = world.create();
        world.registry().emplace<ecs::Transform>(entity);
        world.registry().emplace<GravitySystem>(entity, settings);
        return entity;
    }

    /// A body in `system`: a source if gm > 0, affected if `moves`.
    ecs::Entity body(ecs::Entity system, const dvec3& position, const dvec3& velocity, f64 gm,
                     bool moves = true) {
        const ecs::Entity entity = world.create();
        world.registry().emplace<ecs::Transform>(entity, ecs::Transform{.position = position});
        if (gm > 0.0) {
            world.registry().emplace<GravitySource>(entity, GravitySource{.gm = gm});
        }
        if (moves) {
            world.registry().emplace<GravityAffected>(entity,
                                                      GravityAffected{.velocity = velocity});
        }
        REQUIRE(ecs::set_parent(world, entity, system));
        return entity;
    }

    [[nodiscard]] dvec3 position(ecs::Entity entity) const {
        return world.registry().get<ecs::Transform>(entity).position;
    }
    [[nodiscard]] dvec3 velocity(ecs::Entity entity) const {
        return world.registry().get<GravityAffected>(entity).velocity;
    }

    void run(u64 ticks, f64 dt, JobSystem* jobs = nullptr) {
        for (u64 tick = 0; tick < ticks; ++tick) {
            step_gravity(world, dt * static_cast<f64>(tick), dt, jobs);
        }
    }
};

/// The figure-8 (Chenciner & Montgomery 2000; Simó's values): equal masses, G m = 1.
constexpr f64 figure_8_period = 6.32591398;
const dvec3 figure_8_position{0.97000436, -0.24308753, 0.0};
const dvec3 figure_8_velocity{-0.93240737, -0.86473146, 0.0}; // of the middle body

} // namespace

TEST_CASE("the kernel sums every source's pull, as the textbook does") {
    const Cloud cloud(53, 37, 7); // neither a multiple of the four lanes
    for (const f64 softening : {0.0, 2.5}) {
        CAPTURE(softening);
        std::vector<dvec3> out(cloud.targets.size());
        gravity_accelerations(cloud.sources, cloud.targets, out, softening);
        for (usize i = 0; i < out.size(); ++i) {
            const dvec3 expected = plain_sum(cloud, cloud.targets[i], softening);
            CAPTURE(i);
            CHECK(glm::length(out[i] - expected) <= 1e-13 * glm::length(expected));
        }
    }
}

TEST_CASE("SIMD and scalar kernels agree bit for bit, and so do jobs and none") {
    MESSAGE("SIMD kernel: ", std::string(gravity_simd() ? "SSE2" : "none (scalar)"));
    const Cloud cloud(301, 500, 11);
    std::vector<dvec3> best(cloud.targets.size());
    std::vector<dvec3> scalar(cloud.targets.size());
    std::vector<dvec3> parallel(cloud.targets.size());
    gravity_accelerations(cloud.sources, cloud.targets, best, 1.0);
    gravity_accelerations(cloud.sources, cloud.targets, scalar, 1.0, nullptr,
                          GravityKernel::Scalar);
    JobSystem jobs({.worker_threads = 3});
    gravity_accelerations(cloud.sources, cloud.targets, parallel, 1.0, &jobs);
    CHECK(same_bits(best, scalar));
    CHECK(same_bits(best, parallel));

    // Speed, reported not checked (it depends on the machine and the build).
    const Cloud big(2048, 2048, 13);
    std::vector<dvec3> out(big.targets.size());
    const auto time = [&](GravityKernel kernel, JobSystem* pool) {
        const auto start = std::chrono::steady_clock::now();
        gravity_accelerations(big.sources, big.targets, out, 1.0, pool, kernel);
        const std::chrono::duration<f64, std::milli> took =
            std::chrono::steady_clock::now() - start;
        return took.count();
    };
    const f64 pairs = 2048.0 * 2048.0;
    const f64 scalar_ms = time(GravityKernel::Scalar, nullptr);
    const f64 simd_ms = time(GravityKernel::Best, nullptr);
    const f64 jobs_ms = time(GravityKernel::Best, &jobs);
    MESSAGE("2048 x 2048 pairs: scalar ", scalar_ms, " ms (", pairs / scalar_ms / 1e3,
            " M pairs/s), SIMD ", simd_ms, " ms, SIMD + 4 threads ", jobs_ms, " ms");
}

TEST_CASE("softening: a finite pull at any distance, and none from a body on itself") {
    GravitySources sources;
    sources.resize(1);
    sources.set(0, dvec3(0.0), 2.0);
    const f64 eps = 0.5;
    for (const f64 r : {0.1, 0.5, 3.0}) {
        std::vector<dvec3> out(1);
        const std::vector<dvec3> at{dvec3(r, 0.0, 0.0)};
        gravity_accelerations(sources, at, out, eps);
        CHECK(out[0].x == doctest::Approx(-2.0 * r / std::pow(r * r + eps * eps, 1.5)));
        CHECK(out[0].y == 0.0);
    }
    for (const f64 softening : {0.0, eps}) {
        std::vector<dvec3> out(1, dvec3(9.0));
        const std::vector<dvec3> at{dvec3(0.0)};
        gravity_accelerations(sources, at, out, softening);
        CHECK(out[0] == dvec3(0.0));
    }
    CHECK(softened_potential(dvec3(0.0), dvec3(3.0, 4.0, 0.0), 2.0, 0.0) == doctest::Approx(-0.4));
}

TEST_CASE("a body circles a fixed source and comes back after one period") {
    Fixture fixture;
    const ecs::Entity system =
        fixture.system({.integrator = {.method = "yoshida4"}, .softening = 0.0});
    const ecs::Entity sun = fixture.body(system, dvec3(0.0), dvec3(0.0), 1.0, false);
    const ecs::Entity planet =
        fixture.body(system, dvec3(1.0, 0.0, 0.0), dvec3(0.0, 0.0, -1.0), 0.0);
    fixture.run(1000, two_pi / 1000.0);
    CHECK(fixture.position(sun) == dvec3(0.0)); // a source alone is held where it is
    // Yoshida4 at 1000 steps an orbit: measured 7.9e-9.
    CHECK(glm::length(fixture.position(planet) - dvec3(1.0, 0.0, 0.0)) < 1e-7);
    CHECK(glm::length(fixture.velocity(planet) - dvec3(0.0, 0.0, -1.0)) < 1e-7);
    const GravityRun& run = fixture.world.resources().get<GravityRuns>().runs.at(system);
    CHECK(run.last.steps == 1);
    CHECK(run.last.evaluations == 3);
}

TEST_CASE("bodies that pull each other keep their momentum and centre of mass") {
    Fixture fixture;
    const ecs::Entity system = fixture.system({.integrator = {.method = "leapfrog"}});
    // A heavy and a light body on a circular orbit about their centre of mass.
    const f64 gm_a = 3.0;
    const f64 gm_b = 1.0;
    const f64 separation = 2.0;
    const f64 speed = std::sqrt((gm_a + gm_b) / separation); // relative speed
    const ecs::Entity a = fixture.body(system, dvec3(-separation * gm_b / 4.0, 0.0, 0.0),
                                       dvec3(0.0, 0.0, speed * gm_b / 4.0), gm_a);
    const ecs::Entity b = fixture.body(system, dvec3(separation * gm_a / 4.0, 0.0, 0.0),
                                       dvec3(0.0, 0.0, -speed * gm_a / 4.0), gm_b);
    fixture.run(5000, 0.01);
    const dvec3 momentum = gm_a * fixture.velocity(a) + gm_b * fixture.velocity(b);
    const dvec3 centre = (gm_a * fixture.position(a) + gm_b * fixture.position(b)) / 4.0;
    CHECK(glm::length(momentum) < 1e-13);
    CHECK(glm::length(centre) < 1e-12);
    // Still a circle: the separation has not drifted.
    CHECK(glm::length(fixture.position(b) - fixture.position(a)) ==
          doctest::Approx(separation).epsilon(1e-4));
}

TEST_CASE("the figure-8 three-body orbit, as entities in a world") {
    Fixture fixture;
    const ecs::Entity system = fixture.system({.integrator = {.method = "yoshida4"}});
    const std::array<ecs::Entity, 3> bodies{
        fixture.body(system, figure_8_position, -figure_8_velocity * 0.5, 1.0),
        fixture.body(system, -figure_8_position, -figure_8_velocity * 0.5, 1.0),
        fixture.body(system, dvec3(0.0), figure_8_velocity, 1.0)};
    const std::array<dvec3, 3> start{figure_8_position, -figure_8_position, dvec3(0.0)};
    const u64 ticks = 6326; // a step of about 1 ms
    fixture.run(ticks, figure_8_period / static_cast<f64>(ticks));
    for (usize i = 0; i < 3; ++i) {
        CAPTURE(i);
        CHECK(glm::length(fixture.position(bodies[i]) - start[i]) < 1e-6);
    }
}

TEST_CASE("bodies join and leave a system as their components come and go") {
    Fixture fixture;
    const ecs::Entity system = fixture.system({.integrator = {.method = "leapfrog"}});
    const ecs::Entity sun = fixture.body(system, dvec3(0.0), dvec3(0.0), 1.0, false);
    const ecs::Entity probe = fixture.body(system, dvec3(10.0, 0.0, 0.0), dvec3(0.0), 0.0);
    fixture.run(1, 0.1);
    CHECK(fixture.velocity(probe).x < 0.0); // pulled toward the sun

    // A second probe joins; the sun stops pulling.
    const ecs::Entity late = fixture.body(system, dvec3(0.0, 10.0, 0.0), dvec3(0.0), 0.0);
    fixture.world.registry().remove<GravitySource>(sun);
    const dvec3 before = fixture.velocity(probe);
    fixture.run(1, 0.1);
    CHECK(fixture.velocity(probe) == before);
    CHECK(fixture.velocity(late) == dvec3(0.0));
    const GravityRun& run = fixture.world.resources().get<GravityRuns>().runs.at(system);
    CHECK(run.affected.size() == 2);
    CHECK(run.sources.empty());

    // A body outside any system is left alone; a removed system's run is dropped.
    const ecs::Entity loner = fixture.world.create();
    fixture.world.registry().emplace<ecs::Transform>(loner);
    fixture.world.registry().emplace<GravityAffected>(loner,
                                                      GravityAffected{.velocity = dvec3(1.0)});
    fixture.world.registry().remove<GravitySystem>(system);
    fixture.run(1, 0.1);
    CHECK(fixture.position(loner) == dvec3(0.0));
    CHECK(fixture.world.resources().get<GravityRuns>().runs.empty());
}

TEST_CASE("a system with a bad integrator does not move, and says why") {
    Fixture fixture;
    const ecs::Entity system = fixture.system({.integrator = {.method = "warp"}});
    const ecs::Entity probe = fixture.body(system, dvec3(1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0), 0.0);
    fixture.run(3, 0.1);
    CHECK(fixture.position(probe) == dvec3(1.0, 0.0, 0.0));
    CHECK(!fixture.world.resources().get<GravityRuns>().runs.at(system).error.empty());
    // Fixed in place (the inspector): it moves.
    fixture.world.registry().get<GravitySystem>(system).integrator.method = "leapfrog";
    fixture.run(1, 0.1);
    CHECK(fixture.position(probe) != dvec3(1.0, 0.0, 0.0));
}

TEST_CASE("the same cluster run twice, with and without jobs, ends bit for bit the same") {
    const auto run = [](JobSystem* jobs) {
        Fixture fixture;
        ecs::Schedule schedule;
        schedule.set_jobs(jobs);
        add_gravity_systems(schedule);
        const ecs::Entity system =
            fixture.system({.integrator = {.method = "yoshida4"}, .softening = 0.5});
        Pcg32 rng(2026);
        std::vector<ecs::Entity> stars;
        for (int i = 0; i < 300; ++i) {
            const dvec3 at(rng.uniform(-20.0, 20.0), rng.uniform(-20.0, 20.0),
                           rng.uniform(-20.0, 20.0));
            const dvec3 v(rng.uniform(-0.1, 0.1), rng.uniform(-0.1, 0.1), rng.uniform(-0.1, 0.1));
            stars.push_back(fixture.body(system, at, v, 0.01));
        }
        for (u64 tick = 0; tick < 30; ++tick) {
            schedule.run(ecs::Phase::Sim, fixture.world,
                         {.dt = 0.05, .time = 0.05 * static_cast<f64>(tick), .tick = tick});
        }
        std::vector<dvec3> state;
        for (const ecs::Entity star : stars) {
            state.push_back(fixture.position(star));
            state.push_back(fixture.velocity(star));
        }
        return state;
    };
    JobSystem jobs({.worker_threads = 3});
    const std::vector<dvec3> alone = run(nullptr);
    CHECK(same_bits(alone, run(nullptr)));
    CHECK(same_bits(alone, run(&jobs)));
    CHECK(std::isfinite(glm::length(alone[0]))); // they moved somewhere finite
}

TEST_CASE("systems are data: read from world files, checked, and saved") {
    Fixture fixture;
    constexpr std::string_view text = R"({
      "$type": "plato.World@1",
      "entities": [
        { "name": "system",
          "components": {
            "plato.Transform": {},
            "plato.GravitySystem": { "integrator": { "method": "dormand_prince45",
                                                     "relative_tolerance": 1e-10 },
                                     "softening": 0.1 } },
          "children": [
            { "name": "sun", "components": { "plato.Transform": {},
                                             "plato.GravitySource": { "gm": 1.32712440018e20 } } },
            { "name": "probe", "components": { "plato.Transform": { "position": [1.5e11, 0, 0] },
                                               "plato.GravityAffected": { "velocity": [0, 0, -29780] } } }
          ] }
      ]
    })";
    auto def = reflect::from_json<ecs::WorldDef>(fixture.types, text);
    REQUIRE(def);
    REQUIRE(ecs::spawn_world(fixture.world, *def, {.components = &fixture.components}));
    const auto systems = fixture.world.registry().view<GravitySystem>();
    REQUIRE(systems.size() == 1);
    const GravitySystem& system = fixture.world.registry().get<GravitySystem>(systems.front());
    CHECK(system.integrator.method == "dormand_prince45");
    CHECK(system.integrator.relative_tolerance == 1e-10);
    CHECK(system.softening == 0.1);
    fixture.run(10, 3600.0); // ten hours of an Earth-like orbit
    CHECK(fixture.world.resources().get<GravityRuns>().runs.at(systems.front()).error.empty());

    auto saved = ecs::save_world(fixture.world, fixture.components);
    REQUIRE(saved);
    auto json = reflect::to_json(fixture.types, *saved);
    REQUIRE(json);
    CHECK(json->find("plato.GravityAffected") != std::string::npos);

    const auto refused = [&](std::string_view type, std::string_view fields) {
        const std::string doc = std::string(R"({"$type": ")") + std::string(type) + R"(@1", )" +
                                std::string(fields) + "}";
        bool ok = false;
        if (type == "plato.GravitySystem") {
            ok = reflect::from_json<GravitySystem>(fixture.types, doc).has_value();
        } else if (type == "plato.GravitySource") {
            ok = reflect::from_json<GravitySource>(fixture.types, doc).has_value();
        }
        return !ok;
    };
    CHECK(refused("plato.GravitySystem", R"("softening": -1)"));
    CHECK(refused("plato.GravitySystem", R"("integrator": { "method": "euler" })"));
    CHECK(refused("plato.GravitySource", R"("gm": -5)"));
}
