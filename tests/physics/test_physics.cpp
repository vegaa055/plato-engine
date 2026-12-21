// Rigid bodies through Jolt (ADR 0026): definitions, the bodies kept in step with their
// entities, and physics checked against what mechanics says: elastic collisions,
// momentum through a pile-up, the tennis-racket flip, determinism.
#include <plato/assets/asset_registry.hpp>
#include <plato/core/file.hpp>
#include <plato/core/file_watcher.hpp>
#include <plato/core/id.hpp>
#include <plato/core/jobs.hpp>
#include <plato/core/random.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/rails.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace plato;
using namespace plato::physics;
namespace fs = std::filesystem;

namespace physics_tests {

constexpr f64 tick = 1.0 / 60.0;

class TempDir {
public:
    TempDir()
        : path_(fs::temp_directory_path() / std::format("plato-physics-{}", Uuid::generate())) {
        fs::create_directories(path_);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code error;
        fs::remove_all(path_, error);
    }
    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

    void write(const fs::path& relative, std::string_view text) const {
        const fs::path file = path_ / relative;
        fs::create_directories(file.parent_path());
        REQUIRE(files::write_text(file, text));
    }
    /// Rewrites a file so that its stamp surely changes (file times can be coarse).
    void rewrite(const fs::path& relative, std::string_view text) const {
        const auto before = file_stamp(path_ / relative);
        write(relative, text);
        for (int tries = 0; tries < 200 && file_stamp(path_ / relative) == before; ++tries) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            write(relative, text);
        }
        REQUIRE(file_stamp(path_ / relative) != before);
    }

private:
    fs::path path_;
};

std::string collider(std::string_view id, std::string_view shapes) {
    return std::format(R"({{"$type": "plato.ColliderDef@1", "$id": "{}", "shapes": [{}]}})", id,
                       shapes);
}

std::string body(std::string_view id, std::string_view fields) {
    return std::format(R"({{"$type": "plato.RigidBodyDef@1", "$id": "{}", {}}})", id, fields);
}

/// The definitions the tests use.
void write_definitions(const TempDir& dir) {
    dir.write("ball.collider.json",
              collider("test.colliders.ball", R"({"kind": "sphere", "radius": 0.5})"));
    dir.write("crate.collider.json", collider("test.colliders.crate", R"({"kind": "box"})"));
    // A box 1 x 2 x 3 m: its middle axis is y.
    dir.write("slab.collider.json",
              collider("test.colliders.slab", R"({"kind": "box", "half_extents": [0.5, 1, 1.5]})"));
    // A heavy head on a light handle: its centre of mass is off the origin.
    dir.write("hammer.collider.json",
              collider("test.colliders.hammer",
                       R"({"kind": "box", "half_extents": [0.1, 1, 0.1], "density": 100},
                          {"kind": "box", "half_extents": [0.5, 0.25, 0.25],
                           "position": [0, 1.25, 0], "density": 8000})"));
    dir.write("ball.body.json",
              body("test.ball", R"("collider": "test.colliders.ball", "restitution": 1,
        "friction": 0, "can_sleep": false)"));
    dir.write("crate.body.json", body("test.crate", R"("collider": "test.colliders.crate")"));
    dir.write("slab.body.json",
              body("test.slab", R"("collider": "test.colliders.slab", "can_sleep": false)"));
    dir.write("plain_slab.body.json", body("test.plain_slab", R"("collider": "test.colliders.slab",
        "can_sleep": false, "gyroscopic": false)"));
    dir.write("hammer.body.json", body("test.hammer", R"("collider": "test.colliders.hammer")"));
    dir.write("heavy.body.json",
              body("test.heavy", R"("collider": "test.colliders.crate", "mass": 500)"));
    dir.write("wall.body.json",
              body("test.wall", R"("collider": "test.colliders.crate", "motion": "static")"));
    dir.write("pusher.body.json",
              body("test.pusher", R"("collider": "test.colliders.crate", "motion": "kinematic")"));
    dir.write("broken.body.json", body("test.broken", R"("collider": "test.colliders.nothing")"));
}

/// A world with physics, its definitions in a folder of their own.
struct Fixture {
    TempDir dir;
    reflect::TypeRegistry types;
    ecs::ComponentTypes components{types};
    JobSystem loader{{.worker_threads = 1}};
    std::optional<assets::AssetRegistry> assets;
    ecs::World world;
    ecs::Schedule schedule;
    f64 time = 0.0;
    u64 ticks = 0;
    JobSystem* jobs = nullptr;

    explicit Fixture(bool hot_reload = false) {
        write_definitions(dir);
        REQUIRE(ecs::register_types(types));
        REQUIRE(sim::register_types(types));
        REQUIRE(register_types(types));
        REQUIRE(components.add<ecs::Transform>());
        REQUIRE(sim::add_components(components));
        REQUIRE(add_components(components));
        auto made = assets::AssetRegistry::create({.types = &types,
                                                   .jobs = &loader,
                                                   .root = dir.path(),
                                                   .hot_reload = hot_reload,
                                                   .poll_interval_seconds = 1e9});
        REQUIRE_MESSAGE(made, (made ? std::string() : made.error().message));
        assets.emplace(std::move(*made));
        sim::init_frames(world);
        sim::init_gravity(world);
        init_physics(world, {.assets = &*assets});
        ecs::add_transform_systems(schedule);
        sim::add_frame_systems(schedule);
        sim::add_rail_systems(schedule);
        sim::add_gravity_systems(schedule);
        add_physics_systems(schedule);
    }

    void load(std::string_view entities, f64 start = 0.0) {
        const std::string text = std::format(
            R"({{"$type": "plato.World@1", "time": {}, "entities": [{}]}})", start, entities);
        const auto def = reflect::from_json<ecs::WorldDef>(types, text);
        REQUIRE_MESSAGE(def, (def ? std::string() : def.error().message));
        REQUIRE(ecs::spawn_world(world, *def, {.components = &components, .assets = &*assets}));
        time = start;
        physics().sync(world); // the bodies, before the first step
    }

    void step(u32 count = 1, f64 dt = tick) {
        schedule.set_jobs(jobs);
        for (u32 i = 0; i < count; ++i) {
            const ecs::SystemContext context{
                .dt = dt, .normal_dt = tick, .time = time, .tick = ticks};
            schedule.run(ecs::Phase::Sim, world, context);
            schedule.run(ecs::Phase::PostSim, world, context);
            time += dt;
            ++ticks;
        }
    }

    [[nodiscard]] ecs::Entity named(std::string_view name) const {
        for (auto [entity, each] : world.registry().view<ecs::Name>().each()) {
            if (each.value == name) {
                return entity;
            }
        }
        FAIL("no entity named ", std::string(name));
        return ecs::null_entity;
    }
    [[nodiscard]] PhysicsWorld& physics() { return world.resources().get<PhysicsWorld>(); }
    [[nodiscard]] ecs::Transform& transform(std::string_view name) {
        return world.registry().get<ecs::Transform>(named(name));
    }
    [[nodiscard]] RigidBody& rigid(std::string_view name) {
        return world.registry().get<RigidBody>(named(name));
    }
};

std::string entity(std::string_view name, std::string_view def, const dvec3& position,
                   const dvec3& velocity = dvec3(0.0), const dvec3& spin = dvec3(0.0),
                   std::string_view extra = "") {
    return std::format(R"({{"name": "{}", "components": {{
        "plato.Transform": {{"position": [{}, {}, {}]}},
        "plato.RigidBody": {{"def": "{}", "velocity": [{}, {}, {}],
                             "angular_velocity": [{}, {}, {}]}}{}}}}})",
                       name, position.x, position.y, position.z, def, velocity.x, velocity.y,
                       velocity.z, spin.x, spin.y, spin.z, extra);
}

/// 27 crates in a cube, flung at its middle: they collide, again and again.
std::string pile_up() {
    std::string text;
    Pcg32 random(7);
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            for (int z = -1; z <= 1; ++z) {
                const dvec3 at(1.6 * x, 1.6 * y, 1.6 * z);
                const dvec3 velocity =
                    -0.8 * at + dvec3(random.uniform(-0.3, 0.3), random.uniform(-0.3, 0.3),
                                      random.uniform(-0.3, 0.3));
                const dvec3 spin(random.uniform(-1, 1), random.uniform(-1, 1),
                                 random.uniform(-1, 1));
                if (!text.empty()) {
                    text += ",";
                }
                text += entity(std::format("crate {} {} {}", x, y, z), "test.crate", at, velocity,
                               spin);
            }
        }
    }
    return text;
}

/// Every body's state, bit for bit.
struct State {
    std::vector<dvec3> positions;
    std::vector<dquat> rotations;
    std::vector<dvec3> velocities;
    bool operator==(const State&) const = default;
};

State state_of(const ecs::World& world) {
    State state;
    for (auto [e, transform, body] : world.registry().view<ecs::Transform, RigidBody>().each()) {
        state.positions.push_back(transform.position);
        state.rotations.push_back(transform.rotation);
        state.velocities.push_back(body.velocity);
        state.velocities.push_back(body.angular_velocity);
    }
    return state;
}

} // namespace physics_tests

using namespace physics_tests;

TEST_CASE("rigid body definitions: checks") {
    CHECK(ColliderShape{}.validate());
    CHECK_FALSE(ColliderShape{.kind = "torus"}.validate());
    CHECK_FALSE(ColliderShape{.kind = "sphere", .radius = 0.0}.validate());
    CHECK_FALSE(ColliderShape{.kind = "box", .half_extents = dvec3(1.0, 0.0, 1.0)}.validate());
    CHECK_FALSE(ColliderShape{.kind = "capsule", .half_height = -1.0}.validate());
    CHECK_FALSE(ColliderShape{.rotation = dquat(2.0, 0.0, 0.0, 0.0)}.validate());
    CHECK_FALSE(ColliderShape{.density = -1.0}.validate());
    CHECK_FALSE(ColliderDef{}.validate());

    RigidBodyDef def;
    def.collider.name = "c";
    CHECK(def.validate());
    const auto refused = [&](auto change) {
        RigidBodyDef copy = def;
        change(copy);
        return !copy.validate();
    };
    CHECK(refused([](RigidBodyDef& d) { d.motion = "floating"; }));
    CHECK(refused([](RigidBodyDef& d) { d.collider.name.clear(); }));
    CHECK(refused([](RigidBodyDef& d) { d.density = 0.0; }));
    CHECK(refused([](RigidBodyDef& d) { d.mass = -1.0; }));
    CHECK(refused([](RigidBodyDef& d) { d.restitution = 1.5; }));
    CHECK(refused([](RigidBodyDef& d) { d.linear_damping = -0.1; }));
    CHECK(refused([](RigidBodyDef& d) { d.max_speed = 0.0; }));
    CHECK(refused([](RigidBodyDef& d) { d.quality = "best"; }));
}

TEST_CASE("a free body coasts, and spins, as it was set going") {
    Fixture f;
    f.load(entity("crate", "test.crate", dvec3(1e9, 0, 0), dvec3(3, -2, 1), dvec3(0, 0.5, 0)));
    f.step(60);
    CHECK(f.physics().refusal(f.named("crate")) == "");
    const dvec3 v(3.0f, -2.0f, 1.0f); // single precision inside Jolt
    const dvec3 expected = dvec3(1e9, 0, 0) + v;
    // Far from the origin, a double position keeps its millimetres.
    MESSAGE(std::format("{:.9f} m off", f.transform("crate").position.x - expected.x));
    CHECK(std::abs(f.transform("crate").position.x - expected.x) < 1e-3);
    CHECK(f.transform("crate").position.y == doctest::Approx(expected.y).epsilon(1e-6));
    CHECK(f.transform("crate").position.z == doctest::Approx(expected.z).epsilon(1e-6));
    CHECK(f.rigid("crate").velocity == v);
    // Half a radian about y in a second.
    const dquat turned = f.transform("crate").rotation;
    CHECK(2.0 * std::acos(std::abs(turned.w)) == doctest::Approx(0.5).epsilon(1e-5));
    CHECK(std::abs(turned.y) > 0.24);
    const PhysicsStats stats = f.physics().stats();
    CHECK(stats.bodies == 1);
    CHECK(stats.spaces == 1);
    CHECK(stats.awake == 1);
}

TEST_CASE("two equal balls meeting head on, elastically, swap their velocities") {
    Fixture f;
    f.load(entity("left", "test.ball", dvec3(-2, 0, 0), dvec3(1, 0, 0)) + "," +
           entity("right", "test.ball", dvec3(2, 0, 0), dvec3(-1, 0, 0)));
    const BodyTotals before = f.physics().totals(ecs::null_entity);
    f.step(240);
    const BodyTotals after = f.physics().totals(ecs::null_entity);
    MESSAGE(std::format("velocities {} and {}; energy {} -> {}", f.rigid("left").velocity.x,
                        f.rigid("right").velocity.x, before.kinetic_energy, after.kinetic_energy));
    CHECK(f.rigid("left").velocity.x == doctest::Approx(-1.0).epsilon(1e-3));
    CHECK(f.rigid("right").velocity.x == doctest::Approx(1.0).epsilon(1e-3));
    CHECK(glm::length(after.momentum) < 1e-3);
    CHECK(after.kinetic_energy == doctest::Approx(before.kinetic_energy).epsilon(2e-3));
    CHECK(f.transform("left").position.x < -1.0);
    CHECK(f.transform("right").position.x > 1.0);
}

TEST_CASE("a pile-up keeps its momentum and angular momentum") {
    Fixture f;
    f.load(pile_up());
    const BodyTotals before = f.physics().totals(ecs::null_entity);
    REQUIRE(before.bodies == 27);
    f.step(180);
    const BodyTotals after = f.physics().totals(ecs::null_entity);
    const f64 scale = 27.0 * 1000.0; // a crate's mass times 1 m/s
    MESSAGE(std::format("momentum {} -> {}, angular momentum {} -> {}, energy {} -> {}",
                        glm::length(before.momentum), glm::length(after.momentum),
                        glm::length(before.angular_momentum), glm::length(after.angular_momentum),
                        before.kinetic_energy, after.kinetic_energy));
    CHECK(glm::length(after.momentum - before.momentum) < 1e-4 * scale);
    CHECK(glm::length(after.angular_momentum - before.angular_momentum) < 1e-3 * scale);
    // Crates that collide lose energy (restitution 0, friction): they must have met.
    CHECK(after.kinetic_energy < 0.8 * before.kinetic_energy);
}

TEST_CASE("the tennis-racket flip: spin about the middle axis is unstable") {
    // Count how often the slab's spin about its own y axis changes sign in 30 s.
    const auto flips = [](std::string_view def) {
        Fixture f;
        f.load(entity("slab", def, dvec3(0.0), dvec3(0.0), dvec3(0.02, 2.0, 0.0)));
        const auto own_spin = [&] {
            return glm::conjugate(f.transform("slab").rotation) * f.rigid("slab").angular_velocity;
        };
        const auto angular_momentum = [&] {
            const auto mass = f.physics().mass_of(f.named("slab"));
            REQUIRE(mass);
            return mass->inertia * f.rigid("slab").angular_velocity;
        };
        const dvec3 start = angular_momentum();
        f64 worst = 0.0;
        u32 changes = 0;
        bool positive = own_spin().y > 0.0;
        for (int i = 0; i < 1800; ++i) {
            f.step();
            const bool now = own_spin().y > 0.0;
            changes += now != positive ? 1 : 0;
            positive = now;
            worst = std::max(worst, glm::length(angular_momentum() - start) / glm::length(start));
        }
        return std::pair(changes, worst);
    };
    const auto [gyroscopic, drift] = flips("test.slab");
    const auto [plain, ignored] = flips("test.plain_slab");
    MESSAGE(std::format("sign changes: {} with gyroscopic forces, {} without; angular "
                        "momentum within {:.2e}",
                        gyroscopic, plain, drift));
    CHECK(gyroscopic >= 2); // flips, and flips back
    CHECK(plain == 0);      // spins on about a fixed axis: not how a free body moves
    CHECK(drift < 0.02);
}

TEST_CASE("the same run gives the same bits: again, with jobs, and in long ticks") {
    const auto run = [](JobSystem* jobs, u32 ticks_per_step) {
        Fixture f;
        f.jobs = jobs;
        f.load(pile_up());
        f.step(180 / ticks_per_step, tick * ticks_per_step);
        CHECK(f.physics().stats().steps == ticks_per_step);
        return state_of(f.world);
    };
    const State once = run(nullptr, 1);
    CHECK(run(nullptr, 1) == once);
    JobSystem jobs({.worker_threads = 3});
    CHECK(run(&jobs, 1) == once);
    CHECK(run(&jobs, 1) == once);
    CHECK(run(nullptr, 6) == once); // six normal steps a tick
    CHECK(run(&jobs, 30) == once);
}

TEST_CASE("changes from outside reach the bodies: moves, pushes, removal") {
    Fixture f;
    f.load(entity("a", "test.crate", dvec3(0.0), dvec3(1, 0, 0)) + "," +
           entity("b", "test.crate", dvec3(100, 0, 0)));
    f.step(10);
    // A teleport: it goes on from where it was put, as it was moving.
    f.transform("a").position = dvec3(0, 50, 0);
    f.step(60);
    CHECK(f.transform("a").position.x == doctest::Approx(1.0).epsilon(1e-6));
    CHECK(f.transform("a").position.y == doctest::Approx(50.0));
    // A push.
    f.rigid("a").velocity = dvec3(0, 0, -2);
    f.step(30);
    CHECK(f.transform("a").position.z == doctest::Approx(-1.0).epsilon(1e-6));
    CHECK(f.transform("a").position.x == doctest::Approx(1.0).epsilon(1e-6));
    // Gone: its body with it.
    f.world.registry().remove<RigidBody>(f.named("a"));
    f.step();
    CHECK(f.physics().stats().bodies == 1);
    f.world.destroy(f.named("b"));
    f.step();
    CHECK(f.physics().stats().bodies == 0);
    CHECK(f.physics().stats().spaces == 0);
}

TEST_CASE("static bodies stay; kinematic ones move as told and push the rest") {
    Fixture f;
    f.load(entity("wall", "test.wall", dvec3(3, 0, 0)) + "," +
           entity("ball", "test.ball", dvec3(0, 0, 0), dvec3(2, 0, 0)) + "," +
           entity("pusher", "test.pusher", dvec3(0, 10, 0), dvec3(1, 0, 0)) + "," +
           entity("crate", "test.crate", dvec3(2, 10, 0)));
    f.step(120);
    CHECK(f.transform("wall").position == dvec3(3, 0, 0));
    CHECK(f.rigid("ball").velocity.x == doctest::Approx(-2.0).epsilon(1e-2)); // bounced back
    // The pusher keeps its speed whatever it meets, and the crate is shoved along.
    CHECK(f.rigid("pusher").velocity.x == 1.0);
    CHECK(f.transform("pusher").position.x == doctest::Approx(2.0).epsilon(1e-5));
    CHECK(f.transform("crate").position.x > 2.5);
    CHECK_FALSE(f.physics().mass_of(f.named("wall"))->mass > 0.0);
}

TEST_CASE("mass: from the shapes' densities, or as given; the centre of mass where it is") {
    Fixture f;
    f.load(entity("crate", "test.crate", dvec3(0.0)) + "," +
           entity("heavy", "test.heavy", dvec3(5, 0, 0)) + "," +
           entity("hammer", "test.hammer", dvec3(10, 0, 0)));
    f.step();
    const auto crate = f.physics().mass_of(f.named("crate"));
    REQUIRE(crate);
    CHECK(crate->mass == doctest::Approx(1000.0).epsilon(1e-6)); // 1 m^3 of 1000 kg/m^3
    // A cube's inertia about its centre: m s^2 / 6.
    CHECK(crate->inertia[0][0] == doctest::Approx(1000.0 / 6.0).epsilon(1e-5));
    CHECK(f.physics().mass_of(f.named("heavy"))->mass == doctest::Approx(500.0));
    const auto hammer = f.physics().mass_of(f.named("hammer"));
    REQUIRE(hammer);
    const f64 handle = 0.2 * 2.0 * 0.2 * 100.0; // kg
    const f64 head = 1.0 * 0.5 * 0.5 * 8000.0;
    CHECK(hammer->mass == doctest::Approx(handle + head).epsilon(1e-5));
    CHECK(hammer->center_of_mass.x == doctest::Approx(10.0).epsilon(1e-6));
    CHECK(hammer->center_of_mass.y == doctest::Approx(head * 1.25 / (handle + head)).epsilon(1e-5));
}

TEST_CASE("bodies in a reference frame move in its space") {
    Fixture f;
    f.load(R"({"name": "lab", "components": {"plato.Transform": {"position": [1e12, 0, 0]},
                "plato.ReferenceFrame": {"velocity": [30000, 0, 0]}},
               "children": [)" +
           entity("crate", "test.crate", dvec3(0.0), dvec3(1, 0, 0)) + "]}," +
           entity("outside", "test.crate", dvec3(0.0)));
    f.step(60);
    CHECK(f.transform("crate").position.x == doctest::Approx(1.0).epsilon(1e-6));
    CHECK(f.physics().stats().spaces == 2);
    CHECK(f.physics().totals(f.named("lab")).bodies == 1);
    CHECK(f.physics().totals(ecs::null_entity).bodies == 1);
    // Moved to another frame: made again in the space there.
    REQUIRE(ecs::set_parent(f.world, f.named("crate"), ecs::null_entity));
    f.step();
    CHECK(f.physics().totals(ecs::null_entity).bodies == 2);
    CHECK(f.physics().stats().spaces == 1);
}

TEST_CASE("what cannot be simulated is named, and left alone") {
    Fixture f;
    f.load(R"({"name": "group", "components": {"plato.Transform": {}}, "children": [)" +
           entity("inside", "test.crate", dvec3(0.0), dvec3(1, 0, 0)) + "]}," +
           entity("orbiting", "test.crate", dvec3(0.0), dvec3(1, 0, 0), dvec3(0.0),
                  R"(, "plato.GravityAffected": {})") +
           "," + entity("broken", "test.broken", dvec3(0.0)) + "," +
           entity("unknown", "test.nothing", dvec3(0.0)));
    f.step(10);
    CHECK(f.physics().refusal(f.named("inside")).contains("not a reference frame"));
    CHECK(f.physics().refusal(f.named("orbiting")).contains("one mover at a time"));
    CHECK(f.physics().refusal(f.named("broken")).contains("collider 'test.colliders.nothing'"));
    CHECK(f.physics().refusal(f.named("unknown")).contains("definition 'test.nothing'"));
    CHECK(f.transform("inside").position == dvec3(0.0)); // not moved
    CHECK(f.physics().stats().bodies == 0);
    // Put right: simulated.
    REQUIRE(ecs::set_parent(f.world, f.named("inside"), ecs::null_entity));
    f.step(60);
    CHECK(f.physics().refusal(f.named("inside")).empty());
    CHECK(f.transform("inside").position.x == doctest::Approx(1.0).epsilon(1e-5));
}

TEST_CASE("a scale or a reloaded definition makes the body again, where it is") {
    Fixture f(true);
    f.load(entity("crate", "test.crate", dvec3(0.0), dvec3(1, 0, 0)));
    f.step(60);
    CHECK(f.physics().mass_of(f.named("crate"))->mass == doctest::Approx(1000.0).epsilon(1e-6));
    f.transform("crate").scale = dvec3(2.0);
    f.step();
    CHECK(f.physics().mass_of(f.named("crate"))->mass == doctest::Approx(8000.0).epsilon(1e-6));
    CHECK(f.rigid("crate").velocity.x == doctest::Approx(1.0));

    f.dir.rewrite("crate.body.json",
                  body("test.crate", R"("collider": "test.colliders.crate", "density": 10)"));
    usize queued = 0;
    for (int check = 0; check < 3 && queued == 0; ++check) {
        queued += f.assets->check_files();
    }
    REQUIRE(queued == 1);
    f.assets->wait_idle();
    f.assets->update();
    const f64 x = f.transform("crate").position.x;
    f.step();
    CHECK(f.physics().mass_of(f.named("crate"))->mass == doctest::Approx(80.0).epsilon(1e-6));
    CHECK(f.transform("crate").position.x == doctest::Approx(x + tick).epsilon(1e-6));
}

TEST_CASE("awake bodies hold time warp back; sleeping ones do not") {
    Fixture f;
    CHECK(f.physics().warp_limit(tick).what.empty());
    f.load(pile_up());
    f.step();
    const sim::WarpLimit limit = physics_warp_limit(f.world, tick);
    CHECK(limit.what == "rigid bodies");
    CHECK(limit.longest_tick == doctest::Approx(std::floor(20'000.0 / 27.0) * tick));
    // Brought to rest, they fall asleep.
    for (auto [e, body] : f.world.registry().view<RigidBody>().each()) {
        body.velocity = dvec3(0.0);
        body.angular_velocity = dvec3(0.0);
    }
    f.world.registry().clear<RigidBody>();
    f.step();
    CHECK(physics_warp_limit(f.world, tick).what.empty());
}
