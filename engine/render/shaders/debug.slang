// Debug lines (render::DebugDraw): one-pixel line lists over the scene.
//
// The CPU writes each frame's line ends, already camera-relative, into a buffer the
// vertex shader reads through a pointer; there is no vertex buffer. Colours are linear
// RGBA packed in 8 bits per channel and blend as premultiplied alpha. They are drawn onto the
// finished picture, so exposure and the tone curve leave them alone.

/// Must match render::DebugVertex in debug_pass.hpp (16 bytes).
struct DebugVertex {
    float3 position; // camera-relative world position
    uint color;      // RGBA8, R in the lowest byte
};

/// Must match render::DebugConstants (80 bytes, checked through reflection).
struct DebugConstants {
    float4x4 clip_from_world; // projection * view rotation (no translation)
    DebugVertex* vertices;
    uint first;               // index of this draw's first vertex
    float brightness;         // of every line; below 1 the picture is fading to black
};
[[vk::push_constant]] DebugConstants constants;

struct VertexOutput {
    float4 position : SV_Position;
    float4 color : COLOR;
};

float4 unpack_rgba8(uint packed) {
    return float4(float(packed & 0xff), float((packed >> 8) & 0xff), float((packed >> 16) & 0xff),
                  float(packed >> 24)) / 255.0;
}

[shader("vertex")]
VertexOutput vs_main(uint vertex_id : SV_VertexID) {
    const DebugVertex v = constants.vertices[constants.first + vertex_id];
    VertexOutput output;
    output.position = mul(constants.clip_from_world, float4(v.position, 1.0));
    output.color = unpack_rgba8(v.color);
    return output;
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    return float4(input.color.rgb * constants.brightness * input.color.a, input.color.a); // premultiplied
}
