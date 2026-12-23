// The sky as light: the baked sky (sky_bake.slang), blurred for what reflects it, a face and
// mip a draw. The first mips are what surfaces reflect, each rougher than the one before;
// the last is what a matte surface gathers from everywhere above it, over pi: under a sky of
// one brightness it shows that brightness.
import cube;

/// Must match render::SkyLightConstants in sky_pass.hpp.
struct SkyLightConstants {
    float face;      // 0-5
    float size;      // of the mip, texels
    float roughness; // 0-1; below 0: matte
    float reserved;
};
[[vk::push_constant]] SkyLightConstants constants;

[[vk::binding(0, 0)]] SamplerCube sky_map;

static const float pi = 3.14159265358979;

[shader("vertex")]
float4 vs_main(uint vertex_id : SV_VertexID) : SV_Position {
    return float4(vertex_id == 1 ? 3.0 : -1.0, vertex_id == 2 ? 3.0 : -1.0, 0.0, 1.0);
}

/// Evenly spread points in the unit square (Hammersley).
float2 spread(uint i, uint count) {
    return float2((float(i) + 0.5) / float(count), float(reversebits(i)) * 2.3283064365386963e-10);
}

[shader("fragment")]
float4 fs_main(float4 position : SV_Position) : SV_Target {
    const float2 st = position.xy / constants.size * 2.0 - 1.0;
    const float3 n = normalize(cube_direction(uint(constants.face), st));
    if (constants.roughness == 0.0) {
        return float4(sky_map.SampleLevel(n, 0.0).rgb, 1.0);
    }
    const float3 aside = normalize(cross(abs(n.y) < 0.9 ? float3(0.0, 1.0, 0.0)
                                                        : float3(1.0, 0.0, 0.0), n));
    const float3 across = cross(n, aside);
    const bool matte = constants.roughness < 0.0;
    const float alpha = constants.roughness * constants.roughness;
    const uint count = 1024;
    float3 sum = 0.0;
    float weight = 0.0;
    for (uint i = 0; i < count; ++i) {
        const float2 at = spread(i, count);
        const float phi = 2.0 * pi * at.y;
        // Matte: directions as often as the light from them counts. Rough: half vectors as
        // often as GGX has them, seen from straight above (what the split sum assumes).
        const float c = matte ? sqrt(1.0 - at.x)
                              : sqrt((1.0 - at.x) / (1.0 + (alpha * alpha - 1.0) * at.x));
        const float s = sqrt(max(1.0 - c * c, 0.0));
        const float3 h = (aside * cos(phi) + across * sin(phi)) * s + n * c;
        const float3 l = matte ? h : 2.0 * dot(n, h) * h - n;
        const float share = matte ? 1.0 : dot(n, l);
        if (share > 0.0) {
            sum += sky_map.SampleLevel(l, 0.0).rgb * share;
            weight += share;
        }
    }
    return float4(sum / max(weight, 1e-4), 1.0);
}
