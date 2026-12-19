#include <plato/core/assert.hpp>
#include <plato/core/jobs.hpp>
#include <plato/sim/gravity.hpp>

#include <cmath>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define PLATO_GRAVITY_SSE2 1
#else
#define PLATO_GRAVITY_SSE2 0
#endif

namespace plato::sim {

namespace {

constexpr usize lanes = GravitySources::lanes;
/// Below this many target-source pairs, one thread does it all: jobs cost more.
constexpr usize parallel_pairs = 64 * 1024;
/// Targets per job, at least.
constexpr u32 targets_per_job = 32;

/// The reference: four lanes, each summing every fourth source, in the order the SIMD
/// kernel uses, then (lane 0 + lane 1) + (lane 2 + lane 3).
dvec3 accelerate_scalar(const GravitySources& sources, const dvec3& at, f64 eps2) {
    f64 ax[lanes] = {};
    f64 ay[lanes] = {};
    f64 az[lanes] = {};
    const f64* sx = sources.x();
    const f64* sy = sources.y();
    const f64* sz = sources.z();
    const f64* sgm = sources.gm();
    for (usize j = 0; j < sources.padded_size(); j += lanes) {
        for (usize lane = 0; lane < lanes; ++lane) {
            const f64 dx = sx[j + lane] - at.x;
            const f64 dy = sy[j + lane] - at.y;
            const f64 dz = sz[j + lane] - at.z;
            const f64 r2 = ((dx * dx + dy * dy) + dz * dz) + eps2;
            const f64 f = r2 != 0.0 ? sgm[j + lane] / (r2 * std::sqrt(r2)) : 0.0;
            ax[lane] += f * dx;
            ay[lane] += f * dy;
            az[lane] += f * dz;
        }
    }
    return {(ax[0] + ax[1]) + (ax[2] + ax[3]), (ay[0] + ay[1]) + (ay[2] + ay[3]),
            (az[0] + az[1]) + (az[2] + az[3])};
}

/// The four gms at block `j`, with source `self`'s left out (0) if it is among them:
/// `copy` is room for the changed ones.
const f64* gms_without(const f64* sgm, usize j, i64 self, f64 (&copy)[lanes]) {
    if (self < 0 || static_cast<usize>(self) / lanes * lanes != j) {
        return sgm + j;
    }
    for (usize lane = 0; lane < lanes; ++lane) {
        copy[lane] = sgm[j + lane];
    }
    copy[static_cast<usize>(self) - j] = 0.0;
    return copy;
}

f64 potential_scalar(const GravitySources& sources, const dvec3& at, i64 self, f64 eps2) {
    f64 u[lanes] = {};
    f64 copy[lanes];
    const f64* sx = sources.x();
    const f64* sy = sources.y();
    const f64* sz = sources.z();
    for (usize j = 0; j < sources.padded_size(); j += lanes) {
        const f64* gm = gms_without(sources.gm(), j, self, copy);
        for (usize lane = 0; lane < lanes; ++lane) {
            const f64 dx = sx[j + lane] - at.x;
            const f64 dy = sy[j + lane] - at.y;
            const f64 dz = sz[j + lane] - at.z;
            const f64 r2 = ((dx * dx + dy * dy) + dz * dz) + eps2;
            u[lane] += r2 != 0.0 ? gm[lane] / std::sqrt(r2) : 0.0;
        }
    }
    return -((u[0] + u[1]) + (u[2] + u[3]));
}

#if PLATO_GRAVITY_SSE2

f64 lane_sum(__m128d low, __m128d high) {
    const f64 a = _mm_cvtsd_f64(low) + _mm_cvtsd_f64(_mm_unpackhi_pd(low, low));
    const f64 b = _mm_cvtsd_f64(high) + _mm_cvtsd_f64(_mm_unpackhi_pd(high, high));
    return a + b;
}

/// Two lanes of the four: sources j and j + 1, into accumulators ax, ay, az.
inline void pull_pair(const f64* sx, const f64* sy, const f64* sz, const f64* sgm, usize j,
                      __m128d px, __m128d py, __m128d pz, __m128d eps2, __m128d& ax, __m128d& ay,
                      __m128d& az) {
    const __m128d dx = _mm_sub_pd(_mm_loadu_pd(sx + j), px);
    const __m128d dy = _mm_sub_pd(_mm_loadu_pd(sy + j), py);
    const __m128d dz = _mm_sub_pd(_mm_loadu_pd(sz + j), pz);
    const __m128d r2 = _mm_add_pd(
        _mm_add_pd(_mm_add_pd(_mm_mul_pd(dx, dx), _mm_mul_pd(dy, dy)), _mm_mul_pd(dz, dz)), eps2);
    const __m128d s = _mm_mul_pd(r2, _mm_sqrt_pd(r2));
    // A source at the target itself (r2 = 0): gm / 0 is masked to 0.
    const __m128d f =
        _mm_and_pd(_mm_div_pd(_mm_loadu_pd(sgm + j), s), _mm_cmpneq_pd(r2, _mm_setzero_pd()));
    ax = _mm_add_pd(ax, _mm_mul_pd(f, dx));
    ay = _mm_add_pd(ay, _mm_mul_pd(f, dy));
    az = _mm_add_pd(az, _mm_mul_pd(f, dz));
}

dvec3 accelerate_sse2(const GravitySources& sources, const dvec3& at, f64 eps2) {
    const __m128d px = _mm_set1_pd(at.x);
    const __m128d py = _mm_set1_pd(at.y);
    const __m128d pz = _mm_set1_pd(at.z);
    const __m128d e2 = _mm_set1_pd(eps2);
    __m128d ax01 = _mm_setzero_pd();
    __m128d ay01 = _mm_setzero_pd();
    __m128d az01 = _mm_setzero_pd();
    __m128d ax23 = _mm_setzero_pd();
    __m128d ay23 = _mm_setzero_pd();
    __m128d az23 = _mm_setzero_pd();
    const f64* sx = sources.x();
    const f64* sy = sources.y();
    const f64* sz = sources.z();
    const f64* sgm = sources.gm();
    for (usize j = 0; j < sources.padded_size(); j += lanes) {
        pull_pair(sx, sy, sz, sgm, j, px, py, pz, e2, ax01, ay01, az01);
        pull_pair(sx, sy, sz, sgm, j + 2, px, py, pz, e2, ax23, ay23, az23);
    }
    return {lane_sum(ax01, ax23), lane_sum(ay01, ay23), lane_sum(az01, az23)};
}

/// Two lanes of a potential: the sources at sx, sy, sz, their gms at `gm`.
inline __m128d potential_pair(const f64* sx, const f64* sy, const f64* sz, const f64* gm,
                              __m128d px, __m128d py, __m128d pz, __m128d eps2) {
    const __m128d dx = _mm_sub_pd(_mm_loadu_pd(sx), px);
    const __m128d dy = _mm_sub_pd(_mm_loadu_pd(sy), py);
    const __m128d dz = _mm_sub_pd(_mm_loadu_pd(sz), pz);
    const __m128d r2 = _mm_add_pd(
        _mm_add_pd(_mm_add_pd(_mm_mul_pd(dx, dx), _mm_mul_pd(dy, dy)), _mm_mul_pd(dz, dz)), eps2);
    return _mm_and_pd(_mm_div_pd(_mm_loadu_pd(gm), _mm_sqrt_pd(r2)),
                      _mm_cmpneq_pd(r2, _mm_setzero_pd()));
}

f64 potential_sse2(const GravitySources& sources, const dvec3& at, i64 self, f64 eps2) {
    const __m128d px = _mm_set1_pd(at.x);
    const __m128d py = _mm_set1_pd(at.y);
    const __m128d pz = _mm_set1_pd(at.z);
    const __m128d e2 = _mm_set1_pd(eps2);
    __m128d u01 = _mm_setzero_pd();
    __m128d u23 = _mm_setzero_pd();
    f64 copy[lanes];
    const f64* sx = sources.x();
    const f64* sy = sources.y();
    const f64* sz = sources.z();
    for (usize j = 0; j < sources.padded_size(); j += lanes) {
        const f64* gm = gms_without(sources.gm(), j, self, copy);
        u01 = _mm_add_pd(u01, potential_pair(sx + j, sy + j, sz + j, gm, px, py, pz, e2));
        u23 = _mm_add_pd(
            u23, potential_pair(sx + j + 2, sy + j + 2, sz + j + 2, gm + 2, px, py, pz, e2));
    }
    return -lane_sum(u01, u23);
}

#endif

void accelerate_range(const GravitySources& sources, std::span<const dvec3> targets,
                      std::span<dvec3> out, f64 eps2, GravityKernel kernel, usize begin,
                      usize end) {
#if PLATO_GRAVITY_SSE2
    if (kernel == GravityKernel::Best) {
        for (usize i = begin; i < end; ++i) {
            out[i] = accelerate_sse2(sources, targets[i], eps2);
        }
        return;
    }
#endif
    (void)kernel;
    for (usize i = begin; i < end; ++i) {
        out[i] = accelerate_scalar(sources, targets[i], eps2);
    }
}

void potential_range(const GravitySources& sources, std::span<const dvec3> targets,
                     std::span<const i64> self, std::span<f64> out, f64 eps2, GravityKernel kernel,
                     usize begin, usize end) {
#if PLATO_GRAVITY_SSE2
    if (kernel == GravityKernel::Best) {
        for (usize i = begin; i < end; ++i) {
            out[i] = potential_sse2(sources, targets[i], self.empty() ? -1 : self[i], eps2);
        }
        return;
    }
#endif
    (void)kernel;
    for (usize i = begin; i < end; ++i) {
        out[i] = potential_scalar(sources, targets[i], self.empty() ? -1 : self[i], eps2);
    }
}

/// Runs `range(begin, end)` over all the targets: across `jobs` if there is enough work.
template <class Range>
void over_targets(usize targets, usize sources, JobSystem* jobs, const Range& range) {
    if (jobs != nullptr && targets * sources >= parallel_pairs && targets > targets_per_job) {
        jobs->parallel_for(static_cast<u32>(targets), targets_per_job,
                           [&](u32 begin, u32 end, u32) { range(begin, end); });
        return;
    }
    range(usize{0}, targets);
}

} // namespace

void GravitySources::clear() noexcept {
    count_ = 0;
    x_.clear();
    y_.clear();
    z_.clear();
    gm_.clear();
}

void GravitySources::resize(usize count) {
    count_ = count;
    const usize padded = (count + lanes - 1) / lanes * lanes;
    // Padding: sources of no mass at the origin, which pull nothing.
    for (auto* array : {&x_, &y_, &z_, &gm_}) {
        array->assign(padded, 0.0);
    }
}

void GravitySources::set(usize index, const dvec3& position, f64 gm) noexcept {
    PLATO_ASSERT(index < count_);
    set_position(index, position);
    gm_[index] = gm;
}

void GravitySources::set_position(usize index, const dvec3& position) noexcept {
    PLATO_ASSERT(index < count_);
    x_[index] = position.x;
    y_[index] = position.y;
    z_[index] = position.z;
}

void gravity_accelerations(const GravitySources& sources, std::span<const dvec3> targets,
                           std::span<dvec3> out, f64 softening, JobSystem* jobs,
                           GravityKernel kernel) {
    PLATO_ASSERT(out.size() == targets.size());
    const f64 eps2 = softening * softening;
    over_targets(targets.size(), sources.padded_size(), jobs, [&](usize begin, usize end) {
        accelerate_range(sources, targets, out, eps2, kernel, begin, end);
    });
}

void gravity_potentials(const GravitySources& sources, std::span<const dvec3> targets,
                        std::span<const i64> self, std::span<f64> out, f64 softening,
                        JobSystem* jobs, GravityKernel kernel) {
    PLATO_ASSERT(out.size() == targets.size());
    PLATO_ASSERT(self.empty() || self.size() == targets.size());
    const f64 eps2 = softening * softening;
    over_targets(targets.size(), sources.padded_size(), jobs, [&](usize begin, usize end) {
        potential_range(sources, targets, self, out, eps2, kernel, begin, end);
    });
}

bool gravity_simd() noexcept {
    return PLATO_GRAVITY_SSE2 != 0;
}

f64 softened_potential(const dvec3& from, const dvec3& at, f64 gm, f64 softening) noexcept {
    const dvec3 d = from - at;
    const f64 r2 = ((d.x * d.x + d.y * d.y) + d.z * d.z) + softening * softening;
    return r2 > 0.0 ? -gm / std::sqrt(r2) : 0.0;
}

} // namespace plato::sim
