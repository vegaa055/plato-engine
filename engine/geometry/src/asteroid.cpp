#include <plato/core/noise.hpp>
#include <plato/core/random.hpp>
#include <plato/geometry/asteroid.hpp>
#include <plato/geometry/primitives.hpp>

#include <algorithm>
#include <vector>

namespace plato::geometry {

namespace {

struct Crater {
    dvec3 centre; ///< on the unit sphere
    f64 radius;   ///< chord length on the unit sphere
    f64 depth;
};

/// Height of a crater at `x` = distance from its centre / its radius: a bowl down to
/// -depth at the centre, a raised rim at the edge, nothing beyond twice the radius.
/// Continuous everywhere. `bowl` gets how far inside the bowl (1 at the floor).
f64 crater_height(f64 x, f64 depth, f64& bowl) {
    const f64 rim = depth * 0.3;
    if (x < 1.0) {
        bowl = std::max(bowl, 1.0 - x * x);
        return (depth + rim) * x * x - depth;
    }
    if (x < 2.0) {
        return rim * (2.0 - x) * (2.0 - x);
    }
    return 0.0;
}

} // namespace

Result<> AsteroidParams::validate() const {
    if (!(roughness >= 0.0F && roughness <= 1.0F)) {
        return fail(ErrorCode::InvalidData, "roughness must be 0-1, not {}", roughness);
    }
    if (!(frequency > 0.0F && frequency <= 64.0F)) {
        return fail(ErrorCode::InvalidData, "frequency must be above 0 and at most 64, not {}",
                    frequency);
    }
    if (octaves < 1 || octaves > 12) {
        return fail(ErrorCode::InvalidData, "octaves must be 1-12, not {}", octaves);
    }
    if (craters > 256) {
        return fail(ErrorCode::InvalidData, "at most 256 craters, not {}", craters);
    }
    if (!(crater_size > 0.0F && crater_size <= 1.0F) ||
        !(crater_depth >= 0.0F && crater_depth <= 0.5F)) {
        return fail(ErrorCode::InvalidData,
                    "crater_size must be above 0 and at most 1, crater_depth 0-0.5");
    }
    if (!(color_variation >= 0.0F && color_variation <= 1.0F)) {
        return fail(ErrorCode::InvalidData, "color_variation must be 0-1, not {}", color_variation);
    }
    return {};
}

MeshData make_asteroid(vec3 size, u32 subdivisions, const AsteroidParams& params, vec3 color,
                       Shading shading) {
    // A unit sphere to push around; scaled to `size` at the end.
    MeshData mesh = make_icosphere(vec3(2.0F), subdivisions, color, Shading::Smooth);

    Pcg32 random(params.seed);
    std::vector<Crater> craters(params.craters);
    for (Crater& crater : craters) {
        crater.centre = random.unit_vector();
        const f64 u = random.uniform();
        // Many small craters, a few big ones; deeper as they get bigger.
        const f64 scale = 0.25 + 0.75 * u * u;
        crater.radius = static_cast<f64>(params.crater_size) * scale;
        crater.depth = static_cast<f64>(params.crater_depth) * scale * random.uniform(0.6, 1.0);
    }
    const u32 shape_seed = hash_combine(params.seed, 0x5a17U);
    const u32 colour_seed = hash_combine(params.seed, 0xc0101U);
    const noise::Fbm shape_noise{.octaves = params.octaves};
    const noise::Fbm colour_noise{.octaves = 3};
    const auto frequency = static_cast<f64>(params.frequency);
    const dvec3 half = dvec3(size) * 0.5;

    for (Vertex& v : mesh.vertices) {
        const dvec3 direction = glm::normalize(dvec3(v.position));
        f64 radius = 1.0 + static_cast<f64>(params.roughness) *
                               noise::fbm(direction * frequency, shape_noise, shape_seed);
        f64 bowl = 0.0;
        for (const Crater& crater : craters) {
            const f64 x = glm::length(direction - crater.centre) / crater.radius;
            radius += crater_height(x, crater.depth, bowl);
        }
        radius = std::max(radius, 0.2);
        v.position = vec3(direction * radius * half);
        const f64 patch =
            1.0 + static_cast<f64>(params.color_variation) *
                      noise::fbm(direction * (frequency * 2.0), colour_noise, colour_seed);
        const f64 shade = std::clamp(patch * (1.0 - 0.25 * bowl), 0.0, 2.0);
        v.color = color * static_cast<f32>(shade);
    }
    compute_smooth_normals(mesh);
    if (shading == Shading::Flat) {
        flatten(mesh);
    }
    return mesh;
}

} // namespace plato::geometry
