// Sky bake: the nebula and the milky way, rendered once into a cube map (one face per
// draw) when the sky's settings change. The background shader samples it every frame,
// which costs far less than this noise for every pixel.
//
// Faces follow Vulkan's cube-map layout (+x, -x, +y, -y, +z, -z); within a face, s
// runs along the image's rows and t down its columns (render::cube_direction mirrors
// cube_direction below).

import noise;

/// Must match render::SkyBakeConstants in sky_pass.hpp.
struct SkyBakeConstants {
    float4 nebula; // rgb: colour, a: strength
    float4 pole;   // xyz: galactic pole (unit), w: band width (radians)
    float4 params; // x: nebula scale, y: milky way strength, z: face (0-5), w: face size
};

[[vk::push_constant]] SkyBakeConstants constants;

struct VertexOutput {
    float4 position : SV_Position;
};

/// One triangle covering the face.
[shader("vertex")]
VertexOutput vs_main(uint vertex_id: SV_VertexID) {
    const float2 uv = float2(float((vertex_id << 1) & 2), float(vertex_id & 2));
    VertexOutput output;
    output.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

/// The direction through `st` (each in [-1, 1], t down) on cube face `face`.
float3 cube_direction(uint face, float2 st) {
    switch (face) {
    case 0: return float3(1.0, -st.y, -st.x);
    case 1: return float3(-1.0, -st.y, st.x);
    case 2: return float3(st.x, 1.0, st.y);
    case 3: return float3(st.x, -1.0, -st.y);
    case 4: return float3(st.x, -st.y, 1.0);
    default: return float3(-st.x, -st.y, -1.0);
    }
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    const float2 st = input.position.xy / constants.params.w * 2.0 - 1.0;
    const float3 direction = normalize(cube_direction(uint(constants.params.z), st));

    // The galactic band: distance from its plane, in band widths.
    const float height = dot(direction, constants.pole.xyz) / constants.pole.w;
    const float band = exp(-height * height);

    // Nebula: noise in the band.
    const float scale = constants.params.x;
    const float nebula = fbm(direction * scale) * band;
    float3 color = constants.nebula.rgb * constants.nebula.a * smoothstep(0.25, 0.75, nebula);

    // The milky way: a faint glow of unresolved stars along the band's core, broken up
    // and crossed by darker dust.
    const float core = exp(-height * height * 4.0);
    const float clumps = 0.6 + 0.8 * fbm(direction * 9.0 + 3.7);
    const float dust = smoothstep(0.45, 0.7, fbm(direction * scale * 2.3 + 5.1));
    color += float3(0.85, 0.88, 1.0) * (constants.params.y * 0.012 * core * clumps *
                                        (1.0 - 0.65 * dust));
    return float4(color, 1.0);
}
