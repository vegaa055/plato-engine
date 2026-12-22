#include <plato/terrain/patch.hpp>

#include <algorithm>
#include <cmath>

namespace plato::terrain {

using geometry::patch_row;
using geometry::TerrainVertex;

f64 grid_unit(const Surface& surface) noexcept {
    const f64 reach = surface.def().radius + std::max(surface.highest(), 0.0);
    return std::exp2(std::ceil(std::log2(reach / 0x1.0p30)));
}

f64 patch_size(const Surface& surface, u32 level) noexcept {
    return surface.def().radius * (pi / 2.0) / static_cast<f64>(u64{1} << level);
}

u32 finest_level(const TerrainDef& def) noexcept {
    const f64 widest = def.radius * (pi / 2.0) / patch_cells;
    const f64 levels = std::ceil(std::log2(widest / def.finest));
    return static_cast<u32>(std::clamp(levels, 0.0, static_cast<f64>(deepest_level)));
}

Patch make_patch(const Surface& surface, const PatchKey& key) {
    // The patch and two vertices beyond every edge: the neighbours' own, so a normal on the
    // edge comes out the same from both sides.
    constexpr i32 border = 2;
    constexpr i32 cells = static_cast<i32>(patch_cells);
    constexpr i32 row = cells + 1 + 2 * border;
    struct Sample {
        dvec3 place{0.0};
        f64 ground = 0.0;
    };
    std::vector<Sample> samples(static_cast<usize>(row * row));
    const auto at = [&](i32 i, i32 j) -> Sample& {
        return samples[static_cast<usize>((j + border) * row + i + border)];
    };
    const TerrainDef& def = surface.def();
    const auto outside = [](i32 k) { return k < 0 || k > cells; };
    for (i32 j = -border; j <= cells + border; ++j) {
        for (i32 i = -border; i <= cells + border; ++i) {
            if (outside(i) && outside(j)) {
                continue; // the corners beyond: nothing asks
            }
            const dvec3 direction = vertex_direction(key, i, j);
            const f64 ground = surface.ground(direction);
            const f64 height = def.sea ? std::max(ground, def.sea_level) : ground;
            at(i, j) = {.place = direction * (def.radius + height), .ground = ground};
        }
    }

    const auto normal = [&](i32 i, i32 j, i32 step) {
        return glm::cross(at(i + step, j).place - at(i - step, j).place,
                          at(i, j + step).place - at(i, j - step).place);
    };
    const f64 unit = grid_unit(surface);
    Patch patch;
    patch.vertices.reserve(geometry::patch_vertices);
    PatchBounds& bounds = patch.bounds;
    bounds.centre = at(cells / 2, cells / 2).place;
    bounds.direction = glm::normalize(bounds.centre);
    f64 lowest_cosine = 1.0;
    for (i32 j = 0; j <= cells; ++j) {
        for (i32 i = 0; i <= cells; ++i) {
            const Sample& sample = at(i, j);
            const f64 out = glm::length(sample.place);
            const dvec3 direction = sample.place / out;
            const dvec3 grid = glm::round(sample.place / unit);
            TerrainVertex vertex{.position = ivec3(grid),
                                 .normal = geometry::encode_normal(normal(i, j, 1)),
                                 .coarse_normal = 0,
                                 .color = surface.color(direction, sample.ground)};
            if (i % 2 == 0 && j % 2 == 0) {
                vertex.coarse_normal = geometry::encode_normal(normal(i, j, 2));
            }
            patch.vertices.push_back(vertex);
            bounds.radius = std::max(bounds.radius, glm::length(sample.place - bounds.centre));
            bounds.top = std::max(bounds.top, out);
            lowest_cosine = std::min(lowest_cosine, glm::dot(direction, bounds.direction));
        }
    }
    bounds.spread = std::acos(std::clamp(lowest_cosine, -1.0, 1.0));
    // What finer patches add between these vertices.
    bounds.top += surface.unresolved(patch_size(surface, key.level) / patch_cells);
    return patch;
}

} // namespace plato::terrain
