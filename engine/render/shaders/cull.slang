// Chooses what is drawn (ADR 0042): asks of every meshlet of every instance whether it can be
// seen, and writes the draws of those that can.
//
// Every meshlet has a slot, in the order in which they are to be drawn, and 64 slots are a
// workgroup's work. It takes three steps:
//
//   cs_cull    which slots are seen: a bit for each
//   cs_sum     how many are before each group of 64
//   cs_write   the draws of those that are seen, one after the other
//
// So nothing is left between the draws of what is not seen, and their order is always that of
// the slots: which of two surfaces in the same place wins does not depend on how the threads
// ran.
//
// A meshlet is left out if
//   - it is outside the view: its sphere is behind one of the view's planes;
//   - it faces away: the eye is inside the cone from which none of its triangles is seen;
//   - it is hidden: everything that was drawn where it would be is nearer (the depth pyramid,
//     depth_pyramid.slang).
//
// Hidden by what, if nothing has been drawn yet? The first pass (first) takes the depths of
// the last frame, seen from where that was seen from. That is only a guess, so what it calls
// hidden is not given up but put aside. When what it did let through is drawn, the second
// pass (again) asks again for those, with this frame's own depths.
import geometry;

/// Must match render::GpuCullView (192 bytes).
struct CullView {
    float4 planes[6]; // a point p is inside where dot(xyz, p) + w >= 0; unit normals
    float4 eye_x;     // the pyramid's view: rows of its axes from the world's; w: what to add
    float4 eye_y;     // to come from this frame's camera to that one, in its axes
    float4 eye_z;
    float4 lens;      // x, y: the projection's scales; z: the nearest distance drawn
    uint2 size;       // of the picture that the pyramid is of, pixels
    uint flags;
    uint reserved;
    uint4 reserved2;
};
static const uint ask_hidden = 1;
static const uint ask_facing = 2;

/// An instance's meshlets (or some of them), in slots that follow each other. Must match
/// render::GpuMeshletRun
/// (16 bytes).
struct Run {
    uint instance;
    uint first_slot;
    uint count; // top bit: seen from behind too, so facing is not asked
    uint first_meshlet;
};
static const uint both_sides = 0x80000000;

/// 64 slots. Must match render::GpuCullGroup (8 bytes).
struct Group {
    uint first_run; // that of its first slot
    uint batch;
};

/// Slots that one command draws; whole groups. Must match render::GpuCullBatch (8 bytes).
struct Batch {
    uint first_group;
    uint groups;
};

/// VkDrawIndexedIndirectCommand.
struct Draw {
    uint index_count;
    uint instance_count;
    uint first_index;
    int vertex_offset;
    uint first_instance;
};

/// Must match render::GpuCullCounts (32 bytes).
struct Counts {
    uint outside;
    uint facing_away;
    uint hidden;
    uint drawn;
    uint triangles;
    uint3 reserved;
};

/// Must match render::CullConstants (112 bytes).
struct CullConstants {
    CullView* view;
    GpuInstance* instances;
    MeshRecord* meshes;
    Run* runs;
    Group* groups;
    Batch* batches;
    uint2* seen;   // for each group, a bit for each slot
    uint2* aside;  // the same: what first calls hidden, and again asks about
    uint* before;  // for each group, and one past the last: how many are seen before it
    Draw* draws;   // each batch's from its first slot on
    uint* drawn;   // for each batch: how many
    Counts* counts;
    uint group_count;
    uint run_count;
    uint row; // groups in a row of the dispatch
    uint step;
};
static const uint step_only = 0;  // the only time it is asked
static const uint step_first = 1;
static const uint step_again = 2;
[[vk::push_constant]] CullConstants constants;

/// The farthest depth (reverse-Z: the least) of each 2x2 pixels, then of ever larger squares.
[[vk::binding(0, 0)]] Sampler2D pyramid;

bool outside(CullView* view, float3 centre, float radius) {
    [unroll]
    for (uint p = 0; p < 6; ++p) {
        if (dot(view->planes[p].xyz, centre) + view->planes[p].w < -radius) {
            return true;
        }
    }
    return false;
}

/// The tangents of the directions between which a circle is seen: `x` across, one unit ahead.
/// (Mara and McGuire, 2D Polyhedral Bounds of a Clipped, Perspective-Projected 3D Sphere.)
float2 tangents(float x, float radius) {
    const float ahead = 1.0 - radius * radius;
    const float v = sqrt(x * x + ahead);
    return float2((v * x - radius) / (v + x * radius), (v * x + radius) / (v - x * radius));
}

bool hidden(CullView* view, float3 centre, float radius) {
    const float3 eye = float3(dot(view->eye_x.xyz, centre) + view->eye_x.w,
                              dot(view->eye_y.xyz, centre) + view->eye_y.w,
                              dot(view->eye_z.xyz, centre) + view->eye_z.w);
    const float ahead = -eye.z;
    const float nearest = ahead - radius;
    if (!(nearest > view->lens.z)) {
        return false; // around the eye, or beside it
    }
    // One unit ahead: distances between galaxies have no squares in a float.
    const float across = radius / ahead;
    const float2 x = tangents(eye.x / ahead, across) * view->lens.x;
    const float2 y = tangents(eye.y / ahead, across) * view->lens.y;
    const float2 size = float2(view->size);
    const float2 low = float2(min(x.x, x.y), min(y.x, y.y)) * 0.5 + 0.5;
    const float2 high = float2(max(x.x, x.y), max(y.x, y.y)) * 0.5 + 0.5;
    if (any(high < 0.0) || any(low > 1.0)) {
        return false; // out of that view: nothing is known
    }
    const uint2 first = uint2(clamp(low * size, 0.0, size - 1.0));
    const uint2 last = uint2(clamp(high * size, 0.0, size - 1.0));
    // The finest mip where it is no more than 2x2 texels. Its texels are 2^(mip + 1) pixels.
    const uint2 span = last - first;
    const uint widest = max(span.x, span.y);
    const uint shift = widest == 0 ? 1 : max(firstbithigh(widest) + 1, 1);
    const int mip = int(shift) - 1;
    const int2 a = int2(first >> shift);
    const int2 b = int2(last >> shift);
    const float farthest = min(min(pyramid.Load(int3(a.x, a.y, mip)).x,
                                   pyramid.Load(int3(b.x, a.y, mip)).x),
                               min(pyramid.Load(int3(a.x, b.y, mip)).x,
                                   pyramid.Load(int3(b.x, b.y, mip)).x));
    return view->lens.z / nearest * 1.00001 < farthest;
}

/// The run that `slot` of `group` is in: the last that begins at it or before.
Run run_at(uint group, uint slot) {
    uint low = constants.groups[group].first_run;
    uint high = group + 1 < constants.group_count ? constants.groups[group + 1].first_run
                                                  : constants.run_count - 1;
    while (low < high) {
        const uint middle = (low + high + 1) / 2;
        if (constants.runs[middle].first_slot <= slot) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    return constants.runs[low];
}

/// Whether a meshlet is seen, or why not: seen, outside, facing away or hidden is 1.
struct Verdict {
    uint seen;
    uint outside;
    uint facing_away;
    uint hidden;
};

Verdict judge(GpuInstance instance, Meshlet meshlet, bool facing_asked) {
    Verdict verdict = { 0, 0, 0, 0 };
    const float3 x = instance.world_x.xyz;
    const float3 y = instance.world_y.xyz;
    const float3 z = instance.world_z.xyz;
    const float3 middle = meshlet.sphere.xyz;
    const float3 centre = float3(dot(x, middle) + instance.world_x.w,
                                 dot(y, middle) + instance.world_y.w,
                                 dot(z, middle) + instance.world_z.w);
    // The columns' lengths are the scales. A little more, for the rounding.
    const float scale = sqrt(max(x.x * x.x + y.x * y.x + z.x * z.x,
                                 max(x.y * x.y + y.y * y.y + z.y * z.y,
                                     x.z * x.z + y.z * y.z + z.z * z.z)));
    const float3 place =
        float3(instance.world_x.w, instance.world_y.w, instance.world_z.w);
    const float3 large = abs(place) + abs(centre); // what was added up to get there
    const float radius = meshlet.sphere.w * scale * 1.0005 +
                         max(large.x, max(large.y, large.z)) * 1e-6;

    CullView* view = constants.view;
    if (constants.step != step_again) { // it was asked the first time
        if (outside(view, centre, radius)) {
            verdict.outside = 1;
            return verdict;
        }
        if (facing_asked && (view->flags & ask_facing) != 0) {
            // Where the eye is among the mesh: which side of a triangle it is on is the same
            // there, however the instance is stretched.
            const float3 to_middle = middle + float3(dot(instance.normal_x.xyz, place),
                                                     dot(instance.normal_y.xyz, place),
                                                     dot(instance.normal_z.xyz, place));
            const float3 size = abs(middle);
            if (dot(to_middle, meshlet.cone.xyz) >=
                meshlet.cone.w * length(to_middle) * 1.0001 + meshlet.sphere.w * 1.0005 +
                    max(size.x, max(size.y, size.z)) * 1e-6) {
                verdict.facing_away = 1;
                return verdict;
            }
        }
    }
    if ((view->flags & ask_hidden) != 0 && hidden(view, centre, radius)) {
        verdict.hidden = 1;
        return verdict;
    }
    verdict.seen = 1;
    return verdict;
}

uint2 bit_of(uint thread) {
    return thread < 32 ? uint2(1u << thread, 0) : uint2(0, 1u << (thread - 32));
}

groupshared uint seen_low, seen_high, hidden_low, hidden_high;
groupshared uint outside_count, facing_count, triangle_count;

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_cull(uint3 id : SV_GroupID, uint thread : SV_GroupIndex) {
    if (thread == 0) {
        seen_low = seen_high = hidden_low = hidden_high = 0;
        outside_count = facing_count = triangle_count = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    const uint group = id.y * constants.row + id.x;
    const uint2 bit = bit_of(thread);
    if (group < constants.group_count &&
        (constants.step != step_again || any((constants.aside[group] & bit) != 0))) {
        const uint slot = group * 64 + thread;
        const Run run = run_at(group, slot);
        const uint number = slot - run.first_slot;
        if (number < (run.count & ~both_sides)) {
            const GpuInstance instance = constants.instances[run.instance];
            const Meshlet meshlet = constants.meshes[instance.mesh].meshlets[run.first_meshlet + number];
            const Verdict verdict = judge(instance, meshlet, (run.count & both_sides) == 0);
            if (verdict.seen != 0) {
                InterlockedOr(seen_low, bit.x);
                InterlockedOr(seen_high, bit.y);
                InterlockedAdd(triangle_count, meshlet.index_count / 3);
            } else if (verdict.hidden != 0) {
                InterlockedOr(hidden_low, bit.x);
                InterlockedOr(hidden_high, bit.y);
            }
            InterlockedAdd(outside_count, verdict.outside);
            InterlockedAdd(facing_count, verdict.facing_away);
        }
    }

    GroupMemoryBarrierWithGroupSync();
    if (thread == 0 && group < constants.group_count) {
        const uint2 seen = uint2(seen_low, seen_high);
        const uint2 hides = uint2(hidden_low, hidden_high);
        constants.seen[group] = seen;
        Counts* counts = constants.counts;
        if (constants.step == step_first) {
            constants.aside[group] = hides; // not decided yet
        } else if (any(hides != 0)) {
            InterlockedAdd(counts->hidden, countbits(hides.x) + countbits(hides.y));
        }
        if (any(seen != 0)) {
            InterlockedAdd(counts->drawn, countbits(seen.x) + countbits(seen.y));
            InterlockedAdd(counts->triangles, triangle_count);
        }
        if (outside_count != 0) {
            InterlockedAdd(counts->outside, outside_count);
        }
        if (facing_count != 0) {
            InterlockedAdd(counts->facing_away, facing_count);
        }
    }
}

static const uint summers = 128;
groupshared uint sums[summers];

/// One workgroup for all: each thread adds up its share of the groups, then the shares before
/// its own are added to those.
[shader("compute")]
[numthreads(summers, 1, 1)]
void cs_sum(uint thread : SV_GroupIndex) {
    const uint share = (constants.group_count + summers - 1) / summers;
    const uint first = min(thread * share, constants.group_count);
    const uint end = min(first + share, constants.group_count);
    uint sum = 0;
    for (uint g = first; g < end; ++g) {
        const uint2 seen = constants.seen[g];
        sum += countbits(seen.x) + countbits(seen.y);
    }
    sums[thread] = sum;
    GroupMemoryBarrierWithGroupSync();
    if (thread == 0) {
        uint total = 0;
        for (uint t = 0; t < summers; ++t) {
            const uint own = sums[t];
            sums[t] = total;
            total += own;
        }
        constants.before[constants.group_count] = total;
    }
    GroupMemoryBarrierWithGroupSync();
    uint before = sums[thread];
    for (uint g = first; g < end; ++g) {
        const uint2 seen = constants.seen[g];
        constants.before[g] = before;
        before += countbits(seen.x) + countbits(seen.y);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_write(uint3 id : SV_GroupID, uint thread : SV_GroupIndex) {
    const uint group = id.y * constants.row + id.x;
    if (group >= constants.group_count) {
        return;
    }
    const uint index = constants.groups[group].batch;
    const Batch batch = constants.batches[index];
    const uint before_batch = constants.before[batch.first_group];
    if (thread == 0 && group == batch.first_group) {
        constants.drawn[index] =
            constants.before[batch.first_group + batch.groups] - before_batch;
    }
    const uint2 seen = constants.seen[group];
    const uint2 bit = bit_of(thread);
    if (all((seen & bit) == 0)) {
        return;
    }
    // Those of the group before this one: the bits below its own.
    const uint2 below = thread < 32 ? uint2(bit.x - 1, 0) : uint2(~0u, bit.y - 1);
    const uint rank = countbits(seen.x & below.x) + countbits(seen.y & below.y);

    const uint slot = group * 64 + thread;
    const Run run = run_at(group, slot);
    const uint mesh = constants.instances[run.instance].mesh;
    Meshlet* meshlet = constants.meshes[mesh].meshlets + run.first_meshlet + (slot - run.first_slot);
    Draw draw;
    draw.index_count = meshlet->index_count;
    draw.instance_count = 1;
    draw.first_index = meshlet->first_index;
    draw.vertex_offset = 0;
    draw.first_instance = run.instance;
    constants.draws[batch.first_group * 64 + constants.before[group] - before_batch + rank] = draw;
}
