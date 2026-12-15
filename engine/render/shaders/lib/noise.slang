// Hashing and noise for procedural backgrounds and surfaces.
module noise;

/// Pseudo-random value in [0, 1) for a 2D point ("Hash without Sine", D. Hoskins).
public float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

/// Pseudo-random value in [0, 1) for a 3D point.
public float hash13(float3 p) {
    float3 p3 = frac(p * 0.1031);
    p3 += dot(p3, p3.zyx + 31.32);
    return frac((p3.x + p3.y) * p3.z);
}

/// Smooth value noise in [0, 1).
public float value_noise(float3 p) {
    const float3 i = floor(p);
    const float3 f = frac(p);
    const float3 u = f * f * (3.0 - 2.0 * f);
    const float n000 = hash13(i);
    const float n100 = hash13(i + float3(1.0, 0.0, 0.0));
    const float n010 = hash13(i + float3(0.0, 1.0, 0.0));
    const float n110 = hash13(i + float3(1.0, 1.0, 0.0));
    const float n001 = hash13(i + float3(0.0, 0.0, 1.0));
    const float n101 = hash13(i + float3(1.0, 0.0, 1.0));
    const float n011 = hash13(i + float3(0.0, 1.0, 1.0));
    const float n111 = hash13(i + float3(1.0, 1.0, 1.0));
    const float x00 = lerp(n000, n100, u.x);
    const float x10 = lerp(n010, n110, u.x);
    const float x01 = lerp(n001, n101, u.x);
    const float x11 = lerp(n011, n111, u.x);
    return lerp(lerp(x00, x10, u.y), lerp(x01, x11, u.y), u.z);
}

/// Five octaves of value noise, in [0, 1).
public float fbm(float3 p) {
    float sum = 0.0;
    float amplitude = 0.5;
    for (int octave = 0; octave < 5; ++octave) {
        sum += amplitude * value_noise(p);
        p = p * 2.03 + 17.1;
        amplitude *= 0.5;
    }
    return sum / 0.96875; // the amplitudes sum to 31/32
}
