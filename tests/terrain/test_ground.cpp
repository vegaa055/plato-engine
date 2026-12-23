// The ground to stand on (ADR 0039): finding patches, their triangles, how fast it rises.
#include <plato/core/random.hpp>
#include <plato/geometry/terrain_patch.hpp>
#include <plato/terrain/ground.hpp>
#include <plato/terrain/patch.hpp>
#include <plato/terrain/surface_library.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <set>

#include "terrain_test.hpp"

using namespace plato;
using namespace plato::terrain;

TEST_CASE("patch_at undoes vertex_direction, at every level and on every face") {
    Pcg32 random(1);
    for (int n = 0; n < 20'000; ++n) {
        const u32 level = static_cast<u32>(random.uniform(0.0, 24.0));
        const f64 side = std::exp2(level);
        const PatchKey key{.face = static_cast<u32>(random.uniform(0.0, 6.0)),
                           .level = level,
                           .x = static_cast<u32>(random.uniform(0.0, side)),
                           .y = static_cast<u32>(random.uniform(0.0, side))};
        const auto i = static_cast<i32>(random.uniform(1.0, 32.0));
        const auto j = static_cast<i32>(random.uniform(1.0, 32.0));
        const PatchKey found = patch_at(vertex_direction(key, i, j), level);
        CAPTURE(level);
        REQUIRE(found == key);
    }
}

TEST_CASE("patches_near: every patch within reach, few beyond, across edges and corners") {
    const auto surface = Surface::create(small_planet());
    REQUIRE(surface);
    const u32 level = finest_level((*surface)->def());
    const f64 size = patch_size(**surface, level);
    Pcg32 random(2);
    std::vector<PatchKey> keys;
    for (int n = 0; n < 300; ++n) {
        dvec3 direction = random.unit_vector();
        if (n % 3 == 0) { // about a corner of the cube, where three patches meet
            direction = glm::normalize(dvec3(1, 1, 1) + 0.05 * direction);
        }
        const f64 reach = random.uniform(1.0, 3.0 * size);
        REQUIRE(patches_near(**surface, direction, reach, level, 4096, keys));
        CHECK(keys.front() == patch_at(direction, level));
        std::set<u64> found;
        for (const PatchKey& key : keys) {
            found.insert(key.packed());
        }
        CHECK(found.size() == keys.size());
        const f64 widest = (reach + 3.0 * size) / size;
        CHECK(static_cast<f64>(keys.size()) < 4.0 * widest * widest);
        // Points all over the disc are in a patch found.
        const dvec3 side = glm::normalize(glm::cross(direction, random.unit_vector()));
        const dvec3 other = glm::cross(direction, side);
        for (int k = 0; k < 40; ++k) {
            const f64 angle = random.uniform(0.0, tau);
            const f64 out = reach * std::sqrt(random.uniform(0.0, 1.0)) / 3700.0;
            const dvec3 at = glm::normalize(
                direction + out * (std::cos(angle) * side + std::sin(angle) * other));
            REQUIRE(found.contains(patch_at(at, level).packed()));
        }
    }
    CHECK(!patches_near(**surface, dvec3(0, 0, 1), 10.0 * size, level, 20, keys));
    CHECK(keys.size() == 20);
}

TEST_CASE("a ground mesh is the drawn patch's triangles, with the neighbours' beyond its edges") {
    const auto surface = Surface::create(small_planet());
    REQUIRE(surface);
    const u32 level = finest_level((*surface)->def());
    const std::vector<u16> drawn = geometry::patch_indices();
    for (const PatchKey key : {PatchKey{.face = 0, .level = level, .x = 3, .y = 5},
                               PatchKey{.face = 4, .level = level, .x = 0, .y = 0}}) {
        const GroundMesh mesh = make_ground_mesh(**surface, key);
        const Patch patch = make_patch(**surface, key);
        const f64 unit = grid_unit(**surface);
        REQUIRE(mesh.own == geometry::patch_triangles);
        CHECK(mesh.indices.size() == 3 * (mesh.own + 4 * 2 * geometry::patch_cells));
        for (usize i = 0; i < drawn.size(); ++i) {
            const dvec3 solid = mesh.origin + dvec3(mesh.vertices[mesh.indices[i]]);
            const dvec3 seen = dvec3(patch.vertices[drawn[i]].position) * unit;
            REQUIRE(glm::length(solid - seen) < unit + 4e-5); // floats, hundreds of metres from it
        }
        const auto corner = [&](usize i) {
            return mesh.origin + dvec3(mesh.vertices[mesh.indices[i]]);
        };
        const f64 cell = patch_size(**surface, level) / geometry::patch_cells;
        for (usize i = 0; i < mesh.indices.size(); i += 3) {
            const dvec3 a = corner(i);
            const dvec3 normal = glm::cross(corner(i + 1) - a, corner(i + 2) - a);
            REQUIRE(glm::dot(normal, a) > 0.0); // from outside, the rim's too
            REQUIRE(glm::length(corner(i + 1) - a) < 6.0 * cell);
        }
        // The rim's vertices are the neighbour's own.
        const GroundMesh beyond = make_ground_mesh(**surface, neighbour(key, PatchEdge::MinX));
        usize shared = 0;
        for (usize i = usize{mesh.own} * 3; i < mesh.indices.size(); ++i) {
            for (const vec3& v : beyond.vertices) {
                if (glm::length(beyond.origin + dvec3(v) - corner(i)) < 1e-3) {
                    ++shared;
                    break;
                }
            }
        }
        CHECK(shared >= 6 * geometry::patch_cells);
    }
}

TEST_CASE("the ground rises no faster than it says") {
    const auto surface = Surface::create(small_planet());
    REQUIRE(surface);
    const Surface& s = **surface;
    Pcg32 random(3);
    f64 nearest = 0.0; // to breaking it
    for (int n = 0; n < 200'000; ++n) {
        const f64 distance = std::exp2(random.uniform(-3.0, 9.0));
        const dvec3 from = random.unit_vector();
        const dvec3 to =
            glm::normalize(from + distance / s.def().radius *
                                      glm::normalize(glm::cross(from, random.unit_vector())));
        const f64 rose = std::abs(s.height(to) - s.height(from));
        nearest = std::max(nearest, rose / s.rise(distance));
    }
    MESSAGE("at most ", nearest, " of the bound");
    CHECK(nearest < 1.0);
    CHECK(s.rise(0.0) == 0.0);
    CHECK(s.rise(10.0) < s.rise(20.0));
    CHECK(s.rise(1e9) <= s.highest() - s.lowest());
}

TEST_CASE("the library hands out the surface in use, and makes a new one for a new version") {
    SurfaceLibrary library;
    const auto one = library.get("small", 1, small_planet(), {});
    REQUIRE(one);
    CHECK(*library.get("small", 1, small_planet(), {}) == *one);
    CHECK(*library.get("small", 2, small_planet(), {}) != *one);
    TerrainDef bad = small_planet();
    bad.radius = -1.0;
    CHECK(!library.get("small", 3, bad, {}));
}
