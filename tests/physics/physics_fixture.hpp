// The physics tests' world: definitions on disk, the sim and physics systems, and helpers
// to load entities and step them.
#pragma once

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

inline constexpr f64 tick = 1.0 / 60.0;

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

inline std::string collider(std::string_view id, std::string_view shapes) {
    return std::format(R"({{"$type": "plato.ColliderDef@1", "$id": "{}", "shapes": [{}]}})", id,
                       shapes);
}

inline std::string body(std::string_view id, std::string_view fields) {
    return std::format(R"({{"$type": "plato.RigidBodyDef@1", "$id": "{}", {}}})", id, fields);
}

/// 24 small thrusters, 4 for each pair of axes: any force, or any torque, without the
/// other.
inline std::string rcs_thrusters() {
    std::string text;
    for (int a = 0; a < 3; ++a) {
        for (int b = 0; b < 3; ++b) {
            if (a == b) {
                continue;
            }
            for (const f64 side : {-1.0, 1.0}) {
                for (const f64 push : {-1.0, 1.0}) {
                    dvec3 position(0.0);
                    position[a] = side;
                    dvec3 direction(0.0);
                    direction[b] = push;
                    text += std::format(
                        R"({}{{"def": "test.thrusters.rcs", "position": [{}, {}, {}],
                            "direction": [{}, {}, {}]}})",
                        text.empty() ? "" : ",", position.x, position.y, position.z, direction.x,
                        direction.y, direction.z);
                }
            }
        }
    }
    return text;
}

/// The definitions the tests use.
inline void write_definitions(const TempDir& dir) {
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
    // Ground: a static sphere (scaled to the size wanted); a probe that nothing slows.
    dir.write("ground.body.json",
              body("test.ground", R"("collider": "test.colliders.ball", "motion": "static")"));
    dir.write("probe.body.json", body("test.probe", R"("collider": "test.colliders.ball",
        "can_sleep": false, "max_speed": 100000, "max_spin": 1000)"));
    // Voxel bodies (ADR 0029): their voxels are their solid, so they name no collider.
    dir.write("rock.body.json", body("test.rock", R"("motion": "static", "density": 2000)"));
    dir.write("boulder.body.json", body("test.boulder", R"("density": 2000, "can_sleep": false)"));
    // Craft: a 2 x 2 x 4 m hull, its mass the craft's.
    dir.write("hull.collider.json",
              collider("test.colliders.hull", R"({"kind": "box", "half_extents": [1, 1, 2]})"));
    dir.write("hull.body.json", body("test.hull", R"("collider": "test.colliders.hull",
        "max_speed": 100000, "max_spin": 100)"));
    const auto thruster = [&](std::string_view id, f64 thrust, f64 isp) {
        dir.write(std::format("{}.thruster.json", id),
                  std::format(R"({{"$type": "plato.ThrusterDef@1", "$id": "{}", "thrust": {},
                                 "isp": {}}})",
                              id, thrust, isp));
    };
    thruster("test.thrusters.main", 20000.0, 300.0);
    thruster("test.thrusters.small_main", 2000.0, 300.0);
    thruster("test.thrusters.rcs", 200.0, 220.0);
    dir.write("assist.json", R"({"$type": "plato.FlightAssistDef@1", "$id": "test.assist",
        "max_rate": [2, 2, 2], "max_speed": [20, 20, 20],
        "rotation": {"kp": 4}, "translation": {"kp": 2}})");
    const auto craft = [&](std::string_view id, std::string_view fields) {
        dir.write(std::format("{}.craft.json", id),
                  std::format(R"({{"$type": "plato.CraftDef@1", "$id": "{}", {}}})", id, fields));
    };
    craft("test.crafts.rocket", R"("dry_mass": 100, "fuel": 100, "thrusters": [
        {"def": "test.thrusters.main", "position": [0, 0, 2], "direction": [0, 0, -1]}])");
    craft("test.crafts.rcs", std::format(R"("dry_mass": 1000, "fuel": 100,
        "thrusters": [{}], "assist": "test.assist")",
                                         rcs_thrusters()));
    craft("test.crafts.wheeled", R"("dry_mass": 1000, "assist": "test.assist",
        "wheels": {"torque": [500, 500, 500], "momentum": 2000})");
    craft("test.crafts.lopsided", std::format(R"("dry_mass": 1000, "fuel": 100,
        "thrusters": [{}, {{"def": "test.thrusters.small_main", "position": [0.3, 0, 2],
                            "direction": [0, 0, -1]}}], "assist": "test.assist")",
                                              rcs_thrusters()));
    craft("test.crafts.broken", R"("dry_mass": 1000, "thrusters": [
        {"def": "test.thrusters.nothing"}])");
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
        sim::place_on_rails(world, start);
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

inline std::string entity(std::string_view name, std::string_view def, const dvec3& position,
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
inline std::string pile_up() {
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

inline State state_of(const ecs::World& world) {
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
