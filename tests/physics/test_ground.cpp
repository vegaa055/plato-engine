// Solid ground (ADR 0039): bodies land, rest, slide and roll on a planet's terrain.
#include <plato/physics/ground.hpp>
#include <plato/terrain/ground.hpp>
#include <plato/terrain/patch.hpp>
#include <plato/voxel/volume.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <string>

#include "physics_fixture.hpp"

using namespace physics_tests;

namespace {

constexpr f64 radius = 100'000.0;
constexpr f64 gravity = 2.0; ///< m/s^2 at the radius

/// A planet's definition; `layers` are its relief.
std::string planet(std::string_view id, std::string_view layers, std::string_view extra = "") {
    return std::format(R"({{"$type": "plato.Terrain@1", "$id": "{}", "radius": {}, "seed": 3,
                           "layers": [{}]{}}})",
                       id, radius, layers, extra);
}

constexpr std::string_view hills =
    R"({"kind": "fbm", "feature": 4000, "height": 150, "octaves": 12},
       {"kind": "craters", "feature": 600, "height": 60, "octaves": 4, "density": 0.5})";

struct GroundFixture : Fixture {
    GroundFixture() {
        dir.write("smooth.terrain.json", planet("test.smooth", ""));
        dir.write("hills.terrain.json", planet("test.hills", hills));
        dir.write("wet.terrain.json", planet("test.wet", "", R"(, "sea": true, "sea_level": 30)"));
        dir.write("brick.body.json", body("test.brick", R"("collider": "test.colliders.crate",
            "friction": 0.6)"));
        dir.write("ice.body.json", body("test.ice", R"("collider": "test.colliders.crate",
            "friction": 0, "can_sleep": false)"));
        dir.write("marble.body.json", body("test.marble", R"("collider": "test.colliders.ball",
            "friction": 0.6, "can_sleep": false)"));
        dir.write("bullet.body.json", body("test.bullet", R"("collider": "test.colliders.ball",
            "max_speed": 100000)"));
        // The registry indexed the folder before these were there.
        assets.reset();
        REQUIRE(terrain::register_types(types));
        auto made = assets::AssetRegistry::create({.types = &types,
                                                   .jobs = &loader,
                                                   .root = dir.path(),
                                                   .hot_reload = true,
                                                   .poll_interval_seconds = 1e9});
        REQUIRE_MESSAGE(made, (made ? std::string() : made.error().message));
        assets.emplace(std::move(*made));
        world.resources().get<PhysicsWorld>() = PhysicsWorld({.assets = &*assets});
    }

    /// `entities` in the frame of a planet with ground; `motion`: more of the frame.
    void land(std::string_view terrain, std::string_view entities, std::string_view motion = "") {
        load(std::format(R"({{"name": "planet", "components": {{
            "plato.Transform": {{}}, "plato.ReferenceFrame": {{"extent": 1e6{}}},
            "plato.GravitySource": {{"gm": {}, "radius": {}}},
            "plato.GroundCollider": {{"terrain": "{}"}}}}, "children": [{}]}})",
                         motion, gravity * radius * radius, 0.9 * radius, terrain, entities));
        REQUIRE(physics().ground_refusal(named("planet")) == "");
    }
    f64 altitude(std::string_view name) {
        const auto below = physics().ground_below(named("planet"), transform(name).position);
        REQUIRE(below);
        return below->altitude;
    }
    std::shared_ptr<const terrain::Surface> surface(const std::string& name) {
        auto def = assets->load_now<terrain::TerrainDef>(name);
        REQUIRE(def);
        auto made = terrain::Surface::create(**def);
        REQUIRE(made);
        return *made;
    }
};

/// A place `up` metres over the ground in `direction`.
dvec3 over(const terrain::Surface& surface, const dvec3& direction, f64 up) {
    const dvec3 d = glm::normalize(direction);
    return d * (surface.def().radius + surface.height(d) + up);
}

} // namespace

TEST_CASE("a crate comes to rest on hills, asleep, and nothing is made while it sleeps") {
    GroundFixture f;
    const auto surface = f.surface("test.hills");
    const dvec3 direction(0.3, 0.8, -0.5);
    f.land("test.hills", entity("crate", "test.brick", over(*surface, direction, 12.0)));
    f.step(60 * 40);
    const PhysicsStats stats = f.physics().stats();
    MESSAGE("at rest ", f.altitude("crate"), " m up its middle, on ", stats.ground_patches,
            " patches; ", glm::length(f.rigid("crate").velocity), " m/s");
    CHECK(f.altitude("crate") > 0.3);
    CHECK(f.altitude("crate") < 0.95);
    CHECK(stats.awake == 0);
    CHECK(stats.ground_patches >= 1);
    CHECK(stats.ground_patches <= 9);
    CHECK(stats.ground_made == 0);
    CHECK(stats.dug_out == 0);
    CHECK(glm::length(f.rigid("crate").velocity) == 0.0);
}

TEST_CASE("a ball stops where the ground is, to a couple of centimetres") {
    GroundFixture f;
    f.land("test.smooth", entity("ball", "test.marble", dvec3(0, radius + 3.0, 0)));
    f.step(60 * 10);
    CHECK(f.altitude("ball") == doctest::Approx(0.5).epsilon(0.05));
    // The impact is told, with the ground's entity.
    bool told = false;
    GroundFixture g;
    g.land("test.smooth", entity("ball", "test.marble", dvec3(0, radius + 4.5, 0)));
    for (int i = 0; i < 60 * 4 && !told; ++i) {
        g.step();
        for (const Impact& impact : g.physics().impacts()) {
            told = true;
            CHECK((impact.a == g.named("planet") || impact.b == g.named("planet")));
            CHECK(impact.speed == doctest::Approx(4.0).epsilon(0.02)); // 4 m at 2 m/s^2
        }
    }
    CHECK(told);
}

TEST_CASE("sliding and rolling cross from patch to patch without a bump") {
    GroundFixture f;
    f.land("test.smooth", entity("slider", "test.ice", dvec3(0, radius + 0.5, 0), dvec3(20, 0, 7)) +
                              "," +
                              entity("ball", "test.marble", dvec3(-40, radius + 0.52, 90),
                                     dvec3(20, 0, 7), dvec3(14, 0, -40)));
    f.step(60);
    f64 bump = 0.0;
    f64 highest = 0.0;
    f64 slowest = 1e9;
    u32 made = 0;
    for (int i = 0; i < 60 * 12; ++i) {
        f.step();
        made += f.physics().stats().ground_made;
        for (const char* name : {"slider", "ball"}) {
            const dvec3 up = glm::normalize(f.transform(name).position);
            bump = std::max(bump, std::abs(glm::dot(f.rigid(name).velocity, up)));
            highest = std::max(highest, f.altitude(name));
            slowest = std::min(slowest, glm::length(f.rigid(name).velocity));
        }
    }
    MESSAGE("over ", made, " patches: at most ", bump, " m/s up or down, ", highest - 0.5,
            " m off the ground, no slower than ", slowest, " m/s");
    CHECK(made > 20);
    CHECK(bump < 0.5);
    CHECK(highest < 0.55); // a ball that fast hops a little; without the rims, 6 m
    CHECK(slowest > 21.0);
    CHECK(f.physics().stats().ground_patches < 20); // those behind are gone
}

TEST_CASE("nothing falls through, however fast") {
    for (const f64 speed : {50.0, 500.0, 5000.0, 50'000.0}) {
        CAPTURE(speed);
        GroundFixture f;
        const auto surface = f.surface("test.hills");
        const dvec3 direction = glm::normalize(dvec3(-0.7, 0.2, 0.6));
        const dvec3 across = glm::normalize(glm::cross(direction, dvec3(0, 1, 0)));
        f.land("test.hills",
               entity("down", "test.bullet", over(*surface, direction, 2.0 * speed),
                      -speed * direction) +
                   "," +
                   entity("aslant", "test.bullet", over(*surface, direction, speed) + 40.0 * across,
                          speed * (0.7 * across - 0.7 * direction)));
        f64 lowest = 1e9;
        for (int i = 0; i < 60 * 5; ++i) {
            f.step();
            lowest = std::min({lowest, f.altitude("down"), f.altitude("aslant")});
        }
        MESSAGE(speed, " m/s: the lowest ", lowest, " m; dug out ", f.physics().stats().dug_out);
        CHECK(lowest > 0.0);
        CHECK(f.physics().stats().dug_out == 0);
    }
}

TEST_CASE("a body put under the ground is set back on it") {
    GroundFixture f;
    f.land("test.smooth", entity("lost", "test.brick", dvec3(0, radius - 300.0, 0)));
    f.step(60 * 5);
    CHECK(f.physics().stats().dug_out == 1);
    CHECK(f.altitude("lost") > 0.4);
    CHECK(f.altitude("lost") < 1.0);
}

TEST_CASE("the sea is as hard as the ground") {
    GroundFixture f;
    f.land("test.wet", entity("raft", "test.brick", dvec3(0, radius + 33.0, 0)));
    f.step(60 * 8);
    CHECK(glm::length(f.transform("raft").position) ==
          doctest::Approx(radius + 30.5).epsilon(1e-6));
}

TEST_CASE("a body lands on a planet that turns, and turns with it") {
    GroundFixture f;
    // Turning once in 26 minutes: its ground at the equator goes at 400 m/s.
    f.land("test.smooth", entity("crate", "test.brick", dvec3(radius + 5.0, 0, 0)),
           R"(, "angular_velocity": [0, 0.004, 0])");
    f.step(60 * 20);
    CHECK(f.altitude("crate") > 0.4);
    CHECK(f.altitude("crate") < 0.6);
    CHECK(f.physics().stats().awake == 0);
}

TEST_CASE("ground that is not its own frame is where its transform puts it") {
    GroundFixture f;
    f.load(std::format(R"({{"name": "planet", "components": {{
        "plato.Transform": {{"position": [500, 0, 0], "rotation": [0.6, 0.8, 0, 0]}},
        "plato.GravitySource": {{"gm": {}, "radius": {}}},
        "plato.GroundCollider": {{"terrain": "test.hills"}}}}}},{})",
                       gravity * radius * radius, 0.9 * radius,
                       entity("ball", "test.brick", dvec3(500, 0, radius + 300))));
    REQUIRE(f.physics().ground_refusal(f.named("planet")) == "");
    f.step(60 * 40);
    const auto below = f.physics().ground_below(ecs::null_entity, f.transform("ball").position);
    REQUIRE(below);
    CHECK(below->ground == f.named("planet"));
    CHECK(below->altitude > 0.3);
    CHECK(below->altitude < 0.95);
}

TEST_CASE("ground is made only for bodies near it, and goes with them") {
    GroundFixture f;
    f.land("test.hills", entity("high", "test.brick", dvec3(0, radius + 5000.0, 0)));
    f.step(10);
    CHECK(f.physics().stats().ground_patches == 0);
    const auto surface = f.surface("test.hills");
    f.transform("high").position = over(*surface, dvec3(0, 1, 0), 2.0);
    f.step();
    CHECK(f.physics().stats().ground_patches > 0);
    f.world.registry().destroy(f.named("high"));
    f.step();
    CHECK(f.physics().stats().ground_patches == 0);
}

TEST_CASE("edited ground: what rested on it wakes, and lands on what is there now") {
    GroundFixture f;
    f.land("test.smooth", entity("crate", "test.brick", dvec3(0, radius + 1.0, 0)));
    f.step(60 * 6);
    REQUIRE(f.physics().stats().awake == 0);
    f.dir.rewrite("smooth.terrain.json",
                  planet("test.smooth", "", R"(, "sea": true, "sea_level": -20)"));
    usize queued = 0;
    for (int check = 0; check < 3 && queued == 0; ++check) {
        queued += f.assets->check_files();
    }
    REQUIRE(queued == 1);
    f.assets->wait_idle();
    f.assets->update();
    f.step();
    CHECK(f.physics().stats().awake == 1);
    f.step(60 * 10);
    CHECK(f.physics().stats().awake == 0);
    // Removed: nothing holds it.
    f.world.registry().remove<GroundCollider>(f.named("planet"));
    f.step(60);
    CHECK(f.physics().stats().ground_patches == 0);
    CHECK(glm::length(f.rigid("crate").velocity) > 1.0);
}

TEST_CASE("ground that cannot be solid says why") {
    GroundFixture f;
    f.load(R"({"name": "a", "components": {"plato.ReferenceFrame": {},
                "plato.GroundCollider": {"terrain": "test.nothing"}}},
              {"name": "b", "components": {"plato.ReferenceFrame": {},
                "plato.GroundCollider": {"terrain": "test.smooth"}}},
              {"name": "c", "components": {"plato.Transform": {}}, "children": [
                {"name": "d", "components": {"plato.Transform": {},
                  "plato.GroundCollider": {"terrain": "test.smooth"}}}]})");
    f.world.registry().get<GroundCollider>(f.named("b")).restitution = 2.0;
    f.physics().sync(f.world);
    CHECK(f.physics().ground_refusal(f.named("a")).find("test.nothing") != std::string::npos);
    CHECK(f.physics().ground_refusal(f.named("b")).find("restitution") != std::string::npos);
    CHECK(f.physics().ground_refusal(f.named("d")).find("reference frame") != std::string::npos);
    f.step(3);
}

TEST_CASE("the same landings bit for bit, on any number of threads") {
    const auto run = [](JobSystem* jobs) {
        GroundFixture f;
        f.jobs = jobs;
        const auto surface = f.surface("test.hills");
        std::string crates;
        Pcg32 random(4);
        for (int i = 0; i < 30; ++i) {
            const dvec3 direction(random.uniform(-3e-4, 3e-4), 1.0, random.uniform(-3e-4, 3e-4));
            crates +=
                (i > 0 ? "," : "") + entity(std::format("crate {}", i), "test.brick",
                                            over(*surface, direction, random.uniform(2.0, 20.0)),
                                            dvec3(random.uniform(-9, 9), 0, random.uniform(-9, 9)),
                                            dvec3(random.uniform(-2, 2), random.uniform(-2, 2), 0));
        }
        f.land("test.hills", crates);
        f.step(60 * 10);
        CHECK(f.physics().stats().dug_out == 0);
        return state_of(f.world);
    };
    JobSystem two({.worker_threads = 2});
    JobSystem seven({.worker_threads = 7});
    const State alone = run(nullptr);
    CHECK(alone == run(&two));
    CHECK(alone == run(&seven));
}

TEST_CASE("rails hand a body over before it meets the ground, and leave a landed one be") {
    GroundFixture f;
    f.land("test.smooth", std::format(R"({{"name": "lander", "components": {{
        "plato.Transform": {{"position": [0, {}, 0]}},
        "plato.RigidBody": {{"def": "test.brick"}},
        "plato.Coast": {{"velocity": [0, -200, 0]}}, "plato.RailSwitch": {{}}}}}})",
                                      radius + 5000.0));
    f.step(60);
    CHECK(f.physics().stats().bodies == 0); // no focus anywhere: on its rails
    f.step(60 * 40);
    CHECK(f.physics().stats().dug_out == 0);
    CHECK(f.altitude("lander") > 0.4);
    CHECK(f.altitude("lander") < 1.0);
    CHECK(f.world.resources().get<RailStats>().promotions == 1);
    CHECK(f.world.resources().get<RailStats>().demotions == 0);
}

TEST_CASE("rails that only come lower stay rails, however long the tick") {
    GroundFixture f;
    // From 60 km up round to 10 km: falling at up to 25 m/s on the way, a period of 25
    // minutes. Ticks of a minute.
    const f64 a = radius + 35'000.0;
    const f64 fast = std::sqrt(gravity * radius * radius * (2.0 / (radius + 60'000.0) - 1.0 / a));
    f.land("test.smooth", std::format(R"({{"name": "orbiter", "components": {{
        "plato.Transform": {{"position": [{}, 0, 0]}},
        "plato.RigidBody": {{"def": "test.brick"}},
        "plato.Coast": {{"velocity": [0, 0, {}]}}, "plato.RailSwitch": {{}}}}}})",
                                      radius + 60'000.0, fast));
    f64 lowest = 1e9;
    for (int i = 0; i < 100; ++i) {
        f.step(1, 60.0);
        lowest = std::min(lowest, f.altitude("orbiter"));
    }
    CHECK(lowest < 12'000.0);
    CHECK(f.world.resources().get<RailStats>().promotions == 0);
}

TEST_CASE("rails that fall straight down are left above the ground, however long the tick") {
    for (const f64 dt : {1.0, 20.0, 60.0}) {
        CAPTURE(dt);
        GroundFixture f;
        f.land("test.smooth", std::format(R"({{"name": "stone", "components": {{
            "plato.Transform": {{"position": [0, {}, 0]}},
            "plato.RigidBody": {{"def": "test.brick"}},
            "plato.Coast": {{"velocity": [0, 0, 0]}}, "plato.RailSwitch": {{}}}}}})",
                                          radius + 30'000.0));
        const auto& stats = f.world.resources().get<RailStats>();
        for (int i = 0; i < 600 && stats.promotions == 0; ++i) {
            f.step(1, dt);
        }
        CHECK(stats.promotions == 1);
        CHECK(f.altitude("stone") > 0.0);
        CHECK(f.altitude("stone") < 30'000.0);
    }
}

TEST_CASE("a boulder of voxels lands too") {
    GroundFixture f;
    const auto surface = f.surface("test.hills");
    f.land("test.hills",
           entity("boulder", "test.boulder", over(*surface, dvec3(0.1, 1, 0.4), 6.0)));
    auto volume = std::make_shared<voxel::VoxelVolume>(0.5);
    volume->fill_sphere(dvec3(0.0), 5.0, voxel::VoxelId{1});
    f.world.registry().emplace<VoxelCollider>(f.named("boulder"), volume);
    f.step(60 * 15);
    CHECK(f.physics().refusal(f.named("boulder")) == "");
    CHECK(f.altitude("boulder") > 1.8); // 2.5 m from its middle to its corners, about
    CHECK(f.altitude("boulder") < 3.0);
    CHECK(f.physics().stats().dug_out == 0);
}
