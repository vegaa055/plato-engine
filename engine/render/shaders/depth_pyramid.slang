// The depth pyramid (ADR 0042): the farthest depth in ever larger squares of a picture, which
// tells whether something behind them can be seen at all (cull.slang).
//
// A texel of mip m is exactly the square of 2^(m + 1) pixels it stands on: the first mip's
// sides are powers of two, half of the picture's rounded up. Where a square reaches past the
// picture there is nothing to see: that counts as nearest.

/// Must match render::PyramidConstants.
struct PyramidConstants {
    uint2 from; // the size of what is read: the picture, then the mip before
    uint2 to;   // of the mip written
    uint mip;
    uint reserved;
};
[[vk::push_constant]] PyramidConstants constants;

[[vk::binding(0, 0)]] Sampler2D depth;
/// Every mip; the last again where there are fewer.
[[vk::binding(0, 1)]] [format("r32f")] RWTexture2D<float> mips[16];

float read(uint2 at) {
    if (any(at >= constants.from)) {
        return 1.0;
    }
    return constants.mip == 0 ? depth.Load(int3(int2(at), 0)).x : mips[constants.mip - 1][at];
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_reduce(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= constants.to)) {
        return;
    }
    const uint2 at = id.xy * 2;
    mips[constants.mip][id.xy] = min(min(read(at), read(at + uint2(1, 0))),
                                     min(read(at + uint2(0, 1)), read(at + uint2(1, 1))));
}
