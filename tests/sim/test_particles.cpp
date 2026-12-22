// Particle systems without a GPU (ADR 0034): where particles start, which steps are due
// when and what pulls them then, and what a definition may say.
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/particles.hpp>
#include <plato/sim/rails.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <limits>

using namespace plato;
using namespace plato::sim;

namespace {

ParticleSystem ring(u32 count, f64 step = 1.0) {
    ParticleCloud cloud;
    cloud.disk.count = count;
    cloud.disk.inner = 50.0;
    cloud.disk.outer = 100.0;
    ParticleSystem system;
    system.clouds = {cloud};
    system.step = step;
    return system;
}

} // namespace

TEST_CASE("a ring starts on circular orbits about the body at its centre") {
    ParticleSystem system = ring(5000);
    system.clouds[0].normal = dvec3(0.0, 0.0, 2.0);
    system.clouds[0].disk.thickness = 0.5;
    const std::vector<ParticlePull> pulls{{.position = dvec3(0.0), .gm = 1000.0, .radius = 10.0},
                                          {.position = dvec3(300.0, 0.0, 0.0), .gm = 50.0}};
    const ParticleStart start = make_particles(system, pulls);
    REQUIRE(start.particles.size() == 5000);
    CHECK(start.pulling == 0);
    usize inner_half = 0;
    f64 heights = 0.0;
    for (const Particle& particle : start.particles) {
        const f64 r = std::hypot(particle.position.x, particle.position.y);
        CHECK(r >= 50.0 - 1e-9);
        CHECK(r <= 100.0 + 1e-9);
        // The moon is not at the centre: it does not count.
        CHECK(glm::length(particle.velocity) == doctest::Approx(std::sqrt(1000.0 / r)));
        CHECK(glm::cross(particle.position, particle.velocity).z > 0.0); // the way it turns
        CHECK(std::abs(glm::dot(particle.position, particle.velocity)) < 1e-9 * r);
        CHECK(particle.gm == 0.0);
        CHECK(particle.color != 0);
        heights += particle.position.z * particle.position.z / 5000.0;
        inner_half += r * r < 0.5 * (50.0 * 50.0 + 100.0 * 100.0) ? 1U : 0U;
    }
    CHECK(static_cast<f64>(inner_half) / 5000.0 == doctest::Approx(0.5).epsilon(0.05)); // even
    CHECK(std::sqrt(heights) == doctest::Approx(0.5).epsilon(0.05));

    const ParticleStart again = make_particles(system, pulls);
    CHECK(again.particles[4321].position == start.particles[4321].position);
    CHECK(again.particles[4321].velocity == start.particles[4321].velocity);
}

TEST_CASE("a galaxy's halo pulls and comes first, and its disk orbits in it") {
    ParticleSystem system;
    system.step = 0.1;
    system.softening = 0.5;
    for (const f64 x : {-100.0, 100.0}) {
        ParticleCloud cloud;
        cloud.position = dvec3(x, 0.0, 0.0);
        cloud.velocity = dvec3(0.0, 0.0, x / 100.0);
        cloud.halo = {.count = 3000, .gm = 500.0, .scale_radius = 10.0};
        cloud.disk.count = 1000;
        cloud.disk.inner = 1.0;
        cloud.disk.outer = 25.0;
        cloud.disk.falloff = 1.0;
        system.clouds.push_back(cloud);
    }
    REQUIRE(system.validate());
    const ParticleStart start = make_particles(system, {});
    REQUIRE(start.particles.size() == 8000);
    REQUIRE(start.pulling == 6000);
    f64 gm = 0.0;
    GravitySources field;
    field.resize(start.pulling);
    for (u32 i = 0; i < start.particles.size(); ++i) {
        CHECK((start.particles[i].gm > 0.0) == (i < start.pulling));
        gm += start.particles[i].gm;
        if (i < start.pulling) {
            // The other galaxy left out: a disk is set up for its own halo.
            field.set(i, start.particles[i].position, i < 3000 ? start.particles[i].gm : 0.0);
            CHECK(start.particles[i].color == 0); // dark
        }
    }
    CHECK(gm == doctest::Approx(1000.0));
    // The first disk: its speeds against the pull its halo's particles really have.
    f64 needed = 0.0;
    f64 given = 0.0;
    for (u32 i = 6000; i < 7000; ++i) {
        const std::vector<dvec3> at{start.particles[i].position};
        std::vector<dvec3> pull(1);
        gravity_accelerations(field, at, pull, 0.5);
        const dvec3 out = at[0] - dvec3(-100.0, 0.0, 0.0);
        const dvec3 v = start.particles[i].velocity - dvec3(0.0, 0.0, -1.0);
        needed += -glm::dot(pull[0], out) / 1000.0;
        given += glm::dot(v, v) / 1000.0;
    }
    CHECK(given == doctest::Approx(needed).epsilon(0.03));
}

TEST_CASE("steps fall due on their own clock, whatever the ticks are") {
    const auto run = [](f64 tick, int ticks) {
        ecs::World world;
        const ecs::Entity entity = world.create();
        world.registry().emplace<ecs::Transform>(entity);
        world.registry().emplace<ParticleSystem>(entity, ring(10, 0.25));
        update_particles(world, 5.0);
        for (int i = 1; i <= ticks; ++i) {
            update_particles(world, 5.0 + tick * i);
            update_particles(world, 5.0 + tick * i); // asked again, it does nothing
        }
        return world.resources().get<ParticleRuns>().runs.at(entity);
    };
    ParticleRun normal = run(1.0 / 60.0, 600);
    ParticleRun warped = run(1.0, 10);
    CHECK(normal.steps == 40);
    CHECK(normal.pending.size() == 40);
    CHECK(warped.steps == 40);
    CHECK(normal.state_time() == 5.0); // none taken yet
    CHECK(normal.take(1.0).size() == 40);
    CHECK(normal.state_time() == doctest::Approx(15.0));
    CHECK(std::abs(normal.steps_ahead(1.0)) < 1e-6);
    ParticleRun between = run(0.1, 9); // 0.9 s: three steps and 0.6 of one
    CHECK(between.steps == 3);
    CHECK(between.take(1.0).size() == 3);
    CHECK(between.steps_ahead(1.0) == doctest::Approx(0.6));
    CHECK(between.take(1.0).empty());

    // A picture takes the steps up to its own time, within the latest tick: it never has
    // to guess where a particle is by more than one.
    CHECK(warped.take(0.0).size() == 36);
    for (const f64 alpha : {0.0, 0.2, 0.3, 0.55, 0.9, 1.0}) {
        static_cast<void>(warped.take(alpha));
        CHECK(warped.steps_ahead(alpha) >= -1e-6);
        CHECK(warped.steps_ahead(alpha) < 1.0);
    }
    CHECK(warped.pending.empty());
}

TEST_CASE("bodies pull from where they are at each step, and the origin falls with its body") {
    // Two bodies round each other, the particles about the second.
    ecs::World world;
    init_frames(world);
    init_gravity(world);
    ecs::Registry& registry = world.registry();
    const ecs::Entity system = world.create();
    registry.emplace<ecs::Transform>(system);
    registry.emplace<GravitySystem>(system, GravitySystem{.integrator = {.method = "yoshida4"}});
    const f64 gm = 4.0e5;
    const f64 speed = std::sqrt(gm / 1000.0);
    const auto body = [&](const dvec3& at, const dvec3& velocity, f64 pull) {
        const ecs::Entity entity = world.create();
        registry.emplace<ecs::Transform>(entity, ecs::Transform{.position = at});
        registry.emplace<GravityAffected>(entity, GravityAffected{.velocity = velocity});
        registry.emplace<GravitySource>(entity, GravitySource{.gm = pull, .radius = 5.0});
        REQUIRE(ecs::set_parent(world, entity, system));
        return entity;
    };
    const ecs::Entity star = body(dvec3(0.0), dvec3(0.0), gm);
    const ecs::Entity planet = body(dvec3(1000.0, 0.0, 0.0), dvec3(0.0, 0.0, -speed), 10.0);
    registry.emplace<ParticleSystem>(planet, ring(10, 0.3));

    update_particles(world, 0.0);
    const f64 tick = 1.0;
    for (int i = 0; i < 20; ++i) {
        step_gravity(world, tick * i, tick);
        update_particles(world, tick * (i + 1));
    }
    const ParticleRun& run = world.resources().get<ParticleRuns>().runs.at(planet);
    REQUIRE(run.error.empty());
    CHECK(run.in_system);
    REQUIRE(run.pending.size() == 66);
    const f64 rate = speed / 1000.0;
    for (usize i = 0; i < run.pending.size(); ++i) {
        const f64 t = 0.3 * static_cast<f64>(i + 1);
        const ParticleStep& step = run.pending[i];
        REQUIRE(step.pulls.size() == 2);
        // The planet as the star sees it goes round a circle; here the star does.
        const dvec3 to_star(-1000.0 * std::cos(rate * t), 0.0, 1000.0 * std::sin(rate * t));
        CHECK(glm::length(step.pulls[0].position - to_star) < 0.05); // the star moves a little
        CHECK(step.pulls[1].position == dvec3(0.0));                 // the planet itself
        // At the planet's centre nothing is felt; to one side, the tide.
        CHECK(glm::length(pull_of(step, dvec3(0.0))) < 1e-12);
        const dvec3 beside = glm::normalize(to_star) * 100.0;
        const f64 own = 10.0 / (100.0 * 100.0);
        const f64 tide = gm / (900.0 * 900.0) - gm / (1000.0 * 1000.0);
        CHECK(glm::dot(pull_of(step, beside), glm::normalize(to_star)) ==
              doctest::Approx(tide - own).epsilon(1e-3));
    }
    static_cast<void>(star);
}

TEST_CASE("a body on its own pulls with its children, in its own coordinates") {
    ecs::World world;
    init_frames(world);
    ecs::Registry& registry = world.registry();
    const ecs::Entity planet = world.create();
    registry.emplace<ecs::Transform>(planet, ecs::Transform{.position = dvec3(7.0, 8.0, 9.0)});
    registry.emplace<GravitySource>(planet, GravitySource{.gm = 100.0, .radius = 2.0});
    const ecs::Entity moon = world.create();
    registry.emplace<ecs::Transform>(moon, ecs::Transform{.position = dvec3(40.0, 0.0, 0.0)});
    registry.emplace<GravitySource>(moon, GravitySource{.gm = 3.0});
    REQUIRE(ecs::set_parent(world, moon, planet));
    registry.emplace<ParticleSystem>(planet, ring(10));
    update_particles(world, 0.0);
    const ParticleRun& run = world.resources().get<ParticleRuns>().runs.at(planet);
    CHECK_FALSE(run.in_system);
    REQUIRE(run.first.pulls.size() == 2);
    CHECK(run.first.pulls[0].position == dvec3(0.0));
    CHECK(run.first.pulls[1].position == dvec3(40.0, 0.0, 0.0));
    CHECK(run.first.origin_acceleration == dvec3(0.0));
    // Inside the planet the pull falls off to nothing, as inside a uniform sphere.
    const ParticleStep alone{.pulls = {run.first.pulls[0]}};
    CHECK(pull_of(alone, dvec3(2.0, 0.0, 0.0)).x == doctest::Approx(-25.0));
    CHECK(pull_of(alone, dvec3(1.0, 0.0, 0.0)).x == doctest::Approx(-12.5));
    CHECK(pull_of(alone, dvec3(0.0)) == dvec3(0.0));
}

TEST_CASE("a run starts again when its definition changes, and goes with its entity") {
    ecs::World world;
    ecs::Registry& registry = world.registry();
    ecs::Entity entity = world.create();
    registry.emplace<ecs::Transform>(entity);
    registry.emplace<ParticleSystem>(entity, ring(10));
    update_particles(world, 0.0);
    update_particles(world, 3.0);
    auto& runs = world.resources().get<ParticleRuns>().runs;
    const u64 first = runs.at(entity).id;
    CHECK(runs.at(entity).steps == 3);

    registry.get<ParticleSystem>(entity).brightness = 0.5F; // only its looks
    update_particles(world, 4.0);
    CHECK(runs.at(entity).id == first);
    CHECK(runs.at(entity).def.brightness == 0.5F);

    registry.get<ParticleSystem>(entity).step = 0.5;
    update_particles(world, 5.0);
    CHECK(runs.at(entity).id != first);
    CHECK(runs.at(entity).start_time == 5.0);
    const u64 second = runs.at(entity).id;

    // Another world's entity can have the same id.
    world.clear();
    entity = world.create();
    registry.emplace<ecs::Transform>(entity);
    registry.emplace<ParticleSystem>(entity, ring(20, 0.5));
    update_particles(world, 6.0);
    REQUIRE(runs.size() == 1);
    CHECK(runs.at(entity).id != second);
    CHECK(runs.at(entity).count == 20);

    // Long without them (the system switched off): they go on from where they were.
    update_particles(world, 1e6);
    CHECK(runs.at(entity).pending.empty());
    start_particles(world, 1e6 + 0.7); // only starts new ones
    CHECK(runs.at(entity).time == 1e6);
    CHECK(std::abs(runs.at(entity).steps_ahead(1.0)) <= 1.0);

    registry.remove<ParticleSystem>(entity);
    update_particles(world, 1e6 + 1.0);
    CHECK(runs.empty());
}

TEST_CASE("time warp is held to the steps a tick can take") {
    ecs::World world;
    CHECK(particle_warp_limit(world).longest_tick == std::numeric_limits<f64>::infinity());
    const ecs::Entity entity = world.create();
    world.registry().emplace<ecs::Transform>(entity);
    world.registry().emplace<ParticleSystem>(entity, ring(10, 0.25));
    update_particles(world, 0.0);
    CHECK(particle_warp_limit(world).longest_tick == 0.25 * max_particle_steps_per_tick);
    ParticleRun& run = world.resources().get<ParticleRuns>().runs.at(entity);
    run.count = 1'000'000;
    run.pulling = 100; // 300 pairs' worth a particle: two steps
    CHECK(particle_warp_limit(world).longest_tick == doctest::Approx(0.5));
    run.pulling = 1000; // half a step: every other tick takes one
    CHECK(particle_warp_limit(world).longest_tick == doctest::Approx(0.125));
}

TEST_CASE("a particle system's definition is checked, and read from a file") {
    CHECK(ring(10).validate());
    CHECK_FALSE(ParticleSystem{}.validate());        // no particles
    CHECK_FALSE(ring(0).validate());                 // likewise
    CHECK_FALSE(ring(max_particles + 1).validate()); // too many
    CHECK_FALSE(ring(10, 0.0).validate());           // no step
    ParticleSystem bad = ring(10);
    bad.clouds[0].disk.inner = 100.0;
    CHECK_FALSE(bad.validate());
    bad = ring(10);
    bad.clouds[0].normal = dvec3(0.0);
    CHECK_FALSE(bad.validate());
    bad = ring(10);
    bad.clouds[0].disk.falloff = 2.0;
    CHECK_FALSE(bad.validate());
    bad = ring(1'000'000);
    bad.clouds[0].halo = {.count = 100'000, .gm = 1.0};
    CHECK_FALSE(bad.validate()); // too many pairs
    bad.clouds[0].halo.count = 10'000;
    CHECK(bad.validate());

    reflect::TypeRegistry types;
    REQUIRE(ecs::register_types(types));
    REQUIRE(register_types(types));
    const auto read = reflect::from_json<ParticleSystem>(
        types, R"({"$type": "plato.ParticleSystem@1", "step": 0.5, "clouds": [
                   {"halo": {"count": 5, "gm": 2}, "disk": {"count": 7, "outer": 3}}]})");
    REQUIRE(read);
    CHECK(read->clouds.at(0).halo.count == 5);
    CHECK(read->clouds.at(0).disk.outer == 3.0);
    CHECK_FALSE(reflect::from_json<ParticleSystem>(
        types, R"({"$type": "plato.ParticleSystem@1", "step": 0.5})"));
}
