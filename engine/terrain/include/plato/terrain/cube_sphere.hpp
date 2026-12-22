// The cube-sphere: a sphere cut into six square faces, each a quadtree of patches.
//
// A patch is a square of one face: level 0 is the whole face, and each level halves the
// side. Points on a face are given by (a, b) in [-1, 1]; on_cube() puts them on the cube
// and on_sphere() on the unit sphere, with a map that keeps the squares near one size (the
// largest has about 1.4 times the area of the smallest).
//
// Exact where it matters: grid coordinates are binary fractions, which a double holds
// exactly, and on_sphere() treats x, y and z alike. So a point on the edge between two
// patches, or two faces, gets the same direction, bit for bit, whichever patch asks.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/geometry/terrain_patch.hpp>

#include <array>
#include <functional>

namespace plato::terrain {

using geometry::patch_cells;

/// The deepest level there can be: 2^24 patches along a face's side.
constexpr u32 deepest_level = 24;

/// Which patch: its face (0-5: +x, -x, +y, -y, +z, -z), level, and place in the face.
struct PatchKey {
    u32 face = 0;
    u32 level = 0;
    u32 x = 0; ///< along the face's first axis, in patches of this level
    u32 y = 0;

    bool operator==(const PatchKey&) const = default;

    [[nodiscard]] constexpr PatchKey parent() const noexcept {
        return {.face = face, .level = level - 1, .x = x / 2, .y = y / 2};
    }
    /// One of the four quarters: 0-3, x first.
    [[nodiscard]] constexpr PatchKey child(u32 quarter) const noexcept {
        return {.face = face,
                .level = level + 1,
                .x = x * 2 + (quarter & 1U),
                .y = y * 2 + (quarter >> 1U)};
    }
    [[nodiscard]] constexpr u64 packed() const noexcept {
        return (u64{face} << 53U) | (u64{level} << 48U) | (u64{x} << 24U) | y;
    }
};

struct PatchKeyHash {
    [[nodiscard]] usize operator()(const PatchKey& key) const noexcept {
        return std::hash<u64>{}(key.packed() * 0x9E3779B97F4A7C15ULL);
    }
};

/// A patch's edges: at its first and last x, then at its first and last y.
enum class PatchEdge : u8 { MinX, MaxX, MinY, MaxY };
constexpr std::array<PatchEdge, 4> patch_edges{PatchEdge::MinX, PatchEdge::MaxX, PatchEdge::MinY,
                                               PatchEdge::MaxY};
[[nodiscard]] constexpr u32 edge_bit(PatchEdge edge) noexcept {
    return 1U << static_cast<u32>(edge);
}

/// The patch of the same level across `edge`, on another face if need be.
[[nodiscard]] PatchKey neighbour(const PatchKey& key, PatchEdge edge) noexcept;

/// A face's outward axis and the two along it: first x second = outward.
struct FaceAxes {
    ivec3 outward{0};
    ivec3 first{0};
    ivec3 second{0};
};
[[nodiscard]] const FaceAxes& face_axes(u32 face) noexcept;

/// The point (a, b) of a face, on the cube of side 2. A little beyond an edge (|a| > 1 or
/// |b| > 1, not both) it is as far round the edge, on the next face.
[[nodiscard]] dvec3 on_cube(u32 face, f64 a, f64 b) noexcept;
/// From the cube of side 2 to the unit sphere.
[[nodiscard]] dvec3 on_sphere(const dvec3& cube) noexcept;
/// Vertex (i, j) of a patch as a direction from the centre. i and j may be up to a patch
/// outside 0..patch_cells, one at a time: the neighbour's vertices.
[[nodiscard]] dvec3 vertex_direction(const PatchKey& key, i32 i, i32 j) noexcept;

} // namespace plato::terrain
