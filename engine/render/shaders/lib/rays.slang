// Rays through the scene (ADR 0045), for fragment shaders on GPUs that trace them: how much of
// the sun a point sees, and what a surface mirrors. render::RayScene builds what they go
// through: meshes as triangles, and voxels in octrees as boxes, in which march() looks further.
//
// Only shaders that are used if there are rays may import this (mesh_rays.slang and so on): a GPU
// without them does not take the instructions.
//
// A few rays for each pixel, spread over what they are to cover (the sun's disc, the lobe that a
// rough surface mirrors), turned from pixel to pixel. Of reflections, the four pixels that are
// shaded together each find a part, and share it. The same pixel has the same rays each frame:
// nothing flickers, and what grain there is stays put.
module rays;

import frame;
import geometry;
import lighting;
import materials;
import octree;
import space;

static const float pi = 3.14159265358979;

/// Which rays see an instance. Must match RayScene.
static const uint casts_shadows = 1;
static const uint is_seen = 2;

static const float no_end = 1e30;

/// Smoother than this, a surface is a mirror.
static const float sharp = 0.03;

/// How wide a ray is taken to be, metres: `size` where it begins, `spread` more for each metre.
/// Voxels that are smaller than that are not told apart.
struct Width {
    float size;
    float spread;
};

/// Where a ray in the space of an octree's box (0 to 1) meets its voxels.
bool march_box(RayInstance* instance, float3 origin, float3 direction, float from, float to,
               Width width, out OctreeHit hit) {
    const float side = float(1u << instance->levels);
    return march(instance->nodes, instance->levels, origin * side, direction * side, from, to,
                 width.size * instance->voxels_per_metre,
                 width.spread * instance->voxels_per_metre, hit);
}

RayDesc ray_of(float3 origin, float3 direction, float length) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = length;
    return ray;
}

/// Whether anything that casts shadows is in the way.
bool blocked(GpuRays* rays, float3 origin, float3 direction, float length, Width width) {
    const RaytracingAccelerationStructure scene = RaytracingAccelerationStructure(
        (uint64_t(rays->scene.y) << 32) | uint64_t(rays->scene.x));
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, casts_shadows, ray_of(origin, direction, length));
    while (query.Proceed()) {
        if (query.CandidateType() == CANDIDATE_PROCEDURAL_PRIMITIVE) {
            OctreeHit hit;
            if (march_box(rays->instances + query.CandidateInstanceID(),
                          query.CandidateObjectRayOrigin(), query.CandidateObjectRayDirection(),
                          0.0, length, width, hit)) {
                query.CommitProceduralPrimitiveHit(hit.distance);
            }
        }
    }
    return query.CommittedStatus() != COMMITTED_NOTHING;
}

/// Something between 0 and 1 that differs from pixel to pixel, evenly over few of them (J.
/// Jimenez, "Next Generation Post Processing in Call of Duty: Advanced Warfare").
float turn_of(float2 pixel) {
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

/// Two axes across `n`, which is unit (T. Duff et al., "Building an Orthonormal Basis,
/// Revisited").
void axes_of(float3 n, out float3 x, out float3 y) {
    const float s = n.z >= 0.0 ? 1.0 : -1.0;
    const float a = -1.0 / (s + n.z);
    const float b = n.x * n.y * a;
    x = float3(1.0 + s * n.x * n.x * a, s * b, -s * n.x);
    y = float3(b, s + n.y * n.y * a, -n.y);
}

/// Off the surface by two pixels: about as much as what is drawn there may be off what rays
/// meet, which is always the mesh in full.
float clearance(GpuRays* rays, float3 position) {
    return 1e-4 + 2.0 * rays->shadow.w * length(position);
}

/// How much of the sun a point on a surface sees, 0-1. `facing`: the surface's normal; `flat`:
/// that of the triangle there; `bulge`: GpuInstance's.
public float sun_traced(GpuRays* rays, float3 position, float3 facing, float3 flat, float bulge,
                        float3 to_sun, float2 pixel) {
    if (dot(facing, to_sun) <= 0.0) {
        return 1.0; // it is behind the surface anyway
    }
    // Triangles stand for a smooth surface that is a little outside of them. Where the sun is
    // low, that one is lit while its triangle faces away: go from where it would be.
    const float low = saturate(1.0 - dot(flat, to_sun) * 20.0);
    const float smooth = saturate(length(facing - flat) * 20.0);
    const float3 origin =
        position + facing * (clearance(rays, position) + bulge * low * smooth);

    const uint count = max(uint(rays->shadow.x), 1);
    const float radius = tan(rays->shadow.z);
    const Width width = { rays->shadow.w * length(position), 0.0 };
    float3 x;
    float3 y;
    axes_of(to_sun, x, y);
    const float turn = turn_of(pixel) * 2.0 * pi;
    float seen = 0.0;
    for (uint i = 0; i < count; ++i) {
        // Evenly over the disc: a spiral by the golden angle.
        const float r = count > 1 ? radius * sqrt((float(i) + 0.5) / float(count)) : 0.0;
        const float angle = float(i) * 2.39996323 + turn;
        const float3 to = normalize(to_sun + (x * cos(angle) + y * sin(angle)) * r);
        seen += blocked(rays, origin, to, rays->shadow.y, width) ? 0.0 : 1.0;
    }
    return seen / float(count);
}

/// What a ray meets first.
struct Met {
    bool anything;
    bool voxel;
    float distance;
    uint instance;
    uint triangle;
    float2 at;           // in the triangle
    OctreeHit voxel_hit; // its normal in the octree's space
};

Met first_met(GpuRays* rays, float3 origin, float3 direction, Width width) {
    const RaytracingAccelerationStructure scene = RaytracingAccelerationStructure(
        (uint64_t(rays->scene.y) << 32) | uint64_t(rays->scene.x));
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, is_seen, ray_of(origin, direction, no_end));
    Met met;
    met.voxel_hit.distance = no_end;
    met.voxel_hit.normal = 0.0;
    met.voxel_hit.color = 0;
    while (query.Proceed()) {
        if (query.CandidateType() == CANDIDATE_PROCEDURAL_PRIMITIVE) {
            OctreeHit hit;
            const float nearest =
                query.CommittedStatus() == COMMITTED_NOTHING ? no_end : query.CommittedRayT();
            if (march_box(rays->instances + query.CandidateInstanceID(),
                          query.CandidateObjectRayOrigin(), query.CandidateObjectRayDirection(),
                          0.0, nearest, width, hit)) {
                query.CommitProceduralPrimitiveHit(hit.distance);
                met.voxel_hit = hit;
            }
        }
    }
    met.anything = query.CommittedStatus() != COMMITTED_NOTHING;
    met.voxel = query.CommittedStatus() == COMMITTED_PROCEDURAL_PRIMITIVE_HIT;
    met.distance = met.anything ? query.CommittedRayT() : no_end;
    met.instance = met.anything ? query.CommittedInstanceID() : 0;
    met.triangle = met.anything && !met.voxel ? query.CommittedPrimitiveIndex() : 0;
    met.at = met.anything && !met.voxel ? query.CommittedTriangleBarycentrics() : float2(0.0);
    return met;
}

/// `v`, about an instance's middle, as in the world.
float3 turned_by(GpuInstance* instance, float3 v) {
    return float3(dot(instance->world_x.xyz, v), dot(instance->world_y.xyz, v),
                  dot(instance->world_z.xyz, v));
}

float3 normal_by(GpuInstance* instance, float3 n) {
    return normalize(instance->normal_x.xyz * n.x + instance->normal_y.xyz * n.y +
                     instance->normal_z.xyz * n.z);
}

/// The light that comes back from what was met, `across` metres of which a pixel takes in. What
/// is mirrored in that in turn is only the sky, and no sharper than by a surface with `alpha` (a
/// roughness squared): a few rays would now and then find a small highlight, as a speck.
float3 light_from(GpuFrame* frame, SamplerCube sky_light, Met met, float3 origin,
                  float3 direction, float across, float alpha) {
    GpuRays* rays = frame->rays;
    RayInstance* what = rays->instances + met.instance;
    GpuInstance* instance = what->instance;
    const GpuMaterial material = rays->materials[instance->material];
    const float3 position = origin + direction * met.distance;
    Surface surface;
    surface.view = -direction;
    surface.albedo = material.base_color.rgb * instance->tint.rgb;
    float3 emissive = material.emissive.rgb;
    float roughness = material.params.x;
    float metallic = material.params.y;
    float occlusion = 1.0;
    if (met.voxel) {
        surface.normal = normal_by(instance, met.voxel_hit.normal);
        surface.albedo *= octree_color(met.voxel_hit.color);
    } else {
        uint* corners = what->indices + met.triangle * 3;
        const Vertex a = what->vertices[corners[0]];
        const Vertex b = what->vertices[corners[1]];
        const Vertex c = what->vertices[corners[2]];
        const float3 share = float3(1.0 - met.at.x - met.at.y, met.at);
        surface.normal =
            normal_by(instance, float3(a.nx, a.ny, a.nz) * share.x +
                                    float3(b.nx, b.ny, b.nz) * share.y +
                                    float3(c.nx, c.ny, c.nz) * share.z);
        surface.albedo *= float3(a.r, a.g, a.b) * share.x + float3(b.r, b.g, b.b) * share.y +
                          float3(c.r, c.g, c.b) * share.z;
        if (any(material.textures.xzw != no_texture)) {
            // How much of the texture that is, from the triangle's size in it and in the world.
            const float2 ua = float2(a.u, a.v) * material.mapping.xy;
            const float2 ub = float2(b.u, b.v) * material.mapping.xy;
            const float2 uc = float2(c.u, c.v) * material.mapping.xy;
            const float2 uv = ua * share.x + ub * share.y + uc * share.z;
            const float2 u1 = ub - ua;
            const float2 u2 = uc - ua;
            const float3 pa = float3(a.px, a.py, a.pz);
            const float in_texture = abs(u1.x * u2.y - u1.y * u2.x);
            const float in_world =
                length(cross(turned_by(instance, float3(b.px, b.py, b.pz) - pa),
                             turned_by(instance, float3(c.px, c.py, c.pz) - pa)));
            const float taken = across * sqrt(in_texture / max(in_world, 1e-20));
            if (material.textures.x != no_texture) {
                surface.albedo *= sample_texture_over(material.textures.x, uv, taken).rgb;
            }
            if (material.textures.z != no_texture) {
                const float3 packed = sample_texture_over(material.textures.z, uv, taken).rgb;
                occlusion = packed.r;
                roughness *= packed.g;
                metallic *= packed.b;
            }
            if (material.textures.w != no_texture) {
                emissive *= sample_texture_over(material.textures.w, uv, taken).rgb;
            }
        }
    }
    roughness = sqrt(min(roughness * roughness + alpha, 1.0));
    if (dot(surface.normal, direction) > 0.0) {
        surface.normal = -surface.normal; // a thin thing, from behind
    }
    if (shading_of(material) == unlit) {
        return surface.albedo + emissive;
    }

    Lights lights = frame_lights(frame, sky_light, position, surface.normal);
    if ((rays->flags & rays_sun_blocked) != 0 && dot(surface.normal, lights.sun_direction) > 0.0) {
        const Width width = { across, 0.0 };
        const float3 from = position + surface.normal * (clearance(rays, position) + 0.5 * across +
                                                         instance->bulge);
        lights.sun_color *=
            blocked(rays, from, lights.sun_direction, rays->shadow.y, width) ? 0.0 : 1.0;
    }
    lights.ambient *= occlusion;
    lights.fill_color *= occlusion;
    lights.sky *= occlusion;
    float3 reflected = 0.0;
    if (shading_of(material) == pbr) {
        reflected = sky_reflected(frame, sky_light, position, surface.normal, surface.view,
                                  roughness) * occlusion;
    }
    return shade_as(material, surface, lights, reflected, roughness, metallic) + emissive;
}

/// The mean of the four pixels that are shaded together, all of the same triangle. For where all
/// four come by.
float3 shared(float3 value, float2 pixel) {
    const float2 other = 0.5 - frac(floor(pixel) * 0.5) * 2.0; // -0.5 or 0.5: towards the others
    const float3 row = value + other.x * ddx_fine(value);
    return row + other.y * ddy_fine(row);
}

/// scene_reflected() for a single pixel.
float3 pixel_reflected(GpuFrame* frame, SamplerCube sky_light, float3 position,
                              float3 normal, float3 facing, float3 view, float roughness,
                              float2 pixel) {
    GpuRays* rays = frame->rays;
    const float most = rays->reflection.y;
    if (roughness >= most) {
        return sky_reflected(frame, sky_light, position, normal, view, roughness);
    }
    const float alpha = roughness * roughness;
    const uint count = roughness < sharp ? 1 : max(uint(rays->reflection.x), 1);
    const float3 origin = position + facing * clearance(rays, position);
    // Each ray stands for its part of the lobe.
    const Width width = { rays->shadow.w * length(position),
                          rays->shadow.w + alpha / sqrt(float(count)) };
    float3 x;
    float3 y;
    axes_of(normal, x, y);
    // Four pixels have one set of rays; each takes every fourth of them.
    const uint2 place = uint2(pixel) & 1;
    const uint mine = place.x + 2 * place.y;
    const float turn = turn_of(floor(pixel * 0.5));
    float3 light = 0.0;
    uint past = 0;
    for (uint i = 0; i < count; ++i) {
        // The facets that a surface this rough has (GGX), each a mirror.
        const float n = float(i * 4 + mine);
        const float u = (n + turn) / float(count * 4);
        const float angle = (n * 0.61803399 + frac(turn * 7.0)) * 2.0 * pi;
        const float c2 = roughness < sharp ? 1.0 : (1.0 - u) / (1.0 + (alpha * alpha - 1.0) * u);
        const float s = sqrt(max(1.0 - c2, 0.0));
        const float3 facet = x * (cos(angle) * s) + y * (sin(angle) * s) + normal * sqrt(c2);
        float3 to = reflect(-view, facet);
        const float under = dot(to, facing);
        if (under < 0.01) {
            to = normalize(to + facing * (0.02 - 2.0 * min(under, 0.0)));
        }
        const Met met = first_met(rays, origin, to, width);
        if (met.anything) {
            light += light_from(frame, sky_light, met, origin, to,
                                width.size + width.spread * met.distance, alpha);
        } else {
            ++past;
        }
    }
    float3 sky = 0.0;
    const float faded = smoothstep(0.75 * most, most, roughness);
    if (past > 0 || faded > 0.0) {
        sky = sky_reflected(frame, sky_light, position, normal, view, roughness);
    }
    return lerp((light + sky * float(past)) / float(count), sky, faded);
}

/// What a surface mirrors of the scene and, past that, of the sky: sky_reflected()'s, with what
/// is in the way. `facing`: its normal without a texture's. `share`: whether the pixels around
/// may be asked (shared()).
public float3 scene_reflected(GpuFrame* frame, SamplerCube sky_light, float3 position,
                              float3 normal, float3 facing, float3 view, float roughness,
                              float2 pixel, bool share) {
    const float3 light =
        pixel_reflected(frame, sky_light, position, normal, facing, view, roughness, pixel);
    if (!share) {
        return light;
    }
    const float3 mean = shared(light, pixel);
    return roughness < sharp ? light : mean;
}
