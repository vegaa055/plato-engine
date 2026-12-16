// Seeded random numbers for procedural generation: the same seed gives the same
// sequence on every platform and build.
//
//   Pcg32 random(seed);
//   const f64 x = random.uniform();              // [0, 1)
//   const dvec3 dir = random.unit_vector();       // on the unit sphere
//
// PCG32 (O'Neill, pcg-random.org; XSH-RR output): 64-bit state, 32-bit output, small and
// statistically sound. Not for cryptography. Only integer arithmetic and exact float
// conversions are used, so results are identical everywhere; std's distributions are
// not (their algorithms are unspecified), which is why this does not use them.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

namespace plato {

class Pcg32 {
public:
    /// `stream` selects one of 2^63 independent sequences for the same seed.
    explicit constexpr Pcg32(u64 seed, u64 stream = 0x14057b7ef767814fULL) noexcept
        : increment_((stream << 1U) | 1U) {
        next();
        state_ += seed;
        next();
    }

    /// The next 32 random bits.
    constexpr u32 next() noexcept {
        const u64 old = state_;
        state_ = old * 6364136223846793005ULL + increment_;
        const auto shifted = static_cast<u32>(((old >> 18U) ^ old) >> 27U);
        const auto rotation = static_cast<u32>(old >> 59U);
        return (shifted >> rotation) | (shifted << ((32U - rotation) & 31U));
    }

    /// Uniform in [0, 1), with 53 random bits.
    constexpr f64 uniform() noexcept {
        const u64 high = next() >> 5U; // 27 bits
        const u64 low = next() >> 6U;  // 26 bits
        return static_cast<f64>((high << 26U) | low) * 0x1.0p-53;
    }
    /// Uniform in [low, high).
    constexpr f64 uniform(f64 low, f64 high) noexcept { return low + (high - low) * uniform(); }
    /// Uniform in [0, bound), without bias. `bound` must be at least 1.
    constexpr u32 below(u32 bound) noexcept {
        const u32 threshold = (0U - bound) % bound; // 2^32 mod bound
        while (true) {
            const u32 value = next();
            if (value >= threshold) {
                return value % bound;
            }
        }
    }

    /// Uniform on the unit sphere (rejection sampling in the unit ball).
    dvec3 unit_vector() noexcept {
        while (true) {
            const dvec3 p(uniform(-1.0, 1.0), uniform(-1.0, 1.0), uniform(-1.0, 1.0));
            const f64 length_squared = glm::dot(p, p);
            if (length_squared > 1e-12 && length_squared <= 1.0) {
                return p / glm::sqrt(length_squared);
            }
        }
    }

private:
    u64 state_ = 0;
    u64 increment_;
};

/// A well-mixed 32-bit hash of the inputs (for noise lattices and per-item seeds).
[[nodiscard]] constexpr u32 hash_u32(u32 value) noexcept {
    // "lowbias32" (C. Wellons, hash-prospector).
    value ^= value >> 16U;
    value *= 0x7feb352dU;
    value ^= value >> 15U;
    value *= 0x846ca68bU;
    value ^= value >> 16U;
    return value;
}
[[nodiscard]] constexpr u32 hash_combine(u32 seed, u32 value) noexcept {
    return hash_u32(seed ^ (value + 0x9e3779b9U + (seed << 6U) + (seed >> 2U)));
}

} // namespace plato
