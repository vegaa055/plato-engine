// Planet terrain (ADR 0035): patches of one grid, all in one instanced draw.
//
// A vertex's place is a whole number of the planet's grid units, so taking the camera's
// (whole) place from it is exact, and two patches that share a vertex work out the very
// same floats for it. The three things that could still open a crack are closed here:
//   - where the patch across an edge is coarser, the vertices it does not have move onto
//     ones it has, and the edge is drawn as it draws it;
//   - where it is finer, this patch's edge does not blend (below), as that one expects;
//   - where it is the same level, both blend by the vertex's own distance: the same.
//
// Blending ("geomorphing"): with distance, the vertices the parent patch lacks slide to
// where its triangles are, so changing level changes nothing on the screen.
//
// Compiled with -fp-mode precise: the same sums must give the same bits in every patch.
import frame;
import lighting;
#ifdef PLATO_RAYS
import rays;
#endif

static const uint cells = 32; // geometry::patch_cells
static const uint row = cells + 1;

/// Must match geometry::TerrainVertex (24 bytes).
struct TerrainVertex {
    int x, y, z;
    uint normal;
    uint coarse_normal;
    uint color;
};

/// Must match render::GpuTerrainPatch in terrain_pass.hpp (32 bytes).
struct TerrainPatch {
    TerrainVertex* vertices;
    float morph_start; // metres from the camera
    float morph_scale; // 1 / (end - start); 0: never
    uint coarser;      // edges with a coarser patch across them: 1 -x, 2 +x, 4 -y, 8 +y
    uint finer;
    uint level;
    uint reserved;
};

/// Must match render::GpuTerrain in terrain_pass.hpp (224 bytes).
struct Terrain {
    float4x4 clip_from_world; // projection * view rotation (camera-relative world)
    float4 axis_x;            // the planet's axes in the world
    float4 axis_y;
    float4 axis_z;
    float4 centre;            // xyz: the planet's centre, camera-relative; w: metres per unit
    float4 camera_low;        // xyz: what the camera's place has beyond camera, metres
    int4 camera;              // the camera's place in the planet's grid
    float4 steep_color;       // rgb; w: show the levels (1)
    float4 steep;             // x, y: slopes between which steep_color takes over; z: the
                              // planet's shadow is in the frame's lights (1)
    TerrainPatch* patches;
    GpuFrame* frame;
    uint4 reserved;
};

/// Must match render::TerrainConstants.
struct TerrainConstants {
    Terrain* terrain;
};
[[vk::push_constant]] TerrainConstants constants;

/// The sun's cascades and the sky's light. Must match LitSet.
[[vk::binding(0, 0)]] Sampler2DArrayShadow shadow_map;
[[vk::binding(1, 0)]] SamplerCube sky_light;

struct VertexOutput {
    float4 position : SV_Position;
    float3 world_position : POSITION; // camera-relative
    float3 normal : NORMAL;
    float4 color : COLOR; // a: water
    nointerpolation uint level : LEVEL;
};

/// From the camera, in the planet's axes.
float3 place_of(Terrain* terrain, TerrainVertex v) {
    return float3(int3(v.x, v.y, v.z) - terrain->camera.xyz) * terrain->centre.w -
           terrain->camera_low.xyz;
}

float3 decode_normal(uint packed) {
    const float2 p = float2(float(packed & 0xffff), float(packed >> 16)) / 65535.0 * 2.0 - 1.0;
    float3 n = float3(p, 1.0 - abs(p.x) - abs(p.y));
    const float fold = max(-n.z, 0.0);
    n.x += n.x >= 0.0 ? -fold : fold;
    n.y += n.y >= 0.0 ? -fold : fold;
    return normalize(n);
}

float4 decode_color(uint packed) {
    const float4 c = float4(float(packed & 0xff), float((packed >> 8) & 0xff),
                            float((packed >> 16) & 0xff), float(packed >> 24)) / 255.0;
    return float4(c.rgb * c.rgb, c.a);
}

[shader("vertex")]
VertexOutput vs_main(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
    Terrain* terrain = constants.terrain;
    const TerrainPatch patch = terrain->patches[instance_id];
    uint2 at = uint2(vertex_id % row, vertex_id / row);

    // Which edges it is on, as the patch's masks have them.
    const uint on = (at.x == 0 ? 1 : 0) | (at.x == cells ? 2 : 0) | (at.y == 0 ? 4 : 0) |
                    (at.y == cells ? 8 : 0);
    if ((on & patch.coarser & 3) != 0) {
        at.y &= ~1u;
    }
    if ((on & patch.coarser & 12) != 0) {
        at.x &= ~1u;
    }

    const TerrainVertex v = patch.vertices[at.y * row + at.x];
    float3 place = place_of(terrain, v);
    float morph = saturate((length(place) - patch.morph_start) * patch.morph_scale);
    if ((on & patch.coarser) != 0) {
        morph = 1.0;
    } else if ((on & patch.finer) != 0) {
        morph = 0.0;
    }

    // The parent's vertices either side of this one: itself, if the parent has it. Along
    // the diagonal, for one inside a square of the parent's: that is how squares are cut.
    const uint2 odd = at & 1;
    float3 normal = decode_normal(v.normal);
    float4 color = decode_color(v.color);
    if (morph > 0.0) {
        const TerrainVertex a = patch.vertices[(at.y - odd.y) * row + at.x - odd.x];
        const TerrainVertex b = patch.vertices[(at.y + odd.y) * row + at.x + odd.x];
        const float3 coarse_normal = decode_normal(a.coarse_normal) + decode_normal(b.coarse_normal);
        normal = lerp(normal, normalize(coarse_normal), morph);
        if ((odd.x | odd.y) != 0) {
            place = lerp(place, (place_of(terrain, a) + place_of(terrain, b)) * 0.5, morph);
            color = lerp(color, (decode_color(a.color) + decode_color(b.color)) * 0.5, morph);
        }
    }

    VertexOutput output;
    output.world_position = terrain->axis_x.xyz * place.x + terrain->axis_y.xyz * place.y +
                            terrain->axis_z.xyz * place.z;
    output.position = mul(terrain->clip_from_world, float4(output.world_position, 1.0));
    output.normal = terrain->axis_x.xyz * normal.x + terrain->axis_y.xyz * normal.y +
                    terrain->axis_z.xyz * normal.z;
    output.color = color;
    output.level = patch.level;
    return output;
}

/// Six hues in turn, for show_levels.
float3 level_tint(uint level) {
    const float hue = float(level % 6) / 6.0;
    return saturate(abs(frac(hue + float3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0);
}

[shader("fragment")]
float4 fs_main(VertexOutput input) : SV_Target {
    Terrain* terrain = constants.terrain;
    const float3 up = normalize(input.world_position - terrain->centre.xyz);
    Surface s;
    s.normal = normalize(input.normal);
    s.view = normalize(-input.world_position);
    s.albedo = input.color.rgb;
    const float water = input.color.a;

    // Rock shows through where it is steep: slope is the tangent of the tilt.
    const float cosine = max(dot(s.normal, up), 1e-3);
    const float slope = sqrt(max(1.0 - cosine * cosine, 0.0)) / cosine;
    const float bare = smoothstep(terrain->steep.x, terrain->steep.y, slope) * (1.0 - water);
    s.albedo = lerp(s.albedo, terrain->steep_color.rgb, bare);

    float3 tint = 1.0;
    Lights lights = frame_lights(terrain->frame, sky_light, input.world_position, s.normal);
#ifdef PLATO_RAYS
    GpuRays* rays = terrain->frame->rays;
    if ((rays->flags & rays_shadows) != 0) {
        // It is not in what rays go through: it cannot be in its own way.
        lights.sun_color *= sun_traced(rays, input.world_position, s.normal, s.normal, 0.0,
                                       lights.sun_direction, input.position.xy);
    } else
#endif
    {
        lights.sun_color *=
            sun_visibility(terrain->frame, shadow_map, input.world_position, s.normal, tint);
    }
    // The planet's own shadow: once the sun is below the horizon, no slope faces it. (The frame
    // has it already, if it knows of the planet.)
    if (terrain->steep.z == 0.0) {
        lights.sun_color *= smoothstep(-0.03, 0.03, dot(up, lights.sun_direction));
    }

    float3 color = shade_blinn_phong(s, lights, 0.02 * water, 160.0) * tint;
    if (terrain->steep_color.w > 0.5) {
        color *= 0.35 + level_tint(input.level);
    }
    return float4(color, 1.0);
}
