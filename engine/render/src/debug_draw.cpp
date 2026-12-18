#include <plato/render/debug_draw.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace plato::render {

namespace {

constexpr f64 tau = 2.0 * std::numbers::pi;

u32 channel(f32 value) noexcept {
    return static_cast<u32>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

} // namespace

u32 pack_color(const vec4& color) noexcept {
    return channel(color.r) | (channel(color.g) << 8U) | (channel(color.b) << 16U) |
           (channel(color.a) << 24U);
}

vec4 unpack_color(u32 packed) noexcept {
    return vec4(static_cast<f32>(packed & 0xffU), static_cast<f32>((packed >> 8U) & 0xffU),
                static_cast<f32>((packed >> 16U) & 0xffU), static_cast<f32>(packed >> 24U)) /
           255.0F;
}

void perpendicular_basis(const dvec3& axis, dvec3& u, dvec3& v) noexcept {
    // Cross with the world axis least aligned with `axis`: never degenerate.
    const dvec3 a = glm::abs(axis);
    const dvec3 helper = a.x <= a.y && a.x <= a.z ? dvec3(1, 0, 0)
                         : a.y <= a.z             ? dvec3(0, 1, 0)
                                                  : dvec3(0, 0, 1);
    u = glm::normalize(glm::cross(helper, axis));
    v = glm::cross(axis, u);
}

Trail::Trail(usize capacity, f64 min_spacing)
    : points_(std::max<usize>(capacity, 2))
    , min_spacing_(std::max(min_spacing, 0.0)) {}

bool Trail::add(const dvec3& point) {
    if (!points_.empty() && glm::distance(points_.back(), point) < min_spacing_) {
        return false;
    }
    points_.push_overwrite(point);
    return true;
}

std::vector<DebugLine>& DebugDraw::list(DepthTest depth) noexcept {
    return depth == DepthTest::On ? tested_ : overlay_;
}

void DebugDraw::line(const dvec3& a, const dvec3& b, const vec4& color, DepthTest depth) {
    const u32 packed = pack_color(color);
    list(depth).push_back({.a = a, .b = b, .color_a = packed, .color_b = packed});
}

void DebugDraw::line(const dvec3& a, const dvec3& b, const vec4& color_a, const vec4& color_b,
                     DepthTest depth) {
    list(depth).push_back(
        {.a = a, .b = b, .color_a = pack_color(color_a), .color_b = pack_color(color_b)});
}

void DebugDraw::polyline(std::span<const dvec3> points, const vec4& color, bool closed,
                         DepthTest depth) {
    if (points.size() < 2) {
        return;
    }
    for (usize i = 0; i + 1 < points.size(); ++i) {
        line(points[i], points[i + 1], color, depth);
    }
    if (closed && points.size() > 2) {
        line(points.back(), points.front(), color, depth);
    }
}

void DebugDraw::arrow(const dvec3& from, const dvec3& to, const vec4& color, DepthTest depth) {
    const dvec3 shaft = to - from;
    const f64 length = glm::length(shaft);
    if (!(length > 0.0) || !std::isfinite(length)) {
        return;
    }
    line(from, to, color, depth);
    const dvec3 direction = shaft / length;
    dvec3 u;
    dvec3 v;
    perpendicular_basis(direction, u, v);
    const f64 head = 0.2 * length;
    const dvec3 base = to - direction * head;
    const f64 width = 0.4 * head;
    for (const dvec3& fin : {u, -u, v, -v}) {
        line(to, base + fin * width, color, depth);
    }
}

void DebugDraw::vector(const dvec3& origin, const dvec3& value, f64 scale, const vec4& color,
                       DepthTest depth) {
    arrow(origin, origin + value * scale, color, depth);
}

void DebugDraw::circle(const dvec3& center, const dvec3& normal, f64 radius, const vec4& color,
                       u32 segments, DepthTest depth) {
    const f64 length = glm::length(normal);
    if (!(length > 0.0) || !(radius > 0.0)) {
        return;
    }
    segments = std::max(segments, 3U);
    dvec3 u;
    dvec3 v;
    perpendicular_basis(normal / length, u, v);
    const auto point = [&](u32 i) {
        const f64 angle = tau * static_cast<f64>(i) / static_cast<f64>(segments);
        return center + (u * std::cos(angle) + v * std::sin(angle)) * radius;
    };
    dvec3 previous = point(0);
    for (u32 i = 1; i <= segments; ++i) {
        const dvec3 next = i == segments ? point(0) : point(i);
        line(previous, next, color, depth);
        previous = next;
    }
}

void DebugDraw::sphere(const dvec3& center, f64 radius, const vec4& color, u32 segments,
                       DepthTest depth) {
    circle(center, {1, 0, 0}, radius, color, segments, depth);
    circle(center, {0, 1, 0}, radius, color, segments, depth);
    circle(center, {0, 0, 1}, radius, color, segments, depth);
}

void DebugDraw::box(const dvec3& center, const dvec3& half_extents, const dquat& rotation,
                    const vec4& color, DepthTest depth) {
    const auto corner = [&](int i) {
        const dvec3 sign((i & 1) != 0 ? 1.0 : -1.0, (i & 2) != 0 ? 1.0 : -1.0,
                         (i & 4) != 0 ? 1.0 : -1.0);
        return center + rotation * (sign * half_extents);
    };
    for (int i = 0; i < 8; ++i) {
        for (const int bit : {1, 2, 4}) {
            if ((i & bit) == 0) { // each edge once: from the corner without the bit
                line(corner(i), corner(i | bit), color, depth);
            }
        }
    }
}

void DebugDraw::axes(const dvec3& origin, const dquat& rotation, f64 size, DepthTest depth) {
    arrow(origin, origin + rotation * dvec3(size, 0, 0), debug_colors::x_axis, depth);
    arrow(origin, origin + rotation * dvec3(0, size, 0), debug_colors::y_axis, depth);
    arrow(origin, origin + rotation * dvec3(0, 0, size), debug_colors::z_axis, depth);
}

void DebugDraw::grid(const dvec3& center, const dvec3& u, const dvec3& v, f64 cell, u32 half_cells,
                     const vec4& color, u32 major_every, const vec4& major_color, DepthTest depth) {
    if (!(cell > 0.0) || half_cells == 0) {
        return;
    }
    const f64 extent = cell * static_cast<f64>(half_cells);
    const auto count = static_cast<i64>(half_cells);
    for (i64 i = -count; i <= count; ++i) {
        const bool major = major_every != 0 && i % static_cast<i64>(major_every) == 0;
        const vec4& c = major ? major_color : color;
        const f64 offset = cell * static_cast<f64>(i);
        line(center + u * offset - v * extent, center + u * offset + v * extent, c, depth);
        line(center + v * offset - u * extent, center + v * offset + u * extent, c, depth);
    }
}

void DebugDraw::trail(const Trail& trail, const vec4& color, DepthTest depth) {
    this->trail(trail, color, dquat(1.0, 0.0, 0.0, 0.0), dvec3(0.0), depth);
}

void DebugDraw::trail(const Trail& trail, const vec4& color, const dquat& rotation,
                      const dvec3& offset, DepthTest depth) {
    const usize n = trail.size();
    if (n < 2) {
        return;
    }
    const auto faded = [&](usize i) {
        return vec4(vec3(color), color.a * static_cast<f32>(i) / static_cast<f32>(n - 1));
    };
    const auto placed = [&](usize i) { return offset + rotation * trail[i]; };
    dvec3 from = placed(0);
    for (usize i = 0; i + 1 < n; ++i) {
        const dvec3 to = placed(i + 1);
        line(from, to, faded(i), faded(i + 1), depth);
        from = to;
    }
}

void DebugDraw::clear() noexcept {
    tested_.clear();
    overlay_.clear();
}

std::span<const DebugLine> DebugDraw::lines(DepthTest depth) const noexcept {
    return depth == DepthTest::On ? tested_ : overlay_;
}

usize DebugDraw::line_count() const noexcept {
    return tested_.size() + overlay_.size();
}

} // namespace plato::render
