// What surfaces are made of: the table of all textures (ADR 0044), and light as each of the
// shading models gives it back.
module materials;

import geometry;
import lighting;

/// Every texture there is (rhi::TextureTable). A material has the numbers of its own.
[[vk::binding(0, 1)]] public Texture2D<float4> textures[];
[[vk::binding(1, 1)]] public SamplerState texture_sampler;

public float4 sample_texture(uint number, float2 uv) {
    return textures[NonUniformResourceIndex(number)].Sample(texture_sampler, uv);
}

/// Where there is no next pixel to tell how much of the texture one takes in: `across` is that,
/// of the whole texture.
public float4 sample_texture_over(uint number, float2 uv, float across) {
    uint width;
    uint height;
    textures[NonUniformResourceIndex(number)].GetDimensions(width, height);
    const float texels = across * float(max(width, height));
    return textures[NonUniformResourceIndex(number)].SampleLevel(texture_sampler, uv,
                                                                 log2(max(texels, 1.0)));
}

/// render::ShadingModel.
public static const uint unlit = 0;
public static const uint lambert = 1;
public static const uint blinn_phong = 2;
public static const uint pbr = 3;

public uint shading_of(GpuMaterial material) {
    return uint(material.mapping.w);
}

/// By whichever model the material has. `reflected`: what a mirror of this roughness would show.
/// Without what the material gives off itself.
public float3 shade_as(GpuMaterial material, Surface surface, Lights lights, float3 reflected,
                       float roughness, float metallic) {
    switch (shading_of(material)) {
    case unlit: return surface.albedo;
    case lambert: return shade_lambert(surface, lights);
    case blinn_phong:
        return shade_blinn_phong(surface, lights, material.params.z, material.params.w);
    default:
        return shade_pbr(surface, lights, reflected, roughness, metallic, material.params.z);
    }
}
