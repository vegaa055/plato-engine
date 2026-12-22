// Terrain: the cube-sphere, surfaces from definitions, patches, and definitions as files.
#include <plato/core/file.hpp>
#include <plato/core/id.hpp>
#include <plato/core/jobs.hpp>
#include <plato/reflect/json.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/terrain/patch.hpp>
#include <plato/terrain/patch_queue.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <set>

#include "terrain_test.hpp"

using namespace plato;
using namespace plato::terrain;

namespace {

/// Directions all over the sphere, evenly enough.
std::vector<dvec3> directions(u32 count) {
    std::vector<dvec3> all;
    for (u32 i = 0; i < count; ++i) {
        const f64 y = 1.0 - 2.0 * (static_cast<f64>(i) + 0.5) / static_cast<f64>(count);
        const f64 turn = 2.399963229728653 * static_cast<f64>(i);
        const f64 r = std::sqrt(1.0 - y * y);
        all.emplace_back(r * std::cos(turn), y, r * std::sin(turn));
    }
    return all;
}

} // namespace

TEST_CASE("a patch's neighbour shares its edge exactly, over every edge of the cube") {
    constexpr i32 last = static_cast<i32>(patch_cells);
    for (const u32 level : {0U, 1U, 3U, 24U}) {
        const u32 side = 1U << level;
        const std::set<u32> places{0U, side / 2, side - 1};
        for (u32 face = 0; face < 6; ++face) {
            for (const u32 x : places) {
                for (const u32 y : places) {
                    const PatchKey key{.face = face, .level = level, .x = x, .y = y};
                    for (const PatchEdge edge : patch_edges) {
                        const PatchKey other = neighbour(key, edge);
                        CHECK(other.level == level);
                        CHECK(!(other == key));
                        // The neighbour has this patch across one of its edges...
                        u32 back = 0;
                        for (const PatchEdge theirs : patch_edges) {
                            back += neighbour(other, theirs) == key ? 1U : 0U;
                        }
                        CHECK(back == 1);
                        // ...and every vertex of ours along the edge, bit for bit.
                        const auto along = [&](const PatchKey& patch, PatchEdge which, i32 k) {
                            switch (which) {
                            case PatchEdge::MinX: return vertex_direction(patch, 0, k);
                            case PatchEdge::MaxX: return vertex_direction(patch, last, k);
                            case PatchEdge::MinY: return vertex_direction(patch, k, 0);
                            case PatchEdge::MaxY: break;
                            }
                            return vertex_direction(patch, k, last);
                        };
                        u32 shared = 0;
                        for (const PatchEdge theirs : patch_edges) {
                            if (!(neighbour(other, theirs) == key)) {
                                continue;
                            }
                            for (i32 k = 0; k <= last; ++k) {
                                const dvec3 mine = along(key, edge, k);
                                shared += mine == along(other, theirs, k) ||
                                                  mine == along(other, theirs, last - k)
                                              ? 1U
                                              : 0U;
                            }
                        }
                        CHECK(shared == patch_cells + 1);
                    }
                }
            }
        }
    }
}

TEST_CASE("a vertex beyond a patch's edge is the neighbour's own") {
    // On the last patch of a face, one step out: the first row of the next face's.
    for (u32 face = 0; face < 6; ++face) {
        const PatchKey key{.face = face, .level = 2, .x = 3, .y = 1};
        const PatchKey other = neighbour(key, PatchEdge::MaxX);
        REQUIRE(other.face != face);
        for (const i32 beyond : {1, 2}) {
            for (const i32 j : {0, 7, 32}) {
                const dvec3 out = vertex_direction(key, static_cast<i32>(patch_cells) + beyond, j);
                bool found = false;
                for (i32 b = 0; b <= static_cast<i32>(patch_cells) && !found; ++b) {
                    for (i32 a = 0; a <= static_cast<i32>(patch_cells) && !found; ++a) {
                        found = vertex_direction(other, a, b) == out;
                    }
                }
                CHECK(found);
            }
        }
    }
}

TEST_CASE("patches cover the sphere once, in squares of about one size") {
    f64 total = 0.0;
    f64 smallest = 1e9;
    f64 largest = 0.0;
    constexpr u32 side = 8;
    for (u32 face = 0; face < 6; ++face) {
        const FaceAxes& axes = face_axes(face);
        CHECK(glm::cross(dvec3(axes.first), dvec3(axes.second)) == dvec3(axes.outward));
        for (u32 y = 0; y < side; ++y) {
            for (u32 x = 0; x < side; ++x) {
                const PatchKey key{.face = face, .level = 3, .x = x, .y = y};
                f64 area = 0.0;
                for (i32 j = 0; j < 32; j += 4) {
                    for (i32 i = 0; i < 32; i += 4) {
                        const dvec3 a = vertex_direction(key, i, j);
                        const dvec3 b = vertex_direction(key, i + 4, j);
                        const dvec3 c = vertex_direction(key, i + 4, j + 4);
                        const dvec3 d = vertex_direction(key, i, j + 4);
                        const dvec3 normal = glm::cross(c - a, d - b) * 0.5;
                        CHECK(glm::dot(normal, a) > 0.0); // it faces outwards
                        area += glm::length(normal);
                    }
                }
                total += area;
                smallest = std::min(smallest, area);
                largest = std::max(largest, area);
            }
        }
    }
    CHECK(total == doctest::Approx(2.0 * tau).epsilon(0.002));
    CHECK(largest / smallest < 1.6);
}

TEST_CASE("keys: parents, children and packing") {
    const PatchKey key{.face = 4, .level = 5, .x = 21, .y = 10};
    std::set<u64> packed{key.packed()};
    for (u32 quarter = 0; quarter < 4; ++quarter) {
        CHECK(key.child(quarter).parent() == key);
        packed.insert(key.child(quarter).packed());
    }
    CHECK(packed.size() == 5);
}

TEST_CASE("the same definition gives the same ground, within its bounds") {
    const auto surface = Surface::create(small_planet());
    const auto again = Surface::create(small_planet());
    TerrainDef reseeded = small_planet();
    reseeded.seed = 99;
    const auto other = Surface::create(reseeded);
    REQUIRE((surface && again && other));
    u32 different = 0;
    f64 low = 1e9;
    f64 high = -1e9;
    for (const dvec3& direction : directions(4000)) {
        const f64 height = (*surface)->height(direction);
        CHECK(height == (*again)->height(direction));
        different += height != (*other)->height(direction) ? 1U : 0U;
        low = std::min(low, height);
        high = std::max(high, height);
    }
    CHECK(low >= (*surface)->lowest());
    CHECK(high <= (*surface)->highest());
    CHECK(high - low > 100.0); // there is some relief
    CHECK(different > 2000);
    CHECK(low == (*surface)->def().sea_level); // and some sea, which is flat
}

TEST_CASE("craters are bowls below the ground around them, with rims above it") {
    TerrainDef def;
    def.radius = 10000.0;
    def.layers = {{.kind = "craters", .feature = 4000.0, .height = 500.0, .octaves = 1}};
    const auto surface = Surface::create(def);
    REQUIRE(surface);
    f64 low = 0.0;
    f64 high = 0.0;
    u32 flat = 0;
    for (const dvec3& direction : directions(20000)) {
        const f64 height = (*surface)->height(direction);
        low = std::min(low, height);
        high = std::max(high, height);
        flat += height == 0.0 ? 1U : 0U;
    }
    CHECK(low < -200.0);
    CHECK(high > 30.0);
    CHECK(high < 250.0);
    CHECK(flat > 100); // between them, nothing
}

TEST_CASE("a heightmap: north up, longitude 0 at +z, exact at its own points, smooth between") {
    Heightmap map{.width = 8, .height = 4, .metres = std::vector<f32>(32, 100.0F)};
    // Uniform stays uniform, poles and the seam included.
    for (const dvec3& direction : directions(500)) {
        CHECK(map.sample(direction) == doctest::Approx(100.0));
    }
    // Row 1 is latitude 22.5 north; column 5 is longitude 67.5 east.
    map.metres[1 * 8 + 5] = 500.0F;
    const auto towards = [](f64 latitude, f64 longitude) {
        const f64 lat = glm::radians(latitude);
        const f64 lon = glm::radians(longitude);
        return dvec3(std::cos(lat) * std::sin(lon), std::sin(lat), std::cos(lat) * std::cos(lon));
    };
    CHECK(map.sample(towards(22.5, 67.5)) == doctest::Approx(500.0));
    CHECK(map.sample(towards(22.5, 22.5)) == doctest::Approx(100.0));
    CHECK(map.sample(towards(-22.5, 67.5)) == doctest::Approx(100.0));
    const f64 between = map.sample(towards(22.5, 45.0));
    CHECK(between > 250.0);
    CHECK(between < 400.0);
}

TEST_CASE("a heightmap's file is 16-bit little-endian numbers, exactly as many as it says") {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / std::format("plato-terrain-{}", Uuid::generate());
    std::filesystem::create_directories(folder);
    std::vector<std::byte> bytes;
    for (u32 i = 0; i < 8; ++i) {
        const u32 value = i == 3 ? 65535U : 0x0100U * i;
        bytes.push_back(static_cast<std::byte>(value & 0xFFU));
        bytes.push_back(static_cast<std::byte>(value >> 8U));
    }
    REQUIRE(files::write_bytes(folder / "heights.r16", bytes));
    TerrainDef def;
    def.heightmap = {.file = "heights.r16", .width = 4, .height = 2, .low = -10.0, .high = 90.0};
    const auto map = read_heightmap(def.heightmap, folder / "heights.r16");
    REQUIRE(map);
    CHECK(map->metres[0] == doctest::Approx(-10.0));
    CHECK(map->metres[3] == doctest::Approx(90.0));
    CHECK(map->metres[1] == doctest::Approx(-10.0 + 100.0 * 256.0 / 65535.0));
    CHECK(load_surface(def, folder / "planet.terrain.json"));
    def.heightmap.width = 6;
    CHECK(!load_surface(def, folder / "planet.terrain.json"));
    def.heightmap.file = "missing.r16";
    CHECK(!load_surface(def, folder / "planet.terrain.json"));
    CHECK(!Surface::create(def)); // it names a file, but no heights came
    std::filesystem::remove_all(folder);
}

TEST_CASE("definitions that make no sense are refused") {
    CHECK(TerrainDef{}.validate());
    CHECK(small_planet().validate());
    const auto refused = [](auto change) {
        TerrainDef def = small_planet();
        change(def);
        return !def.validate();
    };
    CHECK(refused([](TerrainDef& def) { def.radius = 0.0; }));
    CHECK(refused([](TerrainDef& def) { def.finest = 0.0; }));
    CHECK(refused([](TerrainDef& def) { def.layers[0].kind = "hills"; }));
    CHECK(refused([](TerrainDef& def) { def.layers[0].octaves = 0; }));
    CHECK(refused([](TerrainDef& def) { def.layers[0].height = def.radius; }));
    CHECK(refused([](TerrainDef& def) { std::ranges::reverse(def.colors); }));
    CHECK(refused([](TerrainDef& def) { def.steep_to = def.steep_from; }));
    CHECK(refused([](TerrainDef& def) { def.layers.resize(17); }));
}

TEST_CASE("a definition reads from JSON") {
    reflect::TypeRegistry types;
    REQUIRE(register_types(types));
    const auto def = reflect::from_json<TerrainDef>(types, R"({
        "$type": "plato.Terrain@1", "radius": 1000, "seed": 3,
        "layers": [ { "kind": "ridged", "feature": 200, "height": 50 } ],
        "colors": [ { "height": 0, "color": [0.1, 0.2, 0.3] } ] })");
    REQUIRE(def);
    CHECK(def->layers.size() == 1);
    CHECK(def->layers[0].kind == "ridged");
    CHECK(def->colors[0].color.b == doctest::Approx(0.3F));
    CHECK(
        !reflect::from_json<TerrainDef>(types, R"({ "$type": "plato.Terrain@1", "radius": -1 })"));
}

TEST_CASE("normals survive 32 bits") {
    for (const dvec3& direction : directions(3000)) {
        const dvec3 back = geometry::decode_normal(geometry::encode_normal(direction));
        CHECK(glm::length(back - direction) < 1e-4);
    }
    CHECK(geometry::decode_normal(geometry::encode_normal(dvec3(0.0))).y > 0.99);
}

TEST_CASE("a patch: on the ground, inside its bounds, its even vertices its parent's") {
    const auto surface = Surface::create(small_planet());
    REQUIRE(surface);
    const f64 unit = grid_unit(**surface);
    CHECK(((*surface)->def().radius + (*surface)->highest()) / unit <= 0x1.0p30);
    const PatchKey parent_key{.face = 1, .level = 2, .x = 2, .y = 1};
    const Patch parent = make_patch(**surface, parent_key);
    REQUIRE(parent.vertices.size() == geometry::patch_vertices);
    for (u32 quarter = 0; quarter < 4; ++quarter) {
        const PatchKey key = parent_key.child(quarter);
        const Patch patch = make_patch(**surface, key);
        for (u32 j = 0; j < geometry::patch_row; ++j) {
            for (u32 i = 0; i < geometry::patch_row; ++i) {
                const geometry::TerrainVertex& vertex = patch.vertices[j * geometry::patch_row + i];
                const dvec3 place = dvec3(vertex.position) * unit;
                const dvec3 up = vertex_direction(key, static_cast<i32>(i), static_cast<i32>(j));
                const f64 height = glm::length(place) - (*surface)->def().radius;
                CHECK(std::abs(height - (*surface)->height(up)) < 2.0 * unit + 1e-6);
                CHECK(glm::length(place - patch.bounds.centre) <= patch.bounds.radius + 2.0 * unit);
                CHECK(glm::length(place) <= patch.bounds.top + 2.0 * unit);
                CHECK(glm::dot(up, patch.bounds.direction) >= std::cos(patch.bounds.spread) - 1e-9);
                if (i % 2 == 0 && j % 2 == 0) {
                    const u32 at = (j / 2 + (quarter >> 1U) * 16) * geometry::patch_row + i / 2 +
                                   (quarter & 1U) * 16;
                    CHECK(vertex.position == parent.vertices[at].position);
                    CHECK(vertex.color == parent.vertices[at].color);
                    CHECK(vertex.coarse_normal == parent.vertices[at].normal);
                }
            }
        }
    }
}

TEST_CASE("patches that meet have the same normals along the edge") {
    const auto surface = Surface::create(small_planet());
    REQUIRE(surface);
    for (const u32 x : {1U, 3U}) { // inside a face, and over the cube's edge
        const PatchKey key{.face = 0, .level = 2, .x = x, .y = 2};
        const Patch mine = make_patch(**surface, key);
        const Patch theirs = make_patch(**surface, neighbour(key, PatchEdge::MaxX));
        for (u32 j = 0; j < geometry::patch_row; ++j) {
            const geometry::TerrainVertex& vertex =
                mine.vertices[j * geometry::patch_row + patch_cells];
            const auto same = std::ranges::find(theirs.vertices, vertex.position,
                                                &geometry::TerrainVertex::position);
            REQUIRE(same != theirs.vertices.end());
            CHECK(glm::length(geometry::decode_normal(same->normal) -
                              geometry::decode_normal(vertex.normal)) < 1e-4);
        }
    }
}

TEST_CASE("the queue makes patches on workers, and the same ones as without") {
    const auto surface = Surface::create(small_planet());
    REQUIRE(surface);
    JobSystem jobs({.worker_threads = 2});
    PatchQueue queue(&jobs);
    const PatchKey key{.face = 3, .level = 1, .x = 0, .y = 1};
    queue.submit(7, *surface, key);
    queue.submit(8, *surface, key.child(2));
    CHECK(queue.contains(7, key));
    CHECK(!queue.contains(8, key));
    queue.wait();
    auto made = queue.collect(1);
    REQUIRE(made.size() == 1);
    CHECK(made[0].owner == 7);
    CHECK(made[0].key == key);
    const Patch direct = make_patch(**surface, key);
    CHECK(std::ranges::equal(made[0].patch.vertices, direct.vertices, {},
                             &geometry::TerrainVertex::position,
                             &geometry::TerrainVertex::position));
    CHECK(queue.pending() == 1);
    CHECK(queue.collect(10).size() == 1);
    CHECK(queue.pending() == 0);
}
