// A particle on the GPU (ADR 0034): written by particle_drift.slang and
// particle_pull.slang (plato::particles), drawn from by particles.slang. In the cloud's own units: a length of `scale` metres and
// a time of one step, so every number is near 1 whatever the cloud's size, and a float
// holds it.
module particle;

/// Must match render::ParticlePlace in particles.hpp (16 bytes). Apart from the rest,
/// since the pull of every particle on every other reads only this.
public struct ParticlePlace {
    public float3 position; // from the cloud's origin
    public float gm;        // 0: a tracer
};

/// Must match render::ParticleMotion in particles.hpp (48 bytes).
public struct ParticleMotion {
    public float3 velocity;
    public uint color;      // linear RGBA8, R in the lowest byte; 0: not drawn
    public float3 acceleration;
    public uint reserved0;
    public float3 low;      // position's rounding error: the place is position + low
    public uint reserved1;
};
