// Meshes: vertex colours lit by one distant sun plus a little ambient light. Faces
// are flat (each face has its own vertices), the low-poly look.

/// Must match render::MeshConstants in mesh_pass.hpp (checked through reflection).
/// 128 bytes: the most push-constant space every Vulkan GPU guarantees.
struct MeshConstants {
    float4x4 clip_from_object; // projection * view rotation * camera-relative model
    float4 normal_x;           // xyz: world-space normal matrix, column 0
    float4 normal_y;           //      column 1
    float4 normal_z;           //      column 2
    float4 tint;               // rgb: multiplies the vertex colour
};
[[vk::push_constant]] MeshConstants constants;

struct VertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 color : COLOR;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 normal : NORMAL;
    float3 color : COLOR;
};

[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    VertexOutput output;
    output.position = mul(constants.clip_from_object, float4(input.position, 1.0));
    output.normal = constants.normal_x.xyz * input.normal.x + constants.normal_y.xyz * input.normal.y +
                    constants.normal_z.xyz * input.normal.z;
    output.color = input.color * constants.tint.rgb;
    return output;
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    const float3 sun_direction = normalize(float3(0.45, 0.75, 0.5)); // towards the sun
    const float3 n = normalize(input.normal);
    const float sun = max(dot(n, sun_direction), 0.0);
    // Faint fill from the opposite side, so shadowed faces keep their shape.
    const float fill = max(dot(n, -sun_direction), 0.0) * 0.12;
    const float ambient = 0.06;
    return float4(input.color * (ambient + fill + 0.94 * sun), 1.0);
}
