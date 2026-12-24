#include <plato/geometry/octree.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace plato::geometry {

namespace {

/// Of `voxel` in the node that is one level above `level`.
u32 octant_of(ivec3 voxel, u32 level) noexcept {
    const uvec3 half = (uvec3(voxel) >> level) & 1U;
    return half.x | (half.y << 1U) | (half.z << 2U);
}

/// Where the child in `octant` is, after its parent. It must be there.
u32 child_offset(const OctreeNode& node, u32 octant) noexcept {
    const u32 before = node.mask() & ((1U << octant) - 1U);
    return node.offset() + static_cast<u32>(std::popcount(before));
}

int lowest(const vec3& v) noexcept {
    if (v.x <= v.y && v.x <= v.z) {
        return 0;
    }
    return v.y <= v.z ? 1 : 2;
}

} // namespace

u32 encode_octree_color(const vec3& color) noexcept {
    const auto part = [](f32 v) {
        return static_cast<u32>(std::lround(std::sqrt(std::clamp(v, 0.0F, 1.0F)) * 255.0F));
    };
    return part(color.r) | (part(color.g) << 8U) | (part(color.b) << 16U);
}

vec3 decode_octree_color(u32 color) noexcept {
    const vec3 root =
        vec3(uvec3(color & 0xFFU, (color >> 8U) & 0xFFU, (color >> 16U) & 0xFFU)) / 255.0F;
    return root * root;
}

const OctreeNode* Octree::find(ivec3 voxel) const noexcept {
    if (nodes.empty() || glm::any(glm::lessThan(voxel, ivec3(0))) ||
        glm::any(glm::greaterThanEqual(voxel, ivec3(side())))) {
        return nullptr;
    }
    const OctreeNode* node = nodes.data();
    for (u32 level = levels; !node->solid();) {
        --level;
        const u32 octant = octant_of(voxel, level);
        if ((node->mask() >> octant & 1U) == 0) {
            return nullptr;
        }
        node += child_offset(*node, octant);
    }
    return node;
}

std::optional<OctreeHit> raycast(const Octree& octree, const vec3& origin, const vec3& direction,
                                 f32 from, f32 to, const OctreeDetail& detail) noexcept {
    if (octree.nodes.empty()) {
        return std::nullopt;
    }
    // One that goes along a plane between voxels would never reach the next.
    vec3 d = direction;
    for (int a = 0; a < 3; ++a) {
        if (std::abs(d[a]) < 1e-12F) {
            d[a] = std::copysign(1e-12F, d[a]);
        }
    }
    const vec3 inverse = 1.0F / d;
    const i32 side = octree.side();
    const vec3 low = -origin * inverse;
    const vec3 high = (vec3(static_cast<f32>(side)) - origin) * inverse;
    const vec3 enters = glm::min(low, high);
    const vec3 leaves = glm::max(low, high);
    const int last_entered = lowest(-enters);
    f32 t = enters[last_entered];
    int axis = last_entered; // that it last went into another node along
    if (t < from) {
        t = from;
        axis = -1;
    }
    if (t > std::min({leaves.x, leaves.y, leaves.z, to})) {
        return std::nullopt;
    }
    ivec3 voxel = glm::clamp(ivec3(glm::floor(origin + d * t)), ivec3(0), ivec3(side - 1));

    std::array<u32, Octree::most_levels + 1> path{}; // the nodes that hold it, by level
    u32 level = octree.levels;
    // Every step goes on along an axis, and never back.
    for (i32 step = 0; step < 3 * side + 3; ++step) {
        u32 at = path[level];
        const f32 enough = detail.size + detail.spread * t;
        for (;;) {
            const OctreeNode& node = octree.nodes[at];
            if (node.solid() || static_cast<f32>(1U << level) <= enough) {
                OctreeHit hit{.distance = t, .normal = ivec3(0), .color = node.color};
                if (axis >= 0) {
                    hit.normal[axis] = d[axis] > 0.0F ? -1 : 1;
                }
                return hit;
            }
            --level;
            const u32 octant = octant_of(voxel, level);
            if ((node.mask() >> octant & 1U) == 0) {
                break; // empty, all of this size
            }
            at += child_offset(node, octant);
            path[level] = at;
        }
        const ivec3 first = (voxel >> ivec3(static_cast<i32>(level)))
                            << ivec3(static_cast<i32>(level));
        const ivec3 end = first + (i32{1} << level);
        const vec3 planes = glm::mix(vec3(first), vec3(end), glm::greaterThan(d, vec3(0.0F)));
        const vec3 reached = (planes - origin) * inverse;
        axis = lowest(reached);
        t = std::max(t, reached[axis]);
        if (t > to) {
            return std::nullopt;
        }
        // Along the axis it is certain which one is next; along the others it is still in this
        // one, whatever rounding makes of it.
        ivec3 next = glm::clamp(ivec3(glm::floor(origin + d * t)), first, end - 1);
        next[axis] = d[axis] > 0.0F ? end[axis] : first[axis] - 1;
        if (next[axis] < 0 || next[axis] >= side) {
            return std::nullopt;
        }
        const ivec3 changed = voxel ^ next;
        level =
            static_cast<u32>(std::bit_width(static_cast<u32>(changed.x | changed.y | changed.z)));
        voxel = next;
    }
    return std::nullopt;
}

} // namespace plato::geometry
