#include <plato/geometry/terrain_patch.hpp>

#include <algorithm>
#include <cmath>

namespace plato::geometry {

u32 encode_normal(const dvec3& normal) noexcept {
    const f64 sum = std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z);
    if (!(sum > 0.0)) {
        return encode_normal(dvec3(0.0, 1.0, 0.0));
    }
    dvec2 p(normal.x / sum, normal.y / sum);
    if (normal.z < 0.0) {
        // The lower half folds over the diagonals.
        p = dvec2((1.0 - std::abs(p.y)) * (p.x >= 0.0 ? 1.0 : -1.0),
                  (1.0 - std::abs(p.x)) * (p.y >= 0.0 ? 1.0 : -1.0));
    }
    const auto pack = [](f64 value) {
        return static_cast<u32>(std::lround((std::clamp(value, -1.0, 1.0) * 0.5 + 0.5) * 65535.0));
    };
    return pack(p.x) | (pack(p.y) << 16U);
}

dvec3 decode_normal(u32 packed) noexcept {
    const dvec2 p(static_cast<f64>(packed & 0xFFFFU) / 65535.0 * 2.0 - 1.0,
                  static_cast<f64>(packed >> 16U) / 65535.0 * 2.0 - 1.0);
    dvec3 n(p.x, p.y, 1.0 - std::abs(p.x) - std::abs(p.y));
    const f64 fold = std::max(-n.z, 0.0);
    n.x += n.x >= 0.0 ? -fold : fold;
    n.y += n.y >= 0.0 ? -fold : fold;
    return glm::normalize(n);
}

std::vector<u16> patch_indices() {
    std::vector<u16> indices;
    indices.reserve(usize{patch_triangles} * 3);
    for (u32 j = 0; j < patch_cells; ++j) {
        for (u32 i = 0; i < patch_cells; ++i) {
            const u32 a = j * patch_row + i;
            const u32 b = a + 1;
            const u32 c = b + patch_row;
            const u32 d = a + patch_row;
            for (const u32 index : {a, b, c, a, c, d}) {
                indices.push_back(static_cast<u16>(index));
            }
        }
    }
    return indices;
}

} // namespace plato::geometry
