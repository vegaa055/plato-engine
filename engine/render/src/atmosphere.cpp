#include <plato/render/atmosphere.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <span>
#include <thread>

namespace plato::render {

namespace {

bool in_range(const vec3& value, f32 most) noexcept {
    return value.x >= 0.0F && value.y >= 0.0F && value.z >= 0.0F && value.x <= most &&
           value.y <= most && value.z <= most;
}

/// Between the four entries around (x, y), each 0-1 from the first to the last.
vec3 sample(std::span<const vec4> table, u32 width, u32 height, f64 x, f64 y) noexcept {
    const f64 u = std::clamp(x, 0.0, 1.0) * static_cast<f64>(width - 1);
    const f64 v = std::clamp(y, 0.0, 1.0) * static_cast<f64>(height - 1);
    const u32 i = std::min(static_cast<u32>(u), width - 2);
    const u32 j = std::min(static_cast<u32>(v), height - 2);
    const auto s = static_cast<f32>(u - static_cast<f64>(i));
    const auto t = static_cast<f32>(v - static_cast<f64>(j));
    const usize at = usize{j} * width + i;
    return vec3(glm::mix(glm::mix(table[at], table[at + 1], s),
                         glm::mix(table[at + width], table[at + width + 1], s), t));
}

vec3 exp_of(const vec3& v) noexcept {
    return {std::exp(v.x), std::exp(v.y), std::exp(v.z)};
}

constexpr f64 per_sphere = 1.0 / (4.0 * pi); ///< light sent every way alike

/// By the cosine of the angle light turns through.
f64 rayleigh_phase(f64 cosine) noexcept {
    return 3.0 / (16.0 * pi) * (1.0 + cosine * cosine);
}

/// Cornette and Shanks's.
f64 mie_phase(f64 cosine, f64 g) noexcept {
    const f64 g2 = g * g;
    const f64 d = 1.0 + g2 - 2.0 * g * cosine;
    return 3.0 / (8.0 * pi) * (1.0 - g2) / (2.0 + g2) * (1.0 + cosine * cosine) /
           (d * std::sqrt(d));
}

/// The light tables are finest where the sun is at the horizon, and near the ground.
f64 light_x(f64 mu) noexcept {
    return 0.5 + 0.5 * std::copysign(std::sqrt(std::abs(mu)), mu);
}
f64 light_mu(f64 x) noexcept {
    const f64 s = 2.0 * x - 1.0;
    return s * std::abs(s);
}

/// How far to where the ray is `radius` from the middle, going out; the ray passes the middle
/// at `h` and starts `along` beyond that.
f64 leaves(f64 h2, f64 along, f64 radius) noexcept {
    return std::sqrt(std::max(radius * radius - h2, 0.0)) - along;
}

/// Works a table's rows out, some at a time: none needs another. It is done when a planet
/// comes into view, between two frames.
template <typename Row>
void each_row(u32 rows, const Row& row) {
    std::atomic<u32> next{0};
    const auto work = [&] {
        for (u32 j = next++; j < rows; j = next++) {
            row(j);
        }
    };
    std::vector<std::jthread> helpers(std::clamp(std::thread::hardware_concurrency(), 1U, 8U) - 1U);
    for (std::jthread& helper : helpers) {
        helper = std::jthread(work);
    }
    work();
} // the helpers' ends are waited for

} // namespace

Result<> AtmosphereDef::validate() const {
    if (!(height > 0.0F && height <= 1e8F)) {
        return fail(ErrorCode::InvalidData, "height must be above 0 and at most 1e8 m, not {}",
                    height);
    }
    if (!(rayleigh_height > 0.0F) || !(mie_height > 0.0F) || !(absorption_width > 0.0F)) {
        return fail(ErrorCode::InvalidData,
                    "rayleigh_height, mie_height and absorption_width must be above 0");
    }
    if (!in_range(rayleigh, 1.0F) || !in_range(mie, 1.0F) || !in_range(mie_absorption, 1.0F) ||
        !in_range(absorption, 1.0F)) {
        return fail(ErrorCode::InvalidData, "coefficients must be 0-1 a metre");
    }
    if (!(mie_forward >= 0.0F && mie_forward <= 0.99F)) {
        return fail(ErrorCode::InvalidData, "mie_forward must be 0-0.99, not {}", mie_forward);
    }
    if (!in_range(ground_color, 1.0F) || !in_range(refracted, 1.0F)) {
        return fail(ErrorCode::InvalidData, "ground_color and refracted must be 0-1");
    }
    return {};
}

Air::Air(const AtmosphereDef& def, f64 radius)
    : def_(def)
    , radius_(radius)
    , top_(radius + static_cast<f64>(def.height)) {
    make_through();
    make_multiple();
    make_gathered();
}

Air::Medium Air::medium(f64 altitude) const noexcept {
    const auto h = static_cast<f32>(std::max(altitude, 0.0));
    const vec3 rayleigh = def_.rayleigh * std::exp(-h / def_.rayleigh_height);
    const f32 dust = std::exp(-h / def_.mie_height);
    const f32 layer =
        std::max(0.0F, 1.0F - std::abs(h - def_.absorption_altitude) / def_.absorption_width);
    const vec3 mie = def_.mie * dust;
    return {.rayleigh = rayleigh,
            .mie = mie,
            .extinction = rayleigh + mie + def_.mie_absorption * dust + def_.absorption * layer};
}

vec3 Air::through_exact(f64 distance, f64 mu, u32 steps) const noexcept {
    const f64 along = distance * mu;
    const f64 h2 = distance * distance - along * along;
    const f64 length = leaves(h2, along, top_);
    vec3 depth{0.0F};
    // Finest where the air is thickest: at the start, or where the ray is lowest.
    const f64 lowest = std::clamp(-along, 0.0, length);
    const f64 first = -std::sqrt(lowest);
    const f64 last = std::sqrt(length - lowest);
    const f64 step = (last - first) / static_cast<f64>(steps);
    for (u32 i = 0; i < steps; ++i) {
        const f64 v = first + (static_cast<f64>(i) + 0.5) * step;
        const f64 s = along + lowest + v * std::abs(v);
        const f64 r = std::sqrt(h2 + s * s);
        depth += medium(r - radius_).extinction * static_cast<f32>(2.0 * std::abs(v) * step);
    }
    return exp_of(-depth);
}

// By how far the ray goes to leave the air, between the least and the most it can from there
// without meeting the ground: Bruneton's mapping, which is finest at the horizon.
vec3 Air::through(f64 distance, f64 mu) const noexcept {
    const f64 r = std::clamp(distance, radius_, top_);
    const f64 most = std::sqrt(top_ * top_ - radius_ * radius_);
    const f64 rho = std::sqrt(std::max(r * r - radius_ * radius_, 0.0));
    const f64 along = r * std::clamp(mu, -1.0, 1.0);
    const f64 length = std::max(leaves(r * r - along * along, along, top_), 0.0);
    const f64 least = top_ - r;
    return sample(tables_.through, AtmosphereTables::through_mus, AtmosphereTables::through_heights,
                  (length - least) / std::max(rho + most - least, 1.0), rho / most);
}

void Air::make_through() {
    constexpr u32 width = AtmosphereTables::through_mus;
    constexpr u32 height = AtmosphereTables::through_heights;
    tables_.through.resize(usize{width} * height);
    const f64 most = std::sqrt(top_ * top_ - radius_ * radius_);
    for (u32 j = 0; j < height; ++j) {
        const f64 rho = most * static_cast<f64>(j) / static_cast<f64>(height - 1);
        const f64 r = std::sqrt(rho * rho + radius_ * radius_);
        const f64 least = top_ - r;
        for (u32 i = 0; i < width; ++i) {
            const f64 length =
                least + (rho + most - least) * static_cast<f64>(i) / static_cast<f64>(width - 1);
            const f64 mu = length > 0.0
                               ? (most * most - rho * rho - length * length) / (2.0 * r * length)
                               : 1.0;
            tables_.through[usize{j} * width + i] =
                vec4(through_exact(r, std::clamp(mu, -1.0, 1.0), 40), 0.0F);
        }
    }
}

Air::Seen Air::march(const dvec3& from, const dvec3& direction, f64 length, const dvec3& to_sun,
                     u32 steps, bool alike, vec3* again) const {
    Seen seen;
    const f64 along = glm::dot(from, direction);
    const dvec3 closest = from - direction * along;
    const f64 h2 = glm::dot(closest, closest);
    if (h2 >= top_ * top_) {
        return seen;
    }
    // Distances are from where the ray passes the middle.
    const f64 half = std::sqrt(top_ * top_ - h2);
    const f64 begin = std::max(along, -half);
    f64 end = std::min(along + length, half);
    bool ground = false;
    if (h2 < radius_ * radius_) {
        const f64 surface = -std::sqrt(radius_ * radius_ - h2);
        if (surface >= begin && surface <= end) {
            end = surface;
            ground = true;
        }
    }
    if (!(end > begin)) {
        return seen;
    }
    const f64 cosine = glm::dot(direction, to_sun);
    const f64 rayleigh = alike ? per_sphere : rayleigh_phase(cosine);
    const f64 mie = alike ? per_sphere : mie_phase(cosine, static_cast<f64>(def_.mie_forward));

    const f64 lowest = std::clamp(0.0, begin, end);
    const f64 first = -std::sqrt(lowest - begin);
    const f64 last = std::sqrt(end - lowest);
    const f64 step = (last - first) / static_cast<f64>(steps);
    f64 before = begin;
    for (u32 i = 0; i < steps; ++i) {
        const f64 v = first + static_cast<f64>(i + 1) * step;
        const f64 after = i + 1 == steps ? end : lowest + v * std::abs(v);
        const f64 middle = 0.5 * (before + after);
        const auto size = static_cast<f32>(after - before);
        before = after;
        const dvec3 at = closest + direction * middle;
        const f64 r = std::sqrt(h2 + middle * middle);
        const f64 mu = glm::dot(at, to_sun) / r;
        const Medium air = medium(r - radius_);
        const vec3 scattering = air.rayleigh + air.mie;
        vec3 light{0.0F};
        // The planet's own shadow.
        const f64 horizon = -std::sqrt(std::max(1.0 - (radius_ / r) * (radius_ / r), 0.0));
        if (mu > horizon) {
            light = through(r, mu) *
                    (air.rayleigh * static_cast<f32>(rayleigh) + air.mie * static_cast<f32>(mie));
        }
        if (!tables_.multiple.empty()) {
            light += scattering *
                     sample(tables_.multiple, AtmosphereTables::light_mus,
                            AtmosphereTables::light_heights, light_x(mu),
                            std::sqrt(std::clamp((r - radius_) / (top_ - radius_), 0.0, 1.0)));
        }
        // Over the step, what is scattered in it is dimmed by it too.
        const vec3 kept = exp_of(-air.extinction * size);
        const vec3 weight = (vec3(1.0F) - kept) / glm::max(air.extinction, vec3(1e-12F));
        seen.light += seen.through * light * weight;
        if (again != nullptr) {
            *again += seen.through * scattering * weight;
        }
        seen.through *= kept;
    }
    if (ground && again != nullptr) {
        const dvec3 up = (closest + direction * end) / radius_;
        const f64 mu = glm::dot(up, to_sun);
        if (mu > 0.0) {
            seen.light +=
                seen.through * through(radius_, mu) * def_.ground_color * static_cast<f32>(mu / pi);
        }
    }
    return seen;
}

Air::Seen Air::look(const dvec3& from, const dvec3& direction, f64 length, const dvec3& to_sun,
                    u32 steps) const noexcept {
    Seen seen = march(from, direction, length, to_sun, steps, false, nullptr);
    seen.light *= static_cast<f32>(pi); // the sun that lights white to 1 sends pi a square metre
    return seen;
}

// Light scattered twice or more, taken to be the same from every way: of all the light that
// falls on a point from around after one scattering, a share comes back after another, and a
// share of that, and so on.
void Air::make_multiple() {
    constexpr u32 width = AtmosphereTables::light_mus;
    constexpr u32 height = AtmosphereTables::light_heights;
    constexpr u32 directions = 48;
    std::vector<vec4> table(usize{width} * height);
    each_row(height, [&](u32 j) {
        const f64 up = static_cast<f64>(j) / static_cast<f64>(height - 1);
        const f64 r = radius_ + (top_ - radius_) * std::clamp(up * up, 1e-5, 0.9999);
        for (u32 i = 0; i < width; ++i) {
            const f64 mu = light_mu(static_cast<f64>(i) / static_cast<f64>(width - 1));
            const dvec3 to_sun(std::sqrt(std::max(1.0 - mu * mu, 0.0)), mu, 0.0);
            vec3 twice{0.0F};
            vec3 share{0.0F};
            for (u32 d = 0; d < directions; ++d) { // evenly over the sphere
                const f64 y = 1.0 - (2.0 * static_cast<f64>(d) + 1.0) / directions;
                const f64 turn = static_cast<f64>(d) * pi * (3.0 - std::sqrt(5.0));
                const f64 level = std::sqrt(1.0 - y * y);
                vec3 again{0.0F};
                twice += march(dvec3(0.0, r, 0.0),
                               dvec3(level * std::cos(turn), y, level * std::sin(turn)), 4.0 * top_,
                               to_sun, 16, true, &again)
                             .light;
                share += again;
            }
            twice /= static_cast<f32>(directions);
            share /= static_cast<f32>(directions);
            table[usize{j} * width + i] = vec4(twice / (vec3(1.0F) - share), 0.0F);
        }
    });
    tables_.multiple = std::move(table);
}

void Air::make_gathered() {
    constexpr u32 width = AtmosphereTables::light_mus;
    constexpr u32 height = AtmosphereTables::light_heights;
    constexpr u32 rings = 6;
    constexpr u32 half = 4; // of the ways around: the others mirror them, either side of the sun
    tables_.gathered.resize(usize{width} * height);
    each_row(height, [&](u32 j) {
        const f64 up = static_cast<f64>(j) / static_cast<f64>(height - 1);
        const f64 r = radius_ + (top_ - radius_) * std::clamp(up * up, 1e-5, 0.9999);
        for (u32 i = 0; i < width; ++i) {
            const f64 mu = light_mu(static_cast<f64>(i) / static_cast<f64>(width - 1));
            const dvec3 to_sun(std::sqrt(std::max(1.0 - mu * mu, 0.0)), mu, 0.0);
            vec3 light{0.0F};
            for (u32 k = 0; k < rings * half; ++k) {
                // As much of the light that falls on the ground in each: the mean is what
                // white shows.
                const f64 s = (static_cast<f64>(k / half) + 0.5) / rings;
                const f64 turn = pi * (static_cast<f64>(k % half) + 0.5) / half;
                const f64 level = std::sqrt(s);
                light +=
                    look(dvec3(0.0, r, 0.0),
                         dvec3(level * std::cos(turn), std::sqrt(1.0 - s), level * std::sin(turn)),
                         4.0 * top_, to_sun, 12)
                        .light;
            }
            tables_.gathered[usize{j} * width + i] =
                vec4(light / static_cast<f32>(rings * half), 0.0F);
        }
    });
}

vec3 Air::gathered(f64 distance, f64 mu) const noexcept {
    return sample(tables_.gathered, AtmosphereTables::light_mus, AtmosphereTables::light_heights,
                  light_x(std::clamp(mu, -1.0, 1.0)),
                  std::sqrt(std::clamp((distance - radius_) / (top_ - radius_), 0.0, 1.0)));
}

} // namespace plato::render
