// What is in space around what a frame draws (render/space.hpp, ADR 0043): where the sun is
// from each point, and how much of its light gets there past planets and moons, through the
// air and through rings. Lengths are metres, places relative to the camera.
module space;

static const float pi = 3.14159265358979;

public static const uint max_balls = 16;
public static const uint max_atmospheres = 4;
public static const uint max_rings = 4;

/// The tables' sizes: AtmosphereTables in render/atmosphere.hpp, whose Air class works out all
/// that is here as well.
static const uint through_mus = 128;
static const uint through_heights = 48;
static const uint light_mus = 32;
static const uint light_heights = 24;
/// RingProfile in render/rings.hpp.
static const uint ring_texels = 2048;
static const uint ring_levels = 12;

// Must match the structs of the same names in src/space_data.hpp.

public struct GpuAtmosphere {
    public float4 centre;     // xyz; w: the ground's radius
    public float4 rayleigh;   // rgb: 1/m at the ground; w: 1 / the height it thins over
    public float4 mie;        // the same
    public float4 mie_swallowed; // rgb: 1/m; w: how much dust scatters onwards
    public float4 layer;      // rgb: swallowed in its middle, 1/m; w: the middle's altitude
    public float4 refracted;  // rgb; w: 1 / the layer's width
    public float top;         // radius to where the air ends
    public float half_chord;  // the longest way out from the ground
    public uint rings;        // 1 + the number of the rings around the same planet; 0: none
    public uint shaded;       // a bit for each ball that may shade part of it now
    public float4* through;
    public float4* multiple;
    public float4* gathered;
    public uint smooth;      // whether its ground is a ball just so large
    public uint reserved;
};

public struct GpuRings {
    public float4 centre; // xyz; w: the inner edge's radius
    public float4 axis;   // xyz, unit; w: the outer edge's
    public float4* profile;
    public uint2 reserved;
};

public struct GpuSpace {
    public float4 sun;       // xyz: where it is; w: its radius. 0: at infinity, in...
    public float4 direction; // xyz, unit; w: the angle its radius takes up there
    public uint balls;
    public uint atmospheres;
    public uint rings;
    public uint reserved;
    public float4 ball[max_balls]; // xyz; w: radius
    public GpuAtmosphere atmosphere[max_atmospheres];
    public GpuRings ring[max_rings];
};

/// The sun from a point: which way (unit), and the angle its radius takes up.
public struct Sun {
    public float3 direction;
    public float angle;
};

public Sun sun_from(GpuSpace* space, float3 position) {
    Sun sun;
    if (space->sun.w > 0.0) {
        const float3 to_sun = space->sun.xyz - position;
        const float distance = length(to_sun);
        sun.direction = to_sun / distance;
        sun.angle = asin(min(space->sun.w / distance, 1.0));
    } else {
        sun.direction = space->direction.xyz;
        sun.angle = space->direction.w;
    }
    return sun;
}

/// The part of a disc of radius 1 that is further than `u` from its middle's level.
float beyond(float u) {
    const float x = clamp(u, -1.0, 1.0);
    return (acos(x) - x * sqrt(1.0 - x * x)) / pi;
}

/// render::sun_uncovered's twin.
public float sun_uncovered(float apart, float sun, float ball) {
    if (apart >= sun + ball) {
        return 1.0;
    }
    const float d = apart / sun;
    const float b = ball / sun;
    if (b > 20.0) {
        return 1.0 - beyond(d - b); // its edge is as good as straight
    }
    if (d <= abs(b - 1.0)) {
        return b >= 1.0 ? 0.0 : 1.0 - b * b; // all of the sun, or a ring of it is left
    }
    // Where two discs overlap: a segment of each.
    const float x = (d * d + 1.0 - b * b) / (2.0 * d);
    return saturate(1.0 - beyond(x) - b * b * beyond((d - x) / b));
}

float past_ball(float3 position, Sun sun, float4 ball) {
    const float3 to_ball = ball.xyz - position;
    const float along = dot(to_ball, sun.direction);
    const float across = length(to_ball - sun.direction * along);
    // Nearly always it is nowhere near.
    if (across > ball.w + max(along, 0.0) * sun.angle * 1.01) {
        return 1.0;
    }
    const float distance = length(to_ball);
    return sun_uncovered(atan2(across, along), max(sun.angle, 1e-5),
                         asin(min(ball.w / distance, 1.0)));
}

/// Between the four entries around `at`, each 0-1 from the first to the last.
float3 look_up(float4* table, uint2 size, float2 at) {
    const float2 where = saturate(at) * float2(size - 1);
    const uint2 low = min(uint2(where), size - 2);
    const float2 part = where - float2(low);
    const uint first = low.y * size.x + low.x;
    return lerp(lerp(table[first].rgb, table[first + 1].rgb, part.x),
                lerp(table[first + size.x].rgb, table[first + size.x + 1].rgb, part.x), part.y);
}

/// Of the light that enters the air, what gets to `radius` from the middle, from the angle to
/// straight up with cosine `mu`; the ground is not in the way.
float3 through_air(GpuAtmosphere* air, float radius, float mu) {
    const float ground = air->centre.w;
    const float r = clamp(radius, ground, air->top);
    const float rho = sqrt(max((r - ground) * (r + ground), 0.0));
    const float along = r * mu;
    const float across2 = max(r * r - along * along, 0.0);
    const float chord = sqrt(max(air->top * air->top - across2, 0.0)) - along;
    const float least = air->top - r;
    return look_up(air->through, uint2(through_mus, through_heights),
                   float2((chord - least) / max(rho + air->half_chord - least, 1.0),
                          rho / air->half_chord));
}

/// How much of the sun is above the ground's edge.
float above_horizon(GpuAtmosphere* air, float radius, float mu, float sun_angle) {
    const float ratio = min(air->centre.w / radius, 1.0);
    const float dip = sqrt(max(1.0 - ratio * ratio, 0.0)); // the horizon is at -dip
    // The change of the cosine there, over the change of the angle, is `ratio`.
    return 1.0 - beyond((mu + dip) / max(ratio * sun_angle, 1e-5));
}

/// The sunlight that gets to `from_centre` (from the planet's middle) in and through the air.
public float3 sun_through_air(GpuAtmosphere* air, float3 from_centre, Sun sun) {
    const float along = dot(from_centre, sun.direction);
    const float radius = length(from_centre);
    if (radius <= air->top) {
        const float mu = along / radius;
        const float seen = above_horizon(air, radius, mu, sun.angle);
        return seen > 0.0 ? seen * through_air(air, radius, mu) : 0.0;
    }
    const float across = length(from_centre - sun.direction * along);
    // How far from the planet's middle the light of the sun's edges passes, more or less than
    // that of its middle.
    const float spread = -along * sun.angle;
    if (along >= 0.0 || across >= air->top + spread) {
        return 1.0; // it does not come through this air
    }
    // From beyond the planet: what the ground leaves of the sun's disc, through the air where
    // it passes, at a few heights.
    const float ground = air->centre.w;
    const float seen = sun_uncovered(atan2(across, -along), max(sun.angle, 1e-5),
                                     asin(min(ground / radius, 1.0)));
    float3 light = 0.0;
    if (seen > 0.0) {
        static const uint heights = 4;
        const float lowest = max(across - spread, ground);
        const float highest = max(across + spread, lowest);
        for (uint i = 0; i < heights; ++i) {
            const float passes = lerp(lowest, highest, (float(i) + 0.5) / float(heights));
            const float half_chord = sqrt(max((air->top - passes) * (air->top + passes), 0.0));
            light += passes >= air->top ? 1.0
                                        : through_air(air, air->top, -half_chord / air->top);
        }
        light *= seen / float(heights);
    }
    return max(light, air->refracted.rgb);
}

/// rgb: the colour of the rings `radius` from their middle; a: how much light comes straight
/// through. Seen `width` metres wide.
float4 rings_at(GpuRings* rings, float radius, float width) {
    const float inner = rings->centre.w;
    const float outer = rings->axis.w;
    if (radius <= inner || radius >= outer) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const float across = (radius - inner) / (outer - inner);
    const float level = clamp(log2(max(width * float(ring_texels) / (outer - inner), 1.0)), 0.0,
                              float(ring_levels - 1));
    const uint lower = uint(level);
    float4 found[2];
    for (uint k = 0; k < 2; ++k) {
        const uint count = ring_texels >> min(lower + k, ring_levels - 1);
        const float u = clamp(across * float(count) - 0.5, 0.0, float(count - 1));
        const uint i = uint(u);
        float4* texels = rings->profile + (2 * ring_texels - 2 * count);
        found[k] = lerp(texels[i], texels[min(i + 1, count - 1)], u - float(i));
    }
    return lerp(found[0], found[1], level - float(lower));
}

/// Through a sheet of which `straight` comes straight through, at the cosine `mu` to its axis.
float slanted(float straight, float mu) {
    return pow(max(straight, 1e-6), 1.0 / max(mu, 1e-3));
}

/// The sunlight left at `position` by the rings' shadow.
public float through_rings(GpuRings* rings, float3 position, Sun sun) {
    const float up = dot(sun.direction, rings->axis.xyz);
    const float below = dot(rings->centre.xyz - position, rings->axis.xyz);
    const float distance = below / (abs(up) > 1e-5 ? up : 1e-5);
    // On the rings themselves it is how deep in them that counts: not a shadow.
    if (distance <= 0.0) {
        return 1.0;
    }
    const float radius = length(position + sun.direction * distance - rings->centre.xyz);
    // The sun is no point: the shadow is blurred by its size.
    const float blur = 2.0 * distance * sun.angle / max(abs(up), 1e-3);
    return slanted(rings_at(rings, radius, blur).a, abs(up));
}

/// The sunlight that reaches `position` past the balls of `mask`, 0-1.
public float past_balls(GpuSpace* space, float3 position, Sun sun, uint mask) {
    float light = 1.0;
    for (uint i = 0; i < space->balls; ++i) {
        if ((mask >> i & 1) != 0) {
            light *= past_ball(position, sun, space->ball[i]);
        }
    }
    return light;
}

/// The same past planets and moons, with air or without.
public float3 past_planets(GpuSpace* space, float3 position, Sun sun) {
    float3 light = past_balls(space, position, sun, ~0u);
    for (uint i = 0; i < space->atmospheres; ++i) {
        GpuAtmosphere* air = &space->atmosphere[i];
        light *= sun_through_air(air, position - air->centre.xyz, sun);
    }
    return light;
}

/// The same past and through everything.
public float3 sunlight_at(GpuSpace* space, float3 position, Sun sun) {
    float3 light = past_planets(space, position, sun);
    for (uint i = 0; i < space->rings; ++i) {
        light *= through_rings(&space->ring[i], position, sun);
    }
    return light;
}

/// What a white surface facing `normal` at `position` shows of the light of the skies of the
/// air it is in, in units of the sun's colour.
public float3 daylight_at(GpuSpace* space, float3 position, float3 normal, Sun sun) {
    float3 light = 0.0;
    for (uint i = 0; i < space->atmospheres; ++i) {
        GpuAtmosphere* air = &space->atmosphere[i];
        const float3 from_centre = position - air->centre.xyz;
        const float radius = length(from_centre);
        if (radius >= air->top) {
            continue;
        }
        const float3 up = from_centre / radius;
        const float shade = past_balls(space, position, sun, air->shaded);
        light += air_table(air->gathered, air, radius, dot(up, sun.direction)) *
                 (shade * (0.5 + 0.5 * dot(up, normal)));
    }
    return light;
}

float3 air_table(float4* table, GpuAtmosphere* air, float radius, float mu) {
    const float height = saturate((radius - air->centre.w) / (air->top - air->centre.w));
    return look_up(table, uint2(light_mus, light_heights),
                   float2(0.5 + 0.5 * sign(mu) * sqrt(abs(mu)), sqrt(height)));
}

/// Light on its way to the camera: what is added to it, and how much of what is behind comes
/// through.
public struct Layer {
    public float3 light;
    public float3 through;
};

public Layer nothing() {
    Layer layer;
    layer.light = 0.0;
    layer.through = 1.0;
    return layer;
}

public Layer over(Layer near, Layer far) {
    Layer layer;
    layer.light = near.light + near.through * far.light;
    layer.through = near.through * far.through;
    return layer;
}

/// The air between the camera and `distance` along the unit direction `view`, in units of the
/// sun's colour. `enters`: how far off it begins.
public Layer air_along(GpuSpace* space, uint number, float3 view, float distance,
                       out float enters) {
    // Off by 0.0002 on average and 0.004 at most (test_space_effects.cpp).
    static const uint steps = 20;
    GpuAtmosphere* air = &space->atmosphere[number];
    const float ground = air->centre.w;
    // Distances are from where the ray passes the planet's middle: exact from far away too.
    const float to_closest = dot(air->centre.xyz, view);
    const float3 closest = view * to_closest - air->centre.xyz;
    const float h2 = dot(closest, closest);
    const float h = sqrt(h2);
    enters = 0.0;
    if (h >= air->top) {
        return nothing();
    }
    const float half_chord = sqrt((air->top - h) * (air->top + h));
    const float begin = max(-to_closest, -half_chord);
    float end = min(distance - to_closest, half_chord);
    enters = begin + to_closest;
    if (air->smooth != 0 && h < ground) {
        // A mesh's facets lie below the ground they stand for, by more in their middles.
        const float meets = -sqrt((ground - h) * (ground + h));
        end = meets > -to_closest ? min(end, meets) : end; // it may be behind the camera
    }
    if (end <= begin) {
        return nothing();
    }
    const Sun sun = sun_from(space, view * enters);
    const float cosine = dot(view, sun.direction);
    const float rayleigh = 3.0 / (16.0 * pi) * (1.0 + cosine * cosine);
    const float g = air->mie_swallowed.w;
    const float d = 1.0 + g * g - 2.0 * g * cosine;
    const float mie = 3.0 / (8.0 * pi) * (1.0 - g * g) / (2.0 + g * g) * (1.0 + cosine * cosine) /
                      (d * sqrt(d));

    // The steps are finest where the ray is lowest.
    const float lowest = clamp(0.0, begin, end);
    const float first = -sqrt(lowest - begin);
    const float last = sqrt(end - lowest);
    const float step = (last - first) / float(steps);
    Layer layer = nothing();
    float before = begin;
    for (uint i = 0; i < steps; ++i) {
        const float v = first + float(i + 1) * step;
        const float after = i + 1 == steps ? end : lowest + v * abs(v);
        const float middle = 0.5 * (before + after);
        const float size = after - before;
        before = after;
        const float3 at = closest + view * middle; // from the planet's middle
        const float r = sqrt(h2 + middle * middle);
        const float altitude = max(r - ground, 0.0);
        const float mu = dot(at, sun.direction) / r;

        const float dust = exp(-altitude * air->mie.w);
        const float3 by_air = air->rayleigh.rgb * exp(-altitude * air->rayleigh.w);
        const float3 by_dust = air->mie.rgb * dust;
        const float3 extinction =
            by_air + by_dust + air->mie_swallowed.rgb * dust +
            air->layer.rgb * max(0.0, 1.0 - abs(altitude - air->layer.w) * air->refracted.w);

        float3 light = 0.0;
        float shade = 1.0;
        if (air->shaded != 0) {
            shade = past_balls(space, at + air->centre.xyz, sun, air->shaded);
        }
        const float seen = above_horizon(air, r, mu, sun.angle);
        if (seen > 0.0) {
            float reaches = seen * shade;
            if (air->rings != 0) {
                reaches *= through_rings(&space->ring[air->rings - 1], at + air->centre.xyz, sun);
            }
            light = through_air(air, r, mu) * (by_air * rayleigh + by_dust * mie) * reaches;
        }
        light += air_table(air->multiple, air, r, mu) * (by_air + by_dust) * shade;

        const float3 kept = exp(-extinction * size);
        layer.light += layer.through * light * (1.0 - kept) / max(extinction, 1e-12);
        layer.through *= kept;
    }
    layer.light *= pi; // the sun that lights white to 1 sends pi a square metre
    return layer;
}

/// The rings where a ray along `view` meets them `distance` away, `width` metres of them to a
/// pixel, in units of the sun's colour.
public Layer rings_along(GpuSpace* space, uint number, float3 view, float distance, float width) {
    GpuRings* rings = &space->ring[number];
    const float3 position = view * distance;
    const float4 here = rings_at(rings, length(position - rings->centre.xyz), width);
    if (here.a > 0.9999) {
        return nothing();
    }
    const Sun sun = sun_from(space, position);
    const float to_eye = -dot(view, rings->axis.xyz);
    const float to_sun = dot(sun.direction, rings->axis.xyz);
    const float mu = max(abs(to_eye), 1e-3);
    const float mu0 = max(abs(to_sun), 1e-3);
    const float depth = -log(max(here.a, 1e-6));

    // Scattered once by a layer of bodies (Chandrasekhar), each a matt ball.
    const float cosine = clamp(-dot(view, sun.direction), -1.0, 1.0); // 1: the sun behind us
    const float phase = 8.0 / (3.0 * pi) * (sqrt(1.0 - cosine * cosine) +
                                            (pi - acos(cosine)) * cosine);
    float amount;
    if (to_eye * to_sun > 0.0) { // the lit side
        amount = mu0 / (mu + mu0) * (1.0 - exp(-depth * (1.0 / mu + 1.0 / mu0)));
    } else if (abs(mu - mu0) > 1e-3 * mu0) {
        amount = mu0 / (mu - mu0) * (exp(-depth / mu) - exp(-depth / mu0));
    } else {
        amount = depth / mu0 * exp(-depth / mu0);
    }
    Layer layer;
    layer.light = past_planets(space, position, sun) * here.rgb * (0.25 * phase * amount);
    layer.through = exp(-depth / mu);
    return layer;
}
