// Bodies across frames (ADR 0032): a body that leaves its frame, or comes within another's
// extent, goes on in that frame as it was moving.
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>

#include <cmath>
#include <format>
#include <string>

#include "physics_fixture.hpp"

using namespace physics_tests;

namespace {

std::string probe(std::string_view name, const dvec3& at, const dvec3& velocity,
                  std::string_view def = "test.probe", std::string_view extra = "") {
    return std::format(R"({{"name": "{}", "components": {{
        "plato.Key": {{"value": "{}"}},
        "plato.Transform": {{"position": [{}, {}, {}]}},
        "plato.RigidBody": {{"def": "{}", "velocity": [{}, {}, {}]}}{}}}}})",
                       name, name, at.x, at.y, at.z, def, velocity.x, velocity.y, velocity.z,
                       extra);
}

std::string frame(std::string_view name, const dvec3& at, f64 extent, std::string_view motion = "",
                  std::string_view children = "") {
    return std::format(R"({{"name": "{}", "components": {{
        "plato.Transform": {{"position": [{}, {}, {}]}},
        "plato.ReferenceFrame": {{"extent": {}{}}}}}, "children": [{}]}})",
                       name, at.x, at.y, at.z, extent, motion, children);
}

ecs::Entity parent(Fixture& f, std::string_view name) {
    return ecs::parent_of(f.world.registry(), f.named(name));
}

/// Where a body is in the world's frame, now.
dvec3 in_world(Fixture& f, std::string_view name) {
    const sim::Frames frames = sim::Frames::now(f.world.registry());
    return frames.point(f.transform(name).position, parent(f, name), ecs::null_entity);
}

} // namespace

TEST_CASE("a body that leaves its frame goes on in the world, as it was moving") {
    Fixture f;
    f.load(
        frame("lab", dvec3(1000, 0, 0), 50, "", probe("probe", dvec3(40, 0, 0), dvec3(10, 0, 0))));
    ecs::Registry& registry = f.world.registry();
    const ecs::Entity entity = f.named("probe");
    int crossed = -1;
    for (int i = 0; i < 120; ++i) {
        f.step();
        if (crossed < 0 && parent(f, "probe") == ecs::null_entity) {
            crossed = i;
            // Drawn going on from where it was: the last two ticks' world transforms, both
            // in the world now, one tick's travel apart.
            const dvec3 latest = registry.get<ecs::WorldTransform>(entity).value.position;
            const dvec3 previous = registry.get<ecs::PreviousWorldTransform>(entity).value.position;
            CHECK(glm::length(latest - previous) == doctest::Approx(10.0 * tick).epsilon(1e-6));
        }
    }
    MESSAGE("it left the lab at tick ", crossed, ", ", 40.0 + 10.0 * (crossed + 1) * tick,
            " m from its origin (it leaves beyond 1.1 x 50 m)");
    REQUIRE(crossed >= 0);
    CHECK(40.0 + 10.0 * (crossed + 1) * tick >= 55.0 - 1e-9);
    CHECK(f.physics().refusal(entity) == "");
    CHECK(f.physics().stats().bodies == 1);
    CHECK(glm::length(f.transform("probe").position - dvec3(1060, 0, 0)) < 1e-6);
    CHECK(glm::length(f.rigid("probe").velocity - dvec3(10, 0, 0)) < 1e-6);
}

TEST_CASE("a body that comes within a frame's extent joins it, moving as it was") {
    SUBCASE("a frame that moves") {
        Fixture f;
        f.load(frame("carrier", dvec3(0, 0, 0), 30, R"(, "velocity": [5, 0, 0])") + "," +
               probe("probe", dvec3(-100, 0, 0), dvec3(20, 0, 0)));
        f.step(360); // 15 m/s faster, it comes within 30 m after 4.7 s
        REQUIRE(parent(f, "probe") == f.named("carrier"));
        CHECK(glm::length(f.rigid("probe").velocity - dvec3(15, 0, 0)) < 1e-5);
        CHECK(glm::length(in_world(f, "probe") - dvec3(-100 + 20 * f.time, 0, 0)) < 1e-4);
    }
    SUBCASE("a frame that turns: it flies straight, felt as Coriolis and centrifugal there") {
        Fixture f;
        f.load(frame("spinner", dvec3(0, 0, 0), 30, R"(, "angular_velocity": [0, 0.1, 0])") + "," +
               probe("probe", dvec3(-50, 0, 0), dvec3(10, 0, 5)));
        int entered = -1;
        for (int i = 0; i < 360; ++i) {
            f.step();
            if (entered < 0 && parent(f, "probe") == f.named("spinner")) {
                entered = i;
                // In the turning frame its velocity is less the frame's turning at it.
                const dvec3 r = f.transform("spinner").rotation * f.transform("probe").position;
                const dvec3 expected = dvec3(10, 0, 5) - glm::cross(dvec3(0, 0.1, 0), r);
                CHECK(glm::length(f.rigid("probe").velocity) ==
                      doctest::Approx(glm::length(expected)).epsilon(1e-3));
                // Where it was: the crossing itself moves nothing.
                CHECK(glm::length(in_world(f, "probe") -
                                  (dvec3(-50, 0, 0) + dvec3(10, 0, 5) * f.time)) < 1e-6);
            }
        }
        REQUIRE(entered >= 0);
        const dvec3 straight = dvec3(-50, 0, 0) + dvec3(10, 0, 5) * f.time;
        const f64 off = glm::length(in_world(f, "probe") - straight);
        MESSAGE("after ", f.time - (entered + 1) * tick, " s in the turning frame it is ", off,
                " m off the straight line it flew");
        CHECK(off < 0.1); // the integrator's, in a turning frame: see test_gravity.cpp
    }
}

TEST_CASE("joined bodies cross together; a body held to its frame stays in it") {
    Fixture f;
    f.load(frame("lab", dvec3(1000, 0, 0), 50, "",
                 probe("left", dvec3(40, 0, 0), dvec3(10, 0, 0), "test.crate") + "," +
                     probe("right", dvec3(41.5, 0, 0), dvec3(10, 0, 0), "test.crate") + "," +
                     probe("kite", dvec3(40, 10, 0), dvec3(10, 0, 0), "test.crate")) +
           "," +
           R"({"name": "weld", "components": {"plato.Joint": {"a": "left", "b": "right"}}},
              {"name": "line", "components": {"plato.Joint": {"a": "kite", "kind": "distance",
                  "max_length": 500}}})");
    f.step(180);
    CHECK(parent(f, "left") == ecs::null_entity);
    CHECK(parent(f, "right") == ecs::null_entity);
    CHECK(parent(f, "kite") == f.named("lab")); // held to the lab, by its line
    CHECK(f.physics().refusal(f.named("kite")) == "");
    f.step();
    CHECK(f.physics().stats().joints == 2); // the weld, made again in the world's space
    CHECK(glm::length(f.transform("right").position - f.transform("left").position -
                      dvec3(1.5, 0, 0)) < 1e-3);
}

TEST_CASE("a craft keeps its fuel across frames") {
    Fixture f;
    f.load(frame("lab", dvec3(1000, 0, 0), 50, "",
                 probe("tug", dvec3(45, 0, 0), dvec3(10, 0, 0), "test.hull",
                       R"(, "plato.Craft": {"def": "test.crafts.rcs", "fuel": 60},
                          "plato.CraftControls": {})")));
    f.step(120);
    REQUIRE(parent(f, "tug") == ecs::null_entity);
    const auto status = f.physics().craft_of(f.named("tug"));
    REQUIRE(status);
    CHECK(status->fuel == doctest::Approx(60.0));
}

TEST_CASE("a body off its rails stays in its frame: its rails are that frame's") {
    Fixture f;
    f.load(frame("lab", dvec3(1000, 0, 0), 50, "",
                 probe("courier", dvec3(40, 0, 0), dvec3(10, 0, 0), "test.probe",
                       R"(, "plato.Coast": {"velocity": [10, 0, 0]},
                          "plato.RailSwitch": {"off_rails": true}, "plato.Focus": {})")));
    f.step(180); // off its rails all along: it is its own focus
    CHECK(f.world.registry().get<sim::RailSwitch>(f.named("courier")).off_rails);
    CHECK(f.physics().refusal(f.named("courier")) == "");
    CHECK(parent(f, "courier") == f.named("lab"));
    CHECK(f.transform("courier").position.x > 60.0);
}

TEST_CASE("a body does not go into a frame carried round by a turning one") {
    Fixture f;
    // The station turns; its dock is carried round it, 20 m out.
    f.load(frame("station", dvec3(0, 0, 0), 100, R"(, "angular_velocity": [0, 0.05, 0])",
                 frame("dock", dvec3(20, 0, 0), 15)) +
           "," + probe("probe", dvec3(-150, 0, 0), dvec3(15, 0, 0)));
    f.step(600);
    CHECK(parent(f, "probe") == f.named("station"));
    CHECK(f.physics().refusal(f.named("probe")) == "");
}
