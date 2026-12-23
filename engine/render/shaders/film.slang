// Film: the light of the scene made into the picture on the screen (render::Film). Bloom is
// mixed in, then come exposure, the tone curve and the fade to black. The result is dithered,
// so dark gradients do not band on an 8-bit screen.
import noise;
import tone;

/// Must match render::FilmConstants in film_pass.hpp.
struct FilmConstants {
    float2 resolution;
    float exposure; // times the light
    float bloom;    // the share of it that has spread
    float fade;     // 0: the picture as it is, 1: black
    uint curve;     // render::ToneCurve
};
[[vk::push_constant]] FilmConstants constants;

[[vk::binding(0, 0)]] Sampler2D scene;
[[vk::binding(1, 0)]] Sampler2D bloom;

[shader("vertex")]
float4 vs_main(uint vertex_id : SV_VertexID) : SV_Position {
    return float4(vertex_id == 1 ? 3.0 : -1.0, vertex_id == 2 ? 3.0 : -1.0, 0.0, 1.0);
}

float3 to_srgb(float3 c) {
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055);
}
float3 from_srgb(float3 c) {
    return select(c <= 0.04045, c / 12.92, pow((max(c, 0.0) + 0.055) / 1.055, 2.4));
}

/// By up to one 8-bit step in sRGB, where the steps are; black stays black.
float3 dither(float3 color, float2 pixel) {
    const float3 shown = to_srgb(color);
    const float noise = hash12(pixel) + hash12(pixel + 17.31) - 1.0; // triangular, -1 to 1
    return from_srgb(shown + saturate(shown * 255.0) * noise / 255.0);
}

[shader("fragment")]
float4 fs_main(float4 position : SV_Position) : SV_Target {
    const float2 uv = position.xy / constants.resolution;
    float3 light = scene.SampleLevel(uv, 0.0).rgb;
    if (constants.bloom > 0.0) {
        light = lerp(light, bloom.SampleLevel(uv, 0.0).rgb, constants.bloom);
    }
    const float3 color = tone_map(max(light, 0.0) * constants.exposure, constants.curve);
    return float4(dither(color * (1.0 - constants.fade), position.xy), 1.0);
}
