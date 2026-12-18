#include "shadow_cascades.hpp"

#include <algorithm>
#include <cmath>

namespace plato::render {

std::array<f32, max_cascades + 1> cascade_splits(f32 near, f32 distance, u32 count,
                                                 f32 split) noexcept {
    std::array<f32, max_cascades + 1> splits{};
    count = std::clamp(count, 1U, max_cascades);
    near = std::max(near, 1e-4F);
    distance = std::max(distance, near * 1.001F);
    // Logarithmic splits from the camera's near plane crowd the first cascades into
    // centimetres; start them where a cascade is worth having.
    const f32 log_near = std::max(near, distance * 0.01F);
    for (u32 i = 0; i <= count; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(count);
        const f32 even = near + (distance - near) * t;
        const f32 logarithmic = log_near * std::pow(distance / log_near, t);
        splits[i] = glm::mix(even, logarithmic, std::clamp(split, 0.0F, 1.0F));
    }
    splits[0] = near;
    splits[count] = distance;
    return splits;
}

CascadeSet fit_cascades(const Camera& camera, f32 aspect, const Lighting& lighting,
                        u32 map_size) noexcept {
    CascadeSet set;
    const Shadows& shadows = lighting.shadows;
    const f64 sun_length = glm::length(dvec3(lighting.sun_direction));
    if (!shadows.enabled || map_size == 0 || !(sun_length > 1e-9) || !(aspect > 0.0F) ||
        !(shadows.distance > 0.0F)) {
        return set;
    }
    set.count = std::clamp(shadows.cascades, 1U, max_cascades);

    // The light's frame: z towards the sun, x and y across the map.
    const dvec3 to_sun = dvec3(lighting.sun_direction) / sun_length;
    const dvec3 hint = std::abs(to_sun.y) < 0.99 ? dvec3(0.0, 1.0, 0.0) : dvec3(0.0, 0.0, 1.0);
    const dvec3 x_axis = glm::normalize(glm::cross(hint, to_sun));
    const dvec3 y_axis = glm::cross(to_sun, x_axis);

    // The frustum's spread: a point d along the view is at most d * k off its axis.
    const f64 tan_half = std::tan(camera.vertical_fov * 0.5);
    const f64 k2 =
        tan_half * tan_half * (1.0 + static_cast<f64>(aspect) * static_cast<f64>(aspect));
    const dvec3 forward = camera.forward();
    const f64 reach = std::max(static_cast<f64>(shadows.caster_reach), 0.0);
    const auto splits =
        cascade_splits(static_cast<f32>(camera.near), shadows.distance, set.count, shadows.split);

    for (u32 c = 0; c < set.count; ++c) {
        const f64 near = c == 0 ? camera.near : static_cast<f64>(splits[c]);
        const f64 far = static_cast<f64>(splits[c + 1]);
        // The smallest sphere around the slice's eight corners: its centre is on the
        // view axis, as far from the near corners as from the far ones (or at the far
        // plane, when the slice is wide and shallow).
        const f64 along = std::min(0.5 * (near + far) * (1.0 + k2), far);
        f64 radius = std::sqrt((far - along) * (far - along) + far * far * k2);
        // A little margin so the filter's taps at the edge stay inside the map, then
        // rounded up so the size is exactly the same every frame.
        radius = std::ceil(radius * 1.02 * 16.0) / 16.0;
        const f64 texel = 2.0 * radius / static_cast<f64>(map_size);

        // Snap the centre to the texel grid in absolute light space.
        const dvec3 centre = forward * along; // camera-relative
        const dvec3 absolute = camera.position + centre;
        const f64 snapped_x = std::floor(glm::dot(absolute, x_axis) / texel) * texel;
        const f64 snapped_y = std::floor(glm::dot(absolute, y_axis) / texel) * texel;
        // Back to camera-relative light coordinates (differences of large numbers, in
        // double, before anything becomes float).
        const f64 cx = snapped_x - glm::dot(camera.position, x_axis);
        const f64 cy = snapped_y - glm::dot(camera.position, y_axis);
        const f64 cz = glm::dot(centre, to_sun);

        // Rows: x and y across the sphere, depth from its far side (0) to `reach`
        // past its near side (1).
        const f64 depth_range = 2.0 * radius + reach;
        dmat4 m(0.0);
        const auto set_row = [&m](int row, const dvec3& axis, f64 scale, f64 offset) {
            m[0][row] = axis.x * scale;
            m[1][row] = axis.y * scale;
            m[2][row] = axis.z * scale;
            m[3][row] = offset;
        };
        set_row(0, x_axis, 1.0 / radius, -cx / radius);
        set_row(1, y_axis, 1.0 / radius, -cy / radius);
        set_row(2, to_sun, 1.0 / depth_range, -(cz - radius) / depth_range);
        m[3][3] = 1.0;

        ShadowCascade& cascade = set.cascades[c];
        cascade.clip_from_world = mat4(m);
        cascade.clip_per_metre =
            vec3(static_cast<f32>(1.0 / radius), static_cast<f32>(1.0 / radius),
                 static_cast<f32>(1.0 / depth_range));
        cascade.texel = static_cast<f32>(texel);
        cascade.radius = static_cast<f32>(radius);
        cascade.far = static_cast<f32>(far);
    }
    return set;
}

bool caster_in_cascade(const ShadowCascade& cascade, vec3 centre, f32 radius) noexcept {
    const vec4 clip = cascade.clip_from_world * vec4(centre, 1.0F);
    const vec3 extent = cascade.clip_per_metre * radius;
    return std::abs(clip.x) <= 1.0F + extent.x && std::abs(clip.y) <= 1.0F + extent.y &&
           clip.z + extent.z >= 0.0F && clip.z - extent.z <= 1.0F;
}

} // namespace plato::render
