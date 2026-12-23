// Fades the finished scene to black: one triangle over the whole picture.

/// Must match render::FadeConstants in renderer.cpp (4 bytes).
struct FadeConstants {
    float amount; // 0: the scene as it is, 1: black
};
[[vk::push_constant]] FadeConstants constants;

[shader("vertex")]
float4 vs_main(uint vertex_id : SV_VertexID) : SV_Position {
    return float4(vertex_id == 1 ? 3.0 : -1.0, vertex_id == 2 ? 3.0 : -1.0, 0.0, 1.0);
}

[shader("fragment")]
float4 fs_main() : SV_Target {
    return float4(0.0, 0.0, 0.0, constants.amount); // premultiplied
}
