// Lighting: the shading models materials choose from (render::ShadingModel).
//
// Light is a distant sun, a fill from the opposite side, and ambient light from
// everywhere (render::Lighting). Sun and fill colours are what a white lambert surface
// facing them shows, so `sun_color` is the irradiance divided by pi: the BRDFs below
// come pre-multiplied by pi to match. All colours are linear RGB.
module lighting;

static const float pi = 3.14159265358979;

/// The scene's lights, in the camera-relative world frame (directions only).
public struct Lights {
    public float3 sun_direction; ///< towards the sun, unit length
    public float3 sun_color;
    public float3 fill_color;    ///< from -sun_direction
    public float3 ambient;
};

/// What a surface point reflects: in the camera-relative world frame.
public struct Surface {
    public float3 normal; ///< unit, facing the viewer's side for double-sided materials
    public float3 view;   ///< unit, towards the camera
    public float3 albedo; ///< base colour x vertex colour x tint
};

/// Lambert: matte, light scattered evenly in every direction.
public float3 shade_lambert(Surface s, Lights l) {
    const float sun = max(dot(s.normal, l.sun_direction), 0.0);
    const float fill = max(dot(s.normal, -l.sun_direction), 0.0);
    return s.albedo * (l.ambient + l.fill_color * fill + l.sun_color * sun);
}

/// Blinn-Phong: lambert plus a highlight around the half vector, normalized so a higher
/// shininess makes a smaller, brighter highlight rather than a dimmer one.
public float3 shade_blinn_phong(Surface s, Lights l, float specular, float shininess) {
    const float3 diffuse = shade_lambert(s, l);
    const float n_dot_l = dot(s.normal, l.sun_direction);
    if (n_dot_l <= 0.0) {
        return diffuse;
    }
    const float3 h = normalize(l.sun_direction + s.view);
    const float normalization = (shininess + 8.0) / 8.0;
    const float highlight = normalization * pow(max(dot(s.normal, h), 0.0), shininess);
    return diffuse + l.sun_color * (specular * highlight * n_dot_l);
}

/// Schlick's Fresnel: reflectance rising to 1 at grazing angles.
float3 fresnel_schlick(float3 f0, float cos_theta) {
    const float f = pow(1.0 - saturate(cos_theta), 5.0);
    return f0 + (1.0 - f0) * f;
}

/// GGX (Trowbridge-Reitz) normal distribution, alpha = roughness^2.
float distribution_ggx(float n_dot_h, float alpha) {
    const float a2 = alpha * alpha;
    const float d = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
    return a2 / (pi * d * d);
}

/// Smith's height-correlated visibility for GGX: G / (4 n.l n.v).
float visibility_smith_ggx(float n_dot_v, float n_dot_l, float alpha) {
    const float a2 = alpha * alpha;
    const float v = n_dot_l * sqrt(n_dot_v * n_dot_v * (1.0 - a2) + a2);
    const float l = n_dot_v * sqrt(n_dot_l * n_dot_l * (1.0 - a2) + a2);
    return 0.5 / max(v + l, 1e-5);
}

/// The split-sum environment BRDF, fitted analytically (Karis, "Physically Based Shading
/// on Mobile"): how much ambient light a rough or smooth surface reflects.
float3 environment_brdf(float3 f0, float roughness, float n_dot_v) {
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    const float4 r = roughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28 * n_dot_v)) * r.x + r.y;
    const float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

/// Metallic-roughness: Cook-Torrance (GGX, Smith, Schlick) for the sun, lambert for
/// diffuse; ambient light through the environment BRDF. `specular` sets a dielectric's
/// reflectance: 0.5 is 4% at normal incidence. Metals reflect their base colour and
/// have no diffuse.
public float3 shade_pbr(Surface s, Lights l, float roughness, float metallic, float specular) {
    const float perceptual = clamp(roughness, 0.045, 1.0); // a mirror's highlight is a point
    const float alpha = perceptual * perceptual;
    const float3 f0 = lerp(float3(0.16 * specular * specular), s.albedo, metallic);
    const float3 diffuse_color = s.albedo * (1.0 - metallic);
    const float n_dot_v = max(dot(s.normal, s.view), 1e-4);

    // Ambient and fill: diffuse plus what the environment BRDF says is reflected.
    const float3 environment = environment_brdf(f0, perceptual, n_dot_v);
    const float fill = max(dot(s.normal, -l.sun_direction), 0.0);
    float3 color = (diffuse_color + environment) * (l.ambient + l.fill_color * fill);

    const float n_dot_l = dot(s.normal, l.sun_direction);
    if (n_dot_l > 0.0) {
        const float3 h = normalize(l.sun_direction + s.view);
        const float n_dot_h = saturate(dot(s.normal, h));
        const float3 f = fresnel_schlick(f0, saturate(dot(s.view, h)));
        const float3 specular_brdf = distribution_ggx(n_dot_h, alpha) *
                                     visibility_smith_ggx(n_dot_v, n_dot_l, alpha) * f;
        // Light the highlight reflects is light the diffuse does not.
        const float3 diffuse = diffuse_color * (1.0 - f);
        color += (diffuse + specular_brdf * pi) * l.sun_color * n_dot_l;
    }
    return color;
}
