// The first half of a leapfrog step of a particle cloud: see particle_pull.slang.
//
// Places are kept in two floats, the second the first's rounding error: a slow particle
// far from the origin would otherwise lose part of each step.
//
// Compiled with -fp-mode precise (CMakeLists.txt): the driver must do these sums as they
// are written, or it may simplify the error away. The `precise` keyword alone does not say
// so in the SPIR-V (slangc 2026.17). It would slow the pull down, hence a file of its own.
import particle;

/// Must match DriftConstants in solver.cpp.
struct DriftConstants {
    ParticlePlace* places;
    ParticleMotion* motions;
    uint count;
    uint reserved;
};
[[vk::push_constant]] DriftConstants constants;

[shader("compute")]
[numthreads(256, 1, 1)]
void drift_main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= constants.count) {
        return;
    }
    ParticleMotion motion = constants.motions[id.x];
    const float3 position = constants.places[id.x].position;
    // The sum of two floats and its error, exactly (Knuth's two-sum).
    const float3 step = motion.low + (motion.velocity + 0.5 * motion.acceleration);
    const float3 sum = position + step;
    const float3 taken = sum - position;
    constants.places[id.x].position = sum;
    motion.low = (position - (sum - taken)) + (step - taken);
    motion.velocity += 0.5 * motion.acceleration;
    constants.motions[id.x] = motion;
}
