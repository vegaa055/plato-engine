// Octrees made from volumes: the same voxels, the same colours, the same rays.
#include <plato/core/jobs.hpp>
#include <plato/core/random.hpp>
#include <plato/voxel/octree_builder.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace plato;
using namespace plato::voxel;

namespace {

const std::vector<vec3> colors{vec3(0.0F), vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1)};

/// Balls of three kinds with holes in them, over several chunks on both sides of 0.
VoxelVolume lumps(u64 seed) {
    VoxelVolume volume(0.5);
    Pcg32 random(seed);
    for (int i = 0; i < 14; ++i) {
        const dvec3 at{random.uniform(-40.0, 40.0), random.uniform(-20.0, 20.0),
                       random.uniform(-40.0, 40.0)};
        volume.fill_sphere(at, random.uniform(2.0, 14.0), static_cast<VoxelId>(i % 4));
    }
    return volume;
}

bool open(const VoxelVolume& volume, ivec3 voxel) {
    for (int axis = 0; axis < 3; ++axis) {
        for (const int sign : {-1, 1}) {
            ivec3 next = voxel;
            next[axis] += sign;
            if (volume.get(next) == empty_voxel) {
                return true;
            }
        }
    }
    return false;
}

VolumeOctree tree_of(const VoxelVolume& volume, JobSystem* jobs = nullptr) {
    OctreeBuilder builder;
    builder.update(volume, {}, colors, jobs);
    auto tree = builder.assemble();
    REQUIRE_MESSAGE(tree, (tree ? "" : tree.error().message));
    return std::move(*tree);
}

} // namespace

TEST_CASE("an octree holds a volume's voxels, in the colours that are seen") {
    const VoxelVolume volume = lumps(1);
    const VolumeOctree tree = tree_of(volume);
    CHECK(tree.octree.side() >= 96);
    u32 wrong = 0;
    u32 off = 0;
    u64 solid = 0;
    for (const auto& [chunk, entry] : volume.chunks()) {
        for (u32 i = 0; i < chunk_voxels; ++i) {
            const ivec3 local(static_cast<i32>(i % 32), static_cast<i32>(i / 32 % 32),
                              static_cast<i32>(i / 1024));
            const ivec3 voxel = chunk_origin(chunk) + local;
            const VoxelId id = volume.get(voxel);
            const geometry::OctreeNode* node = tree.octree.find(voxel - tree.origin);
            wrong += (id != empty_voxel) != (node != nullptr) ? 1U : 0U;
            solid += node != nullptr ? 1U : 0U;
            if (id != empty_voxel && node != nullptr && open(volume, voxel)) {
                off += node->color != geometry::encode_octree_color(colors[id]) ? 1U : 0U;
            }
        }
    }
    CHECK(wrong == 0);
    CHECK(off == 0);
    CHECK(solid == volume.solid_count());
    // Far fewer nodes than voxels: what is inside takes few.
    CHECK(tree.octree.nodes.size() < volume.solid_count() / 2);
}

TEST_CASE("rays meet the same voxels in an octree as in the volume") {
    const VoxelVolume volume = lumps(2);
    const VolumeOctree tree = tree_of(volume);
    Pcg32 random(3);
    u32 hits = 0;
    u32 wrong = 0;
    for (int i = 0; i < 20000; ++i) {
        const dvec3 from{random.uniform(-90.0, 90.0), random.uniform(-60.0, 60.0),
                         random.uniform(-90.0, 90.0)};
        const dvec3 to{random.uniform(-30.0, 30.0), random.uniform(-15.0, 15.0),
                       random.uniform(-30.0, 30.0)};
        const dvec3 direction = glm::normalize(to - from);
        const auto expected = volume.raycast(from, direction, 300.0);
        const auto hit = geometry::raycast(tree.octree, vec3(from - dvec3(tree.origin)),
                                           vec3(direction), 0.0F, 300.0F);
        hits += expected ? 1U : 0U;
        // One that only touches an edge may go either way.
        if (expected.has_value() != hit.has_value() ||
            (hit && std::abs(static_cast<f64>(hit->distance) - expected->distance) > 1e-3)) {
            ++wrong;
        }
    }
    CHECK(hits > 5000);
    CHECK(wrong <= 5);
}

TEST_CASE("after an edit, an octree is as if made anew, from few of its parts") {
    JobSystem jobs(JobSystemDesc{});
    VoxelVolume volume = lumps(4);
    OctreeBuilder builder;
    CHECK(builder.update(volume, volume.take_dirty(), colors, &jobs) == volume.chunk_count());
    Pcg32 random(5);
    for (int i = 0; i < 25; ++i) {
        CAPTURE(i);
        const dvec3 at{random.uniform(-40.0, 40.0), random.uniform(-20.0, 20.0),
                       random.uniform(-40.0, 40.0)};
        volume.fill_sphere(at, random.uniform(1.0, 6.0), static_cast<VoxelId>(i % 4));
        if (i % 5 == 0) {
            volume.prune();
        }
        const std::vector<ivec3> changed = volume.take_dirty();
        CHECK(builder.update(volume, changed, colors, &jobs) <= changed.size());
        const auto tree = builder.assemble();
        REQUIRE(tree);
        const VolumeOctree anew = tree_of(volume);
        CHECK(tree->origin == anew.origin);
        CHECK(tree->octree.levels == anew.octree.levels);
        CHECK(tree->octree.nodes == anew.octree.nodes);
    }
    CHECK(builder.update(volume, {}, colors, &jobs) == 0);
}

TEST_CASE("large blocks are single nodes, whatever is hidden in them") {
    VoxelVolume volume(1.0);
    volume.fill_box({0, 0, 0}, {31, 31, 31}, 1);
    volume.fill_box({3, 3, 3}, {20, 20, 20}, 2); // not to be seen
    VolumeOctree tree = tree_of(volume);
    CHECK(tree.octree.levels == 5);
    REQUIRE(tree.octree.nodes.size() == 1);
    CHECK(tree.octree.nodes[0].solid());
    CHECK(tree.octree.nodes[0].color == geometry::encode_octree_color(colors[1]));

    // Averages count what is open: one green side of six.
    volume.clear();
    volume.fill_box({0, 0, 0}, {15, 15, 15}, 1);
    volume.fill_box({0, 0, 15}, {15, 15, 15}, 2);
    tree = tree_of(volume);
    const vec3 seen = geometry::decode_octree_color(tree.octree.nodes[0].color);
    CHECK(seen.g == doctest::Approx((256.0F + 64.0F) / 1536.0F).epsilon(0.02));
    CHECK(seen.r + seen.g == doctest::Approx(1.0F).epsilon(0.02));

    // An id that the palette lacks shows, as it does in meshes.
    volume.clear();
    volume.set({-1, -1, -1}, 9);
    tree = tree_of(volume);
    CHECK(tree.origin == ivec3(-32));
    CHECK(geometry::decode_octree_color(tree.octree.nodes[0].color) == vec3(1.0F, 0.0F, 1.0F));
}

TEST_CASE("nothing makes no octree, and too much none either") {
    VoxelVolume volume(1.0);
    CHECK(tree_of(volume).octree.nodes.empty());
    volume.set({1, 2, 3}, 1);
    volume.set({1, 2, 3}, empty_voxel); // its chunk is still there
    CHECK(volume.chunk_count() == 1);
    CHECK(tree_of(volume).octree.nodes.empty());

    volume.set({0, 0, 0}, 1);
    volume.set({200'000, 0, 0}, 1);
    OctreeBuilder builder;
    builder.update(volume, {}, colors);
    const auto tree = builder.assemble();
    REQUIRE_FALSE(tree);
    CHECK(tree.error().message.find("too far") != std::string::npos);
}
