// The mesh pass and materials's per-instance maths (no GPU needed).
#include <plato/core/random.hpp>
#include <plato/core/units.hpp>
#include <plato/geometry/primitives.hpp>
#include <plato/platform/os.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/render/camera.hpp>
#include <plato/render/material.hpp>
#include <plato/render/mesh.hpp>
#include <plato/rhi/shader.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>

#include "mesh_pass.hpp" // engine/render/src: internal to plato::render

using namespace plato;
using namespace plato::literals;
using namespace plato::render;

namespace {

/// Signed area of a triangle in normalized device coordinates, by the Vulkan spec's
/// rule (framebuffer y points down): positive is front-facing with
/// VK_FRONT_FACE_COUNTER_CLOCKWISE, which the mesh pipeline uses.
f32 vulkan_signed_area(const std::array<vec2, 3>& p) {
    f32 sum = 0.0F;
    for (usize i = 0; i < 3; ++i) {
        const vec2& a = p[i];
        const vec2& b = p[(i + 1) % 3];
        sum += a.x * b.y - b.x * a.y;
    }
    return -0.5F * sum;
}

/// Where mesh.slang puts a vertex, from the camera: the same sums in the same order.
vec3 world_of(const GpuInstance& gpu, const vec3& p) {
    const vec3 about_middle(glm::dot(vec3(gpu.world_x), p), glm::dot(vec3(gpu.world_y), p),
                            glm::dot(vec3(gpu.world_z), p));
    const vec3 middle(gpu.world_x.w, gpu.world_y.w, gpu.world_z.w);
    const vec3 middle_low(gpu.normal_x.w, gpu.normal_y.w, gpu.normal_z.w);
    return (about_middle + middle) + middle_low;
}

} // namespace

TEST_CASE("faces toward the camera are front faces after projection") {
    // The whole chain the GPU sees: object -> camera-relative world -> view -> clip,
    // with the projection's y flip. Faces the camera can see must have positive
    // Vulkan area (kept by back-face culling); faces turned away, negative.
    const MeshData box = geometry::make_box(vec3(2.0F), vec3(1.0F));
    Camera camera;
    FreeFlyController controller;
    const MeshInstance instance{.position = dvec3(29.0, 20.0, 50.0),
                                .orientation = glm::angleAxis(0.7, glm::normalize(dvec3(1, 2, 3))),
                                .scale = dvec3(1.0, 1.5, 0.75)};
    // Beyond the box on all three of its own axes (half extents 1, 1.5, 0.75), so three
    // faces face the camera and three face away.
    camera.position = instance.position + instance.orientation * dvec3(2.0, 3.0, 2.5);
    controller.look_at(camera, instance.position);
    const GpuInstance constants = make_instance(instance, camera);

    const mat4 clip_from_world = camera.projection(16.0F / 9.0F) * camera.view_rotation();

    const dmat4 model = glm::translate(dmat4(1.0), instance.position) *
                        glm::mat4_cast(instance.orientation) *
                        glm::scale(dmat4(1.0), instance.scale);
    int front = 0;
    int back = 0;
    for (usize t = 0; t < box.indices.size(); t += 3) {
        std::array<vec2, 3> ndc{};
        std::array<dvec3, 3> world{};
        for (usize k = 0; k < 3; ++k) {
            const vec3& p = box.vertices[box.indices[t + k]].position;
            const vec4 clip = clip_from_world * vec4(world_of(constants, p), 1.0F);
            REQUIRE(clip.w > 0.0F); // in front of the camera
            ndc[k] = vec2(clip) / clip.w;
            world[k] = dvec3(model * dvec4(dvec3(p), 1.0));
        }
        const dvec3 outward = glm::cross(world[1] - world[0], world[2] - world[0]);
        const bool faces_camera = glm::dot(outward, camera.position - world[0]) > 0.0;
        const f32 area = vulkan_signed_area(ndc);
        CHECK((area > 0.0F) == faces_camera);
        (faces_camera ? front : back) += 1;
    }
    CHECK(front == 6); // three faces seen, two triangles each
    CHECK(back == 6);
}

TEST_CASE("instance transforms are camera-relative: far from the origin loses nothing") {
    const Camera at_origin;
    const MeshInstance near_origin{.position = dvec3(0.25, 0.0, -10.0)};
    Camera far_away;
    far_away.position = dvec3(1.0_AU, -2.0_AU, 0.5_AU);
    MeshInstance far_instance = near_origin;
    far_instance.position += far_away.position;

    const GpuInstance a = make_instance(near_origin, at_origin);
    const GpuInstance b = make_instance(far_instance, far_away);
    // Doubles are 30 micrometres apart at 1 AU: that much of its place it never had.
    for (const vec3& p : {vec3(0.0F), vec3(0.5F, -0.5F, 0.5F)}) {
        CHECK(glm::length(world_of(a, p) - world_of(b, p)) < 1e-4F);
    }
}

TEST_CASE("beside a large mesh nothing jitters as the camera moves") {
    // What moves on the screen by itself: how much a vertex's error changes from one place
    // of the camera to the next, in pixels at 1080 lines.
    struct Case {
        f64 size;     ///< the mesh's, metres
        f64 distance; ///< from the camera to the vertex
        f64 allowed;
    };
    Pcg32 random(6);
    f64 worst_before = 0.0;
    for (const auto& [size, distance, allowed] :
         {Case{100.0, 0.01, 0.01}, Case{1e4, 1.0, 0.01}, Case{1e4, 0.05, 0.1},
          Case{6.4e6, 1e4, 0.01}, Case{1.4e9, 1e6, 0.01}}) {
        f64 worst = 0.0;
        for (u32 trial = 0; trial < 200; ++trial) {
            const MeshInstance instance{
                .position = random.unit_vector() * size,
                .orientation = glm::angleAxis(random.uniform(0.0, 6.0), random.unit_vector()),
                .scale = dvec3(size)};
            const vec3 vertex(random.unit_vector());
            const dvec3 place =
                instance.position + instance.orientation * (instance.scale * dvec3(vertex));
            const dvec3 look = random.unit_vector();
            dvec3 last{0.0};
            dvec3 last_before{0.0};
            for (u32 step = 0; step < 8; ++step) {
                Camera camera;
                camera.position =
                    place - look * distance + random.unit_vector() * (distance * 1e-3);
                const GpuInstance gpu = make_instance(instance, camera);
                const dvec3 exact = place - camera.position;
                const dvec3 error = dvec3(world_of(gpu, vertex)) - exact;
                // Without the second float, for comparison.
                const vec3 low(gpu.normal_x.w, gpu.normal_y.w, gpu.normal_z.w);
                const dvec3 before = dvec3(world_of(gpu, vertex) - low) - exact;
                if (step > 0) {
                    const f64 pixels = 540.0 / std::tan(camera.vertical_fov / 2.0) / distance;
                    worst = std::max(worst, glm::length(error - last) * pixels);
                    worst_before =
                        std::max(worst_before, glm::length(before - last_before) * pixels);
                }
                last = error;
                last_before = before;
            }
        }
        CAPTURE(size);
        CAPTURE(distance);
        CHECK(worst < allowed);
    }
    CHECK(worst_before > 0.5); // the second float is what does it
}

TEST_CASE("normals stay perpendicular to surfaces under non-uniform scale") {
    const MeshInstance instance{.orientation = glm::angleAxis(0.785, dvec3(0.0, 0.0, 1.0)),
                                .scale = dvec3(4.0, 1.0, 1.0)};
    const Camera camera;
    const GpuInstance constants = make_instance(instance, camera);

    const dmat3 model =
        glm::mat3_cast(instance.orientation) * dmat3(glm::scale(dmat4(1.0), instance.scale));
    const vec3 normal = glm::normalize(vec3(1.0F, 1.0F, 0.0F));
    const vec3 tangent(1.0F, -1.0F, 0.0F);
    const mat3 normal_matrix(vec3(constants.normal_x), vec3(constants.normal_y),
                             vec3(constants.normal_z));
    const vec3 world_normal = normal_matrix * normal;
    const vec3 world_tangent = mat3(model) * tangent;
    CHECK(glm::dot(world_normal, world_tangent) == doctest::Approx(0.0F).epsilon(1e-5));
    // The plain model matrix would have bent it.
    CHECK(std::abs(glm::dot(mat3(model) * normal, world_tangent)) > 1.0F);
    CHECK(constants.tint == vec4(1.0F));
}

TEST_CASE("instances carry their camera-relative world transform") {
    Camera camera;
    camera.position = dvec3(1.0e9, -2.0e9, 5.0e8);
    const MeshInstance instance{.position = camera.position + dvec3(3.0, -4.0, 12.0),
                                .orientation = glm::angleAxis(0.4, glm::normalize(dvec3(1, 1, 0))),
                                .scale = dvec3(2.0, 0.5, 1.0),
                                .tint = vec3(0.2F, 0.4F, 0.6F)};
    const GpuInstance gpu = make_instance(instance, camera);
    const vec3 world = world_of(gpu, vec3(0.5F, -1.0F, 2.0F));
    const dvec3 expected =
        dvec3(3.0, -4.0, 12.0) + instance.orientation * (instance.scale * dvec3(0.5, -1.0, 2.0));
    CHECK(world.x == doctest::Approx(expected.x).epsilon(1e-5));
    CHECK(world.y == doctest::Approx(expected.y).epsilon(1e-5));
    CHECK(world.z == doctest::Approx(expected.z).epsilon(1e-5));
    CHECK(gpu.tint == vec4(0.2F, 0.4F, 0.6F, 1.0F));
}

TEST_CASE("materials: definitions, validation and pipeline keys") {
    const auto pbr = make_material({.shading = "pbr",
                                    .base_color = vec3(0.5F),
                                    .roughness = 0.3F,
                                    .metallic = 1.0F,
                                    .emissive = vec3(2.0F, 0.0F, 0.0F)},
                                   "metal");
    REQUIRE(pbr);
    CHECK(pbr->key.model == ShadingModel::Pbr);
    CHECK(pbr->gpu.base_color == vec4(0.5F, 0.5F, 0.5F, 1.0F));
    CHECK(pbr->gpu.params == vec4(0.3F, 1.0F, 0.5F, 32.0F));
    CHECK(pbr->gpu.emissive.x == 2.0F);
    CHECK(pbr->name == "metal");

    CHECK(!make_material({.shading = "toon"}, "x"));
    CHECK(!make_material({.blend = "multiply"}, "x"));
    CHECK(!make_material({.base_color = vec3(1.5F)}, "x"));
    CHECK(!make_material({.roughness = -0.1F}, "x"));
    CHECK(!make_material({.shininess = 0.0F}, "x"));
    CHECK(!make_material({.emissive = vec3(-1.0F)}, "x"));
    const auto bad = make_material({.metallic = 2.0F}, "hull");
    REQUIRE(!bad);
    CHECK(bad.error().message.find("hull") != std::string::npos);

    // Opaque pipelines sort before additive ones, whatever the model.
    const MaterialKey opaque_pbr{.model = ShadingModel::Pbr};
    const MaterialKey additive_unlit{.model = ShadingModel::Unlit,
                                     .blend = MaterialBlend::Additive};
    const MaterialKey two_sided{.model = ShadingModel::Pbr, .double_sided = true};
    CHECK(opaque_pbr.packed() < additive_unlit.packed());
    CHECK(opaque_pbr.packed() != two_sided.packed());
    CHECK(to_string(ShadingModel::BlinnPhong) == "blinn_phong");
}

TEST_CASE("materials are data: plato.Material reads from JSON") {
    reflect::TypeRegistry types;
    REQUIRE(register_types(types));
    const auto def = reflect::from_json<MaterialDef>(types, R"({
        "$type": "plato.Material@1",
        "shading": "blinn_phong",
        "base_color": [0.9, 0.2, 0.1],
        "shininess": 64
    })");
    REQUIRE(def);
    CHECK(def->shading == "blinn_phong");
    CHECK(def->shininess == 64.0F);
    CHECK(def->roughness == MaterialDef{}.roughness); // defaults kept
    CHECK(!reflect::from_json<MaterialDef>(types,
                                           R"({"$type": "plato.Material@1", "shading": "x"})"));
}

TEST_CASE("draws sort by pipeline, then page, then mesh, then view order") {
    std::vector<DrawItem> draws = {{.pipeline = 0x100, .mesh = 1, .source = 0},
                                   {.pipeline = 2, .mesh = 5, .source = 1},
                                   {.pipeline = 2, .mesh = 1, .source = 2},
                                   {.pipeline = 6, .mesh = 1, .source = 3},
                                   {.pipeline = 2, .mesh = 1, .source = 4},
                                   {.pipeline = 2, .mesh = 0, .source = 5, .page = 1}};
    sort_draws(draws);
    std::vector<u32> order;
    for (const DrawItem& draw : draws) {
        order.push_back(draw.source);
    }
    CHECK(order == std::vector<u32>{2, 4, 1, 5, 3, 0});
}

TEST_CASE("how far a smooth surface is outside of its triangles") {
    const MeshData smooth =
        geometry::make_icosphere(vec3(1.0F), 3, vec3(1.0F), geometry::Shading::Smooth);
    // The middles of the triangles are this far inside of the ball.
    f32 inside = 0.0F;
    for (usize t = 0; t < smooth.indices.size(); t += 3) {
        const vec3 middle = (smooth.vertices[smooth.indices[t]].position +
                             smooth.vertices[smooth.indices[t + 1]].position +
                             smooth.vertices[smooth.indices[t + 2]].position) /
                            3.0F;
        inside = std::max(inside, glm::length(smooth.vertices[0].position) - glm::length(middle));
    }
    const f32 bulge = bulge_of(smooth, smooth.indices);
    CHECK(bulge > 0.5F * inside);
    CHECK(bulge < 2.5F * inside);
    const MeshData flat = geometry::make_box(vec3(2.0F), vec3(1.0F));
    CHECK(bulge_of(flat, flat.indices) == doctest::Approx(0.0F));
}

TEST_CASE("lights reach the shaders normalized") {
    const GpuFrame frame = make_frame({.sun_direction = vec3(0.0F, 0.0F, 3.0F),
                                       .sun_color = vec3(2.0F),
                                       .fill_color = vec3(0.1F),
                                       .ambient = vec3(0.01F)});
    CHECK(frame.sun_direction == vec4(0.0F, 0.0F, 1.0F, 0.0F));
    CHECK(frame.sun_color.x == 2.0F);
    CHECK(make_frame({.sun_direction = vec3(0.0F)}).sun_direction == vec4(0, 1, 0, 0));
    // The defaults are the look from before materials.
    const Lighting defaults;
    CHECK(defaults.ambient == vec3(0.06F));
    CHECK(defaults.fill_color == vec3(0.12F));
    CHECK(defaults.sun_color == vec3(0.94F));
}

TEST_CASE("mesh.slang: vertex shaders for colour and shadows, a fragment shader per model") {
    const auto path = executable_directory() / "shaders" / "mesh.spv";
    if (!std::filesystem::exists(path)) {
        MESSAGE("no compiled shaders (no Vulkan SDK): skipped");
        return;
    }
    const auto code = rhi::load_spirv(path);
    REQUIRE(code);
    const auto reflection = rhi::reflect_spirv(*code);
    REQUIRE(reflection);
    CHECK(reflection->push_constants.size == sizeof(DrawConstants));
    CHECK(reflection->find_entry_point("vs_main") != nullptr);
    for (const ShadingModel model : {ShadingModel::Unlit, ShadingModel::Lambert,
                                     ShadingModel::BlinnPhong, ShadingModel::Pbr}) {
        CAPTURE(to_string(model));
        CHECK(reflection->find_entry_point(std::string("fs_") + std::string(to_string(model))) !=
              nullptr);
    }
    // Everything arrives through pointers but images. The shadow map and the sky's light: set 0
    // (LitSet), read by the lit fragment shaders. Materials' textures and how they are read:
    // set 1 (rhi::TextureTable), read by all.
    REQUIRE(reflection->bindings.size() == 4);
    for (u32 i = 2; i < 4; ++i) {
        CHECK(reflection->bindings[i].set == 1);
        CHECK(reflection->bindings[i].binding == i - 2);
        CHECK(reflection->bindings[i].stages == VK_SHADER_STAGE_FRAGMENT_BIT);
    }
    for (u32 i = 0; i < 2; ++i) {
        CHECK(reflection->bindings[i].set == 0);
        CHECK(reflection->bindings[i].binding == i);
        CHECK(reflection->bindings[i].type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        CHECK(reflection->bindings[i].stages == VK_SHADER_STAGE_FRAGMENT_BIT);
    }
    // Vertices too: nothing is bound for a mesh.
    REQUIRE(reflection->find_entry_point("vs_shadow") != nullptr);
    CHECK(reflection->vertex_inputs.empty());
}
