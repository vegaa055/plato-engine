// The reference-frame tree: conversions between frames, rotating frames, precision far
// from the origin, and finding the frame a position belongs to.
#include <plato/core/units.hpp>
#include <plato/sim/frame_tree.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>

using namespace plato;
using namespace plato::sim;

namespace {

bool near(const dvec3& a, const dvec3& b, f64 tolerance = 1e-9) {
    return glm::length(a - b) <= tolerance * std::max(1.0, glm::length(b));
}

bool same_rotation(const dquat& a, const dquat& b, f64 tolerance = 1e-12) {
    return std::abs(std::abs(glm::dot(a, b)) - 1.0) <= tolerance;
}

dquat about_y(f64 radians) {
    return glm::angleAxis(radians, dvec3(0.0, 1.0, 0.0));
}

} // namespace

TEST_CASE("the tree: frames, parents, depths and common ancestors") {
    FrameTree tree;
    CHECK(tree.size() == 1);
    CHECK(tree.name(root_frame) == "world");
    CHECK(tree.kind(root_frame) == FrameKind::Root);
    const FrameId sun = tree.add("sun", root_frame, {.position = dvec3(1e9, 0.0, 0.0)});
    const FrameId earth = tree.add("earth", sun, {.position = dvec3(1.5e11, 0.0, 0.0)});
    const FrameId surface =
        tree.add("earth surface", earth, {.angular_velocity = dvec3(0.0, 7.292115e-5, 0.0)});
    const FrameId moon = tree.add("moon", earth, {.position = dvec3(3.84e8, 0.0, 0.0)});
    const FrameId other = tree.add("alpha centauri", root_frame, {.position = dvec3(4e16, 0, 0)});
    CHECK(tree.parent(surface) == earth);
    CHECK(tree.depth(surface) == 3);
    CHECK(tree.kind(earth) == FrameKind::Inertial);
    CHECK(tree.kind(surface) == FrameKind::Rotating);
    CHECK(std::string(to_string(tree.kind(surface))) == "rotating");
    CHECK(tree.children(earth).size() == 2);
    CHECK(tree.common_ancestor(surface, moon) == earth);
    CHECK(tree.common_ancestor(moon, moon) == moon);
    CHECK(tree.common_ancestor(surface, sun) == sun);
    CHECK(tree.common_ancestor(moon, other) == root_frame);
    // An invalid parent means the root.
    CHECK(tree.parent(tree.add("lost", FrameId{999}, {})) == root_frame);
}

TEST_CASE("points, directions and orientations convert both ways") {
    FrameTree tree;
    // A frame 100 m along x, turned a quarter about +y: its +x is the world's -z.
    const FrameId a = tree.add(
        "a", root_frame,
        {.position = dvec3(100.0, 0.0, 0.0), .orientation = about_y(std::numbers::pi / 2.0)});
    const FrameId b = tree.add("b", a, {.position = dvec3(0.0, 5.0, 0.0)});
    CHECK(near(tree.point(dvec3(1.0, 0.0, 0.0), a, root_frame), dvec3(100.0, 0.0, -1.0)));
    CHECK(near(tree.point(dvec3(1.0, 0.0, 0.0), b, root_frame), dvec3(100.0, 5.0, -1.0)));
    CHECK(near(tree.point(dvec3(100.0, 5.0, -1.0), root_frame, b), dvec3(1.0, 0.0, 0.0)));
    CHECK(near(tree.direction(dvec3(1.0, 0.0, 0.0), a, root_frame), dvec3(0.0, 0.0, -1.0)));
    CHECK(same_rotation(tree.orientation(dquat(1, 0, 0, 0), b, root_frame),
                        about_y(std::numbers::pi / 2.0)));

    // Between siblings and cousins, there and back.
    const FrameId c =
        tree.add("c", root_frame,
                 {.position = dvec3(-40.0, 2.0, 7.0),
                  .orientation = glm::angleAxis(0.7, glm::normalize(dvec3(1, 2, 3)))});
    const dvec3 p(3.0, -4.0, 12.5);
    const dvec3 in_c = tree.point(p, b, c);
    CHECK(near(tree.point(in_c, c, b), p, 1e-12));
    CHECK(near(tree.point(in_c, c, root_frame), tree.point(p, b, root_frame), 1e-12));
    const dquat q = glm::angleAxis(1.1, glm::normalize(dvec3(-1, 0.5, 2)));
    CHECK(same_rotation(tree.orientation(tree.orientation(q, b, c), c, b), q));
    // A frame's own motion seen from another: its origin and axes.
    const Motion b_in_c = tree.relative(b, c);
    CHECK(near(b_in_c.position, tree.point(dvec3(0.0), b, c), 1e-12));
    CHECK(same_rotation(b_in_c.orientation, tree.orientation(dquat(1, 0, 0, 0), b, c)));
}

TEST_CASE("moving frames: velocities add, with w x r in a rotating one") {
    FrameTree tree;
    const f64 w = 0.01; // rad/s about +y
    const FrameId drifting =
        tree.add("drifting", root_frame,
                 {.position = dvec3(1000.0, 0.0, 0.0), .velocity = dvec3(0.0, 0.0, 25.0)});
    const FrameId spinning =
        tree.add("spinning", drifting, {.angular_velocity = dvec3(0.0, w, 0.0)});

    // At rest in the spinning frame, 100 m out on x: in the drifting frame it moves at
    // w x r = (0, w, 0) x (100, 0, 0) = (0, 0, -100 w).
    const StateVector fixed{.position = dvec3(100.0, 0.0, 0.0), .velocity = dvec3(0.0)};
    const StateVector seen = tree.convert(fixed, spinning, drifting);
    CHECK(near(seen.position, dvec3(100.0, 0.0, 0.0)));
    CHECK(near(seen.velocity, dvec3(0.0, 0.0, -100.0 * w)));
    // In the world, the drift adds.
    CHECK(near(tree.convert(fixed, spinning, root_frame).velocity,
               dvec3(0.0, 0.0, 25.0 - 100.0 * w)));
    // And back: something still in the world turns backwards in the spinning frame.
    const StateVector still{.position = dvec3(1100.0, 0.0, 0.0), .velocity = dvec3(0.0)};
    const StateVector spun = tree.convert(still, root_frame, spinning);
    CHECK(near(spun.position, dvec3(100.0, 0.0, 0.0)));
    CHECK(near(spun.velocity, dvec3(0.0, 0.0, 100.0 * w - 25.0)));
    // Round trips hold for whole motions, angular velocity included.
    const Motion m{.position = dvec3(3, 4, 5),
                   .velocity = dvec3(-1, 2, 0.5),
                   .orientation = glm::angleAxis(0.3, dvec3(1, 0, 0)),
                   .angular_velocity = dvec3(0.1, 0.0, -0.2)};
    const Motion there = tree.convert(m, spinning, root_frame);
    const Motion back = tree.convert(there, root_frame, spinning);
    CHECK(near(back.position, m.position, 1e-12));
    CHECK(near(back.velocity, m.velocity, 1e-12));
    CHECK(same_rotation(back.orientation, m.orientation));
    CHECK(near(back.angular_velocity, m.angular_velocity, 1e-12));
    CHECK(near(there.angular_velocity, m.angular_velocity + dvec3(0.0, w, 0.0), 1e-12));
}

TEST_CASE("a body-fixed frame on the Earth: the equator moves at 465 m/s") {
    using namespace plato::literals;
    FrameTree tree;
    const FrameId earth = tree.add("earth", root_frame, {.position = dvec3(1.0_AU, 0.0, 0.0)});
    const FrameId surface =
        tree.add("earth surface", earth,
                 {.angular_velocity = dvec3(0.0, constants::earth_rotation_rate, 0.0)});
    const StateVector on_equator{.position = dvec3(constants::earth_equatorial_radius, 0.0, 0.0)};
    const StateVector inertial = tree.convert(on_equator, surface, earth);
    CHECK(glm::length(inertial.velocity) == doctest::Approx(465.1).epsilon(1e-3));
}

TEST_CASE("frames far out keep what is inside them exact") {
    using namespace plato::literals;
    FrameTree tree;
    // A system a light-year out, and two craft frames in it a kilometre apart.
    const FrameId system = tree.add("system", root_frame, {.position = dvec3(1.0_ly, 0.0, 0.0)});
    const FrameId first = tree.add("first", system, {.position = dvec3(10'000.0, 0.0, 0.0)});
    const FrameId second = tree.add(
        "second", system, {.position = dvec3(11'000.0, 0.0, 0.0), .orientation = about_y(0.25)});
    // A point 1 mm from the first craft's origin, seen from the second: never through
    // the light-year (their common ancestor is the system).
    const dvec3 part(0.0, 0.001, 0.0);
    const dvec3 seen = tree.point(part, first, second);
    const dvec3 expected = glm::conjugate(about_y(0.25)) * dvec3(-1000.0, 0.001, 0.0);
    CHECK(glm::length(seen - expected) < 1e-12);

    // Through the world's origin the same sum loses the millimetre: double holds a
    // light-year only to a few metres. That is why values live in nearby frames.
    CHECK(std::abs(1.0_ly + 0.3 - 1.0_ly - 0.3) > 0.1); // the 0.3 m is lost at 1 ly
}

TEST_CASE("locate moves things into the frames they reach, and out again") {
    FrameTree tree;
    const FrameId moon =
        tree.add("moon", root_frame, {.position = dvec3(20'000.0, 0.0, 0.0)}, 6000.0);
    const FrameId surface = tree.add(
        "surface", moon,
        {.orientation = about_y(std::numbers::pi / 2.0), .angular_velocity = dvec3(0.0, 0.01, 0.0)},
        2500.0);
    const FrameId beacon = tree.add("beacon", moon, {.position = dvec3(0.0, 4000.0, 0.0)}, 0.0);

    // Far from everything: stays in the world.
    Located at = tree.locate(dvec3(0.0), root_frame);
    CHECK(at.frame == root_frame);
    // Within the moon's extent but not the surface's: the moon.
    at = tree.locate(dvec3(15'000.0, 0.0, 0.0), root_frame);
    CHECK(at.frame == moon);
    CHECK(near(at.position, dvec3(-5000.0, 0.0, 0.0)));
    // Within both: the smallest, as deep as it goes, positioned in its turned axes.
    at = tree.locate(dvec3(18'000.0, 0.0, 0.0), root_frame);
    CHECK(at.frame == surface);
    CHECK(near(at.position, tree.point(dvec3(18'000.0, 0.0, 0.0), root_frame, surface)));
    CHECK(glm::length(at.position) == doctest::Approx(2000.0));
    // A frame of extent 0 is never entered by distance...
    CHECK(tree.locate(dvec3(20'000.0, 4000.0, 0.0), root_frame).frame == moon);
    // ...nor left.
    CHECK(tree.locate(dvec3(1e9, 0.0, 0.0), beacon).frame == beacon);

    // Leaving waits for leave_factor extents, so the boundary does not flicker.
    CHECK(tree.locate(dvec3(2600.0, 0.0, 0.0), surface).frame == surface);
    at = tree.locate(dvec3(2800.0, 0.0, 0.0), surface);
    CHECK(at.frame == moon);
    CHECK(glm::length(at.position) == doctest::Approx(2800.0));
    // From deep inside to far away: out of both at once, in the world's coordinates.
    at = tree.locate(dvec3(0.0, 0.0, 9000.0), surface);
    CHECK(at.frame == root_frame);
    CHECK(near(at.position, tree.point(dvec3(0.0, 0.0, 9000.0), surface, root_frame)));
}
