#include <plato/core/file.hpp>
#include <plato/core/noise.hpp>
#include <plato/core/random.hpp>
#include <plato/terrain/surface.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace plato::terrain {

namespace {

f64 smoothstep(f64 from, f64 to, f64 value) noexcept {
    const f64 t = std::clamp((value - from) / (to - from), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

/// Ridged noise in [0, 1]: crests where gradient noise crosses 0, each octave stronger on
/// the crests of the one before, so valleys stay smooth.
f64 ridged(dvec3 p, u32 octaves, f64 gain, u32 seed) noexcept {
    f64 sum = 0.0;
    f64 total = 0.0;
    f64 amplitude = 1.0;
    f64 weight = 1.0;
    for (u32 octave = 0; octave < octaves; ++octave) {
        const f64 crest =
            1.0 - std::min(std::abs(noise::gradient(p, hash_combine(seed, octave))), 1.0);
        const f64 value = crest * crest * weight;
        sum += amplitude * value;
        total += amplitude;
        weight = std::min(value * 1.8, 1.0);
        amplitude *= gain;
        p *= 2.0;
    }
    return sum / total;
}

/// How far a crater's thrown-out rim reaches, in radii.
constexpr f64 crater_reach = 1.6;
/// A rim's height, as a share of the crater's depth.
constexpr f64 crater_rim = 0.25;

/// Craters of diameters up to 1, depths up to 1, one to a cell of the lattice at most. A
/// crater is what a ball leaves in the ground, so those whose centres are off the surface
/// are smaller and shallower: no two are quite alike.
f64 craters(const dvec3& p, f64 density, u32 seed) noexcept {
    // Cells twice as wide as the farthest a crater reaches: only the 8 nearest can matter.
    constexpr f64 cell = crater_reach;
    const dvec3 q = p / cell;
    const dvec3 base = glm::floor(q - 0.5);
    f64 sum = 0.0;
    for (u32 corner = 0; corner < 8; ++corner) {
        const dvec3 at =
            base + dvec3(static_cast<f64>(corner & 1U), static_cast<f64>((corner >> 1U) & 1U),
                         static_cast<f64>(corner >> 2U));
        u32 hash = hash_combine(seed, static_cast<u32>(static_cast<i64>(at.x)));
        hash = hash_combine(hash, static_cast<u32>(static_cast<i64>(at.y)));
        hash = hash_combine(hash, static_cast<u32>(static_cast<i64>(at.z)));
        const auto random = [&hash] {
            hash = hash_u32(hash + 0x9E3779B9U);
            return static_cast<f64>(hash) * 0x1.0p-32;
        };
        if (random() >= density) {
            continue;
        }
        const f64 x = random();
        const f64 y = random();
        const f64 z = random();
        const f64 size = random();
        const f64 radius = 0.5 * (0.3 + 0.7 * size * size); // more small ones than large
        const f64 t = glm::length(q - at - dvec3(x, y, z)) * cell / radius;
        if (t >= crater_reach) {
            continue;
        }
        const f64 depth = 2.0 * radius;
        if (t < 1.0) {
            sum += depth * (t * t * (1.0 + crater_rim) - 1.0);
        } else {
            const f64 out = (crater_reach - t) / (crater_reach - 1.0);
            sum += depth * crater_rim * out * out;
        }
    }
    return sum;
}

f64 octave_sum(const TerrainLayer& layer) noexcept {
    f64 sum = 0.0;
    f64 amplitude = 1.0;
    for (u32 octave = 0; octave < layer.octaves; ++octave) {
        sum += amplitude;
        amplitude *= layer.gain;
    }
    return sum;
}

} // namespace

f64 Heightmap::sample(const dvec3& direction) const noexcept {
    const f64 east = std::atan2(direction.x, direction.z); // -pi to pi
    const f64 north = std::asin(std::clamp(direction.y, -1.0, 1.0));
    const auto columns = static_cast<i64>(width);
    const auto rows = static_cast<i64>(height);
    const f64 x = (east / tau + 0.5) * static_cast<f64>(width) - 0.5;
    const f64 y = (0.5 - north / pi) * static_cast<f64>(height) - 0.5;
    const auto x0 = static_cast<i64>(std::floor(x));
    const auto y0 = static_cast<i64>(std::floor(y));
    const auto at = [&](i64 column, i64 row) {
        // Past a pole, the row on its other side, half way round.
        if (row < 0 || row >= rows) {
            row = row < 0 ? -1 - row : 2 * rows - 1 - row;
            column += columns / 2;
        }
        column = ((column % columns) + columns) % columns;
        row = std::clamp<i64>(row, 0, rows - 1);
        return static_cast<f64>(metres[static_cast<usize>(row * columns + column)]);
    };
    const auto cubic = [](f64 a, f64 b, f64 c, f64 d, f64 t) {
        return b +
               0.5 * t *
                   (c - a + t * (2.0 * a - 5.0 * b + 4.0 * c - d + t * (3.0 * (b - c) + d - a)));
    };
    const f64 tx = x - static_cast<f64>(x0);
    const f64 ty = y - static_cast<f64>(y0);
    const auto along = [&](i64 row) {
        return cubic(at(x0 - 1, row), at(x0, row), at(x0 + 1, row), at(x0 + 2, row), tx);
    };
    return cubic(along(y0 - 1), along(y0), along(y0 + 1), along(y0 + 2), ty);
}

Result<Heightmap> read_heightmap(const TerrainHeightmap& def, const std::filesystem::path& file) {
    auto bytes = files::read_bytes(file);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    const usize count = usize{def.width} * def.height;
    if (bytes->size() != count * 2) {
        return fail(ErrorCode::InvalidData, "{} holds {} bytes; {} by {} 16-bit heights are {}",
                    file.string(), bytes->size(), def.width, def.height, count * 2);
    }
    Heightmap map{.width = def.width, .height = def.height, .metres = {}};
    map.metres.reserve(count);
    for (usize i = 0; i < count; ++i) {
        const u32 value = std::to_integer<u32>((*bytes)[2 * i]) |
                          (std::to_integer<u32>((*bytes)[2 * i + 1]) << 8U);
        map.metres.push_back(
            static_cast<f32>(def.low + (def.high - def.low) * static_cast<f64>(value) / 65535.0));
    }
    return map;
}

Result<std::shared_ptr<const Surface>> Surface::create(TerrainDef def, Heightmap heightmap) {
    if (auto valid = def.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    const usize count = usize{heightmap.width} * heightmap.height;
    if (def.heightmap.file.empty() != heightmap.metres.empty() ||
        heightmap.metres.size() != count) {
        return fail(ErrorCode::InvalidArgument,
                    "a heightmap goes with a definition that names one, and is {} by {}",
                    def.heightmap.width, def.heightmap.height);
    }
    Surface surface;
    if (count > 0) {
        const auto [low, high] = std::ranges::minmax(heightmap.metres);
        // A cubic overshoots by at most a quarter of the step it is between, twice.
        const f64 over = 0.3 * (static_cast<f64>(high) - static_cast<f64>(low));
        surface.lowest_ = static_cast<f64>(low) - over;
        surface.highest_ = static_cast<f64>(high) + over;
    }
    for (const TerrainLayer& layer : def.layers) {
        if (layer.kind == "ridged") {
            surface.kinds_.push_back(Kind::Ridged);
            surface.highest_ += layer.height;
        } else if (layer.kind == "craters") {
            surface.kinds_.push_back(Kind::Craters);
            // Bowls can overlap, but rarely more than two deep.
            surface.lowest_ -= 2.0 * layer.height * octave_sum(layer);
            surface.highest_ += 2.0 * crater_rim * layer.height * octave_sum(layer);
        } else {
            surface.kinds_.push_back(Kind::Fbm);
            surface.lowest_ -= layer.height;
            surface.highest_ += layer.height;
        }
    }
    if (def.sea) {
        surface.lowest_ = std::max(surface.lowest_, def.sea_level);
        surface.highest_ = std::max(surface.highest_, def.sea_level);
    }
    surface.def_ = std::move(def);
    surface.heightmap_ = std::move(heightmap);
    return std::make_shared<const Surface>(std::move(surface));
}

f64 Surface::ground(const dvec3& direction) const noexcept {
    f64 height = heightmap_.metres.empty() ? 0.0 : heightmap_.sample(direction);
    const dvec3 place = direction * def_.radius;
    for (usize i = 0; i < kinds_.size(); ++i) {
        const TerrainLayer& layer = def_.layers[i];
        f64 share = 1.0;
        if (layer.fade_to > layer.fade_from) {
            share = smoothstep(layer.fade_from, layer.fade_to, height);
            if (share <= 0.0) {
                continue;
            }
        }
        const u32 seed = hash_combine(def_.seed, static_cast<u32>(i));
        const dvec3 p = place / layer.feature;
        f64 value = 0.0;
        switch (kinds_[i]) {
        case Kind::Fbm:
            value = std::clamp(
                noise::fbm(p, {.octaves = layer.octaves, .lacunarity = 2.0, .gain = layer.gain},
                           seed),
                -1.0, 1.0);
            break;
        case Kind::Ridged: value = ridged(p, layer.octaves, layer.gain, seed); break;
        case Kind::Craters: {
            f64 amplitude = 1.0;
            dvec3 q = p;
            for (u32 octave = 0; octave < layer.octaves; ++octave) {
                value += amplitude * craters(q, layer.density, hash_combine(seed, octave));
                amplitude *= layer.gain;
                q *= 2.0;
            }
            break;
        }
        }
        height += share * layer.height * value;
    }
    return height;
}

f64 Surface::height(const dvec3& direction) const noexcept {
    const f64 height = ground(direction);
    return def_.sea ? std::max(height, def_.sea_level) : height;
}

u32 Surface::color(const dvec3& direction, f64 ground) const noexcept {
    const auto pack = [](const vec3& color, u32 water) {
        const auto channel = [](f32 value) {
            // Square roots: 8 bits of linear light would band in the dark.
            return static_cast<u32>(std::lround(std::sqrt(std::clamp(value, 0.0F, 1.0F)) * 255.0F));
        };
        return channel(color.r) | (channel(color.g) << 8U) | (channel(color.b) << 16U) |
               (water << 24U);
    };
    if (def_.sea && ground < def_.sea_level) {
        const f64 depth = 1.0 - std::exp(-3.0 * (def_.sea_level - ground) / def_.deep_at);
        return pack(glm::mix(def_.shallow_color, def_.deep_color, static_cast<f32>(depth)), 255);
    }
    if (def_.colors.empty()) {
        return pack(vec3(0.4F), 0);
    }
    f64 height = ground;
    if (def_.color_noise > 0.0) {
        height += def_.color_noise * noise::fbm(direction * (def_.radius / def_.color_feature),
                                                {.octaves = 5}, hash_combine(def_.seed, 0xC0102U));
    }
    const f64 pole = direction.y * direction.y;
    height += def_.polar_height * pole * pole * pole;
    const auto above = std::ranges::upper_bound(def_.colors, height, {}, &TerrainColor::height);
    if (above == def_.colors.begin()) {
        return pack(above->color, 0);
    }
    const TerrainColor& low = *(above - 1);
    if (above == def_.colors.end()) {
        return pack(low.color, 0);
    }
    const f64 t = (height - low.height) / (above->height - low.height);
    return pack(glm::mix(low.color, above->color, static_cast<f32>(t)), 0);
}

f64 Surface::unresolved(f64 spacing) const noexcept {
    // A wave of height a and length l strays from chords of length s by about 5 a (s / l)^2,
    // and by no more than itself.
    f64 sum = 0.0;
    const auto add = [&](f64 amplitude, f64 length) {
        const f64 ratio = spacing / length;
        sum += amplitude * std::min(5.0 * ratio * ratio, 1.0);
    };
    if (heightmap_.width > 0) {
        add(def_.heightmap.high - def_.heightmap.low,
            tau * def_.radius / static_cast<f64>(heightmap_.width) * 4.0);
    }
    for (const TerrainLayer& layer : def_.layers) {
        f64 amplitude = layer.height;
        f64 length = layer.feature;
        for (u32 octave = 0; octave < layer.octaves; ++octave) {
            add(amplitude, length);
            amplitude *= layer.gain;
            length *= 0.5;
        }
    }
    return sum;
}

f64 Surface::rise(f64 distance) const noexcept {
    // A feature of height a and length l is no steeper than about 5 a / l, craters (whose
    // bowls overlap) 10 a / l; and it rises by no more than its whole height, up and down.
    const auto climb = [&](f64 amplitude, f64 length, f64 steepest) {
        return amplitude * std::min(steepest * distance / length, 2.0);
    };
    f64 sum = 0.0;
    if (heightmap_.width > 0) {
        // Its steps are one sample long, in longitude shorter towards the poles.
        sum = climb(1.6 * (def_.heightmap.high - def_.heightmap.low),
                    pi * def_.radius / static_cast<f64>(heightmap_.height), 5.0);
    }
    for (usize i = 0; i < kinds_.size(); ++i) {
        const TerrainLayer& layer = def_.layers[i];
        f64 rises = 0.0;
        f64 amplitude = layer.height;
        f64 length = layer.feature;
        for (u32 octave = 0; octave < layer.octaves; ++octave) {
            rises += climb(amplitude, length, kinds_[i] == Kind::Craters ? 10.0 : 5.0);
            amplitude *= layer.gain;
            length *= 0.5;
        }
        if (layer.fade_to > layer.fade_from) {
            // It also comes in as the ground below it rises: smoothstep's steepest is 1.5.
            rises += layer.height * std::min(1.5 * sum / (layer.fade_to - layer.fade_from), 1.0);
        }
        sum += rises;
    }
    return std::min(sum, highest_ - lowest_);
}

Result<std::shared_ptr<const Surface>> load_surface(const TerrainDef& def,
                                                    const std::filesystem::path& definition_file) {
    Heightmap map;
    if (!def.heightmap.file.empty()) {
        if (auto valid = def.validate(); !valid) {
            return std::unexpected(std::move(valid.error()));
        }
        auto read =
            read_heightmap(def.heightmap, definition_file.parent_path() / def.heightmap.file);
        if (!read) {
            return std::unexpected(std::move(read.error()));
        }
        map = std::move(*read);
    }
    return Surface::create(def, std::move(map));
}

} // namespace plato::terrain
