// What moves meshes: tracks between their times, and joints in the frames of their parents.
#include <plato/geometry/skeleton.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <numbers>
#include <vector>

using namespace plato;
using namespace plato::geometry;

namespace {

vec4 turn_z(f32 degrees) {
    const f32 half = glm::radians(degrees) / 2.0F;
    return {0.0F, 0.0F, std::sin(half), std::cos(half)};
}

bool near_to(vec3 a, vec3 b) {
    return glm::length(a - b) < 1e-5F;
}

/// Two joints along x, a metre apart; the vertices are at rest where they were modelled.
Rig arm() {
    Rig rig;
    rig.skeleton.joints = {
        {.name = "shoulder", .parent = no_joint, .rest = {}, .inverse_bind = mat4(1.0F)},
        {.name = "elbow",
         .parent = 0,
         .rest = {.translation = vec3(1.0F, 0.0F, 0.0F)},
         .inverse_bind = glm::translate(mat4(1.0F), vec3(-1.0F, 0.0F, 0.0F))}};
    rig.clips = {{.name = "bend",
                  .duration = 2.0F,
                  .tracks = {{.joint = 0,
                              .path = TrackPath::Rotation,
                              .interpolation = Interpolation::Linear,
                              .times = {0.0F, 2.0F},
                              .values = {turn_z(0.0F), turn_z(90.0F)}},
                             {.joint = 1,
                              .path = TrackPath::Rotation,
                              .interpolation = Interpolation::Step,
                              .times = {0.0F, 1.0F},
                              .values = {turn_z(0.0F), turn_z(90.0F)}}}}};
    return rig;
}

} // namespace

TEST_CASE("tracks: linear, step, cubic, and held at both ends") {
    AnimationTrack track{.joint = 0,
                         .path = TrackPath::Translation,
                         .interpolation = Interpolation::Linear,
                         .times = {1.0F, 2.0F, 4.0F},
                         .values = {vec4(0.0F), vec4(10.0F), vec4(20.0F)}};
    CHECK(sample(track, 0.0F).x == 0.0F);
    CHECK(sample(track, 1.5F).x == doctest::Approx(5.0F));
    CHECK(sample(track, 3.0F).x == doctest::Approx(15.0F));
    CHECK(sample(track, 9.0F).x == 20.0F);
    track.interpolation = Interpolation::Step;
    CHECK(sample(track, 1.99F).x == 0.0F);
    CHECK(sample(track, 2.0F).x == 10.0F);

    // x = t^2 between 1 and 3 is what its slopes there make a cubic of.
    track = {.joint = 0,
             .path = TrackPath::Translation,
             .interpolation = Interpolation::Cubic,
             .times = {1.0F, 3.0F},
             .values = {vec4(0.0F), vec4(1.0F), vec4(2.0F), vec4(6.0F), vec4(9.0F), vec4(0.0F)}};
    for (const f32 t : {1.0F, 1.5F, 2.2F, 3.0F}) {
        CHECK(sample(track, t).x == doctest::Approx(t * t));
    }
}

TEST_CASE("rotations go the short way, at an even rate, and stay rotations") {
    AnimationTrack track{.joint = 0,
                         .path = TrackPath::Rotation,
                         .interpolation = Interpolation::Linear,
                         .times = {0.0F, 1.0F},
                         .values = {turn_z(0.0F), -turn_z(80.0F)}}; // the same turn, negated
    for (const f32 t : {0.25F, 0.5F, 0.75F}) {
        const vec4 at = sample(track, t);
        CHECK(glm::length(at) == doctest::Approx(1.0F));
        CHECK(std::abs(glm::dot(at, turn_z(80.0F * t))) == doctest::Approx(1.0F));
    }
}

TEST_CASE("joints carry their children, and at rest move nothing") {
    const Rig rig = arm();
    REQUIRE(check(rig));
    std::array<mat4, 2> joints{};
    const auto hand = [&](u32 joint) { return vec3(joints[joint] * vec4(2.0F, 0.0F, 0.0F, 1.0F)); };
    sample(rig.skeleton, nullptr, 0.0F, joints);
    CHECK(near_to(hand(1), vec3(2.0F, 0.0F, 0.0F)));

    const AnimationClip* clip = rig.find_clip("bend");
    REQUIRE(clip != nullptr);
    CHECK(rig.find_clip("") == clip);
    CHECK(rig.find_clip("wave") == nullptr);
    // At the end the shoulder has turned a quarter, and so has the elbow.
    sample(rig.skeleton, clip, 2.0F, joints);
    CHECK(near_to(hand(0), vec3(0.0F, 2.0F, 0.0F)));
    CHECK(near_to(hand(1), vec3(-1.0F, 1.0F, 0.0F)));
    // Halfway the elbow has just turned, the shoulder by half.
    sample(rig.skeleton, clip, 1.0F, joints);
    const f32 s = std::numbers::sqrt2_v<f32> / 2.0F;
    CHECK(near_to(hand(1), vec3(s - s, s + s, 0.0F)));

    // The root goes over everything: here, twice the size.
    Skeleton large = rig.skeleton;
    large.root = glm::scale(mat4(1.0F), vec3(2.0F));
    sample(large, nullptr, 0.0F, joints);
    CHECK(near_to(hand(1), vec3(4.0F, 0.0F, 0.0F)));
}

TEST_CASE("rigs that do not fit together are refused") {
    Rig rig = arm();
    rig.skeleton.joints[0].parent = 1;
    CHECK(!check(rig));
    rig = arm();
    rig.clips[0].tracks[0].joint = 2;
    CHECK(!check(rig));
    rig = arm();
    rig.clips[0].tracks[0].values.pop_back();
    CHECK(!check(rig));
    rig = arm();
    rig.clips[0].tracks[0].times = {1.0F, 1.0F};
    CHECK(!check(rig));
    rig = arm();
    rig.clips[0].tracks[0].times[1] = std::nanf("");
    CHECK(!check(rig));
}
