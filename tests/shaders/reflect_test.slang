// Test shader for SPIR-V reflection: push constants, three descriptor bindings in two
// sets, and two vertex attributes. The expected values are in rhi/test_shader.cpp.

struct DrawConstants {
    float4x4 transform; // 64 bytes
    float4 color;       // 16
    uint material;      // 4
    uint flags;         // 4
    float2 scale;       // 8 -> 96 bytes in all
};
[[vk::push_constant]] DrawConstants draw;

struct Camera {
    float4x4 view_projection;
};
[[vk::binding(0, 0)]] ConstantBuffer<Camera> camera;  // vertex only
[[vk::binding(1, 0)]] Sampler2D albedo;               // fragment only
[[vk::binding(0, 1)]] StructuredBuffer<float4> palette; // fragment only

struct VertexInput {
    float3 position : POSITION;
    float2 uv : TEXCOORD0;
};

struct VertexOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    VertexOutput output;
    const float4 world = mul(draw.transform, float4(input.position * float3(draw.scale, 1.0), 1.0));
    output.position = mul(camera.view_projection, world);
    output.uv = input.uv;
    return output;
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    const float4 tint = (draw.flags & 1u) != 0 ? palette[draw.material] : float4(1.0);
    return albedo.Sample(input.uv) * draw.color * tint;
}
