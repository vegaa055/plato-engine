// Mesh data and the mesh pass's per-instance maths (no GPU needed).
#include <plato/core/units.hpp>
#include <plato/render/camera.hpp>
#include <plato/render/mesh.hpp>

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

} // namespace

TEST_CASE("boxes: 24 flat vertices, triangles wound counter-clockwise from outside") {
    const vec3 half(1.0F, 2.0F, 0.5F);
    const MeshData box = make_box(half, vec3(0.5F));
    REQUIRE(box.vertices.size() == 24);
    REQUIRE(box.indices.size() == 36);
    CHECK(std::ranges::all_of(box.indices, [](u32 i) { return i < 24; }));

    for (const Vertex& v : box.vertices) {
        CHECK(glm::length(v.normal) == doctest::Approx(1.0F));
        CHECK(std::abs(v.position.x) == doctest::Approx(half.x));
        CHECK(std::abs(v.position.y) == doctest::Approx(half.y));
        CHECK(std::abs(v.position.z) == doctest::Approx(half.z));
        // On the face its normal says it is on.
        CHECK(glm::dot(v.position, v.normal) > 0.0F);
        CHECK(v.color == vec3(0.5F));
    }
    for (usize t = 0; t < box.indices.size(); t += 3) {
        const Vertex& a = box.vertices[box.indices[t]];
        const Vertex& b = box.vertices[box.indices[t + 1]];
        const Vertex& c = box.vertices[box.indices[t + 2]];
        // Counter-clockwise seen from outside: (b - a) x (c - a) points outward.
        const vec3 geometric =
            glm::normalize(glm::cross(b.position - a.position, c.position - a.position));
        CHECK(glm::dot(geometric, a.normal) == doctest::Approx(1.0F));
        CHECK(a.normal == b.normal);
        CHECK(a.normal == c.normal);
    }
}

TEST_CASE("boxes take a colour per face") {
    const vec3 colors[6] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {0, 1, 1}, {1, 0, 1}};
    const MeshData box = make_box(vec3(1.0F), colors);
    // +x, -x, +y, -y, +z, -z, four vertices each.
    CHECK(box.vertices[0].normal == vec3(1, 0, 0));
    CHECK(box.vertices[0].color == colors[0]);
    CHECK(box.vertices[20].normal == vec3(0, 0, -1));
    CHECK(box.vertices[20].color == colors[5]);
}

TEST_CASE("faces toward the camera are front faces after projection") {
    // The whole chain the GPU sees: object -> camera-relative world -> view -> clip,
    // with the projection's y flip. Faces the camera can see must have positive
    // Vulkan area (kept by back-face culling); faces turned away, negative.
    const MeshData box = make_box(vec3(1.0F), vec3(1.0F));
    Camera camera;
    FreeFlyController controller;
    const MeshInstance instance{.position = dvec3(29.0, 20.0, 50.0),
                                .orientation = glm::angleAxis(0.7, glm::normalize(dvec3(1, 2, 3))),
                                .scale = dvec3(1.0, 1.5, 0.75)};
    // Beyond the box on all three of its own axes (half extents 1, 1.5, 0.75), so three
    // faces face the camera and three face away.
    camera.position = instance.position + instance.orientation * dvec3(2.0, 3.0, 2.5);
    controller.look_at(camera, instance.position);
    const MeshConstants constants =
        make_mesh_constants(instance, camera, camera.projection(16.0F / 9.0F));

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
            const vec4 clip = constants.clip_from_object * vec4(p, 1.0F);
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

    const mat4 projection = at_origin.projection(1.0F);
    const MeshConstants a = make_mesh_constants(near_origin, at_origin, projection);
    const MeshConstants b = make_mesh_constants(far_instance, far_away, projection);
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            CHECK(b.clip_from_object[column][row] ==
                  doctest::Approx(a.clip_from_object[column][row]));
        }
    }
}

TEST_CASE("normals stay perpendicular to surfaces under non-uniform scale") {
    const MeshInstance instance{.orientation = glm::angleAxis(0.785, dvec3(0.0, 0.0, 1.0)),
                                .scale = dvec3(4.0, 1.0, 1.0)};
    const Camera camera;
    const MeshConstants constants = make_mesh_constants(instance, camera, mat4(1.0F));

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
