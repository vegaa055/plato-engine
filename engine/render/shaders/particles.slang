// Particles (ADR 0034): a point sprite each, drawn straight from the buffers the solver
// writes. Additive, tested against the scene's depth.
//
// Each is shown `ahead` steps from where the solver left it, by its velocity and
// acceleration. That is the solver's own next step (or, backwards, its last), so the
// motion on the screen is smooth across steps of any length.
import particle;
import space;

/// Must match render::GpuParticleCloud in particle_pass.hpp.
struct ParticleCloud {
    float4x4 clip_from_cloud; // projection * view rotation * the cloud's axes
    ParticlePlace* places;
    ParticleMotion* motions;
    float3 camera;            // from the cloud's origin, in its units
    float ahead;              // steps
    float3 camera_low;        // camera's rounding error
    float scale;              // metres per unit
    float2 resolution;        // pixels
    float size;               // the sprite's radius, pixels
    float brightness;
    float4 axis_x;            // the cloud's axes in the world
    float4 axis_y;
    float4 axis_z;
    GpuSpace* space;          // what the sun's light comes past
    uint sunlit;              // whether there is one
    uint reserved;
};

/// Must match render::ParticlePush.
struct ParticlePush {
    ParticleCloud* cloud;
};
[[vk::push_constant]] ParticlePush push;

struct VertexOutput {
    float4 position : SV_Position;
    float2 offset : OFFSET; // -1.5 to 1.5: from the centre, in radii
    float3 color : COLOR;
};

static const float2 corners[6] = { float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0),
                                   float2(-1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0) };

[shader("vertex")]
VertexOutput vs_main(uint vertex_id : SV_VertexID) {
    ParticleCloud* constants = push.cloud;
    const uint index = vertex_id / 6;
    const ParticleMotion motion = constants.motions[index];
    VertexOutput output;
    output.position = float4(2.0, 2.0, 2.0, 1.0); // clipped away
    output.offset = 0.0;
    output.color = 0.0;
    if (motion.color == 0) {
        return output;
    }
    // Two large numbers and two small ones apart: near the camera the large ones cancel
    // exactly, so nothing jitters however far the origin is.
    const float3 ahead = constants.ahead *
                         (motion.velocity + 0.5 * constants.ahead * motion.acceleration);
    const float3 from_camera = (constants.places[index].position - constants.camera) +
                               ((motion.low - constants.camera_low) + ahead);
    const float4 clip = mul(constants.clip_from_cloud, float4(from_camera * constants.scale, 1.0));
    if (clip.w <= 0.0) {
        return output; // behind the camera
    }
    const float2 corner = corners[vertex_id % 6] * 1.5;
    output.position = clip;
    output.position.xy += corner * constants.size * 2.0 / constants.resolution * clip.w;
    output.offset = corner;
    output.color = constants.brightness * float3(float(motion.color & 0xff),
                                                 float((motion.color >> 8) & 0xff),
                                                 float((motion.color >> 16) & 0xff)) / 255.0;
    if (constants.sunlit != 0) {
        const float3 place = (constants.axis_x.xyz * from_camera.x +
                              constants.axis_y.xyz * from_camera.y +
                              constants.axis_z.xyz * from_camera.z) * constants.scale;
        output.color *= past_planets(constants.space, place, sun_from(constants.space, place));
    }
    return output;
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    return float4(input.color * exp(-2.4 * dot(input.offset, input.offset)), 0.0);
}
