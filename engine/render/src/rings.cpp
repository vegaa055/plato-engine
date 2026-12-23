#include <plato/render/rings.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace plato::render {

namespace {

/// 0-1, the same for the same numbers.
f64 hash(i64 at, u32 seed) noexcept {
    u64 x = static_cast<u64>(at) * 0x9e3779b97f4a7c15ULL + u64{seed} * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
    x ^= x >> 31U;
    return static_cast<f64>(x >> 11U) * 0x1.0p-53;
}

/// Smooth noise about 0, within -1 to 1.
f64 noise(f64 at, u32 seed) noexcept {
    const f64 whole = std::floor(at);
    const f64 part = at - whole;
    const auto i = static_cast<i64>(whole);
    return 2.0 * std::lerp(hash(i, seed), hash(i + 1, seed), part * part * (3.0 - 2.0 * part)) -
           1.0;
}

} // namespace

Result<> RingsDef::validate() const {
    if (bands.size() < 2 || bands.size() > 256) {
        return fail(ErrorCode::InvalidData, "rings need 2-256 bands, not {}", bands.size());
    }
    if (!(bands.front().radius > 0.0) || !(bands.back().radius > bands.front().radius) ||
        !(bands.back().radius <= 1e15)) {
        return fail(ErrorCode::InvalidData,
                    "bands must be at radii above 0, and end further out than they begin");
    }
    for (usize i = 0; i < bands.size(); ++i) {
        const RingBand& band = bands[i];
        if (i > 0 && !(band.radius >= bands[i - 1].radius)) {
            return fail(ErrorCode::InvalidData, "band {} is not further out than the one before",
                        i);
        }
        if (!(band.depth >= 0.0F && band.depth <= 100.0F)) {
            return fail(ErrorCode::InvalidData, "band {}: depth must be 0-100, not {}", i,
                        band.depth);
        }
        if (!(glm::all(glm::greaterThanEqual(band.color, vec3(0.0F))) &&
              glm::all(glm::lessThanEqual(band.color, vec3(1.0F))))) {
            return fail(ErrorCode::InvalidData, "band {}: color must be 0-1", i);
        }
    }
    if (!(ringlets >= 0.0F && ringlets <= 1.0F) || !(ringlet_width > 0.0)) {
        return fail(ErrorCode::InvalidData, "ringlets must be 0-1, and ringlet_width above 0");
    }
    return {};
}

RingProfile make_ring_profile(const RingsDef& def) {
    RingProfile profile;
    profile.inner = def.bands.front().radius;
    profile.outer = def.bands.back().radius;
    profile.texels.reserve(usize{RingProfile::size} * 2);
    const f64 texel = (profile.outer - profile.inner) / RingProfile::size;
    constexpr u32 finer = 4; // looked at in each, so that a narrow gap is not missed
    for (u32 i = 0; i < RingProfile::size; ++i) {
        vec4 sum{0.0F};
        for (u32 k = 0; k < finer; ++k) {
            const f64 radius =
                profile.inner + (static_cast<f64>(i) + (static_cast<f64>(k) + 0.5) / finer) * texel;
            const auto after =
                std::max(std::ranges::upper_bound(def.bands, radius, {}, &RingBand::radius),
                         std::next(def.bands.begin()));
            const RingBand& b = after == def.bands.end() ? def.bands.back() : *after;
            const RingBand& a = *std::prev(after);
            const f64 span = b.radius - a.radius;
            const auto t = static_cast<f32>(
                span > 0.0 ? std::clamp((radius - a.radius) / span, 0.0, 1.0) : 1.0);
            const f64 grain = 0.6 * noise(radius / def.ringlet_width, def.seed) +
                              0.4 * noise(radius / def.ringlet_width * 3.7, def.seed + 1);
            const f32 depth = glm::mix(a.depth, b.depth, t) *
                              std::max(0.0F, 1.0F + def.ringlets * static_cast<f32>(grain));
            sum += vec4(glm::mix(a.color, b.color, t), std::exp(-depth));
        }
        profile.texels.push_back(sum / static_cast<f32>(finer));
    }
    usize from = 0;
    for (u32 count = RingProfile::size / 2; count > 0; count /= 2) {
        const usize next = profile.texels.size();
        for (u32 i = 0; i < count; ++i) {
            const vec4 a = profile.texels[from + 2 * usize{i}];
            const vec4 b = profile.texels[from + 2 * usize{i} + 1];
            // The colour is of what is there, not of the gaps.
            const f32 wa = 1.0F - a.a + 1e-6F;
            const f32 wb = 1.0F - b.a + 1e-6F;
            profile.texels.emplace_back((vec3(a) * wa + vec3(b) * wb) / (wa + wb),
                                        0.5F * (a.a + b.a));
        }
        from = next;
    }
    return profile;
}

vec4 RingProfile::at(f64 radius, f64 width) const noexcept {
    if (texels.empty() || radius < inner || radius > outer) {
        return {0.0F, 0.0F, 0.0F, 1.0F};
    }
    const f64 across = (radius - inner) / (outer - inner);
    const f64 texel = (outer - inner) / size;
    const f64 level =
        std::clamp(std::log2(std::max(width / texel, 1.0)), 0.0, static_cast<f64>(levels - 1));
    const auto in_level = [&](u32 l) {
        const u32 count = size >> l;
        const usize first = 2 * usize{size} - 2 * usize{count};
        const f64 u = std::clamp(across * count - 0.5, 0.0, static_cast<f64>(count - 1));
        const auto i = static_cast<u32>(u);
        const u32 j = std::min(i + 1, count - 1);
        return glm::mix(texels[first + i], texels[first + j],
                        static_cast<f32>(u - static_cast<f64>(i)));
    };
    const auto lower = static_cast<u32>(level);
    return glm::mix(in_level(lower), in_level(std::min(lower + 1, levels - 1)),
                    static_cast<f32>(level - static_cast<f64>(lower)));
}

} // namespace plato::render
