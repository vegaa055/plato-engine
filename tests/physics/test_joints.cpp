// Joints and docking (ADR 0031): bodies held together, and parted.
#include <plato/ecs/key.hpp>

#include <cmath>
#include <format>
#include <string>

#include "physics_fixture.hpp"

using namespace physics_tests;

namespace {

/// A body with a key: `name` is both.
std::string keyed(std::string_view name, std::string_view def, const dvec3& at,
                  std::string_view extra = "") {
    return std::format(R"({{"name": "{}", "components": {{
        "plato.Key": {{"value": "{}"}},
        "plato.Transform": {{"position": [{}, {}, {}]}},
        "plato.RigidBody": {{"def": "{}"}}{}}}}})",
                       name, name, at.x, at.y, at.z, def, extra);
}

std::string joint(std::string_view name, std::string_view fields) {
    return std::format(R"({{"name": "{}", "components": {{"plato.Joint": {{{}}}}}}})", name,
                       fields);
}

/// Where `b` is in `a`'s axes: its position and its rotation.
std::pair<dvec3, dquat> pose_on(Fixture& f, std::string_view a, std::string_view b) {
    const ecs::Transform& one = f.transform(a);
    const ecs::Transform& two = f.transform(b);
    return {glm::conjugate(one.rotation) * (two.position - one.position),
            glm::conjugate(one.rotation) * two.rotation};
}

f64 turn_between(const dquat& a, const dquat& b) {
    return 2.0 * std::acos(std::min(1.0, std::abs(glm::dot(a, b))));
}

Joint& joint_of(Fixture& f, std::string_view name) {
    return f.world.registry().get<Joint>(f.named(name));
}

DockingPort& port_of(Fixture& f, std::string_view name) {
    return f.world.registry().get<DockingPort>(f.named(name));
}

/// The hinge angle of a body turned only about y from where it was made.
f64 angle_about_y(const dquat& q) {
    return 2.0 * std::atan2(q.y, q.w);
}

} // namespace

TEST_CASE("a fixed joint holds two bodies as they were, and they move as one") {
    Fixture f;
    // Overlapping by 0.1 m: joined bodies do not collide.
    f.load(keyed("left", "test.crate", dvec3(0, 0, 0)) + "," +
           R"({"name": "right", "components": {"plato.Key": {"value": "right"},
               "plato.Transform": {"position": [0.9, 0.2, 0], "rotation": [0.9659258, 0, 0.258819, 0]},
               "plato.RigidBody": {"def": "test.crate"}}},)" +
           joint("weld", R"("a": "left", "b": "right")"));
    const auto [at, turn] = pose_on(f, "left", "right");
    f.rigid("left").velocity = dvec3(0, 0, 2);
    f.rigid("left").angular_velocity = dvec3(0, 0.5, 0.2);
    u32 impacts = 0;
    for (int i = 0; i < 120; ++i) {
        f.step();
        impacts += static_cast<u32>(f.physics().impacts().size());
    }
    CHECK(f.physics().joint_refusal(f.named("weld")) == "");
    CHECK(f.physics().stats().joints == 1);
    CHECK(joint_of(f, "weld").placed);
    const auto [now_at, now_turn] = pose_on(f, "left", "right");
    MESSAGE("after 2 s, the right box is ", glm::length(now_at - at) * 1000.0, " mm and ",
            turn_between(now_turn, turn), " rad from where it was on the left one");
    CHECK(glm::length(now_at - at) < 2e-3);
    CHECK(turn_between(now_turn, turn) < 2e-3);
    CHECK(impacts == 0);
    // What the left one had, the two share.
    const BodyTotals totals = f.physics().totals(ecs::null_entity);
    CHECK(totals.momentum.z == doctest::Approx(2000.0).epsilon(1e-3));
    CHECK(f.rigid("right").velocity.z > 0.5);
}

TEST_CASE("a hinge turns about its axis only, between its angles") {
    Fixture f;
    // Doors held to the frame along their edge, x = +0.5, turning about y.
    f.load(keyed("door", "test.crate", dvec3(0, 0, 0)) + "," +
           keyed("stopped", "test.crate", dvec3(0, 0, 10)) + "," +
           joint("hinge", R"("a": "door", "kind": "hinge", "anchor_a": [0.5, 0, 0])") + "," +
           joint("stop", R"("a": "stopped", "kind": "hinge", "anchor_a": [0.5, 0, 0],
                            "min_angle": -0.5, "max_angle": 0.5)"));
    // Turning at 1 rad/s about the hinge: its middle goes round it at 0.5 m/s.
    for (const char* name : {"door", "stopped"}) {
        f.rigid(name).angular_velocity = dvec3(0, 1, 0);
        f.rigid(name).velocity = dvec3(0, 0, 0.5);
    }
    f.step(60);
    const ecs::Transform& door = f.transform("door");
    const dvec3 edge = door.position + door.rotation * dvec3(0.5, 0, 0);
    MESSAGE("after 1 s the door has turned ", angle_about_y(door.rotation), " rad; its hinge is ",
            glm::length(edge - dvec3(0.5, 0, 0)) * 1000.0, " mm from where it was");
    CHECK(angle_about_y(door.rotation) == doctest::Approx(1.0).epsilon(0.02));
    CHECK(glm::length(edge - dvec3(0.5, 0, 0)) < 2e-3);
    CHECK(std::abs(door.rotation.x) < 1e-4);
    CHECK(std::abs(door.rotation.z) < 1e-4);
    f64 widest = 0.0;
    for (int i = 0; i < 180; ++i) {
        f.step();
        widest = std::max(widest, std::abs(angle_about_y(f.transform("stopped").rotation)));
    }
    MESSAGE("the stopped door went at most ", widest, " rad from where it was made");
    CHECK(widest < 0.53);
    CHECK(widest > 0.45);
}

TEST_CASE("a tether goes taut at its length, and keeps its bodies within it") {
    Fixture f;
    f.load(keyed("tug", "test.heavy", dvec3(0, 0, 0)) + "," +
           keyed("load", "test.crate", dvec3(3, 0, 0)) + "," +
           joint("tether", R"("a": "tug", "b": "load", "kind": "distance", "min_length": 0,
                              "max_length": 10, "collide": true)") +
           "," + joint("rope", R"("a": "load", "kind": "distance")")); // to the frame
    // Made as long as the load is from where it was held: 3 m from the world's origin.
    CHECK(joint_of(f, "rope").max_length == doctest::Approx(3.0));
    joint_of(f, "rope").broken = true; // only its length was wanted
    f.rigid("load").velocity = dvec3(4, 0, 0);
    f.step(60);
    const f64 slack = glm::length(f.transform("load").position - f.transform("tug").position);
    CHECK(slack == doctest::Approx(7.0).epsilon(1e-3)); // slack: it flies freely
    f64 longest = 0.0;
    for (int i = 0; i < 240; ++i) {
        f.step();
        longest = std::max(longest,
                           glm::length(f.transform("load").position - f.transform("tug").position));
    }
    MESSAGE("taut, the tether stretched to at most ", longest, " m");
    CHECK(longest < 10.02);
    CHECK(longest > 9.98);
    const BodyTotals totals = f.physics().totals(ecs::null_entity);
    CHECK(totals.momentum.x == doctest::Approx(4000.0).epsilon(1e-3));
    CHECK(f.rigid("tug").velocity.x > 1.0); // the load pulled it along
}

TEST_CASE("a joint breaks when it carries more than it takes") {
    for (const f64 kick : {0.01, 20.0}) {
        CAPTURE(kick);
        Fixture f;
        f.load(keyed("left", "test.crate", dvec3(0, 0, 0)) + "," +
               keyed("right", "test.crate", dvec3(1.5, 0, 0)) + "," +
               joint("weld", R"("a": "left", "b": "right", "break_force": 5000)"));
        f.step();
        f.rigid("right").velocity = dvec3(kick, 0, 0);
        f.step();
        const bool broke = kick > 1.0;
        CHECK(f.physics().broken_joints().size() == (broke ? 1 : 0));
        CHECK(joint_of(f, "weld").broken == broke);
        if (broke) {
            const JointBroken& event = f.physics().broken_joints().front();
            CHECK(event.joint == f.named("weld"));
            MESSAGE("it broke carrying ", event.force, " N");
            CHECK(event.force > 5000.0);
            // It passed on only what it takes, 5000 N for the step: 1000 kg, 1/12 m/s.
            f.step();
            CHECK(f.rigid("left").velocity.x ==
                  doctest::Approx(5000.0 * tick / 1000.0).epsilon(0.02));
            CHECK(f.rigid("right").velocity.x ==
                  doctest::Approx(kick - 5000.0 * tick / 1000.0).epsilon(1e-3));
        }
        f.step(broke ? 59 : 60);
        CHECK(f.physics().stats().joints == (broke ? 0 : 1));
        CHECK(f.physics().broken_joints().empty());
        const f64 apart = glm::length(f.transform("right").position - f.transform("left").position);
        CHECK((apart > 5.0) == broke);
    }
}

TEST_CASE("a joint keeps the pose it was first made at") {
    Fixture f;
    f.load(keyed("left", "test.crate", dvec3(0, 0, 0)) + "," +
           keyed("right", "test.crate", dvec3(1.5, 0, 0)) + "," +
           joint("weld", R"("a": "left", "b": "right")"));
    f.step();
    Joint& weld = joint_of(f, "weld");
    REQUIRE(weld.placed);
    CHECK(glm::length(weld.b_position - dvec3(1.5, 0, 0)) < 1e-9);
    // Moved away, and the joint made again (its definition changed): it pulls back to the
    // pose it recorded, not the one it finds.
    f.transform("right").position += dvec3(0.3, 0.1, 0);
    weld.break_force = 1e9;
    f.step(180);
    const auto [at, turn] = pose_on(f, "left", "right");
    MESSAGE("pulled back to ", glm::length(at - dvec3(1.5, 0, 0)) * 1000.0,
            " mm of the recorded pose");
    CHECK(glm::length(at - dvec3(1.5, 0, 0)) < 0.01);
    CHECK(joint_of(f, "weld").b_position == dvec3(1.5, 0, 0));
}

TEST_CASE("joints wait for their bodies, and say what is wrong with them") {
    Fixture f;
    f.load(keyed("crate", "test.crate", dvec3(0, 0, 0)) + "," +
           keyed("wall", "test.wall", dvec3(5, 0, 0)) + "," +
           keyed("twin", "test.crate", dvec3(0, 5, 0)) + "," +
           R"({"name": "twin again", "components": {"plato.Key": {"value": "twin"},
               "plato.Transform": {"position": [0, 9, 0]}, "plato.RigidBody": {"def": "test.crate"}}},)"
           R"({"name": "lab", "components": {"plato.Transform": {"position": [100, 0, 0]},
               "plato.ReferenceFrame": {}}, "children": [)" +
           keyed("far", "test.crate", dvec3(0, 0, 0)) + "]}," +
           keyed("other wall", "test.wall", dvec3(-5, 0, 0)) + "," +
           joint("to nobody", R"("a": "crate", "b": "nobody")") + "," +
           joint("to twins", R"("a": "crate", "b": "twin")") + "," +
           joint("across", R"("a": "crate", "b": "far")") + "," +
           joint("walls", R"("a": "wall", "b": "other wall")") + "," +
           joint("wall to frame", R"("a": "wall")"));
    f.step();
    auto& physics = f.physics();
    CHECK(physics.joint_refusal(f.named("to nobody")).contains("no entity has the key"));
    CHECK(physics.joint_waiting(f.named("to nobody")));
    CHECK(physics.joint_refusal(f.named("to twins")).contains("more than one entity"));
    CHECK_FALSE(physics.joint_waiting(f.named("to twins")));
    CHECK(physics.joint_refusal(f.named("across")).contains("different frames"));
    CHECK(physics.joint_refusal(f.named("walls")).contains("neither body is dynamic"));
    CHECK(physics.joint_refusal(f.named("wall to frame")).contains("not dynamic"));
    CHECK(physics.stats().joints == 0);

    // The key appears: the joint is made.
    f.world.registry().get<ecs::Key>(f.named("twin again")).value = "nobody";
    f.step();
    CHECK(physics.joint_refusal(f.named("to nobody")) == "");
    CHECK(physics.joined(f.named("crate")));

    const auto check = [](auto change) {
        Joint each;
        each.a = "x";
        change(each);
        return static_cast<bool>(each.validate());
    };
    CHECK(check([](Joint&) {}));
    CHECK_FALSE(check([](Joint& j) { j.kind = "weld"; }));
    CHECK_FALSE(check([](Joint& j) { j.b = "x"; }));
    CHECK_FALSE(check([](Joint& j) { j.a.clear(); }));
    CHECK_FALSE(check([](Joint& j) { j.axis = dvec3(0.0); }));
    CHECK_FALSE(check([](Joint& j) {
        j.min_angle = 1.0;
        j.max_angle = 0.5;
    }));
    CHECK_FALSE(check([](Joint& j) {
        j.min_length = 5.0;
        j.max_length = 2.0;
    }));
    CHECK_FALSE(check([](Joint& j) { j.break_force = -1.0; }));
    DockingPort port;
    CHECK(port.validate());
    port.direction = dvec3(0.0);
    CHECK_FALSE(port.validate());
    port = {};
    port.range = 0.0;
    CHECK_FALSE(port.validate());
}

TEST_CASE("docking: ports that meet slowly dock; undocked, they dock again only once apart") {
    const std::string port_out =
        R"(, "plato.DockingPort": {"position": [0.5, 0, 0], "direction": [1, 0, 0]})";
    const std::string port_in =
        R"(, "plato.DockingPort": {"position": [-0.5, 0, 0], "direction": [-1, 0, 0]})";
    for (const f64 closing : {0.2, 2.0}) {
        CAPTURE(closing);
        Fixture f;
        f.load(keyed("station", "test.wall", dvec3(0, 0, 0), port_out) + "," +
               keyed("ship", "test.ball", dvec3(1.7, 0, 0), port_in)); // it bounces
        f.rigid("ship").velocity = dvec3(-closing, 0, 0);
        f.step(120);
        const bool docks = closing < 0.5;
        CHECK(port_of(f, "ship").joint.empty() != docks);
        CHECK(f.physics().stats().joints == (docks ? 1 : 0));
        if (!docks) {
            CHECK(f.rigid("ship").velocity.x > 1.5); // it bounced off, too fast to dock
            continue;
        }
        CHECK(port_of(f, "station").joint == port_of(f, "ship").joint);
        CHECK(std::abs(f.rigid("ship").velocity.x) < 1e-3); // held by the station
        const ecs::Entity dock = ecs::find_key(f.world.registry(), port_of(f, "ship").joint).entity;
        REQUIRE(dock != ecs::null_entity);
        CHECK(f.world.registry().get<Joint>(dock).kind == "fixed");

        // Undocked: pushed apart at 0.2 m/s, all of it the ship's (the station does not move).
        port_of(f, "ship").undock = true;
        f.step();
        CHECK(port_of(f, "ship").joint.empty());
        CHECK_FALSE(f.world.registry().valid(dock));
        CHECK_FALSE(port_of(f, "ship").armed);
        f.step();
        CHECK(f.rigid("ship").velocity.x == doctest::Approx(0.2).epsilon(1e-3));
        CHECK(f.physics().stats().joints == 0);
        // Turned back before it is clear: it does not dock.
        f.step(30);
        f.rigid("ship").velocity = dvec3(-0.2, 0, 0);
        f.step(120);
        CHECK(port_of(f, "ship").joint.empty());
        // Clear of the station, and back: it docks again.
        f.rigid("ship").velocity = dvec3(0.5, 0, 0);
        f.step(180);
        CHECK(port_of(f, "ship").armed);
        f.rigid("ship").velocity = dvec3(-0.3, 0, 0);
        f.step(400);
        CHECK_FALSE(port_of(f, "ship").joint.empty());
    }
}

TEST_CASE("a craft moves what is fixed to it, and counts it in its delta-v") {
    const auto wanted = [](bool loaded) {
        Fixture f;
        f.load(R"({"name": "tug", "components": {"plato.Key": {"value": "tug"},
                   "plato.Transform": {}, "plato.RigidBody": {"def": "test.hull"},
                   "plato.Craft": {"def": "test.crafts.rcs"},
                   "plato.CraftControls": {"translate": [0, 0, 1],
                                           "assist_translation": true}}},)" +
               keyed("load", "test.crate", dvec3(0, 0, -2.6)) + "," +
               joint("hitch", R"("a": "tug", "b": "load")"));
        if (!loaded) {
            f.world.registry().get<Joint>(f.named("hitch")).broken = true;
        }
        f.step(); // from rest: both ask for the same acceleration
        const auto status = f.physics().craft_of(f.named("tug"));
        REQUIRE(status);
        CHECK(status->carried == doctest::Approx(loaded ? 1000.0 : 0.0));
        const CraftStatus first = *status;
        f.step(59);
        if (loaded) {
            CHECK(f.rigid("tug").velocity.z > 0.1);
            CHECK(f.rigid("load").velocity.z ==
                  doctest::Approx(f.rigid("tug").velocity.z).epsilon(1e-3));
        }
        return first;
    };
    const CraftStatus alone = wanted(false);
    const CraftStatus loaded = wanted(true);
    MESSAGE("the assist asked for ", alone.wanted_force.z, " N alone and ", loaded.wanted_force.z,
            " N with the load; delta-v ", alone.delta_v, " and ", loaded.delta_v, " m/s");
    // It pushes harder, for a mass of 1000 + fuel + 1000: the same acceleration asked for.
    CHECK(loaded.wanted_force.z / (loaded.mass + loaded.carried) ==
          doctest::Approx(alone.wanted_force.z / alone.mass).epsilon(0.02));
    CHECK(loaded.delta_v < 0.6 * alone.delta_v);
}

TEST_CASE("a body joined to another stays off its rails until it is free") {
    Fixture f;
    f.load(R"({"name": "planet", "components": {"plato.Transform": {},
        "plato.ReferenceFrame": {"extent": 1e7}, "plato.GravitySource": {"gm": 1e6, "radius": 100}},
        "children": [{"name": "probe", "components": {"plato.Key": {"value": "probe"},
            "plato.Transform": {"position": [1000, 0, 0]},
            "plato.RigidBody": {"def": "test.probe"},
            "plato.Coast": {"velocity": [0, 0, -31.6227766]},
            "plato.RailSwitch": {"promote": 50, "demote": 80}}},
          {"name": "pod", "components": {"plato.Key": {"value": "pod"},
            "plato.Transform": {"position": [1001.5, 0, 0]},
            "plato.RigidBody": {"def": "test.crate", "velocity": [0, 0, -31.6227766]}}},
          {"name": "watcher", "components": {"plato.Transform": {"position": [1010, 0, 0]},
            "plato.Focus": {}}}]},)" +
           joint("hitch", R"("a": "probe", "b": "pod")"));
    f.step(3);
    REQUIRE(f.world.registry().get<sim::RailSwitch>(f.named("probe")).off_rails);
    REQUIRE(f.physics().joined(f.named("probe")));
    f.transform("watcher").position = dvec3(5000, 0, 0);
    f.step(10);
    CHECK(f.world.registry().get<sim::RailSwitch>(f.named("probe")).off_rails);
    f.world.destroy(f.named("hitch"));
    f.step(2);
    CHECK_FALSE(f.world.registry().get<sim::RailSwitch>(f.named("probe")).off_rails);
}
