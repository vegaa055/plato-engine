// A planet's air and rings (ADR 0043), drawn over the scene behind them: for each pixel, the
// light the air scatters towards the camera as far as the scene is, and the rings, before or
// behind that.
import media;
import space;

/// Must match render::AirConstants in media_pass.hpp.
struct AirConstants {
    GpuEye eye;
    float4 sun_color; // rgb
    GpuSpace* space;
    uint atmosphere;  // 1 + its number; 0: none
    uint rings;       // the same
};
[[vk::push_constant]] AirConstants constants;

/// The scene's depth. Must match MediaPass.
[[vk::binding(0, 0)]] Sampler2D scene_depth;

[shader("vertex")]
float4 vs_main(uint vertex_id : SV_VertexID) : SV_Position {
    return cover(vertex_id);
}

[shader("fragment")]
Filtered fs_main(float4 position : SV_Position) {
    GpuSpace* space = constants.space;
    const float3 ray = ray_of(constants.eye, position.xy);
    const float3 view = normalize(ray);
    const float depth = scene_depth.Load(int3(int2(position.xy), 0)).r;
    const float distance = scene_distance(constants.eye, ray, depth);

    Layer rings = nothing();
    float rings_away = nowhere;
    if (constants.rings != 0) {
        GpuRings* sheet = &space->ring[constants.rings - 1];
        const float turned = dot(view, sheet->axis.xyz);
        const float away = dot(sheet->centre.xyz, sheet->axis.xyz) /
                           (abs(turned) > 1e-7 ? turned : 1e-7);
        const float width = fwidth(length(view * away - sheet->centre.xyz));
        if (away > 0.0 && away < distance) {
            rings = rings_along(space, constants.rings - 1, view, away, width);
            rings_away = away;
        }
    }
    Layer air = nothing();
    float air_away = 0.0;
    if (constants.atmosphere != 0) {
        air = air_along(space, constants.atmosphere - 1, view, distance, air_away);
        if (distance == nowhere) {
            // The stars are drawn far brighter than they are beside a sunlit sky: they go out
            // in it. The sun does not.
            const Sun sun = sun_from(space, 0.0);
            const float apart = length(view - sun.direction);
            const float bright = dot(air.light * constants.sun_color.rgb,
                                     float3(0.2126, 0.7152, 0.0722));
            const float near_sun = saturate(3.0 - apart / max(sun.angle, 1e-5));
            air.through *= lerp(1.0 / (1.0 + 300.0 * bright), 1.0, near_sun);
        }
    }
    const Layer both = rings_away < air_away ? over(rings, air) : over(air, rings);
    return filtered(both.light * constants.sun_color.rgb, both.through);
}
