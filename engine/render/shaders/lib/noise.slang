// Hashing and noise for procedural backgrounds.
//
// Every function here is periodic when given a period: the starfield scrolls by
// offsets the CPU keeps small (wrapped in double precision), and periodic patterns
// make that wrap seamless. See background.slang.
module noise;

/// Wrap lattice coordinates into [0, period).
public float2 wrap(float2 cell, float period) {
    return cell - period * floor(cell / period);
}

/// Pseudo-random value in [0, 1) for a 2D point ("Hash without Sine", D. Hoskins).
public float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

/// Smooth value noise in [0, 1), repeating every `period` units.
public float value_noise(float2 p, float period) {
    const float2 i = floor(p);
    const float2 f = frac(p);
    const float2 u = f * f * (3.0 - 2.0 * f);
    const float a = hash12(wrap(i, period));
    const float b = hash12(wrap(i + float2(1.0, 0.0), period));
    const float c = hash12(wrap(i + float2(0.0, 1.0), period));
    const float d = hash12(wrap(i + float2(1.0, 1.0), period));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

/// Four octaves of value noise, in [0, 1), repeating every `period` units.
public float fbm(float2 p, float period) {
    float sum = 0.0;
    float amplitude = 0.5;
    for (int octave = 0; octave < 4; ++octave) {
        sum += amplitude * value_noise(p, period);
        p *= 2.0;
        period *= 2.0;
        amplitude *= 0.5;
    }
    return sum / 0.9375; // the amplitudes sum to 15/16
}
