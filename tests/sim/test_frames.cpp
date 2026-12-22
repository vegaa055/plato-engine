// Reference frames as entities: plato.ReferenceFrame, the frame tree built from a
// world, moving frames, and world files that hold them.
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/types.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>

#include <doctest/doctest.h>

#include <numbers>

using namespace plato;
using namespace plato::sim;

namespace {

bool near(const dvec3& a, const dvec3& b, f64 tolerance = 1e-9) {
    return glm::length(a - b) <= tolerance * std::max(1.0, glm::length(b));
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
    }

    void load(std::string_view text) {
        auto def = reflect::from_json<ecs::WorldDef>(types, text);
        REQUIRE(def);
        auto spawned =
            ecs::spawn_world(world, *def, {.components = &components, .assets = nullptr});
        REQUIRE(spawned);
        ecs::update_world_transforms(world);
    }

    [[nodiscard]] ecs::Entity named(std::string_view name) const {
        for (auto [entity, n] : world.registry().view<ecs::Name>().each()) {
            if (n.value == name) {
                return entity;
            }
        }
        FAIL("no entity named " << name);
        return ecs::null_entity;
    }
};

constexpr std::string_view system_text = R"({
  "$type": "plato.World@1",
  "entities": [
    { "name": "rock", "components": { "plato.Transform": { "position": [1, 2, 3] } } },
    { "name": "moon",
      "components": { "plato.Transform": { "position": [20000, 0, 0] },
                      "plato.ReferenceFrame": { "velocity": [0, 0, 10], "extent": 6000 } },
      "children": [
        { "name": "surface",
          "components": { "plato.Transform": { "rotation": [0.707107, 0, 0.707107, 0], "scale": [2000, 2000, 2000] },
                          "plato.ReferenceFrame": { "angular_velocity": [0, 0.01, 0], "extent": 2500 } },
          "children": [
            { "name": "outpost", "components": { "plato.Transform": { "position": [1000, 0, 0] } } }
          ] }
      ] },
    { "name": "far station",
      "components": { "plato.Transform": { "position": [9460730472580800, 0, 0] },
                      "plato.ReferenceFrame": { "extent": 2000 } },
      "children": [
        { "name": "pod", "components": { "plato.Transform": { "position": [0, 0.001, 0] } } }
      ] }
  ]
})";

} // namespace

TEST_CASE("reference frames are data: read from JSON and checked") {
    Fixture fixture;
    const auto frame = reflect::from_json<ReferenceFrame>(
        fixture.types,
        R"({"$type": "plato.ReferenceFrame@1", "angular_velocity": [0, 0.5, 0], "extent": 10})");
    REQUIRE(frame);
    CHECK(frame->angular_velocity == dvec3(0.0, 0.5, 0.0));
    CHECK(frame->velocity == dvec3(0.0));
    CHECK(frame->extent == 10.0);
    CHECK(!reflect::from_json<ReferenceFrame>(
        fixture.types, R"({"$type": "plato.ReferenceFrame@1", "extent": -1})"));
}

TEST_CASE("frame entities are frame origins, and the tree follows the hierarchy") {
    Fixture fixture;
    fixture.load(system_text);
    const ecs::Registry& registry = fixture.world.registry();
    const ecs::Entity moon = fixture.named("moon");
    const ecs::Entity surface = fixture.named("surface");
    const ecs::Entity outpost = fixture.named("outpost");
    const ecs::Entity station = fixture.named("far station");
    const ecs::Entity pod = fixture.named("pod");
    CHECK(registry.all_of<ecs::FrameOrigin>(moon));
    CHECK(registry.all_of<ecs::FrameOrigin>(surface));
    CHECK(!registry.all_of<ecs::FrameOrigin>(outpost));
    // In their frames: the outpost 1000 m from the surface's origin, not 2000 x that.
    CHECK(registry.get<ecs::WorldTransform>(outpost).value.position == dvec3(1000.0, 0.0, 0.0));
    CHECK(registry.get<ecs::WorldTransform>(pod).value.position == dvec3(0.0, 0.001, 0.0));

    const Frames frames = Frames::build(registry);
    const FrameTree& tree = frames.tree();
    REQUIRE(tree.size() == 4);
    CHECK(frames.entities().size() == 3);
    CHECK(tree.parent(frames.id(surface)) == frames.id(moon));
    CHECK(tree.parent(frames.id(moon)) == root_frame);
    CHECK(frames.entity(frames.id(station)) == station);
    CHECK(frames.entity(root_frame) == ecs::null_entity);
    CHECK(frames.id(ecs::null_entity) == root_frame);
    CHECK(frames.id(outpost) == root_frame); // not a frame
    CHECK(frames.name(surface) == "surface");
    CHECK(frames.name(ecs::null_entity) == "world");
    CHECK(tree.kind(frames.id(surface)) == FrameKind::Rotating);
    CHECK(tree.kind(frames.id(moon)) == FrameKind::Inertial);
    CHECK(tree.extent(frames.id(moon)) == 6000.0);

    // The outpost in the world: the surface is turned a quarter about +y (its +x is
    // the world's -z), its scale is its mesh's, not the frame's.
    // (0.707107 is a quarter turn to 6 digits: the comparisons allow for that.)
    CHECK(near(frames.point(dvec3(1000.0, 0.0, 0.0), surface, ecs::null_entity),
               dvec3(20'000.0, 0.0, -1000.0), 1e-6));
    // ...and its velocity there: the moon's drift plus the surface's turn.
    const StateVector seen =
        frames.state({.position = dvec3(1000.0, 0.0, 0.0)}, surface, ecs::null_entity);
    CHECK(near(seen.velocity,
               dvec3(0.0, 0.0, 10.0) + glm::cross(dvec3(0.0, 0.01, 0.0), dvec3(0.0, 0.0, -1000.0)),
               1e-6));
    // The pod, a light-year out, from the station's own frame and from a frame beside
    // it: exact to the millimetre.
    const ecs::Transform pose = frames.pose(station, station);
    CHECK(pose.position == dvec3(0.0));
    CHECK(frames.transform(ecs::Transform{.position = dvec3(0.0, 0.001, 0.0)}, station, station)
              .position == dvec3(0.0, 0.001, 0.0));
    // Locate: the camera near the moon's surface goes into the turning frame.
    const Frames::Located at = frames.locate(dvec3(19'000.0, 0.0, 0.0), ecs::null_entity);
    CHECK(at.frame == surface);
    CHECK(glm::length(at.position) == doctest::Approx(1000.0));
}

TEST_CASE("frames move and turn with their motion; their contents go with them") {
    Fixture fixture;
    fixture.load(system_text);
    ecs::Schedule schedule;
    ecs::add_transform_systems(schedule);
    add_frame_systems(schedule);
    const ecs::Entity moon = fixture.named("moon");
    const ecs::Entity surface = fixture.named("surface");
    const ecs::Entity outpost = fixture.named("outpost");
    ecs::Registry& registry = fixture.world.registry();
    const dquat start = registry.get<ecs::Transform>(surface).rotation;

    // 100 ticks of 0.1 s: 10 s.
    for (u64 tick = 0; tick < 100; ++tick) {
        const ecs::SystemContext context{
            .dt = 0.1, .time = 0.1 * static_cast<f64>(tick), .tick = tick};
        schedule.run(ecs::Phase::Sim, fixture.world, context);
        schedule.run(ecs::Phase::PostSim, fixture.world, context);
    }
    CHECK(near(registry.get<ecs::Transform>(moon).position, dvec3(20'000.0, 0.0, 100.0)));
    const dquat turned = registry.get<ecs::Transform>(surface).rotation;
    CHECK(std::abs(glm::dot(turned, glm::angleAxis(0.1, dvec3(0, 1, 0)) * start)) ==
          doctest::Approx(1.0));
    // The outpost has not moved in its frame...
    CHECK(registry.get<ecs::WorldTransform>(outpost).value.position == dvec3(1000.0, 0.0, 0.0));
    // ...but in the world it has gone round 0.1 rad with the surface, and drifted.
    const Frames& frames = fixture.world.resources().get<Frames>();
    const dvec3 there = frames.point(dvec3(1000.0, 0.0, 0.0), surface, ecs::null_entity);
    const dvec3 expected =
        dvec3(20'000.0, 0.0, 100.0) + glm::angleAxis(0.1, dvec3(0, 1, 0)) * dvec3(0, 0, -1000.0);
    CHECK(near(there, expected, 1e-6));
}

TEST_CASE("a frame that gravity moves has the velocity gravity gives it") {
    Fixture fixture;
    fixture.load(system_text);
    ecs::Registry& registry = fixture.world.registry();
    const ecs::Entity moon = fixture.named("moon");
    const StateVector still;
    const dvec3 before = Frames::build(registry).state(still, moon, ecs::null_entity).velocity;
    registry.emplace<GravityAffected>(moon, dvec3(0.0, 7.0, 0.0));
    const dvec3 after = Frames::build(registry).state(still, moon, ecs::null_entity).velocity;
    CHECK(near(after, before + dvec3(0.0, 7.0, 0.0)));
}

TEST_CASE("removing a frame puts its contents back in the frame above") {
    Fixture fixture;
    fixture.load(system_text);
    ecs::Registry& registry = fixture.world.registry();
    const ecs::Entity surface = fixture.named("surface");
    const ecs::Entity outpost = fixture.named("outpost");
    registry.remove<ReferenceFrame>(surface);
    CHECK(!registry.all_of<ecs::FrameOrigin>(surface));
    ecs::update_world_transforms(fixture.world);
    CHECK(ecs::frame_of(registry, outpost) == fixture.named("moon"));
    // Now the surface's scale reaches the outpost, as for any parent.
    CHECK(glm::length(registry.get<ecs::WorldTransform>(outpost).value.position) ==
          doctest::Approx(2'000'000.0));
    CHECK(Frames::build(registry).tree().size() == 3);
}

TEST_CASE("world files save and load frames") {
    Fixture fixture;
    fixture.load(system_text);
    auto saved = ecs::save_world(fixture.world, fixture.components);
    REQUIRE(saved);
    auto text = reflect::to_json(fixture.types, *saved);
    REQUIRE(text);
    CHECK(text->find("plato.ReferenceFrame") != std::string::npos);
    CHECK(text->find("FrameOrigin") == std::string::npos); // derived, never saved

    Fixture again;
    again.load(*text);
    const Frames frames = Frames::build(again.world.registry());
    CHECK(frames.tree().size() == 4);
    CHECK(frames.tree().extent(frames.id(again.named("surface"))) == 2500.0);
}
