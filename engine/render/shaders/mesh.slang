// Meshes, shaded by material.
//
// A draw is of one meshlet, and the GPU wrote it (cull.slang); its number is its instance's
// (transform, tint, material, mesh). Those and the frame's lights are in a buffer the CPU writes
// every frame, reached through pointers in the push constants; the vertices are read by the
// mesh's own pointer, so no draw needs anything bound for it.
// There is one vertex shader and a fragment shader per shading model (fs_unlit,
// fs_lambert, fs_blinn_phong, fs_pbr): a material's pipeline is built with the one it
// names. Positions are camera-relative (the camera is at the origin), so the direction
// to the camera is -position.
//
// A vertex is placed about its mesh's middle first and the camera's offset is added last,
// in two floats (ADR 0036). Close to a large mesh both are large and cancel, exactly: a
// vertex stays put however the camera moves. Compiled with -fp-mode precise, or the
// compiler may add them in another order.
//
// Textures are read by number from one table of all of them (set 1, ADR 0044). A normal
// texture's axes come from how position and texture coordinates change across the pixel, so
// vertices need no tangents.
//
// The sun casts shadows through cascaded shadow maps (shadow_cascades.hpp): vs_shadow
// draws an instance into one cascade (the push constants name it), and the lit fragment
// shaders dim the sun by how much of it a point sees (lib/frame.slang).

import frame;
import geometry;
import lighting;

/// Must match render::GpuMaterial.
struct GpuMaterial {
    float4 base_color; // rgb
    float4 emissive;   // rgb
    float4 params;     // x: roughness, y: metallic, z: specular, w: shininess
    uint4 textures;    // numbers in the table, or none: base colour; normals; occlusion,
                       // roughness and metalness; emitted light
    float4 mapping;    // xy: the textures' repeats, z: strength of the normals
};
static const uint none = 0xFFFFFFFF;

/// Must match render::DrawConstants (40 bytes, checked through reflection).
struct DrawConstants {
    GpuFrame* frame;
    GpuInstance* instances;
    GpuMaterial* materials;
    MeshRecord* meshes;
    uint cascade; // vs_shadow: the cascade drawn into
    uint reserved;
};
[[vk::push_constant]] DrawConstants constants;

/// The cascades, one per layer; reverse-Z depth, compared GREATER_OR_EQUAL (lit when
/// the point is at least as near the sun as what the map saw). Must match LitSet.
[[vk::binding(0, 0)]] Sampler2DArrayShadow shadow_map;
/// The sky's light, by roughness (sky_light.slang). Must match LitSet.
[[vk::binding(1, 0)]] SamplerCube sky_light;

/// Every texture there is (rhi::TextureTable). A material has the numbers of its own.
[[vk::binding(0, 1)]] Texture2D<float4> textures[];
[[vk::binding(1, 1)]] SamplerState texture_sampler;

float4 sample(uint number, float2 uv) {
    return textures[NonUniformResourceIndex(number)].Sample(texture_sampler, uv);
}

struct VertexOutput {
    float4 position : SV_Position;
    float3 world_position : POSITION; // camera-relative
    float3 normal : NORMAL;
    float3 color : COLOR;
    float2 uv : TEXCOORD;
    nointerpolation uint material : MATERIAL;
};

[shader("vertex")]
VertexOutput vs_main(uint vertex_id : SV_VertexID, uint instance_id : SV_VulkanInstanceID) {
    const GpuInstance instance = constants.instances[instance_id];
    const Vertex input = constants.meshes[instance.mesh].vertices[vertex_id];
    VertexOutput output;
    output.world_position = world_of(instance, float3(input.px, input.py, input.pz));
    output.position = mul(constants.frame->clip_from_world, float4(output.world_position, 1.0));
    output.normal = instance.normal_x.xyz * input.nx + instance.normal_y.xyz * input.ny +
                    instance.normal_z.xyz * input.nz;
    output.color = float3(input.r, input.g, input.b) * instance.tint.rgb;
    output.uv = float2(input.u, input.v);
    output.material = instance.material;
    return output;
}

/// Camera-relative world position of `p` (object space).
float3 world_of(GpuInstance instance, float3 p) {
    const float3 about_middle = float3(dot(instance.world_x.xyz, p), dot(instance.world_y.xyz, p),
                                       dot(instance.world_z.xyz, p));
    const float3 middle = float3(instance.world_x.w, instance.world_y.w, instance.world_z.w);
    const float3 middle_low = float3(instance.normal_x.w, instance.normal_y.w,
                                     instance.normal_z.w);
    return (about_middle + middle) + middle_low;
}

/// Depth only, into cascade `constants.cascade`.
[shader("vertex")]
float4 vs_shadow(uint vertex_id : SV_VertexID, uint instance_id : SV_VulkanInstanceID)
    : SV_Position {
    const GpuInstance instance = constants.instances[instance_id];
    Vertex* vertex = constants.meshes[instance.mesh].vertices + vertex_id;
    const float3 world = world_of(instance, float3(vertex->px, vertex->py, vertex->pz));
    return mul(constants.frame->cascades[constants.cascade], float4(world, 1.0));
}

/// What a material is like at one point.
struct Look {
    Surface surface;
    float3 facing;   ///< the mesh's own normal, without the texture's
    float roughness;
    float metallic;
    float occlusion; ///< 0-1: how much of the light from around gets there
    float3 emissive;
};

/// `normal` turned by a texture's `mapped` (xy, -1 to 1; +y is up in the picture, against v).
/// The axes along u and v are found from the changes across the pixel (C. Schueler, "Normal
/// Mapping Without Precomputed Tangents").
float3 turned(float3 normal, float2 mapped, float3 position, float2 uv) {
    const float3 px = ddx(position);
    const float3 py = ddy(position);
    const float2 ux = ddx(uv);
    const float2 uy = ddy(uv);
    const float3 across_x = cross(py, normal);
    const float3 across_y = cross(normal, px);
    // Which way round the pixel's axes are, as the normal sees them.
    const float turn = dot(px, across_x) < 0.0 ? -1.0 : 1.0;
    const float3 along_u = (across_x * ux.x + across_y * uy.x) * turn;
    const float3 along_v = (across_x * ux.y + across_y * uy.y) * turn;
    const float longest = max(dot(along_u, along_u), dot(along_v, along_v));
    if (!(longest > 0.0)) {
        return normal; // no texture coordinates here
    }
    const float scale = rsqrt(longest);
    const float up = sqrt(saturate(1.0 - dot(mapped, mapped)));
    return normalize(along_u * (scale * mapped.x) - along_v * (scale * mapped.y) +
                     normal * max(up, 0.05));
}

Look look_of(VertexOutput input, GpuMaterial material, bool front_face) {
    Look look;
    look.facing = normalize(input.normal);
    // Back faces are drawn only by double-sided materials: light them as their side.
    if (!front_face) {
        look.facing = -look.facing;
    }
    look.surface.normal = look.facing;
    look.surface.view = normalize(-input.world_position);
    look.surface.albedo = material.base_color.rgb * input.color;
    look.roughness = material.params.x;
    look.metallic = material.params.y;
    look.occlusion = 1.0;
    look.emissive = material.emissive.rgb;

    const float2 uv = input.uv * material.mapping.xy;
    if (material.textures.x != none) {
        look.surface.albedo *= sample(material.textures.x, uv).rgb;
    }
    if (material.textures.y != none) {
        const float2 mapped = (sample(material.textures.y, uv).xy * 2.0 - 1.0) * material.mapping.z;
        look.surface.normal = turned(look.facing, mapped, input.world_position, uv);
    }
    if (material.textures.z != none) {
        const float3 packed = sample(material.textures.z, uv).rgb;
        look.occlusion = packed.r;
        look.roughness *= packed.g;
        look.metallic *= packed.b;
    }
    if (material.textures.y != none) {
        // Normals that change within a pixel scatter light as roughness does; as sharp as they
        // are, their highlights would flicker (Kaplanyan et al., "Filtering Distributions of
        // Normals for Shading Antialiasing").
        const float3 nx = ddx(look.surface.normal);
        const float3 ny = ddy(look.surface.normal);
        const float spread = min(0.5 * (dot(nx, nx) + dot(ny, ny)), 0.18);
        const float alpha = look.roughness * look.roughness;
        look.roughness = sqrt(sqrt(saturate(alpha * alpha + spread)));
    }
    if (material.textures.w != none) {
        look.emissive *= sample(material.textures.w, uv).rgb;
    }
    return look;
}

/// The frame's lights, the sun dimmed by shadow, the rest by what is in the way close by.
Lights lights_at(VertexOutput input, Look look, inout float3 tint) {
    Lights lights =
        frame_lights(constants.frame, sky_light, input.world_position, look.surface.normal);
    lights.sun_color *=
        sun_visibility(constants.frame, shadow_map, input.world_position, look.facing, tint);
    lights.ambient *= look.occlusion;
    lights.fill_color *= look.occlusion;
    lights.sky *= look.occlusion;
    return lights;
}

[shader("fragment")]
float4 fs_unlit(VertexOutput input) : SV_Target {
    const Look look = look_of(input, constants.materials[input.material], true);
    return float4(look.surface.albedo + look.emissive, 1.0);
}

[shader("fragment")]
float4 fs_lambert(VertexOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    const Look look = look_of(input, constants.materials[input.material], front_face);
    float3 tint = 1.0;
    const float3 color = shade_lambert(look.surface, lights_at(input, look, tint));
    return float4(color * tint + look.emissive, 1.0);
}

[shader("fragment")]
float4 fs_blinn_phong(VertexOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    const GpuMaterial material = constants.materials[input.material];
    const Look look = look_of(input, material, front_face);
    float3 tint = 1.0;
    const float3 color = shade_blinn_phong(look.surface, lights_at(input, look, tint),
                                           material.params.z, material.params.w);
    return float4(color * tint + look.emissive, 1.0);
}

[shader("fragment")]
float4 fs_pbr(VertexOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    const GpuMaterial material = constants.materials[input.material];
    const Look look = look_of(input, material, front_face);
    float3 tint = 1.0;
    const float3 reflected =
        sky_reflected(constants.frame, sky_light, input.world_position, look.surface.normal,
                      look.surface.view, look.roughness) * look.occlusion;
    const float3 color = shade_pbr(look.surface, lights_at(input, look, tint), reflected,
                                   look.roughness, look.metallic, material.params.z);
    return float4(color * tint + look.emissive, 1.0);
}
