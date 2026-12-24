// Voxels in octrees (ADR 0045), drawn as they are, without triangles: for each octree the inside
// of its box, and from each pixel of that a ray through the tree (lib/octree.slang), to the first
// voxel, or node that is no larger than a pixel. That one's depth is written, so meshes and
// voxels hide each other. vs_shadow and fs_shadow do the same from the sun, into a cascade.
import frame;
import geometry;
import lighting;
import materials;
import octree;
#ifdef PLATO_RAYS
import rays;
#endif

/// Must match render::GpuOctreeInstance (160 bytes).
struct OctreeInstance {
    OctreeNode* nodes;
    uint levels;
    float voxels_per_metre; // along the axis where they are the largest
    float4 eye;             // xyz: the camera, in voxels from the octree's corner
    GpuInstance instance;   // as if a voxel were one metre
};

/// Must match render::OctreeConstants (40 bytes, checked through reflection).
struct OctreeConstants {
    GpuFrame* frame;
    OctreeInstance* octrees;
    GpuMaterial* materials;
    uint cascade; // vs_shadow: the cascade drawn into
    float pixel;  // the angle that nodes need not be smaller than
    float reach;  // vs_shadow: from inside of any of the boxes, this far to the sun is outside
    uint reserved;
};
[[vk::push_constant]] OctreeConstants constants;

/// Must match LitSet.
[[vk::binding(0, 0)]] Sampler2DArrayShadow shadow_map;
[[vk::binding(1, 0)]] SamplerCube sky_light;

struct VertexOutput {
    float4 position : SV_Position;
    float3 world_position : POSITION; // camera-relative, on the box
    nointerpolation uint octree : OCTREE;
};

/// A corner of the box: all 12 of its triangles are one strip of 14 corners, a bit for each.
float3 corner_of(OctreeInstance* octree, uint vertex_id) {
    const uint bit = 1u << vertex_id;
    float3 at = float3((0x287a & bit) != 0 ? 1.0 : 0.0, (0x02af & bit) != 0 ? 1.0 : 0.0,
                       (0x31e3 & bit) != 0 ? 1.0 : 0.0);
    const GpuInstance instance = octree->instance;
    // In a mirror the triangles would wind the other way.
    if (dot(cross(instance.world_x.xyz, instance.world_y.xyz), instance.world_z.xyz) < 0.0) {
        at.x = 1.0 - at.x;
    }
    at *= float(1u << octree->levels);
    return float3(dot(instance.world_x, float4(at, 1.0)), dot(instance.world_y, float4(at, 1.0)),
                  dot(instance.world_z, float4(at, 1.0)));
}

[shader("vertex")]
VertexOutput vs_main(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
    VertexOutput output;
    output.world_position = corner_of(constants.octrees + instance_id, vertex_id);
    output.position = mul(constants.frame->clip_from_world, float4(output.world_position, 1.0));
    output.octree = instance_id;
    return output;
}

[shader("vertex")]
VertexOutput vs_shadow(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
    VertexOutput output;
    output.world_position = corner_of(constants.octrees + instance_id, vertex_id);
    output.position =
        mul(constants.frame->cascades[constants.cascade], float4(output.world_position, 1.0));
    // The far side of the box may be past the cascade's when voxels in it are not.
    output.position.z = 0.5;
    output.octree = instance_id;
    return output;
}

/// A direction in the world, as in an octree.
float3 inside(GpuInstance* instance, float3 v) {
    return float3(dot(instance->normal_x.xyz, v), dot(instance->normal_y.xyz, v),
                  dot(instance->normal_z.xyz, v));
}

struct FragmentOutput {
    float4 color : SV_Target;
    float depth : SV_Depth;
};

[shader("fragment")]
FragmentOutput fs_main(VertexOutput input) {
    OctreeInstance* octree = constants.octrees + input.octree;
    GpuInstance* instance = &octree->instance;
    // From the camera to the far side of the box: that is 1 along the ray.
    const float3 ray = input.world_position;
    const float spread = constants.pixel * length(ray);
    OctreeHit hit;
    if (!march(octree->nodes, octree->levels, octree->eye.xyz, inside(instance, ray), 0.0, 1.0001,
               0.0, spread * octree->voxels_per_metre, hit)) {
        discard;
    }
    const float3 position = ray * hit.distance;
    const GpuMaterial material = constants.materials[instance->material];
    Surface surface;
    surface.normal = normalize(instance->normal_x.xyz * hit.normal.x +
                               instance->normal_y.xyz * hit.normal.y +
                               instance->normal_z.xyz * hit.normal.z);
    surface.view = normalize(-position);
    surface.albedo = material.base_color.rgb * instance->tint.rgb * octree_color(hit.color);

    float3 tint = 1.0;
    Lights lights = frame_lights(constants.frame, sky_light, position, surface.normal);
    float3 reflected = 0.0;
    const bool mirrors = shading_of(material) == pbr;
#ifdef PLATO_RAYS
    GpuRays* rays = constants.frame->rays;
    if ((rays->flags & rays_shadows) != 0) {
        lights.sun_color *= sun_traced(rays, position, surface.normal, surface.normal, 0.0,
                                       lights.sun_direction, input.position.xy);
    } else
#endif
    {
        lights.sun_color *=
            sun_visibility(constants.frame, shadow_map, position, surface.normal, tint);
    }
    if (mirrors) {
#ifdef PLATO_RAYS
        if ((rays->flags & rays_reflections) != 0) {
            reflected = scene_reflected(constants.frame, sky_light, position, surface.normal,
                                        surface.normal, surface.view, material.params.x,
                                        input.position.xy, false);
        } else
#endif
        {
            reflected = sky_reflected(constants.frame, sky_light, position, surface.normal,
                                      surface.view, material.params.x);
        }
    }
    const float3 color = shade_as(material, surface, lights, reflected, material.params.x,
                                  material.params.y);
    const float4 clip = mul(constants.frame->clip_from_world, float4(position, 1.0));
    FragmentOutput output;
    output.color = float4(color * tint + material.emissive.rgb, 1.0);
    output.depth = saturate(clip.z / clip.w);
    return output;
}

/// Depth only.
[shader("fragment")]
float fs_shadow(VertexOutput input) : SV_Depth {
    OctreeInstance* octree = constants.octrees + input.octree;
    GpuInstance* instance = &octree->instance;
    const uint c = constants.cascade;
    // Away from the sun, from outside of the box to its far side.
    const float3 ray = -constants.frame->sun_direction.xyz * constants.reach;
    const float3 from = input.world_position - ray;
    const float size = constants.frame->cascade_texels[c] * octree->voxels_per_metre;
    // What is further to the sun than the cascade reaches (depth 1) does not count.
    const float4x4 cascade = constants.frame->cascades[c];
    const float first = mul(cascade, float4(from, 1.0)).z;
    const float last = mul(cascade, float4(input.world_position, 1.0)).z;
    if (last >= 1.0) {
        discard;
    }
    const float begin = saturate((first - 1.0) / (first - last));
    OctreeHit hit;
    if (!march(octree->nodes, octree->levels, octree->eye.xyz + inside(instance, from),
               inside(instance, ray), begin, 1.0001, size, 0.0, hit)) {
        discard;
    }
    const float3 position = from + ray * hit.distance;
    return saturate(mul(cascade, float4(position, 1.0)).z);
}
