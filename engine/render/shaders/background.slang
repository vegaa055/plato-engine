// Background: the sky at infinity, drawn as one fullscreen triangle before the scene.
//
// The sky depends only on the direction a pixel looks in, never on where the camera
// is: turning the camera turns the sky, flying does not move it. A pixel shows the
// deep-space colour, the baked nebula (a cube map, sky_bake.slang) and the sun's disc
// with its glow. Stars are point sprites drawn over it (stars.slang). The result is
// dithered, so dark gradients do not band on an 8-bit screen.

import noise;

/// Must match render::BackgroundConstants in sky_pass.hpp (checked through reflection
/// when the pipeline is built).
struct BackgroundConstants {
    float4 base_color;     // rgb: deep-space colour (linear)
    float4 camera_right;   // xyz: camera right * tan(fov/2) * aspect
    float4 camera_up;      // xyz: camera up * tan(fov/2)
    float4 camera_forward; // xyz: camera forward
    float4 sun_direction;  // xyz: towards the sun, unit
    float4 sun_color;      // rgb: the sun light's colour, a: glow strength
    float2 resolution;     // pixels
    float pixel_angle;     // radians per pixel (vertically)
    float sun_radius;      // the disc's angular radius in radians (0: no disc)
};

[[vk::push_constant]] BackgroundConstants constants;

/// The baked nebula. Must match SkyPass.
[[vk::binding(0, 0)]] SamplerCube sky_map;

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

/// The sun's disc and glow in `direction`, in units of the sun's colour.
float sun(float3 direction) {
    const float radius = constants.sun_radius;
    if (radius <= 0.0) {
        return 0.0;
    }
    // The angle from the sun's centre, precise even for tiny angles (unlike acos).
    const float angle = 2.0 * asin(saturate(0.5 * length(direction - constants.sun_direction.xyz)));
    // An antialiased edge a pixel wide, and a darker limb.
    const float edge = constants.pixel_angle;
    const float disc = 1.0 - smoothstep(radius - edge, radius + edge, angle);
    const float mu = sqrt(saturate(1.0 - (angle / radius) * (angle / radius)));
    const float limb = 0.55 + 0.45 * mu;
    const float glow = constants.sun_color.a *
                       (0.35 * exp(-angle / (radius * 2.5)) + 0.06 * exp(-angle / (radius * 25.0)));
    return disc * limb * 4.0 + glow;
}

/// Dither by a third of an 8-bit step, in sRGB space where the steps are.
float3 dither(float3 linear_color, float2 pixel) {
    const float3 srgb = pow(max(linear_color, 0.0), 1.0 / 2.2);
    const float noise = hash12(pixel) + hash12(pixel + 17.31) - 1.0; // triangular, -1 to 1
    return pow(max(srgb + noise / 255.0, 0.0), 2.2);
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    // This pixel's view direction. Screen y points down; camera up points up.
    const float2 ndc = input.position.xy / constants.resolution * 2.0 - 1.0;
    const float3 direction = normalize(constants.camera_forward.xyz +
                                       constants.camera_right.xyz * ndc.x -
                                       constants.camera_up.xyz * ndc.y);

    float3 color = constants.base_color.rgb + sky_map.SampleLevel(direction, 0.0).rgb;
    const float3 sun_color = constants.sun_color.rgb;
    const float peak = max(max(sun_color.r, sun_color.g), max(sun_color.b, 1e-4));
    color += (sun_color / peak) * sun(direction);
    return float4(dither(color, input.position.xy), 1.0);
}
