// Stars: point sprites at infinity, one camera-facing quad per star (six vertices,
// pulled from the star buffer by vertex index; no vertex buffer).
//
// A star's direction goes through the view rotation and projection with w = 0, so it
// lands at the far plane (reverse-Z depth 0) and moves only as the camera turns. Each
// sprite is a Gaussian a few pixels wide: brighter stars are larger, and the peak is
// set so a star's total light follows its magnitude (render::star_flux).

/// Must match render::Star (starfield.hpp).
struct Star {
    float3 direction;
    float magnitude;
    float3 color;
    float temperature;
};

/// Must match render::StarConstants in sky_pass.hpp.
struct StarConstants {
    float4x4 clip_from_world; // projection * view rotation
    Star* stars;
    float2 resolution;        // pixels
    float brightness;         // scales every star's light
    float size;               // scales every sprite
};

[[vk::push_constant]] StarConstants constants;

struct VertexOutput {
    float4 position : SV_Position;
    float2 offset : OFFSET; // pixels from the star's centre
    float3 color : COLOR;   // at the centre
    float spread : SPREAD;  // 1 / (2 sigma^2), per square pixel
};

static const float2 corners[6] = { float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0),
                                   float2(-1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0) };

[shader("vertex")]
VertexOutput vs_main(uint vertex_id: SV_VertexID) {
    const Star star = constants.stars[vertex_id / 6];
    const float2 corner = corners[vertex_id % 6];
    VertexOutput output;
    output.offset = 0.0;
    output.color = 0.0;
    output.spread = 1.0;

    const float4 clip = mul(constants.clip_from_world, float4(star.direction, 0.0));
    if (clip.w <= 0.0) {
        output.position = float4(2.0, 2.0, 2.0, 1.0); // behind the camera: clipped away
        return output;
    }
    const float flux = pow(10.0, -0.4 * star.magnitude);
    const float radius = constants.size * (0.9 + 1.6 * pow(flux, 0.25)); // pixels
    const float sigma = radius / 2.2;
    const float half_size = radius * 1.5;
    // The Gaussian's volume is 2 pi sigma^2 times its peak: keep the light it adds
    // proportional to the flux (8 makes a magnitude-0 star peak near 1).
    const float peak = min(constants.brightness * flux * 8.0 / (6.2832 * sigma * sigma), 4.0);

    output.position = clip;
    output.position.xy += corner * half_size * 2.0 / constants.resolution * clip.w;
    output.offset = corner * half_size;
    output.color = star.color * peak;
    output.spread = 1.0 / (2.0 * sigma * sigma);
    return output;
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    const float falloff = exp(-dot(input.offset, input.offset) * input.spread);
    return float4(input.color * falloff, 0.0);
}
