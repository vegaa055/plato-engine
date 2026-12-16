// Meshes, shaded by material.
//
// Each draw reads its instance (transform, tint, material) and the frame's lights from a
// buffer the CPU writes every frame, reached through pointers in the push constants.
// There is one vertex shader and a fragment shader per shading model (fs_unlit,
// fs_lambert, fs_blinn_phong, fs_pbr): a material's pipeline is built with the one it
// names. Positions are camera-relative (the camera is at the origin), so the direction
// to the camera is -position.

import lighting;

/// Must match render::GpuFrame in mesh_pass.hpp.
struct GpuFrame {
    float4 sun_direction; // xyz: towards the sun, unit
    float4 sun_color;     // rgb
    float4 fill_color;    // rgb
    float4 ambient;       // rgb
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
    uint reserved;
};
[[vk::push_constant]] DrawConstants constants;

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
    output.world_position = float3(dot(instance.world_x, p), dot(instance.world_y, p),
                                   dot(instance.world_z, p));
    output.normal = instance.normal_x.xyz * input.normal.x +
                    instance.normal_y.xyz * input.normal.y +
                    instance.normal_z.xyz * input.normal.z;
    output.color = input.color * instance.tint.rgb;
    output.material = instance.material;
    return output;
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
    const float3 color = shade_lambert(surface(input, material, front_face), frame_lights());
    return float4(color + material.emissive.rgb, 1.0);
}

[shader("fragment")]
float4 fs_blinn_phong(VertexOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    const GpuMaterial material = constants.materials[input.material];
    const float3 color = shade_blinn_phong(surface(input, material, front_face), frame_lights(),
                                           material.params.z, material.params.w);
    return float4(color + material.emissive.rgb, 1.0);
}

[shader("fragment")]
float4 fs_pbr(VertexOutput input, bool front_face : SV_IsFrontFace) : SV_Target {
    const GpuMaterial material = constants.materials[input.material];
    const float3 color = shade_pbr(surface(input, material, front_face), frame_lights(),
                                   material.params.x, material.params.y, material.params.z);
    return float4(color + material.emissive.rgb, 1.0);
}
