// Background: a procedural starfield with three parallax layers and a faint nebula,
// drawn as one fullscreen triangle (no vertex buffers).
//
// The CPU turns the camera position (double precision, metres) into per-layer offsets
// measured in star cells and wrapped to [0, 256). The patterns repeat every 256 cells,
// so the wrap is invisible and the floats stay small however far the camera travels.
// That is the engine's precision rule in miniature: doubles on the CPU, small floats
// on the GPU.

import noise;

/// Must match render::BackgroundConstants in background_pass.cpp (checked through
/// reflection when the pipeline is built).
struct BackgroundConstants {
    float4 base_color;      // rgb: deep-space colour (linear)
    float4 tint;            // rgb: nebula colour, a: nebula strength
    float4 layer_offsets01; // star layers 0 and 1: offset in cells (xy, zw)
    float4 layer_offset2;   // xy: star layer 2 offset in cells, z: time in seconds
    float2 resolution;      // pixels
    float2 unused;
};

[[vk::push_constant]] BackgroundConstants constants;

static const float pattern_period = 256.0; // cells; matches the CPU's wrap

struct VertexOutput {
    float4 position : SV_Position;
};

/// One triangle covering the screen: vertices at (-1,-1), (3,-1), (-1,3).
[shader("vertex")]
VertexOutput vs_main(uint vertex_id: SV_VertexID) {
    const float2 uv = float2(float((vertex_id << 1) & 2), float(vertex_id & 2));
    VertexOutput output;
    output.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

/// Brightness of the star (if any) in this pixel's cell.
float star_layer(float2 pixel, float2 offset, float cell_px, float density, float radius_px,
                 float time) {
    const float2 uv = pixel / cell_px + offset;
    const float2 cell = wrap(floor(uv), pattern_period);
    if (hash12(cell) > density) {
        return 0.0;
    }
    const float2 centre = float2(hash12(cell + 11.3), hash12(cell + 27.7)) * 0.8 + 0.1;
    const float dist = length((frac(uv) - centre) * cell_px);
    const float brightness = 0.4 + 0.6 * hash12(cell + 3.1);
    const float twinkle =
        0.85 + 0.15 * sin(time * (1.0 + 3.0 * hash12(cell + 5.9)) + 6.2832 * hash12(cell + 8.2));
    const float core = saturate(1.0 - dist / radius_px);
    const float glow = exp(-dist * dist / (radius_px * radius_px * 6.0)) * 0.25;
    return brightness * twinkle * (core * core + glow);
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    const float2 pixel = input.position.xy - 0.5 * constants.resolution;
    const float time = constants.layer_offset2.z;

    float3 color = constants.base_color.rgb;

    // Nebula, on the farthest layer's grid (96 px cells, 1/8 scale: period 32).
    const float nebula = fbm((pixel / 96.0 + constants.layer_offset2.xy) / 8.0, pattern_period / 8.0);
    color += constants.tint.rgb * constants.tint.a * smoothstep(0.4, 0.9, nebula);

    // Near, middle and far stars.
    color += star_layer(pixel, constants.layer_offsets01.xy, 40.0, 0.10, 1.6, time) *
             float3(1.0, 0.95, 0.9);
    color += star_layer(pixel, constants.layer_offsets01.zw, 64.0, 0.12, 1.2, time) * 0.7 *
             float3(0.85, 0.9, 1.0);
    color += star_layer(pixel, constants.layer_offset2.xy, 96.0, 0.15, 0.9, time) * 0.45;

    return float4(color, 1.0);
}
