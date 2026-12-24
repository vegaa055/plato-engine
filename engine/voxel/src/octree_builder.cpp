#include <plato/core/jobs.hpp>
#include <plato/core/profile.hpp>
#include <plato/voxel/mesher.hpp>
#include <plato/voxel/octree_builder.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <unordered_set>

namespace plato::voxel {

namespace {

using geometry::Octree;
using geometry::OctreeNode;

constexpr vec3 missing_color{1.0F, 0.0F, 1.0F};
constexpr u32 chunk_levels = 5;
static_assert(1 << chunk_levels == chunk_size);

/// What is in a cube of voxels.
struct Cube {
    enum class Kind : u8 { Empty, Solid, Mixed };
    vec3 color{0.0F}; ///< summed over the open sides of its voxels
    u32 sides = 0;    ///< how many those are
    VoxelId id = 0;   ///< if solid: of all voxels in it that can be seen, or else of any
    Kind kind = Kind::Empty;
};

ivec3 octant(u32 index) noexcept {
    return {static_cast<i32>(index & 1U), static_cast<i32>((index >> 1U) & 1U),
            static_cast<i32>((index >> 2U) & 1U)};
}

Cube join(const std::array<const Cube*, 8>& parts) noexcept {
    Cube all;
    bool solid = true;
    bool empty = true;
    const Cube* seen = nullptr; // one that decides the colour
    bool alike = true;
    for (const Cube* part : parts) {
        all.color += part->color;
        all.sides += part->sides;
        solid = solid && part->kind == Cube::Kind::Solid;
        empty = empty && part->kind == Cube::Kind::Empty;
        if (part->sides > 0) {
            alike = alike && (seen == nullptr || seen->id == part->id);
            seen = seen == nullptr ? part : seen;
        }
    }
    all.kind = empty ? Cube::Kind::Empty : solid && alike ? Cube::Kind::Solid : Cube::Kind::Mixed;
    all.id = seen != nullptr ? seen->id : parts[0]->id;
    return all;
}

/// The cubes of a chunk that are 2^level voxels across, x fastest.
struct Layer {
    i32 side = 0;
    std::vector<Cube> cubes;

    explicit Layer(i32 across)
        : side(across)
        , cubes(static_cast<usize>(across * across * across)) {}
    [[nodiscard]] Cube& at(ivec3 p) noexcept {
        return cubes[static_cast<usize>(p.x + side * (p.y + side * p.z))];
    }
    [[nodiscard]] const Cube& at(ivec3 p) const noexcept {
        return cubes[static_cast<usize>(p.x + side * (p.y + side * p.z))];
    }
};

template <class F>
void for_each_cell(i32 side, F&& fn) {
    for (i32 z = 0; z < side; ++z) {
        for (i32 y = 0; y < side; ++y) {
            for (i32 x = 0; x < side; ++x) {
                fn(ivec3(x, y, z));
            }
        }
    }
}

u32 average(const vec3& color, u32 sides, const vec3& otherwise) noexcept {
    return geometry::encode_octree_color(sides > 0 ? color / static_cast<f32>(sides) : otherwise);
}

/// Bits of x, y and z in turn: sorts chunks into the order of their octants, on every level.
u64 morton(uvec3 p) noexcept {
    u64 code = 0;
    for (u32 bit = 0; bit < 21; ++bit) {
        for (u32 axis = 0; axis < 3; ++axis) {
            code |= u64{(p[static_cast<int>(axis)] >> bit) & 1U} << (bit * 3 + axis);
        }
    }
    return code;
}

} // namespace

OctreeBuilder::Part OctreeBuilder::make_part(const VoxelVolume& volume, ivec3 chunk,
                                             std::span<const vec3> colors) {
    PLATO_PROFILE_ZONE("Make octree part");
    Part part;
    const auto* entry = volume.find(chunk);
    if (entry == nullptr || (entry->chunk.uniform() && entry->chunk.get_index(0) == empty_voxel)) {
        return part;
    }
    const auto color_of = [&colors](VoxelId id) {
        return id < colors.size() ? colors[id] : missing_color;
    };
    const ChunkNeighborhood around = ChunkNeighborhood::gather(volume, chunk);
    std::vector<Layer> layers; // from single voxels to the whole chunk
    layers.emplace_back(chunk_size);
    for_each_cell(chunk_size, [&](ivec3 p) {
        const VoxelId id = around.at(p);
        if (id == empty_voxel) {
            return;
        }
        u32 sides = 0;
        for (int axis = 0; axis < 3; ++axis) {
            ivec3 step(0);
            step[axis] = 1;
            sides += (around.at(p + step) == empty_voxel ? 1U : 0U) +
                     (around.at(p - step) == empty_voxel ? 1U : 0U);
        }
        layers[0].at(p) = {.color = color_of(id) * static_cast<f32>(sides),
                           .sides = sides,
                           .id = id,
                           .kind = Cube::Kind::Solid};
    });
    for (u32 level = 1; level <= chunk_levels; ++level) {
        Layer above(chunk_size >> level);
        const Layer& below = layers.back();
        for_each_cell(above.side, [&](ivec3 p) {
            std::array<const Cube*, 8> parts{};
            for (u32 i = 0; i < 8; ++i) {
                parts[i] = &below.at(p * 2 + octant(i));
            }
            above.at(p) = join(parts);
        });
        layers.push_back(std::move(above));
    }

    const Cube& whole = layers.back().at(ivec3(0));
    if (whole.kind == Cube::Kind::Empty) {
        return part;
    }
    part.color = whole.color;
    part.sides = whole.sides;
    part.nodes.emplace_back();
    // Nodes whose place is known, but not yet what is in them.
    struct Open {
        u32 node = 0;
        u32 level = 0;
        ivec3 at{0};
    };
    std::vector<Open> open{{.node = 0, .level = chunk_levels}};
    while (!open.empty()) {
        const Open next = open.back();
        open.pop_back();
        const Cube& cube = layers[next.level].at(next.at);
        if (cube.kind == Cube::Kind::Solid) {
            part.nodes[next.node] = {.children = 0,
                                     .color = geometry::encode_octree_color(color_of(cube.id))};
            continue;
        }
        const auto first = static_cast<u32>(part.nodes.size());
        u32 mask = 0;
        for (u32 i = 0; i < 8; ++i) {
            const ivec3 at = next.at * 2 + octant(i);
            if (layers[next.level - 1].at(at).kind != Cube::Kind::Empty) {
                mask |= 1U << i;
                open.push_back({.node = static_cast<u32>(part.nodes.size()),
                                .level = next.level - 1,
                                .at = at});
                part.nodes.emplace_back();
            }
        }
        part.nodes[next.node] = {.children = mask | (first - next.node) << 8U,
                                 .color = average(cube.color, cube.sides, color_of(cube.id))};
    }
    return part;
}

usize OctreeBuilder::update(const VoxelVolume& volume, std::span<const ivec3> changed,
                            std::span<const vec3> colors, JobSystem* jobs) {
    std::unordered_set<ivec3, ChunkHash> again;
    for (const ivec3 chunk : changed) {
        if (volume.find(chunk) != nullptr) {
            again.insert(chunk);
        }
    }
    std::erase_if(parts_, [&](const auto& part) { return volume.find(part.first) == nullptr; });
    for (const auto& [chunk, entry] : volume.chunks()) {
        if (!parts_.contains(chunk)) {
            again.insert(chunk);
        }
    }
    const std::vector<ivec3> chunks(again.begin(), again.end());
    std::vector<Part> made(chunks.size());
    auto make = [&](u32 begin, u32 end, u32 /*thread*/) {
        for (u32 i = begin; i < end; ++i) {
            made[i] = make_part(volume, chunks[i], colors);
        }
    };
    if (jobs != nullptr) {
        jobs->parallel_for(static_cast<u32>(chunks.size()), 1, make);
    } else {
        make(0, static_cast<u32>(chunks.size()), 0);
    }
    for (usize i = 0; i < chunks.size(); ++i) {
        parts_.insert_or_assign(chunks[i], std::move(made[i]));
    }
    return chunks.size();
}

Result<VolumeOctree> OctreeBuilder::assemble() const {
    PLATO_PROFILE_ZONE("Assemble octree");
    struct Placed {
        u64 code = 0;
        const Part* part = nullptr;
    };
    std::vector<Placed> placed;
    ivec3 low(std::numeric_limits<i32>::max());
    ivec3 high(std::numeric_limits<i32>::min());
    usize count = 0;
    for (const auto& [chunk, part] : parts_) {
        if (!part.nodes.empty()) {
            low = glm::min(low, chunk);
            high = glm::max(high, chunk);
            count += part.nodes.size();
        }
    }
    VolumeOctree result;
    if (count == 0) {
        return result;
    }
    const glm::i64vec3 across = glm::i64vec3(high) - glm::i64vec3(low);
    const auto widest = static_cast<u64>(std::max({across.x, across.y, across.z}));
    const auto levels = static_cast<u32>(std::bit_width(widest));
    if (chunk_levels + levels > Octree::most_levels) {
        return plato::fail(ErrorCode::InvalidArgument,
                           "voxels {} chunks apart are too far from each other for one octree",
                           widest + 1);
    }
    for (const auto& [chunk, part] : parts_) {
        if (!part.nodes.empty()) {
            placed.push_back({.code = morton(uvec3(chunk - low)), .part = &part});
        }
    }
    std::ranges::sort(placed, {}, &Placed::code);

    result.origin = chunk_origin(low);
    result.octree.levels = chunk_levels + levels;
    std::vector<OctreeNode>& nodes = result.octree.nodes;
    nodes.reserve(count + count / 4 + levels + 1);
    nodes.emplace_back();
    bool too_far = false;
    struct Seen {
        vec3 color{0.0F};
        u32 sides = 0;
    };
    // Fills node `at`, which holds the chunks in `range`, `level` levels above single ones.
    const auto fill = [&](auto& self, u32 at, std::span<const Placed> range, u32 level) -> Seen {
        const auto first = static_cast<u32>(nodes.size());
        too_far = too_far || first - at > OctreeNode::most_offset;
        if (level == 0) {
            // The part as it is, but its root goes to where that has its place.
            const Part& part = *range.front().part;
            OctreeNode root = part.nodes.front();
            if (!root.solid()) {
                root.children = root.mask() | (first + root.offset() - 1 - at) << 8U;
            }
            nodes[at] = root;
            nodes.insert(nodes.end(), part.nodes.begin() + 1, part.nodes.end());
            return {.color = part.color, .sides = part.sides};
        }
        std::array<std::span<const Placed>, 8> split;
        u32 mask = 0;
        usize taken = 0;
        for (u32 i = 0; i < 8; ++i) {
            const usize begin = taken;
            while (taken < range.size() && ((range[taken].code >> ((level - 1) * 3)) & 7U) == i) {
                ++taken;
            }
            split[i] = range.subspan(begin, taken - begin);
            if (!split[i].empty()) {
                mask |= 1U << i;
                nodes.emplace_back();
            }
        }
        Seen all;
        u32 child = first;
        for (const auto& part : split) {
            if (!part.empty()) {
                const Seen seen = self(self, child++, part, level - 1);
                all.color += seen.color;
                all.sides += seen.sides;
            }
        }
        nodes[at] = {.children = mask | (first - at) << 8U,
                     .color = average(all.color, all.sides, vec3(0.5F))};
        return all;
    };
    fill(fill, 0, placed, levels);
    if (too_far) {
        return plato::fail(ErrorCode::InvalidArgument, "{} nodes are too many for one octree",
                           nodes.size());
    }
    return result;
}

} // namespace plato::voxel
