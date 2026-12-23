#include <plato/core/jobs.hpp>
#include <plato/geometry/terrain_patch.hpp>
#include <plato/terrain/ground.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace plato::terrain {

namespace {

/// Undoes on_sphere for a face: the (a, b) whose direction has the components (x, y) along
/// the face's axes.
dvec2 to_face(f64 x, f64 y) noexcept {
    // With p = a^2 and q = b^2: 2 x^2 = p (1 - q / 3) and 2 y^2 = q (1 - p / 3). Without
    // p that is a quadratic in q, whose smaller root is written so that none of it cancels.
    const f64 u = 2.0 * x * x;
    const f64 v = 2.0 * y * y;
    const f64 sum = 3.0 - u + v;
    const f64 root = std::sqrt(std::max(sum * sum - 12.0 * v, 0.0));
    const f64 q = std::clamp(6.0 * v / (sum + root), 0.0, 1.0);
    const f64 p = std::clamp(u / (1.0 - q / 3.0), 0.0, 1.0);
    return {std::copysign(std::sqrt(p), x), std::copysign(std::sqrt(q), y)};
}

} // namespace

PatchKey patch_at(const dvec3& direction, u32 level) noexcept {
    PatchKey key{.face = 0, .level = level, .x = 0, .y = 0};
    f64 most = -2.0;
    for (u32 face = 0; face < 6; ++face) {
        const f64 out = glm::dot(direction, dvec3(face_axes(face).outward));
        if (out > most) {
            most = out;
            key.face = face;
        }
    }
    const FaceAxes& axes = face_axes(key.face);
    const dvec2 at =
        to_face(glm::dot(direction, dvec3(axes.first)), glm::dot(direction, dvec3(axes.second)));
    const f64 side = std::exp2(static_cast<f64>(level));
    const auto place = [&](f64 c) {
        return static_cast<u32>(std::clamp(std::floor((c + 1.0) * 0.5 * side), 0.0, side - 1.0));
    };
    key.x = place(at.x);
    key.y = place(at.y);
    return key;
}

bool patches_near(const Surface& surface, const dvec3& direction, f64 reach, u32 level, usize most,
                  std::vector<PatchKey>& out) {
    out.clear();
    // On the unit sphere, by chords: `reach` is at its widest where the ground is lowest.
    const f64 around = reach / (surface.def().radius + surface.lowest());
    const auto touches = [&](const PatchKey& key) {
        constexpr auto cells = static_cast<i32>(patch_cells);
        const dvec3 middle = vertex_direction(key, cells / 2, cells / 2);
        f64 widest = 0.0;
        for (const auto& [i, j] : std::array{std::pair{0, 0}, std::pair{cells, 0},
                                             std::pair{0, cells}, std::pair{cells, cells}}) {
            widest = std::max(widest, glm::length(vertex_direction(key, i, j) - middle));
        }
        return glm::length(middle - direction) <= around + 1.01 * widest;
    };
    // Outwards from the patch below, across edges.
    std::unordered_set<PatchKey, PatchKeyHash> seen;
    out.push_back(patch_at(direction, level));
    seen.insert(out.front());
    for (usize next = 0; next < out.size(); ++next) {
        for (const PatchEdge edge : patch_edges) {
            const PatchKey beyond = neighbour(out[next], edge);
            if (!seen.insert(beyond).second || !touches(beyond)) {
                continue;
            }
            if (out.size() >= most) {
                return false;
            }
            out.push_back(beyond);
        }
    }
    return true;
}

GroundMesh make_ground_mesh(const Surface& surface, const PatchKey& key, JobSystem* jobs) {
    constexpr auto cells = static_cast<i32>(patch_cells);
    constexpr i32 row = cells + 3; // one vertex beyond every edge
    const f64 radius = surface.def().radius;
    const auto place = [&](i32 i, i32 j) {
        const dvec3 direction = vertex_direction(key, i, j);
        return direction * (radius + surface.height(direction));
    };
    const auto outside = [](i32 k) { return k < 0 || k > cells; };

    GroundMesh mesh;
    mesh.origin = place(cells / 2, cells / 2);
    mesh.vertices.resize(static_cast<usize>(row * row));
    auto make_rows = [&](u32 begin, u32 end, u32 /*thread*/) {
        for (auto j = static_cast<i32>(begin); j < static_cast<i32>(end); ++j) {
            for (i32 i = 0; i < row; ++i) {
                // Nothing uses the corners beyond (three patches meet at a cube's corner).
                if (!outside(i - 1) || !outside(j - 1)) {
                    mesh.vertices[static_cast<usize>(j * row + i)] =
                        vec3(place(i - 1, j - 1) - mesh.origin);
                }
            }
        }
    };
    if (jobs != nullptr) {
        jobs->parallel_for(row, 2, make_rows);
    } else {
        make_rows(0, row, 0);
    }
    mesh.indices.reserve(6 * static_cast<usize>((cells + 4) * cells));
    const auto square = [&](i32 i, i32 j) {
        const auto at = [&](i32 a, i32 b) { return static_cast<u32>((b + 1) * row + a + 1); };
        // Cut along (i, j)-(i + 1, j + 1), as geometry::patch_indices cuts what is drawn.
        for (const u32 index :
             {at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j), at(i + 1, j + 1), at(i, j + 1)}) {
            mesh.indices.push_back(index);
        }
    };
    for (i32 j = 0; j < cells; ++j) {
        for (i32 i = 0; i < cells; ++i) {
            square(i, j);
        }
    }
    mesh.own = static_cast<u32>(mesh.indices.size() / 3);
    for (i32 k = 0; k < cells; ++k) {
        square(-1, k);
        square(cells, k);
        square(k, -1);
        square(k, cells);
    }
    return mesh;
}

} // namespace plato::terrain
