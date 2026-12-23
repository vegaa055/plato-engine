// Terrain: what the shader is told about where the camera is, and that it reads what C++
// writes (no GPU needed).
#include <plato/platform/os.hpp>
#include <plato/render/terrain.hpp>
#include <plato/rhi/shader.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>

#include "terrain_pass.hpp" // engine/render/src: internal to plato::render

using namespace plato;
using namespace plato::render;

namespace {

/// Where terrain.slang puts a vertex, from the camera, in the world's axes.
vec3 drawn(const GpuTerrain& gpu, const ivec3& vertex) {
    const vec3 place = vec3(vertex - ivec3(gpu.camera)) * gpu.centre.w - vec3(gpu.camera_low);
    return vec3(gpu.axis_x) * place.x + vec3(gpu.axis_y) * place.y + vec3(gpu.axis_z) * place.z;
}

} // namespace

TEST_CASE("terrain under the camera is placed to a millimetre, on a planet far from anything") {
    TerrainView terrain;
    terrain.unit = 0x1.0p-7; // 8 mm: the Earth's
    terrain.position = dvec3(1.5e11, -2e10, 3e8);
    terrain.orientation = glm::angleAxis(0.7, glm::normalize(dvec3(0.2, 1.0, -0.4)));
    const dvec3 local(3.1e6, 4.2e6, -3.6e6);
    const ivec3 vertex(glm::round(local / terrain.unit));
    const dvec3 place = terrain.orientation * (dvec3(vertex) * terrain.unit);
    // Relative to the planet the camera is known far better than its world position is.
    terrain.position = dvec3(0.0);
    Camera camera;
    camera.position = place + dvec3(1.0, 2.0, -0.5);
    const GpuTerrain gpu = make_terrain(terrain, camera, mat4(1.0F));
    CHECK(glm::length(dvec3(drawn(gpu, vertex)) - dvec3(-1.0, -2.0, 0.5)) < 1e-3);
    // One grid step is one grid step.
    const vec3 step = drawn(gpu, vertex + ivec3(1, 0, 0)) - drawn(gpu, vertex);
    CHECK(glm::length(step) == doctest::Approx(terrain.unit).epsilon(1e-3));
}

TEST_CASE("a planet farther off than its grid reaches is still where it is") {
    TerrainView terrain;
    terrain.unit = 0x1.0p-9;
    terrain.position = dvec3(4e8, 0.0, 0.0);
    const Camera camera{.position = dvec3(0.0)};
    const GpuTerrain gpu = make_terrain(terrain, camera, mat4(1.0F));
    const ivec3 vertex(0, 1737400 * 512, 0);
    const vec3 place = drawn(gpu, vertex);
    CHECK(place.x == doctest::Approx(4e8).epsilon(1e-6));
    CHECK(place.y == doctest::Approx(1737400.0).epsilon(1e-4));
}

TEST_CASE("a patch that never blends has no range") {
    CHECK(make_terrain_patch({}, 16).morph_scale == 0.0F);
    CHECK(make_terrain_patch({}, 16).vertices == 16);
    const GpuTerrainPatch patch =
        make_terrain_patch({.morph_start = 10.0F, .morph_end = 30.0F, .coarser = 5}, 16);
    CHECK(patch.morph_scale == doctest::Approx(0.05F));
    CHECK(patch.coarser == 5);
}

TEST_CASE("terrain.slang takes a pointer, and the shadow map and the sky's light as set 0") {
    const auto path = executable_directory() / "shaders" / "terrain.spv";
    if (!std::filesystem::exists(path)) {
        MESSAGE("no compiled shaders (no Vulkan SDK): skipped");
        return;
    }
    const auto code = rhi::load_spirv(path);
    REQUIRE(code);
    const auto reflection = rhi::reflect_spirv(*code);
    REQUIRE(reflection);
    CHECK(reflection->push_constants.size == sizeof(TerrainConstants));
    CHECK(reflection->vertex_inputs.empty());
    REQUIRE(reflection->bindings.size() == 2); // LitSet's
    CHECK(reflection->bindings[0].type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    CHECK(reflection->bindings[1].type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    // The same sums must give the same bits in every patch: nothing may be contracted into
    // a multiply-add in one place and not in another. (OpDecorate %x NoContraction: 71, 42.)
    u32 exact = 0;
    for (usize i = 5; i < code->size();) {
        const u32 word = (*code)[i];
        const u32 length = word >> 16U;
        REQUIRE(length > 0);
        exact += (word & 0xFFFFU) == 71 && length == 3 && (*code)[i + 2] == 42 ? 1U : 0U;
        i += length;
    }
    CHECK(exact > 20);
}
