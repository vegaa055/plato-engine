// A nebula drawn (ADR 0043): each view ray's way through the volume that nebula_bake.slang
// made, as far as the scene is.
import media;

/// Must match render::NebulaConstants in media_pass.hpp. In the nebula's axes, its middle at 0;
/// the eye's vectors stay as long as they are.
struct NebulaConstants {
    GpuEye eye;
    float4 position; // xyz: the camera, in the nebula's radii; w: its radius, metres
};
[[vk::push_constant]] NebulaConstants constants;

/// Must match MediaPass.
[[vk::binding(0, 0)]] Sampler2D scene_depth;
[[vk::binding(1, 0)]] Sampler3D volume;

[shader("vertex")]
float4 vs_main(uint vertex_id : SV_VertexID) : SV_Position {
    return cover(vertex_id);
}

[shader("fragment")]
Filtered fs_main(float4 position : SV_Position) {
    static const float step_size = 1.0 / 56.0; // radii: a little more than a texel
    const float3 ray = ray_of(constants.eye, position.xy);
    const float3 view = normalize(ray);
    const float depth = scene_depth.Load(int3(int2(position.xy), 0)).r;
    const float distance = scene_distance(constants.eye, ray, depth) / constants.position.w;

    const float to_closest = -dot(constants.position.xyz, view);
    const float3 closest = constants.position.xyz + view * to_closest;
    const float h2 = dot(closest, closest);
    if (h2 >= 1.0) {
        return filtered(0.0, 1.0); // as it is
    }
    const float half_chord = sqrt(1.0 - h2);
    const float begin = max(-to_closest, -half_chord);
    const float end = min(distance - to_closest, half_chord);
    if (end <= begin) {
        return filtered(0.0, 1.0); // as it is
    }
    const uint steps = uint(ceil((end - begin) / step_size));
    const float size = (end - begin) / float(steps);
    float3 light = 0.0;
    float3 through = 1.0;
    // Dust stops blue light more than red.
    const float3 reddening = float3(0.8, 1.0, 1.25);
    for (uint i = 0; i < steps; ++i) {
        const float3 at = closest + view * (begin + (float(i) + 0.5) * size);
        const float4 here = volume.SampleLevel(at * 0.5 + 0.5, 0.0);
        const float3 stopped = here.a * reddening;
        const float3 kept = exp(-stopped * size);
        light += through * here.rgb * (1.0 - kept + 1e-6 * size) / (stopped + 1e-6);
        through *= kept;
        if (through.r < 0.003) {
            break;
        }
    }
    return filtered(light, through);
}
