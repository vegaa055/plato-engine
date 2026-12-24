// Rays through voxels in an octree (ADR 0045). geometry/octree.hpp says what one is, and its
// raycast() is march()'s twin.
module octree;

/// Must match geometry::OctreeNode (8 bytes).
public struct OctreeNode {
    public uint children; // bits 0-7: which octants hold something, 8-31: where the first is
    public uint color;
};

public static const uint most_levels = 16;

public struct OctreeHit {
    public float distance; // along the ray, in lengths of its direction
    public float3 normal;  // of the side it was entered through
    public uint color;
};

public float3 octree_color(uint color) {
    const float3 root =
        float3(float(color & 0xff), float((color >> 8) & 0xff), float((color >> 16) & 0xff)) / 255.0;
    return root * root;
}

uint octant_of(int3 voxel, uint level) {
    const uint3 half = (uint3(voxel) >> level) & 1;
    return half.x | (half.y << 1) | (half.z << 2);
}

int lowest(float3 v) {
    return v.x <= v.y && v.x <= v.z ? 0 : (v.y <= v.z ? 1 : 2);
}

/// The first of what is solid along origin + t * direction (voxels), from <= t <= to, or of what
/// is no larger than size + spread * t.
public bool march(OctreeNode* nodes, uint levels, float3 origin, float3 direction, float from,
                  float to, float size, float spread, out OctreeHit hit) {
    hit.distance = to;
    hit.normal = 0.0;
    hit.color = 0;
    // One that goes along a plane between voxels would never reach the next.
    const float3 d = select(abs(direction) < 1e-12, select(direction < 0.0, -1e-12, 1e-12), direction);
    const float3 inverse = 1.0 / d;
    const int side = 1 << levels;
    const float3 low = -origin * inverse;
    const float3 high = (float3(float(side)) - origin) * inverse;
    const float3 enters = min(low, high);
    const float3 leaves = max(low, high);
    int axis = lowest(-enters);
    float t = enters[axis];
    if (t < from) {
        t = from;
        axis = -1;
    }
    if (t > min(min(leaves.x, leaves.y), min(leaves.z, to))) {
        return false;
    }
    int3 voxel = clamp(int3(floor(origin + d * t)), int3(0), int3(side - 1));

    uint path[most_levels + 1]; // the nodes that hold it, by level
    path[levels] = 0;
    uint level = levels;
    const int most = 3 * side + 3;
    for (int step = 0; step < most; ++step) {
        uint at = path[level];
        const float enough = size + spread * t;
        for (;;) {
            const OctreeNode node = nodes[at];
            const uint mask = node.children & 0xff;
            if (mask == 0 || float(1u << level) <= enough) {
                hit.distance = t;
                if (axis >= 0) {
                    hit.normal[axis] = d[axis] > 0.0 ? -1.0 : 1.0;
                } else {
                    hit.normal = -normalize(direction); // it began in it
                }
                hit.color = node.color;
                return true;
            }
            --level;
            const uint octant = octant_of(voxel, level);
            if ((mask >> octant & 1) == 0) {
                break; // empty, all of this size
            }
            at += (node.children >> 8) + countbits(mask & ((1u << octant) - 1));
            path[level] = at;
        }
        const int3 first = (voxel >> level) << level;
        const int3 end = first + (1 << level);
        const float3 reached = (select(d > 0.0, float3(end), float3(first)) - origin) * inverse;
        axis = lowest(reached);
        t = max(t, reached[axis]);
        if (t > to) {
            return false;
        }
        // Along the axis it is certain which one is next; along the others it is still in this
        // one, whatever rounding makes of it.
        int3 next = clamp(int3(floor(origin + d * t)), first, end - 1);
        next[axis] = d[axis] > 0.0 ? end[axis] : first[axis] - 1;
        if (next[axis] < 0 || next[axis] >= side) {
            return false;
        }
        const int3 changed = voxel ^ next;
        level = uint(firstbithigh(uint(changed.x | changed.y | changed.z))) + 1;
        voxel = next;
    }
    return false;
}
