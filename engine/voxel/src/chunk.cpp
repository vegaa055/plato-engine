#include <plato/core/assert.hpp>
#include <plato/voxel/chunk.hpp>

#include <algorithm>

namespace plato::voxel {

namespace {

constexpr u32 word_bits = 64;

usize words_for(u32 bits) noexcept {
    return bits == 0 ? 0 : (static_cast<usize>(chunk_voxels) * bits + word_bits - 1) / word_bits;
}

} // namespace

u32 bits_for(usize palette_size) noexcept {
    if (palette_size <= 1) {
        return 0;
    }
    u32 bits = 1;
    while ((usize{1} << bits) < palette_size) {
        bits *= 2;
    }
    return bits;
}

Chunk::Chunk(VoxelId fill_id) {
    fill(fill_id);
}

u32 Chunk::read(u32 index) const noexcept {
    if (bits_ == 0) {
        return 0;
    }
    const u32 bit = index * bits_;
    const u64 mask = (u64{1} << bits_) - 1U;
    return static_cast<u32>((words_[bit / word_bits] >> (bit % word_bits)) & mask);
}

void Chunk::write(u32 index, u32 value) noexcept {
    const u32 bit = index * bits_;
    const u64 mask = (u64{1} << bits_) - 1U;
    u64& word = words_[bit / word_bits];
    word = (word & ~(mask << (bit % word_bits))) | (u64{value} << (bit % word_bits));
}

VoxelId Chunk::get_index(u32 index) const noexcept {
    PLATO_ASSERT(index < chunk_voxels);
    return palette_[read(index)];
}

void Chunk::repack(u32 bits) {
    if (bits == bits_) {
        return;
    }
    std::vector<u32> indices(chunk_voxels);
    for (u32 i = 0; i < chunk_voxels; ++i) {
        indices[i] = read(i);
    }
    bits_ = bits;
    words_.assign(words_for(bits), 0);
    if (bits != 0) {
        for (u32 i = 0; i < chunk_voxels; ++i) {
            write(i, indices[i]);
        }
    }
}

u32 Chunk::slot_for(VoxelId id) {
    u32 free_slot = static_cast<u32>(palette_.size());
    for (u32 slot = 0; slot < palette_.size(); ++slot) {
        if (palette_[slot] == id) {
            return slot;
        }
        if (counts_[slot] == 0 && free_slot == palette_.size()) {
            free_slot = slot;
        }
    }
    if (free_slot < palette_.size()) {
        palette_[free_slot] = id; // reuse an entry no voxel uses any more
        return free_slot;
    }
    palette_.push_back(id);
    counts_.push_back(0);
    repack(std::max(bits_, bits_for(palette_.size())));
    return free_slot;
}

bool Chunk::set_index(u32 index, VoxelId id) {
    PLATO_ASSERT(index < chunk_voxels);
    const u32 old_slot = read(index);
    if (palette_[old_slot] == id) {
        return false;
    }
    const u32 slot = slot_for(id);
    --counts_[old_slot];
    ++counts_[slot];
    write(index, slot);
    if (palette_[old_slot] != empty_voxel && id == empty_voxel) {
        --solid_;
    } else if (palette_[old_slot] == empty_voxel && id != empty_voxel) {
        ++solid_;
    }
    if (counts_[slot] == chunk_voxels) {
        fill(id); // one type again: store nothing per voxel
    }
    return true;
}

void Chunk::fill(VoxelId id) {
    palette_.assign(1, id);
    counts_.assign(1, chunk_voxels);
    words_.clear();
    bits_ = 0;
    solid_ = id == empty_voxel ? 0 : chunk_voxels;
}

void Chunk::assign(std::span<const VoxelId> voxels) {
    PLATO_ASSERT(voxels.size() == chunk_voxels);
    palette_.clear();
    counts_.clear();
    solid_ = 0;
    // Most chunks hold a handful of ids: a linear search of the palette is fastest.
    std::vector<u32> slots(chunk_voxels);
    u32 last_slot = 0;
    for (u32 i = 0; i < chunk_voxels; ++i) {
        const VoxelId id = voxels[i];
        if (palette_.empty() || palette_[last_slot] != id) {
            const auto found = std::ranges::find(palette_, id);
            last_slot = static_cast<u32>(found - palette_.begin());
            if (found == palette_.end()) {
                palette_.push_back(id);
                counts_.push_back(0);
            }
        }
        ++counts_[last_slot];
        slots[i] = last_slot;
        solid_ += id != empty_voxel ? 1U : 0U;
    }
    bits_ = bits_for(palette_.size());
    words_.assign(words_for(bits_), 0);
    if (bits_ != 0) {
        for (u32 i = 0; i < chunk_voxels; ++i) {
            write(i, slots[i]);
        }
    }
}

void Chunk::decode(std::span<VoxelId> out) const {
    PLATO_ASSERT(out.size() == chunk_voxels);
    if (bits_ == 0) {
        std::ranges::fill(out, palette_[0]);
        return;
    }
    for (u32 i = 0; i < chunk_voxels; ++i) {
        out[i] = palette_[read(i)];
    }
}

void Chunk::compact() {
    if (distinct() == palette_.size()) {
        return;
    }
    std::vector<VoxelId> voxels(chunk_voxels);
    decode(voxels);
    assign(voxels);
}

u32 Chunk::distinct() const noexcept {
    return static_cast<u32>(std::ranges::count_if(counts_, [](u32 count) { return count != 0; }));
}

usize Chunk::memory_bytes() const noexcept {
    return words_.size() * sizeof(u64) + palette_.size() * sizeof(VoxelId) +
           counts_.size() * sizeof(u32);
}

} // namespace plato::voxel
