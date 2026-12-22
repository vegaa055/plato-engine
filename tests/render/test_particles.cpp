// How particle clouds reach the GPU (ADR 0034): the constants of particles.slang, worked
// through as the shader does, in floats.
#include <plato/platform/os.hpp>
#include <plato/render/particles.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/shader.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "particle_pass.hpp"

using namespace plato;
using namespace plato::render;

namespace {

/// particles.slang's vertex shader up to the clip position, for a particle at `place`
/// (in the cloud's units) that does not move.
vec4 clip_of(const ParticleConstants& constants, const dvec3& place) {
    const vec3 high(place);
    const vec3 low(place - dvec3(high));
    const vec3 from_camera = (high - constants.camera) + (low - constants.camera_low);
    return constants.clip_from_cloud * vec4(from_camera * constants.scale, 1.0F);
}

} // namespace

TEST_CASE("a particle is drawn where the scene has it: moved, turned and scaled") {
    Camera camera;
    camera.position = dvec3(10.0, 20.0, 30.0);
    ParticleView cloud;
    cloud.count = 1;
    cloud.scale = 4.0;
    cloud.position = dvec3(10.0, 20.0, 0.0);
    cloud.orientation = glm::angleAxis(1.5707963267948966, dvec3(0.0, 0.0, 1.0));
    const vec2 resolution(1600.0F, 900.0F);
    const ParticleConstants constants = make_particle_constants(cloud, camera, resolution);
    // 2 units along the cloud's x: 8 m along the world's y.
    const vec4 clip = clip_of(constants, dvec3(2.0, 0.0, 0.0));
    const vec4 expected = camera.projection(1600.0F / 900.0F) * camera.view_rotation() *
                          vec4(0.0F, 8.0F, -30.0F, 1.0F);
    for (int i = 0; i < 4; ++i) {
        CHECK(clip[i] == doctest::Approx(expected[i]).epsilon(1e-6));
    }
}

TEST_CASE("particles beside the camera do not jitter, however far their origin is") {
    // The camera glides past a particle 10 m away, 1e9 m from the cloud's origin, where a
    // float's steps are 64 m.
    ParticleView cloud;
    cloud.count = 1;
    cloud.scale = 1073741824.0; // 2^30
    const vec2 resolution(1000.0F, 1000.0F);
    const dvec3 particle(7.1e8, -3.3e8, 5.2e8);
    f64 worst = 0.0;
    for (int i = 0; i < 500; ++i) {
        Camera camera;
        const f64 along = 0.003 * i;
        camera.position = particle + dvec3(along, 0.0, 10.0);
        const vec4 clip =
            clip_of(make_particle_constants(cloud, camera, resolution), particle / cloud.scale);
        const vec4 exact = camera.projection(1.0F) * camera.view_rotation() *
                           vec4(static_cast<f32>(-along), 0.0F, -10.0F, 1.0F);
        worst = std::max(worst, std::abs(static_cast<f64>(clip.x / clip.w - exact.x / exact.w)));
    }
    MESSAGE("off by at most ", worst * 500.0, " pixels");
    CHECK(worst * 500.0 < 0.05);
}

TEST_CASE("particles.slang takes the pass's constants") {
    const std::filesystem::path file = executable_directory() / "shaders" / "particles.spv";
    if (!std::filesystem::exists(file)) {
        MESSAGE("Skipped: the shaders were not built (no slangc)");
        return;
    }
    const auto code = rhi::load_spirv(file);
    REQUIRE(code);
    const auto reflection = rhi::reflect_spirv(*code);
    REQUIRE(reflection);
    CHECK(reflection->entry_points.size() == 2);
    CHECK(reflection->push_constants.size == sizeof(ParticleConstants));
    CHECK(reflection->bindings.empty());
}
