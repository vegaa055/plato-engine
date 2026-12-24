// Octrees: what is where in them, and rays through them. Larger ones, made from voxels, are
// tested in voxel/test_octree_builder.cpp.
#include <plato/geometry/octree.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace plato;
using namespace plato::geometry;

namespace {

const u32 red = encode_octree_color({1.0F, 0.0F, 0.0F});
const u32 blue = encode_octree_color({0.0F, 0.0F, 1.0F});
const u32 mixed = encode_octree_color({0.5F, 0.0F, 0.5F});

/// 4 voxels a side: the lowest 2 x 2 x 2 are red, voxel (3, 0, 0) is blue, the rest is empty.
Octree small() {
    return {.nodes = {{.children = 0b11U | (1U << 8U), .color = mixed},
                      {.children = 0, .color = red},
                      {.children = 0b10U | (1U << 8U), .color = blue},
                      {.children = 0, .color = blue}},
            .levels = 2};
}

} // namespace

TEST_CASE("octree colours: eight bits each, finest where it is dark") {
    for (const f32 value : {0.0F, 0.001F, 0.02F, 0.2F, 0.5F, 1.0F}) {
        CAPTURE(value);
        const vec3 back = decode_octree_color(encode_octree_color(vec3(value, 0.0F, 1.0F)));
        CHECK(std::abs(back.r - value) <= 0.0001F + 0.004F * std::sqrt(value));
        CHECK(back.g == 0.0F);
        CHECK(back.b == 1.0F);
    }
    CHECK(encode_octree_color(vec3(7.0F, -1.0F, 0.0F)) == red);
}

TEST_CASE("an octree says what is where") {
    const Octree octree = small();
    CHECK(octree.side() == 4);
    u32 solid = 0;
    for (i32 z = -1; z <= 4; ++z) {
        for (i32 y = -1; y <= 4; ++y) {
            for (i32 x = -1; x <= 4; ++x) {
                const OctreeNode* node = octree.find({x, y, z});
                solid += node != nullptr ? 1U : 0U;
                if (node != nullptr) {
                    CHECK(node->color == (x == 3 ? blue : red));
                }
            }
        }
    }
    CHECK(solid == 9);
    CHECK(octree.find({3, 0, 0}) != nullptr);
    CHECK(octree.find({2, 0, 0}) == nullptr);
    CHECK(Octree{}.find({0, 0, 0}) == nullptr);
}

TEST_CASE("rays through an octree") {
    const Octree octree = small();
    // Along x, against the red block.
    auto hit = raycast(octree, {-2.0F, 0.5F, 0.5F}, {2.0F, 0.0F, 0.0F}, 0.0F, 10.0F);
    REQUIRE(hit);
    CHECK(hit->distance == doctest::Approx(1.0F)); // in lengths of the direction
    CHECK(hit->normal == ivec3(-1, 0, 0));
    CHECK(hit->color == red);
    // From the other side, the blue voxel is first.
    hit = raycast(octree, {6.0F, 0.5F, 0.5F}, {-1.0F, 0.0F, 0.0F}, 0.0F, 10.0F);
    REQUIRE(hit);
    CHECK(hit->distance == doctest::Approx(2.0F));
    CHECK(hit->normal == ivec3(1, 0, 0));
    CHECK(hit->color == blue);
    // Between the two, down.
    CHECK_FALSE(raycast(octree, {2.5F, 9.0F, 0.5F}, {0.0F, -1.0F, 0.0F}, 0.0F, 99.0F));
    // It ends too early, begins too late, or misses all of it.
    CHECK_FALSE(raycast(octree, {-2.0F, 0.5F, 0.5F}, {1.0F, 0.0F, 0.0F}, 0.0F, 1.9F));
    CHECK_FALSE(raycast(octree, {-2.0F, 0.5F, 0.5F}, {1.0F, 0.0F, 0.0F}, 7.0F, 99.0F));
    CHECK_FALSE(raycast(octree, {-2.0F, 5.0F, 0.5F}, {1.0F, 0.0F, 0.0F}, 0.0F, 99.0F));
    CHECK_FALSE(raycast(Octree{}, {-2.0F, 0.5F, 0.5F}, {1.0F, 0.0F, 0.0F}, 0.0F, 99.0F));
    // From inside of the red block.
    hit = raycast(octree, {1.0F, 1.0F, 1.0F}, {0.3F, 0.4F, 0.5F}, 0.0F, 10.0F);
    REQUIRE(hit);
    CHECK(hit->distance == 0.0F);
    CHECK(hit->normal == ivec3(0));
}

TEST_CASE("what is too small to be seen is not looked into") {
    const Octree octree = small();
    const vec3 from(9.0F, 1.5F, 0.5F); // past the blue voxel, which is only as high as y = 1
    const vec3 to(-1.0F, 0.0F, 0.0F);
    auto hit = raycast(octree, from, to, 0.0F, 99.0F);
    REQUIRE(hit);
    CHECK(hit->color == red);
    // Blocks of two voxels are enough: the blue one stands for all of its own.
    hit = raycast(octree, from, to, 0.0F, 99.0F, {.size = 2.0F});
    REQUIRE(hit);
    CHECK(hit->color == blue);
    CHECK(hit->distance == doctest::Approx(5.0F));
    // The same by distance, and all of it at once.
    hit = raycast(octree, from, to, 0.0F, 99.0F, {.spread = 0.41F});
    REQUIRE(hit);
    CHECK(hit->color == blue);
    hit = raycast(octree, from, to, 0.0F, 99.0F, {.spread = 1.0F});
    REQUIRE(hit);
    CHECK(hit->color == mixed);
}
