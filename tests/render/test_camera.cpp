#include <plato/render/camera.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>

using namespace plato;
using namespace plato::render;

namespace {

bool near(const dvec3& a, const dvec3& b, f64 tolerance = 1e-9) {
    return glm::length(a - b) < tolerance;
}

} // namespace

TEST_CASE("a default camera looks down -z with +y up") {
    const Camera camera;
    CHECK(near(camera.forward(), {0.0, 0.0, -1.0}));
    CHECK(near(camera.right(), {1.0, 0.0, 0.0}));
    CHECK(near(camera.up(), {0.0, 1.0, 0.0}));
}

TEST_CASE("the view rotation turns the camera's axes into view space") {
    Camera camera;
    FreeFlyController controller;
    camera.position = dvec3(3.0, 2.0, 6.0);
    controller.look_at(camera, dvec3(0.0));

    const mat4 view = camera.view_rotation();
    const vec3 forward = vec3(view * vec4(vec3(camera.forward()), 0.0F));
    const vec3 right = vec3(view * vec4(vec3(camera.right()), 0.0F));
    CHECK(forward.z == doctest::Approx(-1.0F));
    CHECK(right.x == doctest::Approx(1.0F));
    CHECK(near(camera.forward(), -glm::normalize(camera.position), 1e-9));
}

TEST_CASE("look_at faces the target and keeps the horizon level") {
    Camera camera;
    FreeFlyController controller;
    controller.look_at(camera, dvec3(10.0, 0.0, 0.0));
    CHECK(near(camera.forward(), {1.0, 0.0, 0.0}));
    CHECK(controller.yaw() == doctest::Approx(-std::numbers::pi / 2.0));
    CHECK(controller.pitch() == doctest::Approx(0.0));
    CHECK(camera.right().y == doctest::Approx(0.0)); // no roll

    // Straight up is clamped short of the pole.
    controller.look_at(camera, dvec3(0.0, 100.0, 0.0));
    CHECK(controller.pitch() == doctest::Approx(FreeFlyController::max_pitch));
    CHECK(camera.up().y > 0.0);

    // Looking at yourself changes nothing.
    const dquat before = camera.orientation;
    controller.look_at(camera, camera.position);
    CHECK(camera.orientation == before);
}

TEST_CASE("attach reads back a camera's yaw and pitch") {
    Camera camera;
    FreeFlyController first;
    first.look_at(camera, dvec3(-3.0, 1.0, -4.0));
    FreeFlyController second;
    second.attach(camera);
    CHECK(second.yaw() == doctest::Approx(first.yaw()));
    CHECK(second.pitch() == doctest::Approx(first.pitch()));
}

TEST_CASE("looking: right turns right, up tilts up, pitch is clamped, yaw wraps") {
    Camera camera;
    FreeFlyController controller;
    controller.update(camera, {.look = {0.1F, 0.0F}}, 0.016);
    CHECK(camera.forward().x > 0.0); // turned right, toward +x
    controller.update(camera, {.look = {0.0F, 0.2F}}, 0.016);
    CHECK(camera.forward().y > 0.0); // tilted up

    controller.update(camera, {.look = {0.0F, 10.0F}}, 0.016);
    CHECK(controller.pitch() == doctest::Approx(FreeFlyController::max_pitch));
    controller.update(camera, {.look = {0.0F, -20.0F}}, 0.016);
    CHECK(controller.pitch() == doctest::Approx(-FreeFlyController::max_pitch));

    for (int i = 0; i < 1000; ++i) {
        controller.update(camera, {.look = {0.7F, 0.0F}}, 0.016);
    }
    CHECK(std::abs(controller.yaw()) <= std::numbers::pi);
    CHECK(camera.right().y == doctest::Approx(0.0).epsilon(1e-9));
}

TEST_CASE("moving is along the camera's own axes, at speed times boost") {
    Camera camera;
    FreeFlyController controller;
    controller.speed = 10.0;
    controller.look_at(camera, dvec3(10.0, 0.0, 0.0)); // facing +x; right is +z

    controller.update(camera, {.move = {0.0F, 0.0F, 1.0F}}, 0.5);
    CHECK(near(camera.position, {5.0, 0.0, 0.0}));
    controller.update(camera, {.move = {1.0F, 0.0F, 0.0F}, .boost = 2.0F}, 0.5);
    CHECK(near(camera.position, {5.0, 0.0, 10.0}));
    controller.update(camera, {.move = {0.0F, -1.0F, 0.0F}}, 0.1);
    CHECK(near(camera.position, {5.0, -1.0, 10.0}));

    // No input, no motion.
    controller.update(camera, {}, 1.0);
    CHECK(near(camera.position, {5.0, -1.0, 10.0}));
}

TEST_CASE("the camera's projection is reverse-Z with its field of view") {
    Camera camera;
    camera.vertical_fov = glm::radians(90.0);
    camera.near = 0.5;
    const mat4 projection = camera.projection(1.0F);
    const vec4 at_near = projection * vec4(0.0F, 0.0F, -0.5F, 1.0F);
    CHECK(at_near.z / at_near.w == doctest::Approx(1.0F));
    const vec4 corner = projection * vec4(1.0F, 1.0F, -1.0F, 1.0F); // 45 degrees off axis
    CHECK(corner.x / corner.w == doctest::Approx(1.0F));
    CHECK(corner.y / corner.w == doctest::Approx(-1.0F));
}
