// Direct-summation gravity: the acceleration (and the potential) at each target from every
// source, O(N M) (ADR 0021).
//
// Sources are kept as a structure of arrays (x, y, z, gm), padded to a multiple of four
// with sources of gm 0, so the kernel reads them four at a time. The kernel runs on SSE2
// (two doubles at once, the x86-64 baseline) as four lanes, and its scalar version does
// the same arithmetic in the same order: the two give bit-identical results, and so
// would a wider SIMD version with the same four lanes. Targets are independent, so
// splitting them across jobs changes nothing either.
//
// Softening (Plummer): the pull of gm at distance r is gm r / (r^2 + eps^2)^(3/2), finite
// however close two bodies come. eps is one length for the whole system, so the pull
// between any two bodies is exactly symmetric and momentum is kept. A source at a
// target's very position (the target itself) adds nothing.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <span>
#include <vector>

namespace plato {
class JobSystem;
}

namespace plato::sim {

/// Point masses that pull, as a structure of arrays.
class GravitySources {
public:
    static constexpr usize lanes = 4;

    void clear() noexcept;
    /// Makes room for `count` sources; set each with set().
    void resize(usize count);
    void set(usize index, const dvec3& position, f64 gm) noexcept;
    void set_position(usize index, const dvec3& position) noexcept;

    /// Sources set (not counting padding).
    [[nodiscard]] usize size() const noexcept { return count_; }
    /// Size rounded up to a multiple of `lanes`: the arrays' length.
    [[nodiscard]] usize padded_size() const noexcept { return x_.size(); }
    [[nodiscard]] const f64* x() const noexcept { return x_.data(); }
    [[nodiscard]] const f64* y() const noexcept { return y_.data(); }
    [[nodiscard]] const f64* z() const noexcept { return z_.data(); }
    [[nodiscard]] const f64* gm() const noexcept { return gm_.data(); }

private:
    usize count_ = 0;
    std::vector<f64> x_, y_, z_, gm_;
};

enum class GravityKernel : u8 {
    Best,   ///< SIMD where the build has it (SSE2 on x86-64), else scalar
    Scalar, ///< the reference: the same results as SIMD, bit for bit
};

/// Fills `out[i]` with the acceleration at `targets[i]` (m/s^2) from every source, with
/// softening length `softening` (m). Splits the targets across `jobs` when there is
/// enough work (null: this thread). `out` has the targets' size.
void gravity_accelerations(const GravitySources& sources, std::span<const dvec3> targets,
                           std::span<dvec3> out, f64 softening, JobSystem* jobs = nullptr,
                           GravityKernel kernel = GravityKernel::Best);

/// Fills `out[i]` with the potential at `targets[i]` (J/kg) of every source, softened as
/// the pull is: the sum of -gm / sqrt(r^2 + softening^2). A body has no potential in its
/// own field: `self[i]` is target i's own source, left out, or -1 (an empty `self`: none
/// of them is a source). Otherwise as gravity_accelerations(): the same lanes, so the
/// same bits from either kernel, with jobs or without.
void gravity_potentials(const GravitySources& sources, std::span<const dvec3> targets,
                        std::span<const i64> self, std::span<f64> out, f64 softening,
                        JobSystem* jobs = nullptr, GravityKernel kernel = GravityKernel::Best);

/// Whether GravityKernel::Best is SIMD in this build.
[[nodiscard]] bool gravity_simd() noexcept;

/// The softened potential energy of a pair, per unit of the other's mass: -gm / sqrt(r^2
/// + eps^2) (J/kg).
[[nodiscard]] f64 softened_potential(const dvec3& from, const dvec3& at, f64 gm,
                                     f64 softening) noexcept;

} // namespace plato::sim
