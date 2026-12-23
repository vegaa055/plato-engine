// Engine plumes (render/plume.hpp, ADR 0043): each a box around it, and in every pixel of
// that the light along the view ray, as far as the scene is. Added to the picture.
import media;
import noise;

/// Must match render::GpuPlume in space_data.hpp.
struct GpuPlume {
    float4 mouth; // xyz: camera-relative; w: radius
    float4 along; // xyz: which way it goes, unit; w: length
    float4 core;  // rgb: colour; w: brightness
    float4 edge;  // rgb: colour; w: how much its radius grows with each metre
    float4 state; // x: how much the knots stand out, y: how far apart they are, z: flicker,
                  // w: phase
};

/// Must match render::PlumeConstants in media_pass.hpp.
struct PlumeConstants {
    float4x4 clip_from_world; // camera-relative
    GpuPlume* plumes;
    float nearest; // the near plane's distance
    uint reserved;
};
[[vk::push_constant]] PlumeConstants constants;

/// The scene's depth. Must match MediaPass.
[[vk::binding(0, 0)]] Sampler2D scene_depth;

struct VertexOutput {
    float4 position : SV_Position;
    float3 place : PLACE; // camera-relative
    float ahead : AHEAD;  // how far along the camera's forward that is
    nointerpolation uint plume : PLUME;
};

/// The bounds are where nothing is left to see of it.
static const float bounds = 1.9;

float radius_at(GpuPlume* plume, float along) {
    return plume->mouth.w + plume->edge.w * along;
}

/// Two directions at right angles to `n` and each other.
void across_from(float3 n, out float3 a, out float3 b) {
    a = normalize(abs(n.y) < 0.9 ? cross(n, float3(0.0, 1.0, 0.0)) : cross(n, float3(1.0, 0.0, 0.0)));
    b = cross(n, a);
}

[shader("vertex")]
VertexOutput vs_main(uint vertex_id : SV_VertexID, uint instance_id : SV_VulkanInstanceID) {
    // A box's 12 triangles, wound the same way seen from outside.
    static const uint corners[36] = { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
                                      2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 };
    const uint corner = corners[vertex_id];
    GpuPlume* plume = constants.plumes + instance_id;
    float3 a, b;
    across_from(plume->along.xyz, a, b);
    const bool far = (corner & 4) != 0;
    const float along = far ? plume->along.w : 0.0;
    const float reach = bounds * radius_at(plume, along);
    VertexOutput output;
    output.place = plume->mouth.xyz + plume->along.xyz * along +
                   a * ((corner & 1) != 0 ? reach : -reach) +
                   b * ((corner & 2) != 0 ? reach : -reach);
    output.position = mul(constants.clip_from_world, float4(output.place, 1.0));
    output.ahead = output.position.w; // (a fragment's own w is 1 over it)
    output.plume = instance_id;
    return output;
}

/// What a metre of it sends out, `from_mouth` away from the mouth's middle.
float3 light_at(GpuPlume* plume, float3 from_mouth) {
    const float along = dot(from_mouth, plume->along.xyz);
    const float way = along / plume->along.w;
    if (way <= 0.0 || way >= 1.0) {
        return 0.0;
    }
    const float3 aside = from_mouth - plume->along.xyz * along;
    const float mouth = plume->mouth.w;
    const float radius = radius_at(plume, along);
    const float q = dot(aside, aside) / (radius * radius);
    const float thinner = mouth / radius;
    const float fades = (1.0 - way) * (1.0 - way);
    float amount = exp(-3.0 * q) * thinner * thinner * fades;

    // Knots where the shocks cross, ever fainter.
    const float wave = 0.5 + 0.5 * cos(2.0 * 3.14159265 * along / plume->state.y);
    const float knot = plume->state.x * exp(-0.35 * along / plume->state.y);
    amount *= 1.0 + knot * (3.0 * pow(wave, 6.0) * exp(-4.0 * q) - 0.35);

    // Unsteadier further out, and carried along.
    const float3 stirred = float3(aside / radius * 1.5) +
                           plume->along.xyz * (along / radius * 0.8 - plume->state.w * 14.0);
    amount *= 1.0 + plume->state.z * saturate(2.0 * way + 0.2) * (2.0 * value_noise(stirred) - 1.0);

    const float hot = exp(-2.5 * q) * saturate(1.2 - 1.6 * way);
    return lerp(plume->edge.rgb, plume->core.rgb, hot) * (plume->core.w * amount / mouth);
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    static const uint steps = 28;
    GpuPlume* plume = constants.plumes + input.plume;
    const float exit = length(input.place); // this is the box's far side
    const float3 view = input.place / exit;
    const float depth = scene_depth.Load(int3(int2(input.position.xy), 0)).r;
    const float scene = depth > 0.0
                            ? exit / input.ahead * constants.nearest / depth
                            : nowhere;
    const float end = min(exit, scene);

    // Where the ray passes the plume's axis closest, and how close.
    const float3 mouth = plume->mouth.xyz;
    const float3 axis = plume->along.xyz;
    const float cosine = dot(view, axis);
    const float sine2 = max(1.0 - cosine * cosine, 1e-4);
    const float to_mouth = dot(mouth, view);
    const float back = dot(mouth, axis);
    const float along = clamp((to_mouth * cosine - back) / sine2, 0.0, plume->along.w);
    const float closest = max(dot(mouth + axis * along, view), 0.0);
    const float miss = length(mouth + axis * along - view * closest);
    // Steps at even angles seen from there: most of them where it is brightest.
    const float width = max(miss, radius_at(plume, along)) / sqrt(sine2);
    const float reach = bounds * radius_at(plume, plume->along.w) + plume->along.w;
    const float first = atan(max(-closest, -reach) / width);
    const float last = atan(min(end - closest, reach) / width);
    if (last <= first) {
        return 0.0;
    }
    float3 light = 0.0;
    const float step = (last - first) / float(steps);
    for (uint i = 0; i < steps; ++i) {
        const float angle = first + (float(i) + 0.5) * step;
        const float t = closest + width * tan(angle);
        const float size = width * step / (cos(angle) * cos(angle));
        light += light_at(plume, view * t - mouth) * size;
    }
    return float4(light, 0.0);
}
