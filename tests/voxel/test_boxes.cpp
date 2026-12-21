// A chunk's solid voxels as boxes (ADR 0029): every solid voxel in exactly one box,
// no empty voxel in any, and few boxes where the voxels are in large blocks.
#include <plato/core/random.hpp>
#include <plato/voxel/boxes.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace plato;
using namespace plato::voxel;

namespace {

/// Checks that `boxes` cover the solid voxels of `chunk` once each, and nothing else.
void check_cover(const Chunk& chunk, const std::vector<VoxelBox>& boxes) {
    std::vector<u8> covered(chunk_voxels, 0);
    for (const VoxelBox& box : boxes) {
        REQUIRE(box.size.x > 0);
        REQUIRE(box.size.y > 0);
        REQUIRE(box.size.z > 0);
        for (i32 z = box.min.z; z < box.min.z + box.size.z; ++z) {
            for (i32 y = box.min.y; y < box.min.y + box.size.y; ++y) {
                for (i32 x = box.min.x; x < box.min.x + box.size.x; ++x) {
                    REQUIRE(x < chunk_size);
                    REQUIRE(y < chunk_size);
                    REQUIRE(z < chunk_size);
                    ++covered[voxel_index({x, y, z})];
                }
            }
        }
    }
    u32 wrong = 0;
    for (u32 index = 0; index < chunk_voxels; ++index) {
        const u8 expected = chunk.get_index(index) != empty_voxel ? 1 : 0;
        wrong += covered[index] != expected ? 1U : 0U;
    }
    CHECK(wrong == 0);
}

} // namespace

TEST_CASE("an empty chunk has no boxes, and a solid one is a single box") {
    CHECK(solid_boxes(Chunk()).empty());
    const auto boxes = solid_boxes(Chunk(3));
    REQUIRE(boxes.size() == 1);
    CHECK(boxes[0] == VoxelBox{.min = ivec3(0), .size = ivec3(chunk_size)});
}

TEST_CASE("boxes cover a chunk's solid voxels exactly once, whatever their pattern") {
    SUBCASE("random voxels, half of them solid, of several types") {
        Chunk chunk;
        Pcg32 random(11);
        for (u32 index = 0; index < chunk_voxels; ++index) {
            if (random.uniform(0.0, 1.0) < 0.5) {
                chunk.set_index(index, static_cast<VoxelId>(1 + random.next() % 3));
            }
        }
        check_cover(chunk, solid_boxes(chunk));
    }
    SUBCASE("a ball: far fewer boxes than voxels") {
        Chunk chunk;
        u32 solid = 0;
        for (i32 z = 0; z < chunk_size; ++z) {
            for (i32 y = 0; y < chunk_size; ++y) {
                for (i32 x = 0; x < chunk_size; ++x) {
                    const dvec3 d = dvec3(x, y, z) + 0.5 - 16.0;
                    if (glm::dot(d, d) < 14.0 * 14.0) {
                        chunk.set({x, y, z}, 2);
                        ++solid;
                    }
                }
            }
        }
        const auto boxes = solid_boxes(chunk);
        MESSAGE(solid, " solid voxels in ", boxes.size(), " boxes");
        check_cover(chunk, boxes);
        CHECK(boxes.size() * 20 < solid);
    }
}
