// Coherent noise for procedural shapes, on the CPU, in double precision.
//
//   const f64 n = noise::gradient(position, seed);                 // about [-1, 1]
//   const f64 rough = noise::fbm(position, {.octaves = 4}, seed);   // about [-1, 1]
//
// Gradient (Perlin-style) noise on an integer lattice hashed with the seed, quintic
// fade. Deterministic: integer hashing and plain arithmetic, so a seed gives the same
// field on every platform. The GPU's noise (shaders/lib/noise.slang) is separate and
// cheaper; FastNoise2 arrives with voxel terrain (Phase 3.4), where speed matters more.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

namespace plato::noise {

/// Gradient noise at `p`: 0 at lattice points, about [-1, 1], smooth (C2).
[[nodiscard]] f64 gradient(const dvec3& p, u32 seed) noexcept;

struct Fbm {
    u32 octaves = 4;
    f64 lacunarity = 2.0; ///< frequency multiplier per octave
    f64 gain = 0.5;       ///< amplitude multiplier per octave
};

/// Fractal Brownian motion: octaves of gradient noise (each with its own seed),
/// normalized so the result stays about [-1, 1] whatever the octave count.
[[nodiscard]] f64 fbm(const dvec3& p, const Fbm& fractal, u32 seed) noexcept;

} // namespace plato::noise
