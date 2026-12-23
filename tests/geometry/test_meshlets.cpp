// Meshlets: the same triangles in small pieces, whose spheres and cones tell the truth.
#include <plato/core/random.hpp>
#include <plato/geometry/asteroid.hpp>
#include <plato/geometry/meshlets.hpp>
#include <plato/geometry/primitives.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

using namespace plato;
using namespace plato::geometry;

namespace {

/// Every triangle, its corners turned so that the smallest index is first, sorted.
std::vector<std::array<u32, 3>> triangles_of(const MeshData& mesh) {
    std::vector<std::array<u32, 3>> result;
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        std::array<u32, 3> t{mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
        std::ranges::rotate(t, std::ranges::min_element(t));
        result.push_back(t);
    }
    std::ranges::sort(result);
    return result;
}

std::vector<std::pair<std::string, MeshData>> meshes() {
    std::vector<std::pair<std::string, MeshData>> result;
    result.emplace_back("smooth ball",
                        make_icosphere(vec3(3.0F, 2.0F, 2.0F), 4, vec3(1.0F), Shading::Smooth));
    result.emplace_back("flat ball", make_icosphere(vec3(1.0F), 4, vec3(1.0F), Shading::Flat));
    result.emplace_back("cylinder",
                        make_cylinder(vec3(1.0F, 4.0F, 1.0F), 300, vec3(1.0F), Shading::Flat));
    result.emplace_back("rock", make_asteroid(vec3(40.0F, 28.0F, 32.0F), 4, {.seed = 7}, vec3(1.0F),
                                              Shading::Flat));
    return result;
}

} // namespace

TEST_CASE("meshlets have the mesh's triangles, each once, in turn") {
    for (auto& [name, mesh] : meshes()) {
        CAPTURE(name);
        const auto before = triangles_of(mesh);
        const std::vector<Meshlet> meshlets = build_meshlets(mesh);
        CHECK(meshlets.size() > 1);
        CHECK(triangles_of(mesh) == before);
        u32 next = 0;
        for (const Meshlet& meshlet : meshlets) {
            CHECK(meshlet.first_index == next);
            CHECK(meshlet.index_count > 0);
            CHECK(meshlet.index_count % 3 == 0);
            CHECK(meshlet.index_count <= 3 * max_meshlet_triangles);
            next += meshlet.index_count;
        }
        CHECK(next == mesh.indices.size());
    }
}

TEST_CASE("a meshlet's sphere holds it, and its cone never hides a front face") {
    Pcg32 random(11);
    for (auto& [name, mesh] : meshes()) {
        CAPTURE(name);
        const std::vector<Meshlet> meshlets = build_meshlets(mesh);
        const auto corner = [&](u32 i) { return mesh.vertices[mesh.indices[i]].position; };
        f32 farthest = 0.0F; // outside its sphere
        u32 turned_away = 0;
        u32 wrong = 0;
        std::vector<vec3> eyes;
        for (int e = 0; e < 60; ++e) {
            eyes.emplace_back(dvec3{random.uniform(-60.0, 60.0), random.uniform(-60.0, 60.0),
                                    random.uniform(-60.0, 60.0)});
        }
        for (const Meshlet& m : meshlets) {
            for (u32 i = m.first_index; i < m.first_index + m.index_count; ++i) {
                farthest = std::max(farthest, glm::distance(corner(i), m.centre) / m.radius);
            }
            for (const vec3& eye : eyes) {
                const vec3 to = m.centre - eye;
                if (glm::dot(to, m.cone_axis) < m.cone_cutoff * glm::length(to) + m.radius) {
                    continue;
                }
                ++turned_away;
                for (u32 i = m.first_index; i < m.first_index + m.index_count; i += 3) {
                    const vec3 a = corner(i);
                    const vec3 normal = glm::cross(corner(i + 1) - a, corner(i + 2) - a);
                    wrong += glm::dot(normal, eye - a) > 1e-4F * glm::length(normal) ? 1U : 0U;
                }
            }
        }
        CHECK(farthest <= 1.0001F);
        CHECK(wrong == 0);
        CHECK(turned_away > 0); // or this shows nothing
    }
}

TEST_CASE("a small mesh is one meshlet, as it was; a broken one has none") {
    MeshData box = make_box(vec3(2.0F), vec3(1.0F));
    const std::vector<u32> indices = box.indices;
    const std::vector<Meshlet> one = build_meshlets(box);
    REQUIRE(one.size() == 1);
    CHECK(box.indices == indices);
    CHECK(one[0].index_count == indices.size());
    CHECK(one[0].cone_cutoff >= 1.0F); // some side of a box always faces you

    MeshData none;
    CHECK(build_meshlets(none).empty());
    MeshData part = make_box(vec3(1.0F), vec3(1.0F));
    part.indices.pop_back();
    CHECK(build_meshlets(part).empty());
    MeshData out = make_box(vec3(1.0F), vec3(1.0F));
    out.indices[4] = static_cast<u32>(out.vertices.size());
    CHECK(build_meshlets(out).empty());
}
