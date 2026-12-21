#include <plato/voxel/volume.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace plato::voxel {

namespace {

i32 floor_div(i32 a, i32 b) noexcept {
    const i32 q = a / b;
    return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}

i32 floor_mod(i32 a, i32 b) noexcept {
    const i32 r = a % b;
    return r < 0 ? r + b : r;
}

i32 floor_to_int(f64 v) noexcept {
    return static_cast<i32>(std::floor(v));
}

} // namespace

usize ChunkHash::operator()(const ivec3& c) const noexcept {
    // Large odd multipliers (from the "Optimized Spatial Hashing" paper) mixed by xor.
    const auto x = static_cast<u64>(static_cast<u32>(c.x)) * 73856093ULL;
    const auto y = static_cast<u64>(static_cast<u32>(c.y)) * 19349663ULL;
    const auto z = static_cast<u64>(static_cast<u32>(c.z)) * 83492791ULL;
    return x ^ y ^ z;
}

ivec3 chunk_of(ivec3 voxel) noexcept {
    return {floor_div(voxel.x, chunk_size), floor_div(voxel.y, chunk_size),
            floor_div(voxel.z, chunk_size)};
}

ivec3 local_of(ivec3 voxel) noexcept {
    return {floor_mod(voxel.x, chunk_size), floor_mod(voxel.y, chunk_size),
            floor_mod(voxel.z, chunk_size)};
}

VoxelVolume::VoxelVolume(f64 voxel_size)
    : voxel_size_(voxel_size > 0.0 ? voxel_size : 1.0) {}

VoxelId VoxelVolume::get(ivec3 voxel) const noexcept {
    const auto found = chunks_.find(chunk_of(voxel));
    return found == chunks_.end() ? empty_voxel : found->second.chunk.get(local_of(voxel));
}

void VoxelVolume::mark_dirty(ivec3 voxel) {
    const ivec3 chunk = chunk_of(voxel);
    const ivec3 local = local_of(voxel);
    dirty_.insert(chunk);
    for (int axis = 0; axis < 3; ++axis) {
        if (local[axis] == 0) {
            ivec3 neighbour = chunk;
            --neighbour[axis];
            dirty_.insert(neighbour);
        } else if (local[axis] == chunk_size - 1) {
            ivec3 neighbour = chunk;
            ++neighbour[axis];
            dirty_.insert(neighbour);
        }
    }
}

bool VoxelVolume::set(ivec3 voxel, VoxelId id) {
    const ivec3 chunk = chunk_of(voxel);
    auto found = chunks_.find(chunk);
    if (found == chunks_.end()) {
        if (id == empty_voxel) {
            return false; // missing chunks are empty already
        }
        found = chunks_.emplace(chunk, Entry{}).first;
    }
    if (!found->second.chunk.set(local_of(voxel), id)) {
        return false;
    }
    found->second.revision = next_revision_++;
    mark_dirty(voxel);
    return true;
}

u32 VoxelVolume::fill_sphere(dvec3 center, f64 radius, VoxelId id) {
    if (!(radius > 0.0)) {
        return 0;
    }
    const ivec3 min(floor_to_int(center.x - radius), floor_to_int(center.y - radius),
                    floor_to_int(center.z - radius));
    const ivec3 max(floor_to_int(center.x + radius), floor_to_int(center.y + radius),
                    floor_to_int(center.z + radius));
    const f64 radius2 = radius * radius;
    u32 changed = 0;
    for (i32 z = min.z; z <= max.z; ++z) {
        for (i32 y = min.y; y <= max.y; ++y) {
            for (i32 x = min.x; x <= max.x; ++x) {
                const dvec3 offset = dvec3(x, y, z) + 0.5 - center;
                if (glm::dot(offset, offset) <= radius2 && set({x, y, z}, id)) {
                    ++changed;
                }
            }
        }
    }
    return changed;
}

u32 VoxelVolume::fill_box(ivec3 min, ivec3 max, VoxelId id) {
    u32 changed = 0;
    for (i32 z = min.z; z <= max.z; ++z) {
        for (i32 y = min.y; y <= max.y; ++y) {
            for (i32 x = min.x; x <= max.x; ++x) {
                changed += set({x, y, z}, id) ? 1U : 0U;
            }
        }
    }
    return changed;
}

void VoxelVolume::put_chunk(ivec3 chunk, Chunk data) {
    Entry& entry = chunks_[chunk];
    entry.chunk = std::move(data);
    entry.revision = next_revision_++;
    dirty_.insert(chunk);
    for (int axis = 0; axis < 3; ++axis) {
        for (const int step : {-1, 1}) {
            ivec3 neighbour = chunk;
            neighbour[axis] += step;
            dirty_.insert(neighbour);
        }
    }
}

const VoxelVolume::Entry* VoxelVolume::find(ivec3 chunk) const noexcept {
    const auto found = chunks_.find(chunk);
    return found == chunks_.end() ? nullptr : &found->second;
}

usize VoxelVolume::prune() {
    const usize removed = std::erase_if(chunks_, [](auto& item) {
        Chunk& chunk = item.second.chunk;
        if (chunk.empty()) {
            return true;
        }
        chunk.compact();
        return false;
    });
    if (removed > 0) {
        ++next_revision_;
    }
    return removed;
}

void VoxelVolume::clear() {
    for (const auto& [chunk, entry] : chunks_) {
        dirty_.insert(chunk);
    }
    if (!chunks_.empty()) {
        ++next_revision_;
    }
    chunks_.clear();
}

std::optional<RayHit> VoxelVolume::raycast(dvec3 origin, dvec3 direction, f64 max_distance) const {
    const f64 length = glm::length(direction);
    if (!(length > 0.0) || !(max_distance >= 0.0) || chunks_.empty()) {
        return std::nullopt;
    }
    const dvec3 dir = direction / length;
    ivec3 voxel(floor_to_int(origin.x), floor_to_int(origin.y), floor_to_int(origin.z));
    ivec3 step{0};
    dvec3 next{std::numeric_limits<f64>::infinity()};  // t at the next boundary per axis
    dvec3 delta{std::numeric_limits<f64>::infinity()}; // t across one voxel per axis
    for (int axis = 0; axis < 3; ++axis) {
        if (dir[axis] > 0.0) {
            step[axis] = 1;
            delta[axis] = 1.0 / dir[axis];
            next[axis] = (std::floor(origin[axis]) + 1.0 - origin[axis]) * delta[axis];
        } else if (dir[axis] < 0.0) {
            step[axis] = -1;
            delta[axis] = -1.0 / dir[axis];
            next[axis] = (origin[axis] - std::floor(origin[axis])) * delta[axis];
        }
    }
    ivec3 normal{0};
    f64 t = 0.0;
    // A bound on the steps, against rays that never leave (it cannot happen, but a NaN
    // origin would otherwise spin).
    const auto max_steps = static_cast<u64>(3.0 * max_distance) + 3U;
    for (u64 i = 0; i <= max_steps && t <= max_distance; ++i) {
        if (const VoxelId id = get(voxel); id != empty_voxel) {
            return RayHit{.voxel = voxel, .normal = normal, .distance = t, .id = id};
        }
        int axis = 0;
        if (next.y < next[axis]) {
            axis = 1;
        }
        if (next.z < next[axis]) {
            axis = 2;
        }
        t = next[axis];
        next[axis] += delta[axis];
        voxel[axis] += step[axis];
        normal = ivec3(0);
        normal[axis] = -step[axis];
    }
    return std::nullopt;
}

std::vector<ivec3> VoxelVolume::take_dirty() {
    std::vector<ivec3> out(dirty_.begin(), dirty_.end());
    dirty_.clear();
    return out;
}

u64 VoxelVolume::solid_count() const noexcept {
    u64 total = 0;
    for (const auto& [chunk, entry] : chunks_) {
        total += entry.chunk.solid_count();
    }
    return total;
}

usize VoxelVolume::memory_bytes() const noexcept {
    usize total = 0;
    for (const auto& [chunk, entry] : chunks_) {
        total += entry.chunk.memory_bytes();
    }
    return total;
}

} // namespace plato::voxel
