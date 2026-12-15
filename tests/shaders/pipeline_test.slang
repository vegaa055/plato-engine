// Test shader for pipeline creation: a fullscreen triangle (no vertex buffers), push
// constants, and one uniform buffer in set 1, so set 0 must be created empty.

struct Constants {
    float4 color;
    float2 resolution;
    float2 unused;
};
[[vk::push_constant]] Constants constants;

struct Tint {
    float4 value;
};
[[vk::binding(0, 1)]] ConstantBuffer<Tint> tint;

struct VertexOutput {
    float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput vs_main(uint vertex_id: SV_VertexID) {
    const float2 uv = float2(float((vertex_id << 1) & 2), float(vertex_id & 2));
    VertexOutput output;
    output.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    return constants.color * tint.value * (input.position.x / constants.resolution.x);
}
