// Choosing patches: what is split, what is asked for, and that nothing drawn ever has a
// hole in it, whatever has and has not been made yet.
#include <plato/core/random.hpp>
#include <plato/terrain/patch_tree.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

#include "terrain_test.hpp"

using namespace plato;
using namespace plato::terrain;
using geometry::patch_row;
using geometry::TerrainVertex;

namespace {

/// Every patch made, kept from one test to the next: they are all of the same planet.
std::unordered_map<PatchKey, Patch, PatchKeyHash>& made_patches() {
    static std::unordered_map<PatchKey, Patch, PatchKeyHash> patches;
    return patches;
}

/// A planet, and the tree that chooses its patches.
struct Planet {
    std::shared_ptr<const Surface> surface;
    PatchTree tree;
    std::unordered_map<PatchKey, Patch, PatchKeyHash>& patches = made_patches();

    explicit Planet(f64 detail = 3.0)
        : surface(*Surface::create(small_planet()))
        , tree({.size = patch_size(*surface, 0),
                .deepest = finest_level(surface->def()),
                .lowest = surface->def().radius + surface->lowest(),
                .detail = detail}) {}

    void make(const PatchKey& key) {
        auto [entry, added] = patches.try_emplace(key);
        if (added) {
            entry->second = make_patch(*surface, key);
        }
        tree.insert(key, entry->second.bounds);
    }
    /// Until nothing more is wanted.
    const PatchSelection& settle(const Eye& eye) {
        while (true) {
            const PatchSelection& chosen = tree.select(eye);
            if (chosen.wanted.empty()) {
                return chosen;
            }
            const std::vector<PatchKey> wanted = chosen.wanted;
            for (const PatchKey& key : wanted) {
                make(key);
            }
        }
    }
    /// `metres` above the ground there, everything in view.
    [[nodiscard]] Eye above(const dvec3& direction, f64 metres) const {
        const dvec3 up = glm::normalize(direction);
        return {.position = up * (surface->def().radius + surface->height(up) + metres),
                .hide_beyond_horizon = false};
    }
};

struct PatchVertex {
    u32 x = 0;
    u32 y = 0;
};

/// terrain.slang's vs_main, as far as the place goes: the same sums in the same order.
vec3 drawn_vertex(const std::vector<TerrainVertex>& vertices, const PatchDraw& draw,
                  const PatchTree::Morph& range, const dvec3& eye, f64 unit, PatchVertex at) {
    const dvec3 whole = glm::round(eye / unit);
    const ivec3 camera(whole);
    const vec3 camera_low(eye - whole * unit);
    const auto unit32 = static_cast<f32>(unit);
    const auto place_of = [&](const TerrainVertex& v) {
        return vec3(v.position - camera) * unit32 - camera_low;
    };
    const u32 on = (at.x == 0 ? 1U : 0U) | (at.x == patch_cells ? 2U : 0U) | (at.y == 0 ? 4U : 0U) |
                   (at.y == patch_cells ? 8U : 0U);
    if ((on & draw.coarser & 3U) != 0) {
        at.y &= ~1U;
    }
    if ((on & draw.coarser & 12U) != 0) {
        at.x &= ~1U;
    }
    vec3 place = place_of(vertices[at.y * patch_row + at.x]);
    const auto start = static_cast<f32>(range.start);
    const auto end = static_cast<f32>(range.end);
    const f32 scale = end > start ? 1.0F / (end - start) : 0.0F;
    f32 morph = std::clamp((glm::length(place) - start) * scale, 0.0F, 1.0F);
    if ((on & draw.coarser) != 0) {
        morph = 1.0F;
    } else if ((on & draw.finer) != 0) {
        morph = 0.0F;
    }
    const u32 odd_x = at.x & 1U;
    const u32 odd_y = at.y & 1U;
    if (morph > 0.0F && (odd_x | odd_y) != 0) {
        const vec3 a = place_of(vertices[(at.y - odd_y) * patch_row + at.x - odd_x]);
        const vec3 b = place_of(vertices[(at.y + odd_y) * patch_row + at.x + odd_x]);
        const vec3 middle = (a + b) * 0.5F;
        place = place + (middle - place) * morph;
    }
    return place;
}

struct MeshCheck {
    u32 open_edges = 0; ///< sides of triangles without exactly one other against them
    i64 euler = 0;      ///< vertices - edges + faces: 2 for anything like a ball
    usize triangles = 0;
};

/// Everything the selection draws, as the GPU would place it. A point is its bits: the
/// smallest difference between two patches is a hole.
MeshCheck check_mesh(const Planet& planet, const PatchSelection& chosen, const Eye& eye) {
    using Point = std::array<u32, 3>;
    struct PointHash {
        usize operator()(const Point& p) const noexcept {
            return static_cast<usize>(hash_combine(hash_combine(p[0], p[1]), p[2]));
        }
    };
    std::unordered_map<Point, u32, PointHash> points;
    points.reserve(chosen.draws.size() * geometry::patch_vertices);
    std::vector<u64> sides; // from << 32 | to
    sides.reserve(chosen.draws.size() * geometry::patch_triangles * 3);
    MeshCheck result;
    const std::vector<u16> indices = geometry::patch_indices();
    const f64 unit = grid_unit(*planet.surface);
    for (const PatchDraw& draw : chosen.draws) {
        const std::vector<TerrainVertex>& vertices = planet.patches.at(draw.key).vertices;
        const PatchTree::Morph range = planet.tree.morph(draw.key.level);
        std::array<u32, geometry::patch_vertices> ids{};
        for (u32 v = 0; v < geometry::patch_vertices; ++v) {
            const vec3 place = drawn_vertex(vertices, draw, range, eye.position, unit,
                                            {v % patch_row, v / patch_row}) +
                               0.0F; // -0 is 0
            const Point point{std::bit_cast<u32>(place.x), std::bit_cast<u32>(place.y),
                              std::bit_cast<u32>(place.z)};
            ids[v] = points.try_emplace(point, static_cast<u32>(points.size())).first->second;
        }
        for (usize t = 0; t < indices.size(); t += 3) {
            const std::array<u32, 3> triangle{ids[indices[t]], ids[indices[t + 1]],
                                              ids[indices[t + 2]]};
            if (triangle[0] == triangle[1] || triangle[1] == triangle[2] ||
                triangle[2] == triangle[0]) {
                continue; // squashed flat on a coarser edge
            }
            ++result.triangles;
            for (usize side = 0; side < 3; ++side) {
                sides.push_back((u64{triangle[side]} << 32U) | triangle[(side + 1) % 3]);
            }
        }
    }
    // Each side once, and once the other way round: sorted, the two lists are the same and
    // nothing is in them twice.
    std::vector<u64> back;
    back.reserve(sides.size());
    for (const u64 side : sides) {
        back.push_back((side << 32U) | (side >> 32U));
    }
    std::ranges::sort(sides);
    std::ranges::sort(back);
    for (usize i = 0; i < sides.size(); ++i) {
        const bool twice = i > 0 && sides[i] == sides[i - 1];
        result.open_edges += twice || sides[i] != back[i] ? 1U : 0U;
    }
    result.euler = static_cast<i64>(points.size()) - static_cast<i64>(sides.size() / 2) +
                   static_cast<i64>(result.triangles);
    return result;
}

/// The patches drawn cover every face exactly once, and none meets one more than a level
/// away from its own.
void check_balance(const PatchSelection& chosen) {
    std::map<std::array<u32, 4>, const PatchDraw*> drawn;
    f64 covered = 0.0;
    for (const PatchDraw& draw : chosen.draws) {
        drawn[{draw.key.face, draw.key.level, draw.key.x, draw.key.y}] = &draw;
        covered += std::exp2(-2.0 * draw.key.level);
    }
    CHECK(covered == 6.0);
    u32 wrong = 0;
    for (const PatchDraw& draw : chosen.draws) {
        for (const PatchEdge edge : patch_edges) {
            const PatchKey across = neighbour(draw.key, edge);
            const auto has = [&](const PatchKey& key) {
                return drawn.contains({key.face, key.level, key.x, key.y});
            };
            const bool same = has(across);
            const bool coarser = across.level > 0 && has(across.parent());
            u32 finer = 0;
            for (u32 quarter = 0; quarter < 4; ++quarter) {
                finer += has(across.child(quarter)) ? 1U : 0U;
            }
            const bool says_coarser = (draw.coarser & edge_bit(edge)) != 0;
            const bool says_finer = (draw.finer & edge_bit(edge)) != 0;
            wrong += coarser != says_coarser || (finer >= 2) != says_finer ||
                             static_cast<u32>(same) + static_cast<u32>(coarser) +
                                     static_cast<u32>(finer >= 2) !=
                                 1
                         ? 1U
                         : 0U;
        }
    }
    CHECK(wrong == 0);
}

} // namespace

TEST_CASE("the drawn mesh is closed: no crack between any two patches") {
    for (const f64 detail : {least_detail, 3.0}) {
        Planet planet(detail);
        for (const auto& [direction, metres] :
             {std::pair{dvec3(1.0, 0.2, 0.1), 2.0},     // inside a face
              std::pair{dvec3(1.0, 1.0, 0.13), 5.0},    // over an edge of the cube
              std::pair{dvec3(1.0, 1.0, -1.0), 3.0},    // over a corner: three patches meet
              std::pair{dvec3(-0.4, -1.0, 0.7), 400.0}, // some way up
              std::pair{dvec3(0.1, 0.3, 1.0), 9000.0}}) {
            const Eye eye = planet.above(direction, metres);
            const PatchSelection& chosen = planet.settle(eye);
            check_balance(chosen);
            const MeshCheck mesh = check_mesh(planet, chosen, eye);
            CHECK(mesh.open_edges == 0);
            CHECK(mesh.euler == 2);
        }
    }
}

TEST_CASE("nor while patches are still being made, in whatever order they come") {
    Planet planet(least_detail);
    Pcg32 random(17);
    const Eye eye = planet.above(dvec3(1.0, 0.95, 0.9), 3.0);
    for (u32 face = 0; face < 6; ++face) {
        planet.make({.face = face, .level = 0, .x = 0, .y = 0});
    }
    u32 rounds = 0;
    while (true) {
        const PatchSelection& chosen = planet.tree.select(eye);
        check_balance(chosen);
        const MeshCheck mesh = check_mesh(planet, chosen, eye);
        CHECK(mesh.open_edges == 0);
        CHECK(mesh.euler == 2);
        ++rounds;
        if (chosen.wanted.empty()) {
            break;
        }
        // Any third of them, not the most needed.
        std::vector<PatchKey> wanted = chosen.wanted;
        for (usize left = wanted.size() / 3 + 1; left > 0; --left) {
            const auto pick = static_cast<isize>(random.below(static_cast<u32>(wanted.size())));
            planet.make(wanted[static_cast<usize>(pick)]);
            wanted.erase(wanted.begin() + pick);
        }
    }
    CHECK(rounds > 8);
}

TEST_CASE("patches near the eye are split to the finest, far ones hardly") {
    Planet planet;
    const Eye eye = planet.above(dvec3(0.0, 0.1, 1.0), 2.0);
    const PatchSelection& chosen = planet.settle(eye);
    CHECK(chosen.deepest == planet.tree.desc().deepest);
    CHECK(patch_size(*planet.surface, chosen.deepest) / patch_cells <= 10.0);
    for (const PatchDraw& draw : chosen.draws) {
        const PatchBounds& bounds = planet.patches.at(draw.key).bounds;
        const f64 distance = glm::length(bounds.centre - eye.position) - bounds.radius;
        // As fine as its distance asks for, or the finest there is. (Balance never held one
        // back here: detail 3 is enough that neighbours differ by a level at most.)
        CHECK((draw.key.level == chosen.deepest ||
               distance >= 3.0 * patch_size(*planet.surface, draw.key.level)));
    }
    // The other side of the planet is still whole faces, or nearly.
    const auto behind = std::ranges::find_if(
        chosen.draws, [](const PatchDraw& draw) { return draw.key.face == 5; });
    REQUIRE(behind != chosen.draws.end());
    CHECK(behind->key.level <= 2);
}

TEST_CASE("changing level changes nothing: a patch has its parent's shape when it takes over") {
    const Planet planet;
    const PatchTree& tree = planet.tree;
    CHECK(tree.morph(0).end == 0.0);
    for (u32 level = 1; level <= tree.desc().deepest; ++level) {
        const PatchTree::Morph morph = tree.morph(level);
        const f64 size = patch_size(*planet.surface, level);
        // The parent splits nearer than detail times its size: beyond, all blended.
        CHECK(morph.end == doctest::Approx(tree.desc().detail * 2.0 * size));
        // This one splits nearer than detail times its own: by then none of it is blended.
        const f64 farthest = tree.desc().detail * size + 1.6 * size;
        CHECK(morph.start >= farthest - 1e-6);
        CHECK(morph.start < morph.end);
    }
}

TEST_CASE("what the planet hides is not drawn, and nothing that can be seen is left out") {
    Planet planet;
    Pcg32 random(4);
    for (const f64 metres : {2.0, 150.0, 5000.0}) {
        Eye eye = planet.above(dvec3(0.3, 1.0, -0.2), metres);
        eye.hide_beyond_horizon = true;
        const PatchSelection& chosen = planet.settle(eye);
        CHECK(chosen.beyond_horizon > 0);
        std::set<u64> drawn;
        for (const PatchDraw& draw : chosen.draws) {
            drawn.insert(draw.key.packed());
        }
        // Any place on the ground that a clear line reaches is in some patch drawn.
        u32 seen = 0;
        u32 missing = 0;
        for (u32 i = 0; i < 1500; ++i) {
            const PatchKey key{
                .face = random.below(6), .level = 6, .x = random.below(64), .y = random.below(64)};
            const dvec3 up = vertex_direction(key, 16, 16);
            const f64 radius = planet.surface->def().radius;
            const dvec3 place = up * (radius + planet.surface->height(up));
            bool clear = true;
            for (u32 step = 1; step < 100 && clear; ++step) {
                const dvec3 at = glm::mix(eye.position, place, static_cast<f64>(step) / 100.0);
                const f64 out = glm::length(at);
                clear = out > radius + planet.surface->height(at / out);
            }
            if (!clear) {
                continue;
            }
            ++seen;
            PatchKey covering = key;
            bool found = drawn.contains(covering.packed());
            while (!found && covering.level > 0) {
                covering = covering.parent();
                found = drawn.contains(covering.packed());
            }
            // Finer patches than level 6 cover it by their own ancestors.
            for (const PatchDraw& draw : chosen.draws) {
                PatchKey above = draw.key;
                while (above.level > key.level) {
                    above = above.parent();
                }
                found = found || above == key;
            }
            missing += found ? 0U : 1U;
        }
        CHECK(missing == 0);
        if (metres > 1000.0) {
            CHECK(seen > 100);
        }
    }
}

TEST_CASE("the view's sides leave out what is not in front, but still keep it ready") {
    Planet planet;
    const Eye all = planet.above(dvec3(0.0, 0.0, 1.0), 50.0);
    const usize everywhere = planet.settle(all).draws.size();
    // Looking along +x, from over +z.
    const dquat orientation = glm::angleAxis(-pi / 2.0, dvec3(0.0, 1.0, 0.0));
    Eye eye = Eye::looking(all.position, orientation, glm::radians(60.0), 16.0 / 9.0);
    eye.hide_beyond_horizon = false;
    const PatchSelection& chosen = planet.tree.select(eye);
    CHECK(chosen.wanted.empty()); // turning the head asks for nothing new
    CHECK(chosen.draws.size() + chosen.off_screen == everywhere);
    CHECK(chosen.draws.size() < everywhere / 2);
    CHECK(!chosen.draws.empty());
    for (const PatchDraw& draw : chosen.draws) {
        const PatchBounds& bounds = planet.patches.at(draw.key).bounds;
        CHECK(bounds.centre.x - eye.position.x > -bounds.radius);
    }
}

TEST_CASE("wanted: whole faces first, then the coarsest-looking") {
    Planet planet;
    const Eye eye = planet.above(dvec3(0.0, 0.0, 1.0), 10.0);
    CHECK(planet.tree.select(eye).wanted.size() == 6);
    CHECK(planet.tree.select(eye).draws.empty());
    for (u32 face = 0; face < 6; ++face) {
        planet.make({.face = face, .level = 0, .x = 0, .y = 0});
    }
    const PatchSelection& chosen = planet.tree.select(eye);
    REQUIRE(chosen.wanted.size() >= 4);
    for (u32 i = 0; i < 4; ++i) {
        CHECK(chosen.wanted[i].parent() == PatchKey{.face = 4, .level = 0, .x = 0, .y = 0});
    }
}

TEST_CASE("trimming forgets the longest unused, and never what is in use") {
    Planet planet;
    const Eye here = planet.above(dvec3(0.0, 0.0, 1.0), 5.0);
    planet.settle(here);
    const usize one = planet.tree.size();
    const Eye there = planet.above(dvec3(0.0, 0.0, -1.0), 5.0);
    const usize drawn = planet.settle(there).draws.size();
    const usize both = planet.tree.size();
    REQUIRE(both > one);
    CHECK(planet.tree.trim(both).empty());

    const std::vector<PatchKey> gone = planet.tree.trim(both - 10);
    CHECK(gone.size() == 10);
    for (const PatchKey& key : gone) {
        CHECK(!planet.tree.contains(key));
        // No orphan is left that could never be reached.
        for (u32 quarter = 0; quarter < 4; ++quarter) {
            CHECK(!planet.tree.contains(key.child(quarter)));
        }
    }
    // All it can: what is in use, and the whole faces, stay.
    CHECK(!planet.tree.trim(0).empty());
    CHECK(planet.tree.size() >= drawn);
    CHECK(planet.tree.select(there).draws.size() == drawn);
    CHECK(planet.tree.select(there).wanted.empty());
    CHECK(!planet.tree.select(here).wanted.empty());
}
