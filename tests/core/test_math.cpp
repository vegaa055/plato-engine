#include <plato/core/math.hpp>
#include <plato/core/units.hpp>

#include <doctest/doctest.h>

#include <type_traits>

using namespace plato::literals;

// The precision rule is enforced by the type system: double vectors never
// convert to float vectors without an explicit cast.
static_assert(!std::is_convertible_v<plato::dvec3, plato::vec3>);
static_assert(std::is_constructible_v<plato::vec3, plato::dvec3>);

TEST_CASE("camera-relative positions keep precision far from the origin") {
    // An object 25 cm from a camera, both one astronomical unit from the origin.
    const plato::dvec3 camera{1.0_AU, 0.0, 0.0};
    const plato::dvec3 object{1.0_AU + 0.25, 0.0, 0.0};

    // Naive: convert absolute positions to float first. Float spacing at 1 AU
    // is 16 km, so the 25 cm offset disappears completely.
    const float naive = static_cast<float>(object.x) - static_cast<float>(camera.x);
    CHECK(naive == 0.0F);

    // Correct: subtract in double, then narrow the small difference.
    const plato::vec3 relative = plato::to_camera_relative(object, camera);
    CHECK(relative.x == 0.25F);
    CHECK(relative.y == 0.0F);
}

TEST_CASE("projection uses Vulkan's [0, 1] depth range") {
    const plato::mat4 projection = glm::perspective(1.0F, 16.0F / 9.0F, 1.0F, 100.0F);
    const plato::vec4 near_point = projection * plato::vec4(0.0F, 0.0F, -1.0F, 1.0F);
    CHECK(near_point.z / near_point.w == doctest::Approx(0.0F));
}
