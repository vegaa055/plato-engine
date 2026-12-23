// What the passes that draw what is between things share (media_pass.hpp): each pixel's view
// ray, and how far along it the scene is.
module media;

/// The camera, for a view ray per pixel. Must match render::GpuEye in media_pass.hpp.
public struct GpuEye {
    public float4 right;   // xyz: camera right * tan(fov/2) * aspect; w: pixels across
    public float4 up;      // xyz: camera up * tan(fov/2); w: pixels down
    public float4 forward; // xyz: camera forward; w: the near plane's distance
};

/// Unnormalized: 1 long along the camera's forward.
public float3 ray_of(GpuEye eye, float2 pixel) {
    // Screen y points down; camera up points up.
    const float2 ndc = pixel / float2(eye.right.w, eye.up.w) * 2.0 - 1.0;
    return eye.forward.xyz + eye.right.xyz * ndc.x - eye.up.xyz * ndc.y;
}

public static const float nowhere = 1e30;

/// How far the scene is along a ray_of(), in metres; `nowhere` where it is empty.
public float scene_distance(GpuEye eye, float3 ray, float depth) {
    return depth > 0.0 ? length(ray) * eye.forward.w / depth : nowhere;
}

/// Drawn over the picture: it becomes light + picture * through (rhi::BlendMode::Filter).
/// Pixels with nothing in them return (0, 1) rather than `discard`: that only marks a pixel, the
/// shader runs on, and a loop whose length then makes no sense can take the GPU down.
public struct Filtered {
    [[vk::location(0), vk::index(0)]] public float4 light : SV_Target0;
    [[vk::location(0), vk::index(1)]] public float4 through : SV_Target1;
};

public Filtered filtered(float3 light, float3 through) {
    Filtered output;
    output.light = float4(light, 0.0);
    output.through = float4(through, 1.0);
    return output;
}

/// One triangle covering the screen: vertices at (-1,-1), (3,-1), (-1,3).
public float4 cover(uint vertex_id) {
    const float2 uv = float2(float((vertex_id << 1) & 2), float(vertex_id & 2));
    return float4(uv * 2.0 - 1.0, 0.0, 1.0);
}
