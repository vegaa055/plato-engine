// Greedy box merging of a chunk's solid voxels (ADR 0029).
#include <plato/voxel/boxes.hpp>

#include <bitset>
#include <memory>

namespace plato::voxel {

std::vector<VoxelBox> solid_boxes(const Chunk& chunk) {
    std::vector<VoxelBox> boxes;
    // Solid and not yet in a box: one bit a voxel, on the heap (4 KiB).
    auto open = std::make_unique<std::bitset<chunk_voxels>>();
    for (u32 index = 0; index < chunk_voxels; ++index) {
        (*open)[index] = chunk.get_index(index) != empty_voxel;
    }
    if (open->none()) {
        return boxes;
    }
    const auto is_open = [&](i32 x, i32 y, i32 z) { return (*open)[voxel_index({x, y, z})]; };
    for (i32 z = 0; z < chunk_size; ++z) {
        for (i32 y = 0; y < chunk_size; ++y) {
            for (i32 x = 0; x < chunk_size; ++x) {
                if (!is_open(x, y, z)) {
                    continue;
                }
                i32 width = 1;
                while (x + width < chunk_size && is_open(x + width, y, z)) {
                    ++width;
                }
                const auto row_open = [&](i32 row_y, i32 row_z) {
                    for (i32 i = 0; i < width; ++i) {
                        if (!is_open(x + i, row_y, row_z)) {
                            return false;
                        }
                    }
                    return true;
                };
                i32 height = 1;
                while (y + height < chunk_size && row_open(y + height, z)) {
                    ++height;
                }
                i32 depth = 1;
                const auto layer_open = [&](i32 layer_z) {
                    for (i32 j = 0; j < height; ++j) {
                        if (!row_open(y + j, layer_z)) {
                            return false;
                        }
                    }
                    return true;
                };
                while (z + depth < chunk_size && layer_open(z + depth)) {
                    ++depth;
                }
                for (i32 k = 0; k < depth; ++k) {
                    for (i32 j = 0; j < height; ++j) {
                        for (i32 i = 0; i < width; ++i) {
                            (*open)[voxel_index({x + i, y + j, z + k})] = false;
                        }
                    }
                }
                boxes.push_back({.min = {x, y, z}, .size = {width, height, depth}});
            }
        }
    }
    return boxes;
}

} // namespace plato::voxel
