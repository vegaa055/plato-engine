// Debug drawing: shapes, trails and how lines reach the GPU (no GPU needed).
#include <plato/platform/os.hpp>
#include <plato/render/debug_draw.hpp>
#include <plato/rhi/shader.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>

#include "debug_pass.hpp" // engine/render/src: internal to plato::render

using namespace plato;
using namespace plato::render;

namespace {

/// Every end of every line drawn with `depth`.
std::vector<dvec3> ends(const DebugDraw& draw, DepthTest depth = DepthTest::On) {
    std::vector<dvec3> points;
    for (const DebugLine& line : draw.lines(depth)) {
        points.push_back(line.a);
        points.push_back(line.b);
    }
    return points;
}

} // namespace

TEST_CASE("colours pack into 8 bits per channel, red lowest") {
    CHECK(pack_color(vec4(1, 0, 0, 1)) == 0xff0000ffU);
    CHECK(pack_color(vec4(0, 0, 1, 0.5F)) == 0x80ff0000U);
    CHECK(pack_color(vec4(2, -1, 0, 1)) == 0xff0000ffU); // clamped
    const vec4 back = unpack_color(pack_color(vec4(0.2F, 0.4F, 0.6F, 0.8F)));
    CHECK(back.r == doctest::Approx(0.2F).epsilon(0.01));
    CHECK(back.a == doctest::Approx(0.8F).epsilon(0.01));
}

TEST_CASE("lines go to the list of their depth test, and clear empties both") {
    DebugDraw draw;
    draw.line({0, 0, 0}, {1, 0, 0}, vec4(1));
    draw.line({0, 0, 0}, {0, 1, 0}, vec4(1), DepthTest::Off);
    draw.line({0, 0, 0}, {0, 0, 1}, vec4(1, 0, 0, 1), vec4(0, 0, 1, 1));
    CHECK(draw.lines(DepthTest::On).size() == 2);
    CHECK(draw.lines(DepthTest::Off).size() == 1);
    CHECK(draw.line_count() == 3);
    CHECK(draw.lines(DepthTest::On)[1].color_a == pack_color(vec4(1, 0, 0, 1)));
    CHECK(draw.lines(DepthTest::On)[1].color_b == pack_color(vec4(0, 0, 1, 1)));
    draw.clear();
    CHECK(draw.line_count() == 0);
}

TEST_CASE("polylines join points, closed ones back to the start") {
    DebugDraw draw;
    const dvec3 square[] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    draw.polyline(square, vec4(1));
    CHECK(draw.line_count() == 3);
    draw.polyline(square, vec4(1), true);
    CHECK(draw.line_count() == 7);
    CHECK(draw.lines(DepthTest::On).back().b == square[0]);
    draw.polyline(std::span(square, 1), vec4(1));
    CHECK(draw.line_count() == 7);
}

TEST_CASE("arrows: a shaft and four fins at the tip") {
    DebugDraw draw;
    const dvec3 from(1, 2, 3);
    const dvec3 to(1, 2, 13);
    draw.arrow(from, to, vec4(1));
    REQUIRE(draw.line_count() == 5);
    const auto lines = draw.lines(DepthTest::On);
    CHECK(lines[0].a == from);
    CHECK(lines[0].b == to);
    for (usize i = 1; i < 5; ++i) {
        CHECK(lines[i].a == to);
        // Each fin ends 2 m back (a fifth of 10 m) and 0.8 m out from the shaft.
        const dvec3 fin = lines[i].b;
        CHECK(fin.z == doctest::Approx(11.0));
        CHECK(glm::length(dvec2(fin.x - 1.0, fin.y - 2.0)) == doctest::Approx(0.8));
    }
    // Nothing for a zero-length arrow or a zero vector.
    draw.clear();
    draw.arrow(from, from, vec4(1));
    draw.vector(from, dvec3(0.0), 1.0, vec4(1));
    CHECK(draw.line_count() == 0);
    // A vector scaled by a time shows where it gets to.
    draw.vector(from, dvec3(0, 3, 0), 2.0, vec4(1));
    CHECK(draw.lines(DepthTest::On)[0].b == dvec3(1, 8, 3));
}

TEST_CASE("circles and spheres lie at their radius, in their planes") {
    DebugDraw draw;
    const dvec3 center(10, -5, 2);
    const dvec3 normal = glm::normalize(dvec3(1, 1, 0));
    draw.circle(center, normal, 3.0, vec4(1), 24);
    CHECK(draw.line_count() == 24);
    for (const dvec3& p : ends(draw)) {
        CHECK(glm::distance(p, center) == doctest::Approx(3.0));
        CHECK(glm::dot(p - center, normal) == doctest::Approx(0.0).epsilon(1e-9));
    }
    // Closed: the last segment ends where the first began.
    CHECK(glm::distance(draw.lines(DepthTest::On).back().b, draw.lines(DepthTest::On)[0].a) <
          1e-12);
    draw.clear();
    draw.sphere(center, 2.0, vec4(1), 16);
    CHECK(draw.line_count() == 48);
    for (const dvec3& p : ends(draw)) {
        CHECK(glm::distance(p, center) == doctest::Approx(2.0));
    }
    draw.clear();
    draw.circle(center, dvec3(0.0), 1.0, vec4(1));
    draw.circle(center, normal, 0.0, vec4(1));
    CHECK(draw.line_count() == 0);
}

TEST_CASE("boxes have 12 edges between their 8 corners") {
    DebugDraw draw;
    const dquat rotation = glm::angleAxis(0.6, glm::normalize(dvec3(1, 2, 3)));
    draw.box(dvec3(5, 0, 0), dvec3(1, 2, 3), rotation, vec4(1));
    REQUIRE(draw.line_count() == 12);
    for (const DebugLine& line : draw.lines(DepthTest::On)) {
        const f64 length = glm::distance(line.a, line.b);
        const bool edge = std::abs(length - 2.0) < 1e-9 || std::abs(length - 4.0) < 1e-9 ||
                          std::abs(length - 6.0) < 1e-9;
        CHECK(edge);
        const dvec3 local = glm::inverse(rotation) * (line.a - dvec3(5, 0, 0));
        CHECK(std::abs(local.x) == doctest::Approx(1.0));
        CHECK(std::abs(local.y) == doctest::Approx(2.0));
        CHECK(std::abs(local.z) == doctest::Approx(3.0));
    }
}

TEST_CASE("axes point along the rotated x, y and z in red, green and blue") {
    DebugDraw draw;
    const dquat rotation = glm::angleAxis(glm::radians(90.0), dvec3(0, 0, 1));
    draw.axes(dvec3(0.0), rotation, 2.0);
    REQUIRE(draw.line_count() == 15);
    const auto lines = draw.lines(DepthTest::On);
    CHECK(glm::distance(lines[0].b, dvec3(0, 2, 0)) < 1e-12); // x turned onto +y
    CHECK(lines[0].color_a == pack_color(debug_colors::x_axis));
    CHECK(glm::distance(lines[5].b, dvec3(-2, 0, 0)) < 1e-12);
    CHECK(lines[10].b == dvec3(0, 0, 2));
}

TEST_CASE("grids: 2n+1 lines each way, majors in their own colour") {
    DebugDraw draw;
    draw.grid(dvec3(0, 0, 7), {1, 0, 0}, {0, 1, 0}, 1.0, 10, debug_colors::grid, 5);
    CHECK(draw.line_count() == 2 * 21);
    usize majors = 0;
    for (const DebugLine& line : draw.lines(DepthTest::On)) {
        CHECK(line.a.z == 7.0);
        CHECK(std::abs(line.a.x) <= 10.0);
        CHECK(std::abs(line.a.y) <= 10.0);
        majors += line.color_a == pack_color(debug_colors::grid_major) ? 1U : 0U;
    }
    CHECK(majors == 2 * 5); // -10, -5, 0, 5, 10 each way
}

TEST_CASE("trails keep the newest points, spaced, and fade toward the oldest") {
    Trail trail(4, 0.5);
    CHECK(trail.capacity() == 4);
    CHECK(trail.add({0, 0, 0}));
    CHECK(!trail.add({0.2, 0, 0})); // too close to the newest
    CHECK(trail.add({1, 0, 0}));
    CHECK(trail.add({2, 0, 0}));
    CHECK(trail.add({3, 0, 0}));
    CHECK(trail.add({4, 0, 0})); // full: the oldest goes
    CHECK(trail.size() == 4);
    CHECK(trail[0] == dvec3(1, 0, 0));
    CHECK(trail.newest() == dvec3(4, 0, 0));

    DebugDraw draw;
    draw.trail(trail, vec4(1, 1, 1, 0.8F));
    REQUIRE(draw.line_count() == 3);
    const auto lines = draw.lines(DepthTest::On);
    CHECK(unpack_color(lines[0].color_a).a == 0.0F);
    CHECK(unpack_color(lines[2].color_b).a == doctest::Approx(0.8F).epsilon(0.01));
    CHECK(unpack_color(lines[1].color_a).a < unpack_color(lines[1].color_b).a);
    trail.clear();
    CHECK(trail.empty());
    draw.clear();
    draw.trail(trail, vec4(1));
    CHECK(draw.line_count() == 0);
}

TEST_CASE("line ends reach the GPU camera-relative: an AU away loses nothing") {
    DebugDraw draw;
    const dvec3 camera(1.496e11, -3.0e10, 7.0e9);
    draw.line(camera + dvec3(0.25, 0.0, -10.0), camera + dvec3(-0.125, 2.0, -10.0), vec4(1));
    draw.line(camera, camera + dvec3(0, 0, 1), vec4(1), DepthTest::Off);
    std::vector<DebugVertex> vertices;
    make_debug_vertices(draw.lines(DepthTest::On), camera, vertices);
    make_debug_vertices(draw.lines(DepthTest::Off), camera, vertices);
    REQUIRE(vertices.size() == 4);
    CHECK(vertices[0].position == vec3(0.25F, 0.0F, -10.0F));
    CHECK(vertices[1].position == vec3(-0.125F, 2.0F, -10.0F));
    CHECK(vertices[3].position == vec3(0.0F, 0.0F, 1.0F));
    CHECK(vertices[0].color == pack_color(vec4(1)));
}

TEST_CASE("perpendicular bases are orthonormal and right-handed") {
    for (const dvec3& axis : {dvec3(1, 0, 0), dvec3(0, 1, 0), dvec3(0, 0, -1),
                              glm::normalize(dvec3(1, 1, 1)), glm::normalize(dvec3(-3, 0.1, 2))}) {
        dvec3 u;
        dvec3 v;
        perpendicular_basis(axis, u, v);
        CHECK(glm::length(u) == doctest::Approx(1.0));
        CHECK(glm::length(v) == doctest::Approx(1.0));
        CHECK(glm::dot(u, v) == doctest::Approx(0.0).epsilon(1e-12));
        CHECK(glm::dot(u, axis) == doctest::Approx(0.0).epsilon(1e-12));
        CHECK(glm::dot(glm::cross(u, v), axis) == doctest::Approx(1.0));
    }
}

TEST_CASE("debug.slang reads its vertices through a pointer: 80 bytes of constants") {
    const auto path = executable_directory() / "shaders" / "debug.spv";
    if (!std::filesystem::exists(path)) {
        MESSAGE("no compiled shaders (no Vulkan SDK): skipped");
        return;
    }
    const auto code = rhi::load_spirv(path);
    REQUIRE(code);
    const auto reflection = rhi::reflect_spirv(*code);
    REQUIRE(reflection);
    CHECK(reflection->push_constants.size == sizeof(DebugConstants));
    CHECK(reflection->vertex_inputs.empty());
    CHECK(reflection->bindings.empty());
}
