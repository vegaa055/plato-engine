// Bloom: light that spreads in the lens. The picture is made smaller and smaller, each half the
// size of the one before (fs_down), then the smallest is blended into the next larger and so
// on (fs_up). What results is a blur with a sharp middle and a very wide foot, as a lens has.
//
// The filters are those of Call of Duty: Advanced Warfare (J. Jimenez, SIGGRAPH 2014).

/// Must match render::BloomConstants in film_pass.hpp.
struct BloomConstants {
    float2 texel;  // of the image read: 1 / its size
    float2 size;   // of the image drawn into, pixels
    float spread;  // fs_up: the share of the smaller image in the result
    uint first;    // fs_down: it reads the scene itself
};
[[vk::push_constant]] BloomConstants constants;

[[vk::binding(0, 0)]] Sampler2D source;

[shader("vertex")]
float4 vs_main(uint vertex_id : SV_VertexID) : SV_Position {
    return float4(vertex_id == 1 ? 3.0 : -1.0, vertex_id == 2 ? 3.0 : -1.0, 0.0, 1.0);
}

/// The light at `offset` texels from `uv`. What is no number counts as none: one such pixel
/// would spread over the whole picture.
float3 light(float2 uv, float2 offset) {
    const float3 c = source.SampleLevel(uv + offset * constants.texel, 0.0).rgb;
    return float3(c.r > 0.0 ? min(c.r, 6e4) : 0.0, c.g > 0.0 ? min(c.g, 6e4) : 0.0,
                  c.b > 0.0 ? min(c.b, 6e4) : 0.0);
}

/// A block of four, with less weight the brighter it is: a star or a glint of a pixel, there
/// one frame and between pixels the next, would make the whole bloom flicker.
float4 calmed(float3 sum) {
    const float3 mean = sum * 0.25;
    const float w = 1.0 / (1.0 + dot(mean, float3(0.2126, 0.7152, 0.0722)));
    return float4(mean * w, w);
}

[shader("fragment")]
float4 fs_down(float4 position : SV_Position) : SV_Target {
    const float2 uv = position.xy / constants.size;
    const float3 a = light(uv, float2(-2, -2)), b = light(uv, float2(0, -2)),
                 c = light(uv, float2(2, -2)), d = light(uv, float2(-2, 0)),
                 e = light(uv, float2(0, 0)), f = light(uv, float2(2, 0)),
                 g = light(uv, float2(-2, 2)), h = light(uv, float2(0, 2)),
                 i = light(uv, float2(2, 2));
    const float3 j = light(uv, float2(-1, -1)), k = light(uv, float2(1, -1)),
                 l = light(uv, float2(-1, 1)), m = light(uv, float2(1, 1));
    if (constants.first != 0) {
        const float4 sum = 0.5 * calmed(j + k + l + m) + 0.125 * calmed(a + b + d + e) +
                           0.125 * calmed(b + c + e + f) + 0.125 * calmed(d + e + g + h) +
                           0.125 * calmed(e + f + h + i);
        return float4(sum.rgb / sum.a, 1.0);
    }
    return float4(0.125 * (e + j + k + l + m) + 0.03125 * (a + c + g + i) +
                  0.0625 * (b + d + f + h), 1.0);
}

[shader("fragment")]
float4 fs_up(float4 position : SV_Position) : SV_Target {
    const float2 uv = position.xy / constants.size;
    const float3 sum = 4.0 * light(uv, float2(0, 0)) +
                       2.0 * (light(uv, float2(-1, 0)) + light(uv, float2(1, 0)) +
                              light(uv, float2(0, -1)) + light(uv, float2(0, 1))) +
                       light(uv, float2(-1, -1)) + light(uv, float2(1, -1)) +
                       light(uv, float2(-1, 1)) + light(uv, float2(1, 1));
    return float4(sum / 16.0 * constants.spread, constants.spread); // over what is there
}
