// A nebula worked out (ADR 0043): how much dust and gas there is in each part of a cube around
// it, then what light that sends out and how much it stops. Once, when its definition
// changes; nebula.slang draws it.
import noise;

static const uint max_stars = 8;

/// Must match render::GpuNebula in nebula_volume.hpp.
struct GpuNebula {
    float4 shape;      // x: 1 / feature, y: raggedness, z: hollow, w: thickness
    float4 dust;       // rgb: colour; w: stars
    float4 gas;        // rgb; w: glow
    float4 hot;        // rgb
    float4 offset;     // xyz: where in the noise it is (its seed); w: texels across
    float4 star[max_stars];       // xyz: in radii; w: brightness
    float4 star_color[max_stars]; // rgb
};

struct BakeConstants {
    GpuNebula* nebula;
};
[[vk::push_constant]] BakeConstants constants;

/// x: dust, y: gas.
[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> matter;
/// rgb: light sent out by a radius of it, a: how much it stops.
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> volume;
[[vk::binding(2, 0)]] Sampler3D matter_read;

/// The place in the nebula, in radii, of a texel's middle.
float3 place_of(uint3 texel) {
    return (float3(texel) + 0.5) / constants.nebula.offset.w * 2.0 - 1.0;
}

/// Noise whose crests are sharp: torn sheets.
float wisps(float3 p) {
    float sum = 0.0;
    float amplitude = 0.5;
    for (uint octave = 0; octave < 5; ++octave) {
        const float crest = 1.0 - abs(2.0 * value_noise(p) - 1.0);
        sum += amplitude * crest * crest;
        p = p * 2.03 + 11.7;
        amplitude *= 0.5;
    }
    return sum / 0.96875;
}

[shader("compute")]
[numthreads(4, 4, 4)]
void cs_matter(uint3 texel : SV_DispatchThreadID) {
    GpuNebula* nebula = constants.nebula;
    const float3 place = place_of(texel);
    const float3 p = place * nebula->shape.x + nebula->offset.xyz;
    // Folded: the noise is looked up where other noise moves it to.
    const float3 warp = float3(fbm(p + 31.4), fbm(p + 57.9), fbm(p + 83.2)) - 0.5;
    const float3 folded = p + 1.6 * warp;
    const float ragged = nebula->shape.y;
    const float torn = wisps(folded);
    const float body = lerp(fbm(folded), torn, ragged * 0.7);

    // Its edge is as uneven as it is.
    const float edge = length(place) + 0.9 * (fbm(p * 0.8 + 7.7) - 0.5);
    const float inside = smoothstep(0.95, 0.35, edge) * smoothstep(1.0, 0.85, length(place));
    float cleared = 1.0;
    for (uint s = 0; s < uint(nebula->dust.w); ++s) {
        const float away = length(place - nebula->star[s].xyz) / max(nebula->shape.z, 1e-3);
        cleared *= smoothstep(0.35, 1.3, away + 1.2 * (body - 0.5));
    }
    const float cut = lerp(0.1, 0.5, ragged);
    // Much of it in little of its space: pillars and lanes, dark before the glow.
    const float thick = smoothstep(cut, cut + 0.35, body);
    const float dust = thick * thick * 1.6 * inside * cleared;
    // Gas glows in veils: thin sheets, seen edge on as threads.
    const float veil = wisps(folded * 0.8 + 3.1);
    const float gas = lerp(0.12, 1.0, smoothstep(0.35, 0.85, veil)) *
                      smoothstep(0.2, 0.7, fbm(p * 1.1 + 5.3)) * inside * lerp(cleared, 1.0, 0.3);
    matter[texel] = float4(dust, gas, 0.0, 0.0);
}

[shader("compute")]
[numthreads(4, 4, 4)]
void cs_light(uint3 texel : SV_DispatchThreadID) {
    static const uint steps = 40;
    GpuNebula* nebula = constants.nebula;
    const float3 place = place_of(texel);
    const float2 here = matter_read.SampleLevel(place * 0.5 + 0.5, 0.0).xy;
    // Of the noise's many levels most of it is thinner than 1: this makes up for that.
    const float thickness = 2.5 * nebula->shape.w;
    float3 scattered = 0.0;
    float3 glow = 0.0;
    for (uint s = 0; s < uint(nebula->dust.w); ++s) {
        const float3 to_star = nebula->star[s].xyz - place;
        const float away = length(to_star);
        float depth = 0.0;
        for (uint i = 0; i < steps; ++i) {
            const float3 between = place + to_star * ((float(i) + 0.5) / float(steps));
            depth += matter_read.SampleLevel(between * 0.5 + 0.5, 0.0).x;
        }
        depth *= away / float(steps) * thickness;
        const float brightness = nebula->star[s].w;
        // What dust scatters gets through more of it than comes straight.
        const float passes = 0.8 * exp(-depth) + 0.2 * exp(-0.25 * depth);
        scattered += nebula->star_color[s].rgb *
                     (brightness * passes * 0.01 / (away * away + 0.0025));
        glow += lerp(nebula->gas.rgb, nebula->hot.rgb, exp(-away * away / 0.09)) *
                (brightness * exp(-away / 0.45) * exp(-0.5 * depth));
    }
    const float dust = here.x * thickness;
    const float3 light = nebula->dust.rgb * scattered * (0.25 * dust) +
                         glow * (nebula->gas.w * here.y * here.y);
    volume[texel] = float4(light, dust);
}
