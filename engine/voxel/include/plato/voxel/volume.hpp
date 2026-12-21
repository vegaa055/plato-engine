// A voxel volume: chunks in a hash map, addressed by integer voxel coordinates.
//
//   VoxelVolume volume(0.25);                    // voxels 25 cm across
//   volume.set({-3, 10, 2}, rock);               // makes the chunk if needed
//   volume.fill_sphere({0, 0, 0}, 6.0, empty_voxel);   // carve: radius in voxels
//   if (auto hit = volume.raycast(origin, direction, 100.0)) { ... }
//   for (ivec3 chunk : volume.take_dirty()) { mesh it again }
//
// Coordinates are the volume's own: voxel (x, y, z) fills [x, x+1) x [y, y+1) x [z, z+1)
// in voxel units, `voxel_size` metres each. Chunk (cx, cy, cz) holds voxels
// [32 cx, 32 cx + 32) on each axis; negative coordinates round down (voxel -1 is in
// chunk -1). Where the volume sits in the world is up to whoever owns it (an entity's
// transform).
//
// Missing chunks are empty. Setting a voxel in a missing chunk makes it; a chunk that
// becomes empty stays until prune(). Each edit marks its chunk dirty, and the
// neighbouring chunk too when the voxel is on a face of its chunk (that chunk's mesh
// shows or hides a face against it). Each chunk carries a revision, raised by every
// edit, so a mesh made from an older copy can be recognised as stale.
#pragma once

#include <plato/core/math.hpp>
#include <plato/voxel/chunk.hpp>

#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace plato::voxel {

struct ChunkHash {
    [[nodiscard]] usize operator()(const ivec3& c) const noexcept;
};

/// The chunk holding `voxel`, and its place in that chunk.
[[nodiscard]] ivec3 chunk_of(ivec3 voxel) noexcept;
[[nodiscard]] ivec3 local_of(ivec3 voxel) noexcept;
/// The first voxel of `chunk`.
[[nodiscard]] constexpr ivec3 chunk_origin(ivec3 chunk) noexcept {
    return chunk * chunk_size;
}

struct RayHit {
    ivec3 voxel{0};     ///< the solid voxel hit
    ivec3 normal{0};    ///< the face it was entered through (voxel + normal is the empty side)
    f64 distance = 0.0; ///< along the ray, in the units the ray was given in (voxels)
    VoxelId id = empty_voxel;
};

class VoxelVolume {
public:
    struct Entry {
        Chunk chunk;
        u64 revision = 0;
    };
    using ChunkMap = std::unordered_map<ivec3, Entry, ChunkHash>;

    VoxelVolume()
        : VoxelVolume(1.0) {}
    /// Voxels `voxel_size` metres across (1 if not positive).
    explicit VoxelVolume(f64 voxel_size);

    [[nodiscard]] f64 voxel_size() const noexcept { return voxel_size_; }

    [[nodiscard]] VoxelId get(ivec3 voxel) const noexcept;
    /// Returns whether it changed.
    bool set(ivec3 voxel, VoxelId id);
    /// Sets every voxel whose centre is within `radius` voxels of `center` (voxel units).
    /// Returns how many changed.
    u32 fill_sphere(dvec3 center, f64 radius, VoxelId id);
    /// Sets every voxel in [min, max] (inclusive). Returns how many changed.
    u32 fill_box(ivec3 min, ivec3 max, VoxelId id);

    /// Puts a whole chunk in place (generation), replacing any there, and marks it and its
    /// neighbours dirty.
    void put_chunk(ivec3 chunk, Chunk data);
    [[nodiscard]] const Entry* find(ivec3 chunk) const noexcept;
    [[nodiscard]] const ChunkMap& chunks() const noexcept { return chunks_; }
    [[nodiscard]] usize chunk_count() const noexcept { return chunks_.size(); }
    /// Removes chunks with no solid voxel (and compacts the others' palettes). Returns
    /// how many were removed.
    usize prune();
    void clear();

    /// The first solid voxel along origin + t * direction, t in [0, max_distance], all in
    /// voxel units (Amanatides and Woo's traversal). A ray starting inside a solid voxel
    /// hits it at distance 0 with a zero normal.
    [[nodiscard]] std::optional<RayHit> raycast(dvec3 origin, dvec3 direction,
                                                f64 max_distance) const;

    /// Chunks edited since the last call (with neighbours an edit on their face
    /// affects), in no particular order. Includes chunks that no longer exist.
    [[nodiscard]] std::vector<ivec3> take_dirty();
    [[nodiscard]] usize dirty_count() const noexcept { return dirty_.size(); }

    /// Changes whenever the voxels do: with every edit, and when chunks are removed
    /// (prune, clear). Whoever keeps something made from the volume (a collider) compares
    /// it with the one that was current then, and looks at the chunks' revisions only if
    /// it differs.
    [[nodiscard]] u64 revision() const noexcept { return next_revision_; }

    /// Solid voxels in every chunk.
    [[nodiscard]] u64 solid_count() const noexcept;
    /// Bytes the chunks hold (see Chunk::memory_bytes).
    [[nodiscard]] usize memory_bytes() const noexcept;

private:
    void mark_dirty(ivec3 voxel);

    f64 voxel_size_;
    ChunkMap chunks_;
    std::unordered_set<ivec3, ChunkHash> dirty_;
    u64 next_revision_ = 1;
};

} // namespace plato::voxel
