// The second half of a leapfrog step of a particle cloud (ADR 0034); particle_drift.slang
// is the first:
//   drift_main   x += v + a/2, v += a/2      with the acceleration of the last step
//   pull_main    a = the pull at x, v += a/2
// Time is in steps and length in the cloud's own unit, so the step is 1.
//
// The first `pulling` particles pull all of them: every pair is worked out, with Plummer
// softening. The step's bodies pull them too, as uniform spheres.
import particle;

static const uint group_size = 256;
static const uint max_pulls = 32; // sim::max_particle_pulls

struct Pull {
    float3 position;
    float gm;
    float radius;
    uint reserved0;
    uint reserved1;
    uint reserved2;
};

/// Must match StepData in solver.cpp.
struct StepData {
    float3 origin_acceleration;
    uint pull_count;
    Pull pulls[max_pulls];
};

/// Must match PullConstants in solver.cpp.
struct PullConstants {
    ParticlePlace* places;
    ParticleMotion* motions;
    StepData* step;
    uint count;
    uint pulling;
    float softening2; // squared
    float kick;       // 0.5; 0 for the acceleration at the start alone
};
[[vk::push_constant]] PullConstants constants;

// The pulling particles a group is working through, read once for its 256 targets.
groupshared float4 tile[group_size];

[shader("compute")]
[numthreads(256, 1, 1)]
void pull_main(uint3 id : SV_DispatchThreadID, uint local : SV_GroupIndex) {
    const bool real = id.x < constants.count;
    const float3 position = real ? constants.places[id.x].position : float3(0.0);
    float3 total = 0.0;
    for (uint first = 0; first < constants.pulling; first += group_size) {
        const uint mine = first + local;
        if (mine < constants.pulling) {
            const ParticlePlace place = constants.places[mine];
            tile[local] = float4(place.position, place.gm);
        } else {
            tile[local] = 0.0;
        }
        GroupMemoryBarrierWithGroupSync();
        for (uint k = 0; k < group_size; ++k) {
            const float3 d = tile[k].xyz - position;
            const float r2 = dot(d, d) + constants.softening2;
            // Nothing from a particle on itself, or on one in the same place.
            const float inverse = r2 > 0.0 ? rsqrt(r2) : 0.0;
            total += (tile[k].w * inverse * inverse * inverse) * d;
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (!real) {
        return;
    }
    for (uint i = 0; i < constants.step.pull_count; ++i) {
        const Pull pull = constants.step.pulls[i];
        const float3 d = pull.position - position;
        const float r = max(length(d), pull.radius);
        const float inverse = r > 0.0 ? 1.0 / r : 0.0;
        total += (pull.gm * inverse * inverse * inverse) * d;
    }
    total -= constants.step.origin_acceleration;
    constants.motions[id.x].acceleration = total;
    constants.motions[id.x].velocity += constants.kick * total;
}
