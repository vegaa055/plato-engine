// Background: the sky at infinity, drawn as one fullscreen triangle before the scene.
//
// Stars are infinitely far away, so the sky depends only on the direction a pixel
// looks in, never on where the camera is: turning the camera turns the sky, flying
// does not move it. Each pixel's view direction picks a face of a cube around the
// camera; each face is a grid of cells, and a cell may hold one star. Three grids of
// different sizes give faint, middling and bright stars. A band of 3D noise is the
// nebula (a galactic plane, tilted).

import noise;

/// Must match render::BackgroundConstants in background_pass.hpp (checked through
/// reflection when the pipeline is built).
struct BackgroundConstants {
    float4 base_color;     // rgb: deep-space colour (linear)
    float4 tint;           // rgb: nebula colour, a: nebula strength
    float4 camera_right;   // xyz: camera right * tan(fov/2) * aspect
    float4 camera_up;      // xyz: camera up * tan(fov/2)
    float4 camera_forward; // xyz: camera forward, w: time in seconds
    float2 resolution;     // pixels
    float pixel_angle;     // radians per pixel (vertically)
    float unused;
};

[[vk::push_constant]] BackgroundConstants constants;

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

/// The cube face `direction` points at (0-5) and the position on it, in [-1, 1].
float2 cube_face(float3 direction, out float face) {
    const float3 a = abs(direction);
    if (a.x >= a.y && a.x >= a.z) {
        face = direction.x > 0.0 ? 0.0 : 1.0;
        return direction.yz / a.x;
    }
    if (a.y >= a.z) {
        face = direction.y > 0.0 ? 2.0 : 3.0;
        return direction.xz / a.y;
    }
    face = direction.z > 0.0 ? 4.0 : 5.0;
    return direction.xy / a.z;
}

/// Brightness of the star (if any) near `direction` on a grid of `cells` per face edge.
float star_layer(float2 face_uv, float face, float cells, float density, float radius_px,
                 float time) {
    const float2 uv = (face_uv * 0.5 + 0.5) * cells;
    const float2 cell = floor(uv) + face * 4096.0; // distinct cells on every face
    if (hash12(cell) > density) {
        return 0.0;
    }
    const float2 centre = float2(hash12(cell + 11.3), hash12(cell + 27.7)) * 0.8 + 0.1;
    // Cell units to pixels: a face edge spans ~90 degrees (2 units of face_uv).
    const float cell_angle = 2.0 / cells;
    const float dist_px = length(frac(uv) - centre) * cell_angle / constants.pixel_angle;
    const float brightness = 0.4 + 0.6 * hash12(cell + 3.1);
    const float twinkle =
        0.85 + 0.15 * sin(time * (1.0 + 3.0 * hash12(cell + 5.9)) + 6.2832 * hash12(cell + 8.2));
    const float core = saturate(1.0 - dist_px / radius_px);
    const float glow = exp(-dist_px * dist_px / (radius_px * radius_px * 6.0)) * 0.25;
    return brightness * twinkle * (core * core + glow);
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    // This pixel's view direction. Screen y points down; camera up points up.
    const float2 ndc = input.position.xy / constants.resolution * 2.0 - 1.0;
    const float3 direction = normalize(constants.camera_forward.xyz +
                                       constants.camera_right.xyz * ndc.x -
                                       constants.camera_up.xyz * ndc.y);
    const float time = constants.camera_forward.w;

    float3 color = constants.base_color.rgb;

    // Nebula: noise concentrated in a tilted band around the sky.
    const float3 band_normal = normalize(float3(0.25, 0.9, 0.35));
    const float band = exp(-pow(dot(direction, band_normal) / 0.3, 2.0));
    const float nebula = fbm(direction * 2.5) * band;
    color += constants.tint.rgb * constants.tint.a * smoothstep(0.25, 0.75, nebula);

    // Bright, middling and faint stars.
    float face;
    const float2 face_uv = cube_face(direction, face);
    color += star_layer(face_uv, face, 24.0, 0.30, 1.6, time) * float3(1.0, 0.95, 0.9);
    color += star_layer(face_uv, face, 48.0, 0.25, 1.2, time) * 0.7 * float3(0.85, 0.9, 1.0);
    color += star_layer(face_uv, face, 96.0, 0.20, 0.9, time) * 0.45;

    return float4(color, 1.0);
}
