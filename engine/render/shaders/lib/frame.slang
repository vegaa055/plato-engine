// What every lit pass shares about a frame: its lights and the sun's cascaded shadow maps
// (shadow_cascades.hpp), and how much of the sun a point sees through them.
module frame;

import geometry;
import lighting;
import octree;
import space;

public static const uint max_cascades = 4;

/// What rays may hit, by the number it has in the scene. Must match render::GpuRayInstance.
public struct RayInstance {
    public GpuInstance* instance;
    public Vertex* vertices;  // a mesh's
    public uint* indices;     // null: it is an octree
    public OctreeNode* nodes;
    public uint levels;
    public float voxels_per_metre;
    public uint2 reserved;
};

/// What rays are traced through and how (lib/rays.slang). Must match render::GpuRays.
public struct GpuRays {
    public uint2 scene; // the address of the acceleration structure
    public RayInstance* instances;
    public GpuMaterial* materials;
    public uint flags;  // rays_*
    public uint reserved;
    public float4 shadow;     // x: rays to the sun for a pixel, y: how far they go (metres),
                              // z: the angle of the sun's radius, w: that of a pixel
    public float4 reflection; // x: rays for a pixel, y: the roughness from which on there are none
};
public static const uint rays_shadows = 1;     // the sun's shadows are found with rays
public static const uint rays_reflections = 2;
public static const uint rays_sun_blocked = 4; // things cast shadows at all

/// Must match render::GpuFrame in mesh_pass.hpp.
public struct GpuFrame {
    public float4 sun_direction; // xyz: towards the sun, unit
    public float4 sun_color;     // rgb
    public float4 fill_color;    // rgb
    public float4 ambient;       // rgb
    public float4x4 cascades[max_cascades]; // camera-relative world -> cascade clip space
    public float4 cascade_texels;           // metres per texel, per cascade
    public float4 cascade_depth_scale;      // depth units per metre, per cascade
    public float4 shadow;  // x: cascade count (0: no shadows), y: filter radius (texels),
                           // z: bias scale, w: shadow distance (metres)
    public float4 shadow2; // x: 1 / map size, y: show cascades (1), zw: unused
    public float4x4 clip_from_world; // projection * view rotation (camera-relative world)
    public float4 sky_x;     // xyz: rows of the sky's axes from the world's (a rotation)
    public float4 sky_y;
    public float4 sky_z;
    public float4 sky_light; // rgb: the deep-space colour's light, a: the scale of the baked sky's
    public GpuSpace* space;  // what the sunlight comes past and through; null: nothing
    public uint in_space; // whether there is one
    public uint reserved;
    public GpuRays* rays; // null: none are traced
    public uint2 reserved2;
};

/// Tints for show_cascades: red, green, blue, yellow.
static const float3 cascade_tints[max_cascades] = { float3(1.0, 0.45, 0.45),
    float3(0.45, 1.0, 0.45), float3(0.5, 0.6, 1.0), float3(1.0, 1.0, 0.4) };

/// How much of the sun `position` (camera-relative) sees, 0-1; `normal` is the
/// surface's, unit. `tint` is set when show_cascades is on. `shadow_map`: the cascades, one
/// per layer; reverse-Z depth, compared GREATER_OR_EQUAL (lit when the point is at least as
/// near the sun as what the map saw).
public float sun_visibility(GpuFrame* frame, Sampler2DArrayShadow shadow_map, float3 position,
                            float3 normal, inout float3 tint) {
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

/// The mips of the sky's light (sky_light.slang): these many of ever rougher reflections, then
/// the matte one. Must match SkyPass.
static const float rough_mips = 5.0;

float3 sky_at(GpuFrame* frame, SamplerCube sky_light, float3 direction, float mip) {
    const float3 d = float3(dot(frame->sky_x.xyz, direction), dot(frame->sky_y.xyz, direction),
                            dot(frame->sky_z.xyz, direction));
    return frame->sky_light.rgb + frame->sky_light.a * sky_light.SampleLevel(d, mip).rgb;
}

/// What a surface facing `normal` gathers of the sky: what a white matte one shows.
public float3 sky_gathered(GpuFrame* frame, SamplerCube sky_light, float3 normal) {
    return sky_at(frame, sky_light, normal, rough_mips);
}

/// The sky as a surface at `position` reflects it that a viewer in the direction `view` looks at.
public float3 sky_reflected(GpuFrame* frame, SamplerCube sky_light, float3 position, float3 normal,
                            float3 view, float roughness) {
    const float3 from = reflect(-view, normal);
    float3 light = sky_at(frame, sky_light, from, saturate(roughness) * (rough_mips - 1.0));
    if (frame->in_space != 0) {
        light += frame->sun_color.rgb *
                 daylight_at(frame->space, position, from, sun_from(frame->space, position));
    }
    return light;
}

/// The frame's lights for a surface at `position` (camera-relative) that faces `normal`: the
/// sun's as it gets there past planets and through air and rings, but not shadowed by the
/// cascades yet.
public Lights frame_lights(GpuFrame* frame, SamplerCube sky_light, float3 position,
                           float3 normal) {
    Lights lights;
    lights.sun_direction = frame->sun_direction.xyz;
    lights.sun_color = frame->sun_color.rgb;
    lights.fill_color = frame->fill_color.rgb;
    lights.ambient = frame->ambient.rgb;
    lights.sky = sky_gathered(frame, sky_light, normal);
    if (frame->in_space != 0) {
        const Sun sun = sun_from(frame->space, position);
        lights.sun_direction = sun.direction;
        lights.sky += lights.sun_color * daylight_at(frame->space, position, normal, sun);
        lights.sun_color *= sunlight_at(frame->space, position, sun);
    }
    return lights;
}
