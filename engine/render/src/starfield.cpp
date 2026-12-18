#include <plato/core/random.hpp>
#include <plato/render/environment.hpp>
#include <plato/render/starfield.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace plato::render {
namespace {

/// Stars per magnitude grow by about 10^0.48 (three times) each magnitude fainter:
/// density ~ e^(k m).
constexpr f64 magnitude_growth = 0.48 * std::numbers::ln10;

/// A magnitude from that distribution, by inverting its cumulative distribution.
f32 sample_magnitude(Pcg32& random) {
    const f64 span = static_cast<f64>(faintest_magnitude - brightest_magnitude);
    const f64 u = random.uniform();
    const f64 m = std::log1p(u * std::expm1(magnitude_growth * span)) / magnitude_growth;
    return brightest_magnitude + static_cast<f32>(m);
}

/// Most naked-eye stars are cool (K and G giants, the Sun's kind), a few are hot.
f32 sample_temperature(Pcg32& random) {
    const f64 u = random.uniform();
    if (u < 0.1) {
        return static_cast<f32>(random.uniform(10000.0, 30000.0)); // B and A
    }
    return static_cast<f32>(3000.0 + 5000.0 * std::pow(random.uniform(), 1.6)); // M to F
}

} // namespace

StarFieldDesc starfield_desc(const Sky& sky) noexcept {
    return {.seed = sky.star_seed,
            .count = sky.star_count,
            .galactic_pole = sky.galactic_pole,
            .band_width = sky.band_width,
            .galactic_share = sky.galactic_stars};
}

f32 star_flux(f32 magnitude) noexcept {
    return std::pow(10.0F, -0.4F * magnitude);
}

vec3 blackbody_color(f32 kelvin) noexcept {
    // Tanner Helland's fit of the black-body locus in sRGB, then made linear.
    const f64 t = std::clamp(static_cast<f64>(kelvin), 1000.0, 40000.0) / 100.0;
    f64 r = 255.0;
    f64 g = 0.0;
    f64 b = 255.0;
    if (t > 66.0) {
        r = 329.698727446 * std::pow(t - 60.0, -0.1332047592);
        g = 288.1221695283 * std::pow(t - 60.0, -0.0755148492);
    } else {
        g = 99.4708025861 * std::log(t) - 161.1195681661;
        if (t < 19.0) {
            b = 0.0;
        } else if (t < 66.0) {
            b = 138.5177312231 * std::log(t - 10.0) - 305.0447927307;
        }
    }
    const auto linear = [](f64 srgb) {
        return static_cast<f32>(std::pow(std::clamp(srgb, 0.0, 255.0) / 255.0, 2.2));
    };
    const vec3 color(linear(r), linear(g), linear(b));
    return color / std::max({color.r, color.g, color.b});
}

std::vector<Star> generate_starfield(const StarFieldDesc& desc) {
    std::vector<Star> stars;
    stars.reserve(desc.count);
    Pcg32 random(desc.seed, 0x5354415253ULL); // "STARS"

    // The band's frame: the pole, and two axes in its plane.
    const f32 pole_length = glm::length(desc.galactic_pole);
    const dvec3 pole =
        pole_length > 1e-6F ? dvec3(desc.galactic_pole / pole_length) : dvec3(0.0, 1.0, 0.0);
    const dvec3 hint = std::abs(pole.y) < 0.9 ? dvec3(0.0, 1.0, 0.0) : dvec3(1.0, 0.0, 0.0);
    const dvec3 u = glm::normalize(glm::cross(hint, pole));
    const dvec3 v = glm::cross(pole, u);
    const f64 width = std::max(static_cast<f64>(desc.band_width), 0.01);

    for (u32 i = 0; i < desc.count; ++i) {
        dvec3 direction;
        if (random.uniform() < static_cast<f64>(desc.galactic_share)) {
            // Around the band: uniform in longitude, latitude roughly normal (Box-Muller),
            // kept within the hemisphere.
            const f64 longitude = random.uniform(0.0, 2.0 * std::numbers::pi);
            const f64 normal = std::sqrt(-2.0 * std::log(1.0 - random.uniform())) *
                               std::cos(2.0 * std::numbers::pi * random.uniform());
            const f64 latitude = std::clamp(normal * width, -1.5, 1.5);
            direction = std::cos(latitude) * (std::cos(longitude) * u + std::sin(longitude) * v) +
                        std::sin(latitude) * pole;
        } else {
            direction = random.unit_vector();
        }
        const f32 temperature = sample_temperature(random);
        // Paler than a black body, as the eye sees stars.
        const vec3 color = glm::mix(blackbody_color(temperature), vec3(1.0F), 0.35F);
        stars.push_back({.direction = vec3(glm::normalize(direction)),
                         .magnitude = sample_magnitude(random),
                         .color = color / std::max({color.r, color.g, color.b}),
                         .temperature = temperature});
    }
    return stars;
}

} // namespace plato::render
