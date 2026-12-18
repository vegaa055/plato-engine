// Meshes, shaded by material.
//
// Each draw reads its instance (transform, tint, material) and the frame's lights from a
// buffer the CPU writes every frame, reached through pointers in the push constants.
// There is one vertex shader and a fragment shader per shading model (fs_unlit,
// fs_lambert, fs_blinn_phong, fs_pbr): a material's pipeline is built with the one it
// names. Positions are camera-relative (the camera is at the origin), so the direction
// to the camera is -position.
//
// The sun casts shadows through cascaded shadow maps (shadow_cascades.hpp): vs_shadow
// draws an instance into one cascade (the push constants name it), and the lit fragment
// shaders dim the sun by how much of it a point sees.

import lighting;

static const uint max_cascades = 4;

/// Must match render::GpuFrame in mesh_pass.hpp.
struct GpuFrame {
    float4 sun_direction; // xyz: towards the sun, unit
    float4 sun_color;     // rgb
    float4 fill_color;    // rgb
    float4 ambient;       // rgb
    float4x4 cascades[max_cascades]; // camera-relative world -> cascade clip space
    float4 cascade_texels;           // metres per texel, per cascade
    float4 cascade_depth_scale;      // depth units per metre, per cascade
    float4 shadow;  // x: cascade count (0: no shadows), y: filter radius (texels),
                    // z: bias scale, w: shadow distance (metres)
    float4 shadow2; // x: 1 / map size, y: show cascades (1), zw: unused
};

/// Must match render::GpuMaterial.
struct GpuMaterial {
    float4 base_color; // rgb
    float4 emissive;   // rgb
    float4 params;     // x: roughness, y: metallic, z: specular, w: shininess
    float4 reserved;
};

/// Must match render::GpuInstance.
struct GpuInstance {
    float4x4 clip_from_object; // projection * view rotation * camera-relative model
    float4 world_x;            // rows of the camera-relative world-from-object 3x4
    float4 world_y;
    float4 world_z;
    float4 normal_x;           // columns of the world-space normal matrix
    float4 normal_y;
    float4 normal_z;
    float4 tint;               // rgb: multiplies the vertex colour
    uint material;             // index into the frame's material table
    uint3 reserved;
};

/// Must match render::DrawConstants (32 bytes, checked through reflection).
struct DrawConstants {
    GpuFrame* frame;
    GpuInstance* instances;
    GpuMaterial* materials;
    uint instance;
    uint cascade; // vs_shadow: the cascade drawn into
};
[[vk::push_constant]] DrawConstants constants;

/// The cascades, one per layer; reverse-Z depth, compared GREATER_OR_EQUAL (lit when
/// the point is at least as near the sun as what the map saw). Must match ShadowPass.
[[vk::binding(0, 0)]] Sampler2DArrayShadow shadow_map;

struct VertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 color : COLOR;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 world_position : POSITION; // camera-relative
    float3 normal : NORMAL;
    float3 color : COLOR;
    nointerpolation uint material : MATERIAL;
};

[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    const GpuInstance instance = constants.instances[constants.instance];
    const float4 p = float4(input.position, 1.0);
    VertexOutput output;
    output.position = mul(instance.clip_from_object, p);
    output.world_position = world_of(instance, p);
    output.normal = instance.normal_x.xyz * input.normal.x +
                    instance.normal_y.xyz * input.normal.y +
                    instance.normal_z.xyz * input.normal.z;
    output.color = input.color * instance.tint.rgb;
    output.material = instance.material;
    return output;
}

/// Camera-relative world position of `p` (object space).
float3 world_of(GpuInstance instance, float4 p) {
    return float3(dot(instance.world_x, p), dot(instance.world_y, p), dot(instance.world_z, p));
}

/// What vs_shadow reads: the position only (location 0, as in VertexInput).
struct ShadowInput {
    float3 position : POSITION;
};

/// Depth only, into cascade `constants.cascade`.
[shader("vertex")]
float4 vs_shadow(ShadowInput input) : SV_Position {
    const GpuInstance instance = constants.instances[constants.instance];
    const float3 world = world_of(instance, float4(input.position, 1.0));
    return mul(constants.frame->cascades[constants.cascade], float4(world, 1.0));
}

/// Tints for show_cascades: red, green, blue, yellow.
static const float3 cascade_tints[max_cascades] = { float3(1.0, 0.45, 0.45),
    float3(0.45, 1.0, 0.45), float3(0.5, 0.6, 1.0), float3(1.0, 1.0, 0.4) };

/// How much of the sun `position` (camera-relative) sees, 0-1; `normal` is the
/// surface's, unit. `tint` is set when show_cascades is on.
float sun_visibility(float3 position, float3 normal, inout float3 tint) {
    let frame = constants.frame;
    const uint count = uint(frame->shadow.x);
    const float n_dot_l = dot(normal, frame->sun_direction.xyz);
    if (count == 0 || n_dot_l <= 0.0) {
        return 1.0; // no shadows, or the sun is behind the surface anyway
    }
    const float distance = length(position);
    const float shadow_distance = frame->shadow.w;
    if (distance >= shadow_distance) {
        return 1.0;
    }
    const float radius = frame->shadow.y;
    const float bias = frame->shadow.z;
    const float texel_uv = frame->shadow2.x;
    // Stay a filter's width (and a texel) inside a cascade's edge.
    const float margin = (radius + 1.5) * texel_uv * 2.0;

    for (uint c = 0; c < count; ++c) {
        const float texel = frame->cascade_texels[c];
        // Normal offset: step off the surface by about a texel, more as it turns from
        // the sun, so its own texels do not shadow it.
        const float3 offset = normal * texel * bias * (0.6 + 1.4 * (1.0 - n_dot_l));
        const float4 clip = mul(frame->cascades[c], float4(position + offset, 1.0));
        if (any(abs(clip.xy) > 1.0 - margin) || clip.z < 0.0 || clip.z > 1.0) {
            continue;
        }
        // A little nearer the sun than the point itself, against acne.
        const float reference = clip.z + texel * 0.5 * bias * frame->cascade_depth_scale[c];
        const float2 uv = clip.xy * 0.5 + 0.5;
        // 3x3 taps, each a hardware-filtered 2x2 comparison.
        float lit = 0.0;
        [unroll]
        for (int y = -1; y <= 1; ++y) {
            [unroll]
            for (int x = -1; x <= 1; ++x) {
                const float2 tap = uv + float2(float(x), float(y)) * radius * texel_uv;
                lit += shadow_map.SampleCmpLevelZero(float3(tap, float(c)), reference);
            }
        }
        lit /= 9.0;
        if (frame->shadow2.y > 0.5) {
            tint = cascade_tints[c];
        }
        // Fade out over the last tenth of the distance, so the edge is not a line.
        const float fade = saturate((shadow_distance - distance) / (0.1 * shadow_distance));
        return lerp(1.0, lit, fade);
    }
    return 1.0;
}

Lights frame_lights() {
    const GpuFrame frame = *constants.frame;
    Lights lights;
    lights.sun_direction = frame.sun_direction.xyz;
    lights.sun_color = frame.sun_color.rgb;
    lights.fill_color = frame.fill_color.rgb;
    lights.ambient = frame.ambient.rgb;
    return lights;
}

/// The frame's lights, the sun dimmed by shadow at `s`.
Lights shadowed_lights(VertexOutput input, Surface s, inout float3 tint) {
    Lights lights = frame_lights();
    lights.sun_color *= sun_visibility(input.world_position, s.normal, tint);
    return lights;
}

Surface surface(VertexOutput input, GpuMaterial material, bool front_face) {
    Surface s;
    s.normal = normalize(input.normal);
    // Back faces are drawn only by double-sided materials: light them as their side.
    if (!front_face) {
        s.normal = -s.normal;
    }
    s.view = normalize(-input.world_position);
    s.albedo = material.base_color.rgb * input.color;
    return s;
}

[shader("fragment")]
float4 fs_unlit(VertexOutput input) : SV_Target {
    const GpuMaterial material = constants.materials[input.material];
    return float4(material.base_color.rgb * input.color + material.emissive.rgb, 1.0);
}

[shader("fragment")]
float4 fs_lambert(VertexOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    const GpuMaterial material = constants.materials[input.material];
    const Surface s = surface(input, material, front_face);
    float3 tint = 1.0;
    const float3 color = shade_lambert(s, shadowed_lights(input, s, tint));
    return float4(color * tint + material.emissive.rgb, 1.0);
}

[shader("fragment")]
float4 fs_blinn_phong(VertexOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    const GpuMaterial material = constants.materials[input.material];
    const Surface s = surface(input, material, front_face);
    float3 tint = 1.0;
    const float3 color = shade_blinn_phong(s, shadowed_lights(input, s, tint), material.params.z,
                                           material.params.w);
    return float4(color * tint + material.emissive.rgb, 1.0);
}

[shader("fragment")]
float4 fs_pbr(VertexOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    const GpuMaterial material = constants.materials[input.material];
    const Surface s = surface(input, material, front_face);
    float3 tint = 1.0;
    const float3 color = shade_pbr(s, shadowed_lights(input, s, tint), material.params.x,
                                   material.params.y, material.params.z);
    return float4(color * tint + material.emissive.rgb, 1.0);
}
