// Tone curves: from light, which has no upper end, to what a screen can show (0-1), all linear
// RGB. render::ToneCurve names them.
module tone;

/// Colours as they are up to 0.76, and what is brighter eased towards white, keeping its hue.
/// The shoulder of Khronos' "PBR Neutral" without its toe, which takes 0.04 from everything:
/// here black space would lose what little it has.
float3 neutral(float3 c) {
    const float start = 0.76;
    const float peak = max(c.r, max(c.g, c.b));
    if (peak <= start) {
        return c;
    }
    const float room = 1.0 - start;
    const float eased = 1.0 - room * room / (peak + room - start);
    const float whiter = 1.0 - 1.0 / (0.15 * (peak - eased) + 1.0);
    return lerp(c * (eased / peak), eased, whiter);
}

/// The Academy's film look (RRT and sRGB ODT), as fitted by Stephen Hill.
float3 aces(float3 c) {
    const float3 v = float3(dot(float3(0.59719, 0.35458, 0.04823), c),
                            dot(float3(0.07600, 0.90834, 0.01566), c),
                            dot(float3(0.02840, 0.13383, 0.83777), c));
    const float3 f = (v * (v + 0.0245786) - 0.000090537) /
                     (v * (0.983729 * v + 0.4329510) + 0.238081);
    return saturate(float3(dot(float3(1.60475, -0.53108, -0.07367), f),
                           dot(float3(-0.10208, 1.10813, -0.00605), f),
                           dot(float3(-0.00327, -0.07276, 1.07602), f)));
}

/// Troy Sobotka's AgX, as fitted by Benjamin Wrensch: very bright colours lose their colour.
float3 agx(float3 c) {
    const float3 v = float3(
        dot(float3(0.842479062253094, 0.0784335999999992, 0.0792237451477643), c),
        dot(float3(0.0423282422610123, 0.878468636469772, 0.0791661274605434), c),
        dot(float3(0.0423756549057051, 0.0784336, 0.879142973793104), c));
    const float low = -12.47393;
    const float high = 4.026069;
    const float3 x = (clamp(log2(max(v, 1e-10)), low, high) - low) / (high - low);
    const float3 x2 = x * x;
    const float3 x4 = x2 * x2;
    const float3 s = 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x +
                     0.4298 * x2 + 0.1191 * x - 0.00232;
    const float3 shown = float3(
        dot(float3(1.19687900512017, -0.0980208811401368, -0.0990297440797205), s),
        dot(float3(-0.0528968517574562, 1.15190312990417, -0.0989611768448433), s),
        dot(float3(-0.0529716355144438, -0.0980434501171241, 1.15107367264116), s));
    return pow(saturate(shown), 2.2);
}

/// `curve`: a render::ToneCurve.
public float3 tone_map(float3 light, uint curve) {
    switch (curve) {
    case 1: return neutral(light);
    case 2: return aces(light);
    case 3: return agx(light);
    default: return saturate(light);
    }
}
