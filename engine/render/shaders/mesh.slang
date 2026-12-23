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
    float4 reserved;
};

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

struct VertexOutput {
    float4 position : SV_Position;
    float3 world_position : POSITION; // camera-relative
    float3 normal : NORMAL;
    float3 color : COLOR;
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

/// The frame's lights, the sun dimmed by shadow at `s`.
Lights shadowed_lights(VertexOutput input, Surface s, inout float3 tint) {
    Lights lights = frame_lights(constants.frame, sky_light, input.world_position, s.normal);
    lights.sun_color *=
        sun_visibility(constants.frame, shadow_map, input.world_position, s.normal, tint);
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
    const float3 reflected = sky_reflected(constants.frame, sky_light, input.world_position, s.normal,
                                           s.view, material.params.x);
    const float3 color = shade_pbr(s, shadowed_lights(input, s, tint), reflected,
                                   material.params.x, material.params.y, material.params.z);
    return float4(color * tint + material.emissive.rgb, 1.0);
}
