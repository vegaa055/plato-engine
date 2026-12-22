#include <plato/terrain/cube_sphere.hpp>

#include <cmath>
#include <cstdlib>

namespace plato::terrain {

namespace {

constexpr std::array<FaceAxes, 6> faces{{
    {.outward = {1, 0, 0}, .first = {0, 0, -1}, .second = {0, 1, 0}},
    {.outward = {-1, 0, 0}, .first = {0, 0, 1}, .second = {0, 1, 0}},
    {.outward = {0, 1, 0}, .first = {1, 0, 0}, .second = {0, 0, -1}},
    {.outward = {0, -1, 0}, .first = {1, 0, 0}, .second = {0, 0, 1}},
    {.outward = {0, 0, 1}, .first = {1, 0, 0}, .second = {0, 1, 0}},
    {.outward = {0, 0, -1}, .first = {-1, 0, 0}, .second = {0, 1, 0}},
}};

i32 dot(const ivec3& a, const ivec3& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

} // namespace

const FaceAxes& face_axes(u32 face) noexcept {
    return faces[face % 6U];
}

PatchKey neighbour(const PatchKey& key, PatchEdge edge) noexcept {
    const auto side = static_cast<i32>(1U << key.level);
    auto x = static_cast<i32>(key.x);
    auto y = static_cast<i32>(key.y);
    switch (edge) {
    case PatchEdge::MinX: --x; break;
    case PatchEdge::MaxX: ++x; break;
    case PatchEdge::MinY: --y; break;
    case PatchEdge::MaxY: ++y; break;
    }
    if (x >= 0 && x < side && y >= 0 && y < side) {
        return {.face = key.face,
                .level = key.level,
                .x = static_cast<u32>(x),
                .y = static_cast<u32>(y)};
    }
    // Over the edge. The patch's centre on a cube of side 2 * side, folded onto the next
    // face: what was one step past the edge is one step in from it.
    const FaceAxes& from = face_axes(key.face);
    const i32 a = 2 * x + 1 - side; // odd, -side - 1 to side + 1
    const i32 b = 2 * y + 1 - side;
    const bool over_a = std::abs(a) > side;
    const ivec3 out = over_a ? from.first * (a > 0 ? 1 : -1) : from.second * (b > 0 ? 1 : -1);
    const ivec3 along = over_a ? from.second * b : from.first * a;
    const ivec3 centre = out * side + from.outward * (side - 1) + along;
    PatchKey to{.face = 0, .level = key.level, .x = 0, .y = 0};
    while (face_axes(to.face).outward != out) {
        ++to.face;
    }
    const FaceAxes& axes = face_axes(to.face);
    to.x = static_cast<u32>((dot(centre, axes.first) + side - 1) / 2);
    to.y = static_cast<u32>((dot(centre, axes.second) + side - 1) / 2);
    return to;
}

dvec3 on_cube(u32 face, f64 a, f64 b) noexcept {
    const FaceAxes& axes = face_axes(face);
    f64 out = 1.0;
    if (std::abs(a) > 1.0) {
        out = 2.0 - std::abs(a);
        a = a > 0.0 ? 1.0 : -1.0;
    }
    if (std::abs(b) > 1.0) {
        out = 2.0 - std::abs(b);
        b = b > 0.0 ? 1.0 : -1.0;
    }
    return dvec3(axes.outward) * out + dvec3(axes.first) * a + dvec3(axes.second) * b;
}

dvec3 on_sphere(const dvec3& cube) noexcept {
    const dvec3 s = cube * cube;
    // Each component from its own square and the sum and product of the others': both are
    // the same whichever way round the others are taken.
    const auto map = [](f64 c, f64 p, f64 q) {
        return c * std::sqrt(1.0 - (p + q) * 0.5 + p * q / 3.0);
    };
    return {map(cube.x, s.y, s.z), map(cube.y, s.x, s.z), map(cube.z, s.x, s.y)};
}

dvec3 vertex_direction(const PatchKey& key, i32 i, i32 j) noexcept {
    // Whole numbers over a power of two: exact.
    const auto cells = static_cast<f64>(u64{patch_cells} << key.level);
    const f64 a = 2.0 * (static_cast<f64>(key.x) * patch_cells + i) / cells - 1.0;
    const f64 b = 2.0 * (static_cast<f64>(key.y) * patch_cells + j) / cells - 1.0;
    return on_sphere(on_cube(key.face, a, b));
}

} // namespace plato::terrain
