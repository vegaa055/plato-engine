#include <plato/core/noise.hpp>
#include <plato/core/random.hpp>

#include <cmath>

namespace plato::noise {

namespace {

/// The 12 edge directions of a cube, as for improved Perlin noise.
constexpr f64 gradients[12][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0},
                                  {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1},
                                  {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}};

f64 corner(i64 x, i64 y, i64 z, u32 seed, f64 dx, f64 dy, f64 dz) noexcept {
    u32 h = hash_combine(seed, static_cast<u32>(x));
    h = hash_combine(h, static_cast<u32>(y));
    h = hash_combine(h, static_cast<u32>(z));
    const f64* g = gradients[h % 12U];
    return g[0] * dx + g[1] * dy + g[2] * dz;
}

constexpr f64 fade(f64 t) noexcept {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

constexpr f64 lerp(f64 a, f64 b, f64 t) noexcept {
    return a + (b - a) * t;
}

} // namespace

f64 gradient(const dvec3& p, u32 seed) noexcept {
    const f64 fx = std::floor(p.x);
    const f64 fy = std::floor(p.y);
    const f64 fz = std::floor(p.z);
    const auto x = static_cast<i64>(fx);
    const auto y = static_cast<i64>(fy);
    const auto z = static_cast<i64>(fz);
    const f64 dx = p.x - fx;
    const f64 dy = p.y - fy;
    const f64 dz = p.z - fz;
    const f64 u = fade(dx);
    const f64 v = fade(dy);
    const f64 w = fade(dz);
    const f64 x00 =
        lerp(corner(x, y, z, seed, dx, dy, dz), corner(x + 1, y, z, seed, dx - 1.0, dy, dz), u);
    const f64 x10 = lerp(corner(x, y + 1, z, seed, dx, dy - 1.0, dz),
                         corner(x + 1, y + 1, z, seed, dx - 1.0, dy - 1.0, dz), u);
    const f64 x01 = lerp(corner(x, y, z + 1, seed, dx, dy, dz - 1.0),
                         corner(x + 1, y, z + 1, seed, dx - 1.0, dy, dz - 1.0), u);
    const f64 x11 = lerp(corner(x, y + 1, z + 1, seed, dx, dy - 1.0, dz - 1.0),
                         corner(x + 1, y + 1, z + 1, seed, dx - 1.0, dy - 1.0, dz - 1.0), u);
    // The 12-gradient set peaks near 1; this keeps the range about [-1, 1].
    return lerp(lerp(x00, x10, v), lerp(x01, x11, v), w);
}

f64 fbm(const dvec3& p, const Fbm& fractal, u32 seed) noexcept {
    f64 sum = 0.0;
    f64 amplitude = 1.0;
    f64 total = 0.0;
    dvec3 point = p;
    for (u32 octave = 0; octave < fractal.octaves; ++octave) {
        sum += amplitude * gradient(point, hash_combine(seed, octave));
        total += amplitude;
        amplitude *= fractal.gain;
        point *= fractal.lacunarity;
    }
    return total > 0.0 ? sum / total : 0.0;
}

} // namespace plato::noise
