// Barnes-Hut gravity (ADR 0033): its accuracy against the direct sum at each opening
// angle, the same bits from SIMD, scalar and jobs, awkward clouds, gravity systems that
// use it, and the star clusters to try it on.
#include <plato/core/jobs.hpp>
#include <plato/core/random.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/key.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/cluster.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/gravity_tree.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/scenario.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace plato;
using namespace plato::sim;

namespace {

bool same_bits(std::span<const dvec3> a, std::span<const dvec3> b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size_bytes()) == 0;
}

/// Sources, each of them a target too.
struct Cloud {
    GravitySources sources;
    std::vector<dvec3> at;

    void add(const dvec3& position, f64 gm) {
        at.push_back(position);
        gms.push_back(gm);
    }
    void finish() {
        sources.resize(at.size());
        for (usize i = 0; i < at.size(); ++i) {
            sources.set(i, at[i], gms[i]);
        }
    }
    [[nodiscard]] std::vector<dvec3> tree(f64 theta, f64 softening = 0.0, JobSystem* jobs = nullptr,
                                          GravityKernel kernel = GravityKernel::Best) const {
        GravityTree made;
        std::vector<dvec3> out(at.size(), dvec3(7.0));
        made.accelerations(sources, at, out, softening, theta, jobs, kernel);
        return out;
    }
    [[nodiscard]] std::vector<dvec3> direct(f64 softening = 0.0) const {
        std::vector<dvec3> out(at.size());
        gravity_accelerations(sources, at, out, softening);
        return out;
    }
    [[nodiscard]] TreeError error(f64 theta, f64 softening = 0.0) const {
        GravityTree made;
        return compare_with_direct(made, sources, at, softening, theta, at.size());
    }

    std::vector<f64> gms;
};

Cloud plummer(u32 bodies, const dvec3& centre = dvec3(0.0)) {
    Cloud cloud;
    for (const StateVector& star :
         plummer_sphere({.bodies = bodies, .gm = 100.0, .scale_radius = 10.0, .seed = 5})) {
        cloud.add(centre + star.position, 100.0 / bodies);
    }
    cloud.finish();
    return cloud;
}

Cloud uniform(u32 bodies, u64 seed) {
    Cloud cloud;
    Pcg32 random(seed);
    for (u32 i = 0; i < bodies; ++i) {
        const f64 x = random.uniform(-50.0, 50.0);
        const f64 y = random.uniform(-50.0, 50.0);
        const f64 z = random.uniform(-50.0, 50.0);
        cloud.add({x, y, z}, random.uniform(0.0, 2.0));
    }
    cloud.finish();
    return cloud;
}

struct Fixture {
    reflect::TypeRegistry types;
    ecs::ComponentTypes components{types};
    ecs::World world;
    ecs::Entity system = ecs::null_entity;

    explicit Fixture(const GravitySystem& settings) {
        REQUIRE(ecs::register_types(types));
        REQUIRE(register_types(types));
        REQUIRE(register_scenario_types(types));
        REQUIRE(components.add<ecs::Transform>());
        REQUIRE(components.add<ecs::Key>());
        REQUIRE(add_components(components));
        REQUIRE(add_scenario_components(components));
        init_frames(world);
        init_gravity(world);
        system = world.create();
        world.registry().emplace<ecs::Transform>(system);
        world.registry().emplace<GravitySystem>(system, settings);
    }

    ecs::Entity cluster(const InitialCluster& stars, const dvec3& at = dvec3(0.0),
                        const dvec3& velocity = dvec3(0.0)) {
        ecs::Registry& registry = world.registry();
        const ecs::Entity entity = world.create();
        registry.emplace<ecs::Transform>(entity, ecs::Transform{.position = at});
        registry.emplace<GravityAffected>(entity, GravityAffected{.velocity = velocity});
        registry.emplace<InitialCluster>(entity, stars);
        REQUIRE(ecs::set_parent(world, entity, system));
        return entity;
    }

    void step(u32 ticks, f64 dt, JobSystem* jobs = nullptr) {
        for (u32 i = 0; i < ticks; ++i) {
            step_gravity(world, dt * i, dt, jobs);
        }
    }
    [[nodiscard]] GravityRun& run() { return world.resources().get<GravityRuns>().runs.at(system); }
};

} // namespace

TEST_CASE("the tree's pulls near the direct sum's as theta falls") {
    struct Expected {
        f64 theta;
        f64 typical; ///< at most, with room over what is measured
        f64 worst;
    };
    const std::vector<std::pair<std::string, Cloud>> clouds{{"Plummer sphere", plummer(4096)},
                                                            {"uniform cube", uniform(4096, 3)}};
    for (const auto& [name, cloud] : clouds) {
        CAPTURE(name);
        // Near the middle of the cube the pulls all but cancel, and an error that is small
        // beside them is not beside what is left: the worst is worse there.
        const f64 room = name == "uniform cube" ? 5.0 : 1.0;
        f64 before = std::numeric_limits<f64>::infinity();
        u64 work_before = 0;
        for (const Expected& expected :
             {Expected{1.0, 1e-2, 0.2}, Expected{0.7, 3e-3, 0.05}, Expected{0.5, 1e-3, 0.02},
              Expected{0.3, 2e-4, 5e-3}, Expected{0.1, 1e-5, 2e-4}}) {
            CAPTURE(expected.theta);
            GravityTree tree;
            const TreeError error = compare_with_direct(tree, cloud.sources, cloud.at, 0.0,
                                                        expected.theta, cloud.at.size());
            const f64 share = static_cast<f64>(tree.stats().pulls()) / (4096.0 * 4096.0);
            MESSAGE(name, ", theta ", expected.theta, ": typical error ", error.typical, ", worst ",
                    error.worst, ", ", 100.0 * share, "% of the direct sum's work");
            CHECK(error.samples == 4096);
            CHECK(error.typical < expected.typical);
            CHECK(error.worst < room * expected.worst);
            CHECK(error.typical < before);
            CHECK(tree.stats().pulls() > work_before);
            before = error.typical;
            work_before = tree.stats().pulls();
        }
    }
}

TEST_CASE("theta 0 is the direct sum, bit for bit") {
    const Cloud cloud = uniform(700, 9);
    CHECK(same_bits(cloud.tree(0.0, 0.5), cloud.direct(0.5)));
    CHECK(cloud.error(0.0).worst == 0.0);
}

TEST_CASE("a whole cell pulls as its centre of mass and shape do, softened alike") {
    // One tight clump seen from ever farther: what is left out is of third order in its
    // size over the distance, so twice as far, an eighth of the error, softened or not
    // (from well beyond the softening length, which blurs shapes nearer than that).
    for (const f64 softening : {0.0, 4.0}) {
        CAPTURE(softening);
        Cloud clump;
        Pcg32 random(21);
        for (int i = 0; i < 8; ++i) {
            const dvec3 at = random.unit_vector();
            clump.add(at * random.uniform(0.0, 1.0), random.uniform(0.5, 1.5));
        }
        clump.finish();
        f64 before = 0.0;
        for (const f64 distance : {15.0, 30.0, 60.0}) {
            std::vector<dvec3> targets;
            for (int i = 0; i < 32; ++i) {
                targets.push_back(distance * random.unit_vector());
            }
            f64 worst = 0.0;
            for (const dvec3& target : targets) { // alone, so no group opens the clump
                const std::vector<dvec3> at{target};
                std::vector<dvec3> exact(1);
                std::vector<dvec3> found(1);
                gravity_accelerations(clump.sources, at, exact, softening);
                GravityTree tree;
                tree.accelerations(clump.sources, at, found, softening, 1.0);
                REQUIRE(tree.stats().cells == 1);
                REQUIRE(tree.stats().pairs == 0);
                worst = std::max(worst, glm::length(found[0] - exact[0]) / glm::length(exact[0]));
            }
            MESSAGE("softening ", softening, ", from ", distance, " m: error ", worst);
            CHECK(worst < 2.0 * std::pow(1.0 / distance, 3.0));
            if (before > 0.0) {
                CHECK(worst < before / 4.5);
            }
            before = worst;
        }
    }
}

TEST_CASE("the tree gives the same bits from SIMD and scalar code, with jobs or without") {
    const Cloud cloud = plummer(3001);
    JobSystem jobs({.worker_threads = 3});
    const std::vector<dvec3> best = cloud.tree(0.6, 0.1);
    CHECK(same_bits(best, cloud.tree(0.6, 0.1, nullptr, GravityKernel::Scalar)));
    CHECK(same_bits(best, cloud.tree(0.6, 0.1, &jobs)));
    // A tree that has been used before remembers nothing that matters.
    GravityTree tree;
    std::vector<dvec3> out(cloud.at.size());
    const Cloud other = uniform(900, 4);
    std::vector<dvec3> others(other.at.size());
    tree.accelerations(other.sources, other.at, others, 0.0, 0.9, &jobs);
    tree.accelerations(cloud.sources, cloud.at, out, 0.1, 0.6, &jobs);
    CHECK(same_bits(best, out));
}

TEST_CASE("awkward clouds: shared places, no mass, great distances, nothing at all") {
    SUBCASE("many sources in one place, which nothing can split") {
        Cloud cloud;
        for (int i = 0; i < 100; ++i) {
            cloud.add(dvec3(3.0, 4.0, 0.0), 1.0);
        }
        cloud.add(dvec3(0.0), 1.0);
        cloud.finish();
        const std::vector<dvec3> found = cloud.tree(0.5);
        CHECK(glm::length(found.back() - dvec3(2.4, 3.2, 0.0)) < 1e-12); // 100 / 5^2
        CHECK(glm::length(found.front() - dvec3(-0.024, -0.032, 0.0)) < 1e-14);
    }
    SUBCASE("all of them in one place") {
        Cloud cloud;
        for (int i = 0; i < 50; ++i) {
            cloud.add(dvec3(1.0, 2.0, 3.0), 1.0);
        }
        cloud.finish();
        for (const dvec3& pull : cloud.tree(1.0)) {
            CHECK(pull == dvec3(0.0));
        }
    }
    SUBCASE("sources of no mass, and none at all") {
        Cloud cloud;
        cloud.add(dvec3(0.0), 0.0);
        cloud.add(dvec3(1.0, 0.0, 0.0), 0.0);
        cloud.finish();
        for (const dvec3& pull : cloud.tree(0.5)) {
            CHECK(pull == dvec3(0.0));
        }
        GravityTree tree;
        std::vector<dvec3> out(2, dvec3(7.0));
        tree.accelerations(GravitySources{}, cloud.at, out, 0.0, 0.5);
        CHECK(out[1] == dvec3(0.0));
        tree.accelerations(cloud.sources, {}, {}, 0.0, 0.5);
        CHECK(tree.stats().pulls() == 0);
    }
    SUBCASE("a cluster far from the origin") {
        // Positions here keep about 1e-7 m: the direct sum has the same error.
        const Cloud cloud = plummer(2000, dvec3(1e9, -3e9, 2e9));
        CHECK(cloud.error(0.5).typical < 1e-3);
    }
    SUBCASE("tight pairs, an astronomical unit apart") {
        Cloud cloud;
        Pcg32 random(8);
        for (int i = 0; i < 300; ++i) {
            const dvec3 at = 1.5e11 * random.unit_vector();
            const dvec3 beside = 1e6 * random.unit_vector();
            cloud.add(at, 4e14);
            cloud.add(at + beside, 4e12);
        }
        cloud.finish();
        CHECK(cloud.error(0.5).worst < 1e-3);
    }
    SUBCASE("targets far outside the sources, and of no mass") {
        const Cloud cloud = plummer(1000);
        std::vector<dvec3> targets;
        Pcg32 random(2);
        for (int i = 0; i < 500; ++i) {
            const f64 out = random.uniform(1.0, 1e5);
            targets.push_back(out * random.unit_vector());
        }
        GravityTree tree;
        const TreeError error = compare_with_direct(tree, cloud.sources, targets, 0.1, 0.5, 500);
        CHECK(error.samples == 500);
        CHECK(error.worst < 1e-2);
    }
    SUBCASE("a position that is not finite: the direct sum says so") {
        Cloud cloud = uniform(300, 6);
        cloud.at[7].x = std::numeric_limits<f64>::quiet_NaN();
        cloud.finish();
        CHECK(std::isnan(cloud.tree(0.5)[0].x));
    }
}

TEST_CASE("the tree's work grows as N log N, near enough") {
    JobSystem jobs({.worker_threads = 3});
    f64 before = 0.0;
    for (const u32 bodies : {4000U, 16000U}) {
        const Cloud cloud = plummer(bodies);
        GravityTree tree;
        std::vector<dvec3> out(cloud.at.size());
        const auto time = [&](auto&& work) {
            const auto start = std::chrono::steady_clock::now();
            work();
            const std::chrono::duration<f64, std::milli> took =
                std::chrono::steady_clock::now() - start;
            return took.count();
        };
        tree.accelerations(cloud.sources, cloud.at, out, 0.1, 0.5, &jobs); // warm
        const f64 tree_ms =
            time([&] { tree.accelerations(cloud.sources, cloud.at, out, 0.1, 0.5, &jobs); });
        const f64 each = static_cast<f64>(tree.stats().pulls()) / bodies;
        MESSAGE(bodies, " bodies, theta 0.5, 4 threads: tree ", tree_ms, " ms (", each,
                " pulls a body)");
        if (before > 0.0) {
            CHECK(each < 2.0 * before); // four times the bodies: the direct sum's is 4
        }
        before = each;
    }
}

TEST_CASE("a Plummer sphere has the mass within each radius, and the speeds, it should") {
    const InitialCluster cluster{.bodies = 20'000, .gm = 50.0, .scale_radius = 4.0, .cutoff = 10};
    const std::vector<StateVector> stars = plummer_sphere(cluster);
    REQUIRE(stars.size() == 20'000);
    dvec3 centre(0.0);
    dvec3 momentum(0.0);
    f64 kinetic = 0.0;
    f64 farthest = 0.0;
    usize inside = 0;
    for (const StateVector& star : stars) {
        centre += star.position;
        momentum += star.velocity;
        kinetic += 0.5 * glm::dot(star.velocity, star.velocity) / 20'000.0;
        farthest = std::max(farthest, glm::length(star.position));
        inside += glm::length(star.position) < cluster.scale_radius ? 1U : 0U;
    }
    CHECK(glm::length(centre) / 20'000.0 < 1e-12);
    CHECK(glm::length(momentum) / 20'000.0 < 1e-12);
    CHECK(farthest < 10.0 * 4.0 + 1.0); // and the shift of the centre
    // 2^-1.5 of an endless sphere's mass is within a, of (100/101)^1.5 within ten.
    CHECK(static_cast<f64>(inside) / 20'000.0 == doctest::Approx(0.3589).epsilon(0.03));
    // Kinetic energy 3 pi / 64 gm / a, per unit mass.
    CHECK(kinetic == doctest::Approx(0.14726 * 50.0 / 4.0).epsilon(0.03));
}

TEST_CASE("a cluster under the tree keeps its energy as well as under the direct sum") {
    const auto drift = [](f64 theta) {
        Fixture f({.integrator = {.method = "leapfrog"}, .softening = 0.5, .theta = theta});
        f.world.registry().emplace<GravityProbe>(f.system, GravityProbe{.every_s = 1.0});
        const ecs::Entity first = f.cluster({.bodies = 1000, .gm = 1000.0, .scale_radius = 10.0});
        REQUIRE(apply_initial_clusters(f.world, f.components));
        CHECK(f.world.registry().valid(first));
        f.step(200, 0.05); // 10 s: a crossing time or three
        REQUIRE(f.run().error.empty());
        REQUIRE(f.run().probe);
        return f.run().probe->worst;
    };
    const Drift direct = drift(0.0);
    const Drift tree = drift(0.5);
    MESSAGE("energy drift: direct ", direct.energy, ", theta 0.5 ", tree.energy,
            "; momentum: direct ", direct.momentum, ", theta 0.5 ", tree.momentum);
    CHECK(direct.momentum < 1e-12);
    CHECK(tree.momentum < 1e-3); // not kept exactly
    CHECK(tree.energy < direct.energy + 1e-3);
}

TEST_CASE("systems choose the tree by theta and size, and run the same with jobs") {
    const auto run = [](JobSystem* jobs, u32 bodies, f64 theta) {
        auto f = std::make_unique<Fixture>(
            GravitySystem{.integrator = {.method = "yoshida4"},
                          .softening = 0.5,
                          .theta = theta,
                          .warp_integrator = {.method = "leapfrog", .max_step = 5.0}});
        f->cluster({.bodies = bodies, .gm = 500.0, .scale_radius = 10.0});
        REQUIRE(apply_initial_clusters(f->world, f->components));
        f->step(20, 0.05, jobs);
        return f;
    };
    JobSystem jobs({.worker_threads = 3});
    const auto alone = run(nullptr, 1200, 0.7);
    const auto shared = run(&jobs, 1200, 0.7);
    CHECK(alone->run().theta == 0.7);
    CHECK(alone->run().tree.stats().nodes > 1);
    CHECK(same_bits(alone->run().state.position, shared->run().state.position));
    CHECK(same_bits(alone->run().state.velocity, shared->run().state.velocity));

    // The direct sum's, for comparison, changes nothing in the run.
    const std::vector<dvec3> before = alone->run().state.position;
    const TreeError error = tree_error(alone->run(), 100);
    CHECK(error.samples >= 100);
    CHECK(error.typical > 0.0);
    CHECK(error.typical < 1e-2);
    CHECK(same_bits(before, alone->run().state.position));

    // Too few sources for a tree: the direct sum, exactly.
    const auto few = run(nullptr, tree_sources - 1, 0.7);
    const auto exact = run(nullptr, tree_sources - 1, 0.0);
    CHECK(few->run().theta == 0.0);
    CHECK(tree_error(few->run()).samples == 0);
    CHECK(same_bits(few->run().state.position, exact->run().state.position));

    // Less work a tick, so longer ticks fit.
    const auto tree = run(&jobs, 1200, 1.0);
    const auto direct = run(&jobs, 1200, 0.0);
    CHECK(gravity_warp_limit(tree->world, 0.05).longest_tick >
          gravity_warp_limit(direct->world, 0.05).longest_tick);
}

TEST_CASE("an initial cluster makes copies of its entity, where and as it moves") {
    Fixture f({.integrator = {.method = "leapfrog"}});
    ecs::Registry& registry = f.world.registry();
    const dvec3 at(100.0, 20.0, 0.0);
    const dvec3 velocity(0.0, 0.0, 3.0);
    const ecs::Entity first =
        f.cluster({.bodies = 400, .gm = 80.0, .scale_radius = 2.0, .cutoff = 4.0}, at, velocity);
    registry.get<ecs::Transform>(first).scale = dvec3(0.25);
    registry.emplace<ecs::Key>(first, ecs::Key{.value = "star"});
    registry.emplace<GravitySource>(first, GravitySource{.gm = 9.0, .radius = 0.125});
    REQUIRE(apply_initial_clusters(f.world, f.components));

    CHECK(registry.view<InitialCluster>().empty());
    CHECK(registry.view<ecs::Key>().size() == 1); // a key names one entity
    CHECK(ecs::child_count(registry, f.system) == 400);
    dvec3 centre(0.0);
    dvec3 mean(0.0);
    usize count = 0;
    for (const ecs::Entity star : ecs::children(registry, f.system)) {
        const ecs::Transform& transform = registry.get<ecs::Transform>(star);
        centre += transform.position / 400.0;
        mean += registry.get<GravityAffected>(star).velocity / 400.0;
        CHECK(transform.scale == dvec3(0.25));
        CHECK(registry.get<GravitySource>(star).gm == doctest::Approx(0.2));
        CHECK(registry.get<GravitySource>(star).radius == 0.125);
        CHECK(registry.get<ecs::PreviousWorldTransform>(star).value.position ==
              registry.get<ecs::WorldTransform>(star).value.position);
        ++count;
    }
    CHECK(count == 400);
    CHECK(glm::length(centre - at) < 1e-12);
    CHECK(glm::length(mean - velocity) < 1e-12);

    // Removing the first, the last and one between leaves the list of children whole.
    f.world.destroy(first);
    ecs::Entity last = ecs::null_entity;
    for (const ecs::Entity star : ecs::children(registry, f.system)) {
        last = star;
    }
    f.world.destroy(last);
    const ecs::Entity late = f.world.create();
    REQUIRE(ecs::set_parent(f.world, late, f.system));
    count = 0;
    for (const ecs::Entity star : ecs::children(registry, f.system)) {
        last = star;
        ++count;
    }
    CHECK(count == 399);
    CHECK(last == late);

    SUBCASE("one that cannot be a star is refused, and nothing is made") {
        const ecs::Entity bare = f.world.create();
        registry.emplace<ecs::Transform>(bare);
        registry.emplace<InitialCluster>(bare, InitialCluster{.gm = 1.0});
        CHECK(!apply_initial_clusters(f.world, f.components));
        CHECK(ecs::child_count(registry, f.system) == 399);
    }
}

TEST_CASE("theta and clusters are checked") {
    CHECK(GravitySystem{.theta = 1.0}.validate());
    CHECK(!GravitySystem{.theta = 1.01}.validate());
    CHECK(!GravitySystem{.theta = -0.1}.validate());
    CHECK(!GravitySystem{.theta = std::numeric_limits<f64>::quiet_NaN()}.validate());
    CHECK(InitialCluster{.gm = 1.0}.validate());
    CHECK(!InitialCluster{.gm = 0.0}.validate());
    CHECK(!InitialCluster{.bodies = 0, .gm = 1.0}.validate());
    CHECK(!InitialCluster{.bodies = max_cluster_bodies + 1, .gm = 1.0}.validate());
    CHECK(!InitialCluster{.gm = 1.0, .scale_radius = 0.0}.validate());
    CHECK(!InitialCluster{.gm = 1.0, .cutoff = 0.0}.validate());
}
