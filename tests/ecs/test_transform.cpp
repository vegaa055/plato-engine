// Transform math, world transforms through hierarchies, interpolation and the schedule.
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>

#include <doctest/doctest.h>

#include <cstring>
#include <vector>

using namespace plato;
using namespace plato::ecs;

namespace {

constexpr f64 quarter_turn = std::numbers::pi / 2.0;

bool near(const dvec3& a, const dvec3& b, f64 tolerance = 1e-12) {
    return glm::length(a - b) <= tolerance * std::max(1.0, glm::length(b));
}

bool same_rotation(const dquat& a, const dquat& b, f64 tolerance = 1e-12) {
    return std::abs(std::abs(glm::dot(a, b)) - 1.0) <= tolerance; // q and -q are the same
}

Transform yaw(f64 radians, dvec3 position = dvec3(0.0), dvec3 scale = dvec3(1.0)) {
    return {.position = position,
            .rotation = glm::angleAxis(radians, dvec3(0.0, 1.0, 0.0)),
            .scale = scale};
}

} // namespace

TEST_CASE("compose scales, then rotates, then translates") {
    const Transform parent = yaw(quarter_turn, dvec3(10.0, 0.0, 0.0), dvec3(2.0));
    const Transform child{.position = dvec3(1.0, 0.0, 0.0)};
    const Transform world = compose(parent, child);
    // (1,0,0) scaled to (2,0,0), a quarter turn about +y takes +x to -z.
    CHECK(near(world.position, dvec3(10.0, 0.0, -2.0)));
    CHECK(near(world.scale, dvec3(2.0)));
    CHECK(same_rotation(world.rotation, parent.rotation));
    CHECK(near(transform_point(parent, dvec3(1.0, 0.0, 0.0)), world.position));
}

TEST_CASE("relative_to undoes compose") {
    const Transform parent = yaw(0.7, dvec3(3.0, -2.0, 5.0), dvec3(1.5));
    const Transform local = yaw(-1.1, dvec3(0.25, 4.0, -1.0), dvec3(0.5, 2.0, 1.0));
    const Transform back = relative_to(parent, compose(parent, local));
    CHECK(near(back.position, local.position));
    CHECK(same_rotation(back.rotation, local.rotation));
    CHECK(near(back.scale, local.scale));
}

TEST_CASE("interpolation is linear in position and takes the short arc in rotation") {
    const Transform from = yaw(0.0, dvec3(0.0), dvec3(1.0));
    const Transform to = yaw(quarter_turn, dvec3(10.0, 0.0, 0.0), dvec3(3.0));
    CHECK(interpolate(from, to, 0.0) == from);
    const Transform half = interpolate(from, to, 0.5);
    CHECK(near(half.position, dvec3(5.0, 0.0, 0.0)));
    CHECK(near(half.scale, dvec3(2.0)));
    CHECK(same_rotation(half.rotation, yaw(quarter_turn / 2.0).rotation));
    // The same rotation written as -q still interpolates the short way.
    Transform negated = to;
    negated.rotation = -to.rotation;
    CHECK(same_rotation(interpolate(from, negated, 0.5).rotation, half.rotation));
}

TEST_CASE("adding a Transform adds its world transforms; removing it removes them") {
    World world;
    const Entity parent = world.create();
    world.registry().emplace<Transform>(parent, Transform{.position = dvec3(100.0, 0.0, 0.0)});
    const Entity child = world.create();
    REQUIRE(set_parent(world, child, parent));
    // Added after the parent is set: placed in the world at once.
    world.registry().emplace<Transform>(child, Transform{.position = dvec3(0.0, 1.0, 0.0)});
    CHECK(near(world.registry().get<WorldTransform>(child).value.position, dvec3(100.0, 1.0, 0.0)));
    CHECK(world.registry().get<PreviousWorldTransform>(child).value ==
          world.registry().get<WorldTransform>(child).value);

    world.registry().remove<Transform>(child);
    CHECK_FALSE(world.registry().any_of<WorldTransform, PreviousWorldTransform>(child));
}

TEST_CASE("world transforms follow their parents, whatever order entities were made in") {
    World world;
    // Created leaf first, so storage order is the reverse of hierarchy order.
    const Entity leaf = world.create();
    const Entity middle = world.create();
    const Entity root = world.create();
    Registry& registry = world.registry();
    registry.emplace<Transform>(leaf, Transform{.position = dvec3(0.0, 0.0, 1.0)});
    registry.emplace<Transform>(middle, Transform{.position = dvec3(1.0, 0.0, 0.0)});
    registry.emplace<Transform>(root, yaw(quarter_turn, dvec3(0.0, 5.0, 0.0)));
    REQUIRE(set_parent(world, middle, root));
    REQUIRE(set_parent(world, leaf, middle));
    const Entity loner = world.create();
    registry.emplace<Transform>(loner, Transform{.position = dvec3(7.0)});

    // Move and turn the root; the hierarchy follows after the update.
    registry.get<Transform>(root).position = dvec3(0.0, 10.0, 0.0);
    registry.get<Transform>(loner).position = dvec3(8.0);
    update_world_transforms(world);

    // Root turned a quarter about +y: local +x -> world -z, local +z -> world +x.
    CHECK(near(registry.get<WorldTransform>(root).value.position, dvec3(0.0, 10.0, 0.0)));
    CHECK(near(registry.get<WorldTransform>(middle).value.position, dvec3(0.0, 10.0, -1.0)));
    CHECK(near(registry.get<WorldTransform>(leaf).value.position, dvec3(1.0, 10.0, -1.0)));
    CHECK(near(registry.get<WorldTransform>(loner).value.position, dvec3(8.0)));
    for (const Entity entity : {root, middle, leaf, loner}) {
        CHECK(registry.get<WorldTransform>(entity).value ==
              compute_world_transform(registry, entity));
    }
}

TEST_CASE("a hierarchy far from the origin keeps sub-millimetre precision") {
    World world;
    Registry& registry = world.registry();
    const Entity star = world.create();
    registry.emplace<Transform>(star, Transform{.position = dvec3(1.5e11, 0.0, 0.0)}); // 1 AU
    const Entity planet = world.create();
    registry.emplace<Transform>(planet, Transform{.position = dvec3(0.0, 0.0, 3.8e8)});
    REQUIRE(set_parent(world, planet, star));
    const Entity hatch = world.create();
    registry.emplace<Transform>(hatch, Transform{.position = dvec3(0.0, 0.001, 0.0)}); // 1 mm
    REQUIRE(set_parent(world, hatch, planet));
    update_world_transforms(world);
    const dvec3 offset = registry.get<WorldTransform>(hatch).value.position -
                         registry.get<WorldTransform>(planet).value.position;
    CHECK(offset.y == doctest::Approx(0.001).epsilon(1e-4));
}

TEST_CASE("a frame origin starts a frame: what is under it is placed relative to it") {
    World world;
    Registry& registry = world.registry();
    // A frame a light-year out, turned a quarter about +y, holding a craft with a part.
    const Entity frame = world.create();
    registry.emplace<Transform>(frame, yaw(quarter_turn, dvec3(9.4607304725808e15, 0.0, 0.0),
                                           dvec3(2000.0))); // its scale is its own
    registry.emplace<FrameOrigin>(frame);
    const Entity craft = world.create();
    registry.emplace<Transform>(craft, Transform{.position = dvec3(1.0, 0.0, 0.0)});
    REQUIRE(set_parent(world, craft, frame));
    const Entity part = world.create();
    registry.emplace<Transform>(part, Transform{.position = dvec3(0.0, 0.001, 0.0)}); // 1 mm
    REQUIRE(set_parent(world, part, craft));
    update_world_transforms(world);

    // The frame itself is placed in the world's frame; its contents in it, exactly.
    CHECK(registry.get<WorldTransform>(frame).value.position.x == 9.4607304725808e15);
    CHECK(registry.get<WorldTransform>(craft).value.position == dvec3(1.0, 0.0, 0.0));
    CHECK(registry.get<WorldTransform>(part).value.position == dvec3(1.0, 0.001, 0.0));
    CHECK(registry.get<WorldTransform>(part).value.scale == dvec3(1.0));
    CHECK(frame_of(registry, part) == frame);
    CHECK(frame_of(registry, craft) == frame);
    CHECK(frame_of(registry, frame) == null_entity);
    for (const Entity entity : {frame, craft, part}) {
        CHECK(registry.get<WorldTransform>(entity).value ==
              compute_world_transform(registry, entity));
    }

    // Settling and Keep::World work within the frame.
    teleport(world, craft, Transform{.position = dvec3(5.0, 0.0, 0.0)});
    CHECK(registry.get<WorldTransform>(part).value.position == dvec3(5.0, 0.001, 0.0));
    CHECK(registry.get<PreviousWorldTransform>(part).value.position == dvec3(5.0, 0.001, 0.0));
    const Entity cargo = world.create();
    REQUIRE(set_parent(world, cargo, frame));
    registry.emplace<Transform>(cargo, Transform{.position = dvec3(0.0, 0.0, 2.0)});
    REQUIRE(set_parent(world, cargo, craft, Keep::World));
    update_world_transforms(world);
    CHECK(near(registry.get<WorldTransform>(cargo).value.position, dvec3(0.0, 0.0, 2.0)));

    // Without the marker, the same hierarchy is placed in the world, as before.
    registry.remove<FrameOrigin>(frame);
    update_world_transforms(world);
    CHECK(registry.get<WorldTransform>(craft).value.position.x ==
          doctest::Approx(9.4607304725808e15));
    CHECK(frame_of(registry, part) == null_entity);
}

TEST_CASE("Keep::World re-parents without moving the entity") {
    World world;
    Registry& registry = world.registry();
    const Entity ship = world.create();
    registry.emplace<Transform>(ship, yaw(0.9, dvec3(50.0, 0.0, -20.0), dvec3(2.0)));
    const Entity cargo = world.create();
    const Transform placed = yaw(-0.3, dvec3(10.0, 2.0, 3.0));
    registry.emplace<Transform>(cargo, placed);

    REQUIRE(set_parent(world, cargo, ship, Keep::World));
    update_world_transforms(world);
    const Transform& in_ship = registry.get<WorldTransform>(cargo).value;
    CHECK(near(in_ship.position, placed.position, 1e-12));
    CHECK(same_rotation(in_ship.rotation, placed.rotation));
    CHECK(near(in_ship.scale, placed.scale));

    detach(world, cargo, Keep::World);
    update_world_transforms(world);
    CHECK(near(registry.get<Transform>(cargo).position, placed.position, 1e-12));
}

TEST_CASE("previous transforms let rendering interpolate between ticks") {
    World world;
    Registry& registry = world.registry();
    const Entity box = world.create();
    registry.emplace<Transform>(box);

    store_previous_transforms(world);
    registry.get<Transform>(box).position = dvec3(2.0, 0.0, 0.0);
    update_world_transforms(world);
    CHECK(near(interpolated_world_transform(registry, box, 0.25).position, dvec3(0.5, 0.0, 0.0)));
    CHECK(near(interpolated_world_transform(registry, box, 1.0).position, dvec3(2.0, 0.0, 0.0)));

    teleport(world, box, Transform{.position = dvec3(-100.0, 0.0, 0.0)});
    CHECK(near(interpolated_world_transform(registry, box, 0.5).position, dvec3(-100.0, 0.0, 0.0)));
}

TEST_CASE("the same edits give bit-identical world transforms") {
    const auto build = [] {
        World world;
        Registry& registry = world.registry();
        std::vector<Entity> entities;
        u64 seed = 12345;
        const auto next = [&seed] {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            return static_cast<f64>(seed >> 11U) * 0x1.0p-53;
        };
        for (int i = 0; i < 200; ++i) {
            const Entity entity = world.create();
            registry.emplace<Transform>(
                entity, yaw(next() * 6.0, dvec3(next(), next(), next()) * 100.0, dvec3(1.01)));
            if (!entities.empty()) {
                const auto parent = static_cast<usize>(next() * static_cast<f64>(entities.size()));
                REQUIRE(set_parent(world, entity, entities[parent]));
            }
            entities.push_back(entity);
        }
        update_world_transforms(world);
        std::vector<Transform> result;
        for (const Entity entity : entities) {
            result.push_back(registry.get<WorldTransform>(entity).value);
        }
        return result;
    };
    const std::vector<Transform> a = build();
    const std::vector<Transform> b = build();
    REQUIRE(a.size() == b.size());
    CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(Transform)) == 0);
}

// --- Schedule ------------------------------------------------------------------------

namespace {

struct Trace {
    std::vector<std::string> calls;
    f64 last_dt = 0.0;
};

void record_a(World& world, const SystemContext& context) {
    world.resources().get<Trace>().calls.emplace_back("a");
    world.resources().get<Trace>().last_dt = context.dt;
}
void record_b(World& world, const SystemContext&) {
    world.resources().get<Trace>().calls.emplace_back("b");
}
void record_c(World& world, const SystemContext&) {
    world.resources().get<Trace>().calls.emplace_back("c");
}

} // namespace

TEST_CASE("a schedule runs each phase's systems in the order they were added") {
    World world;
    Trace& trace = world.resources().emplace<Trace>();
    Schedule schedule;
    CHECK(schedule.add(Phase::Sim, "b", record_b));
    CHECK(schedule.add(Phase::Sim, "a", record_a));
    CHECK(schedule.add(Phase::Render, "c", record_c));
    CHECK_FALSE(schedule.add(Phase::Input, "a", record_c)); // name taken
    CHECK_FALSE(schedule.add(Phase::Input, "null", nullptr));
    CHECK(schedule.size() == 3);

    schedule.run(Phase::Sim, world, {.dt = 1.0 / 60.0});
    CHECK(trace.calls == std::vector<std::string>{"b", "a"});
    CHECK(trace.last_dt == doctest::Approx(1.0 / 60.0));
    schedule.run(Phase::Input, world, {}); // empty phase
    schedule.run(Phase::Render, world, {});
    CHECK(trace.calls == std::vector<std::string>{"b", "a", "c"});

    REQUIRE(schedule.find("a") != nullptr);
    CHECK(schedule.find("a")->runs == 1);
    CHECK(schedule.find("a")->phase == Phase::Sim);
    CHECK(schedule.find("a")->last_ms >= 0.0);

    trace.calls.clear();
    CHECK(schedule.set_enabled("b", false));
    schedule.run(Phase::Sim, world, {});
    CHECK(trace.calls == std::vector<std::string>{"a"});
    CHECK(schedule.set_enabled("b", true));
    CHECK(schedule.remove("a"));
    CHECK_FALSE(schedule.remove("a"));
    CHECK_FALSE(schedule.set_enabled("a", true));
    trace.calls.clear();
    schedule.run(Phase::Sim, world, {});
    CHECK(trace.calls == std::vector<std::string>{"b"});
    CHECK(schedule.systems(Phase::Sim).size() == 1);
    CHECK(to_string(Phase::PostSim) == "PostSim");
}

namespace {

struct Velocity {
    dvec3 linear{0.0};
};

void integrate(World& world, const SystemContext& context) {
    for (auto [entity, transform, velocity] : world.registry().view<Transform, Velocity>().each()) {
        transform.position += velocity.linear * context.dt;
    }
}

} // namespace

TEST_CASE("the transform systems bracket a tick") {
    World world;
    Registry& registry = world.registry();
    const Entity ship = world.create();
    registry.emplace<Transform>(ship);
    registry.emplace<Velocity>(ship, Velocity{.linear = dvec3(6.0, 0.0, 0.0)});
    const Entity turret = world.create();
    registry.emplace<Transform>(turret, Transform{.position = dvec3(0.0, 1.0, 0.0)});
    REQUIRE(set_parent(world, turret, ship));

    Schedule schedule;
    add_transform_systems(schedule);
    schedule.add(Phase::Sim, "Integrate", integrate);
    CHECK(schedule.systems(Phase::Sim)[0].name == "Store previous transforms");

    for (u64 tick = 0; tick < 2; ++tick) {
        const SystemContext context{.dt = 0.5, .time = static_cast<f64>(tick) * 0.5, .tick = tick};
        schedule.run(Phase::Sim, world, context);
        schedule.run(Phase::PostSim, world, context);
    }
    // Two ticks of 3 m: the turret rides along, and halfway between the ticks the
    // interpolated position is between them.
    CHECK(near(registry.get<WorldTransform>(turret).value.position, dvec3(6.0, 1.0, 0.0)));
    CHECK(near(registry.get<PreviousWorldTransform>(turret).value.position, dvec3(3.0, 1.0, 0.0)));
    CHECK(near(interpolated_world_transform(registry, turret, 0.5).position, dvec3(4.5, 1.0, 0.0)));
}
