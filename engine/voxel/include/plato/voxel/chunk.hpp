// A chunk: 32 x 32 x 32 voxels, palette-compressed.
//
//   Chunk chunk;                       // all empty: no storage beyond the palette
//   chunk.set({3, 4, 5}, rock);        // now 2 types: 1 bit per voxel (4 KiB)
//   VoxelId id = chunk.get({3, 4, 5});
//
// A voxel is a VoxelId: 0 is empty, anything else is a type a VoxelBodyDef names. A
// chunk keeps the distinct ids it holds in a palette and, per voxel, an index into it,
// bit-packed at 0, 1, 2, 4, 8 or 16 bits: the fewest that fit the palette. A chunk of
// one type (all empty, or solid rock) stores no indices at all; one of rock with a vein
// of ore, 1 bit a voxel (4 KiB rather than 64 KiB). Widths are powers of two, so an
// index never straddles two words.
//
// Each palette entry counts its voxels. An entry whose count falls to 0 is reused by
// the next new id, so carving and filling does not grow the palette; compact() drops
// such entries and narrows the indices.
//
// Voxels are indexed x fastest, then y, then z: index = x + 32 * (y + 32 * z).
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <span>
#include <vector>

namespace plato::voxel {

using VoxelId = u16;
inline constexpr VoxelId empty_voxel = 0;

inline constexpr i32 chunk_size = 32;
inline constexpr u32 chunk_voxels = 32U * 32U * 32U;

[[nodiscard]] constexpr u32 voxel_index(ivec3 local) noexcept {
    return static_cast<u32>(local.x + chunk_size * (local.y + chunk_size * local.z));
}

class Chunk {
public:
    /// Every voxel empty.
    Chunk()
        : Chunk(empty_voxel) {}
    /// Every voxel `fill`.
    explicit Chunk(VoxelId fill);

    /// `local` in [0, 32) on each axis.
    [[nodiscard]] VoxelId get(ivec3 local) const noexcept { return get_index(voxel_index(local)); }
    [[nodiscard]] VoxelId get_index(u32 index) const noexcept;
    /// Returns whether the voxel changed.
    bool set(ivec3 local, VoxelId id) { return set_index(voxel_index(local), id); }
    bool set_index(u32 index, VoxelId id);
    /// Every voxel `id`: the palette shrinks to that one entry.
    void fill(VoxelId id);
    /// Replaces the contents with `voxels` (chunk_voxels of them, in index order), with
    /// the smallest palette and width that hold them.
    void assign(std::span<const VoxelId> voxels);
    /// Writes every voxel, in index order, to `out` (chunk_voxels of them).
    void decode(std::span<VoxelId> out) const;

    /// Drops palette entries no voxel uses and narrows the indices if it can.
    void compact();

    /// Whether every voxel is the same id (and so no indices are stored).
    [[nodiscard]] bool uniform() const noexcept { return bits_ == 0; }
    /// Whether no voxel is solid.
    [[nodiscard]] bool empty() const noexcept { return solid_ == 0; }
    /// Voxels that are not empty.
    [[nodiscard]] u32 solid_count() const noexcept { return solid_; }
    /// Ids in the palette, with unused (count 0) entries.
    [[nodiscard]] std::span<const VoxelId> palette() const noexcept { return palette_; }
    /// Palette entries some voxel uses.
    [[nodiscard]] u32 distinct() const noexcept;
    [[nodiscard]] u32 bits_per_voxel() const noexcept { return bits_; }
    /// Bytes this chunk holds: indices, palette and counts.
    [[nodiscard]] usize memory_bytes() const noexcept;

private:
    [[nodiscard]] u32 read(u32 index) const noexcept;
    void write(u32 index, u32 value) noexcept;
    /// Re-packs the indices at `bits` per voxel.
    void repack(u32 bits);
    /// The palette slot for `id`: existing, a free one reused, or a new one (widening
    /// the indices if needed).
    u32 slot_for(VoxelId id);

    std::vector<VoxelId> palette_;
    std::vector<u32> counts_; ///< voxels per palette entry
    std::vector<u64> words_;  ///< bit-packed indices; empty when bits_ is 0
    u32 bits_ = 0;
    u32 solid_ = 0;
};

/// The smallest width (0, 1, 2, 4, 8 or 16) whose indices reach `palette_size` entries.
[[nodiscard]] u32 bits_for(usize palette_size) noexcept;

} // namespace plato::voxel
