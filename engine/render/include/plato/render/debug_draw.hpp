// Debug drawing: lines, arrows, shapes and trails, added from anywhere during a frame and
// drawn over the scene.
//
//   render::DebugDraw& draw = ...;            // one per world, cleared after each frame
//   draw.vector(ship.position, velocity, 1.0, debug_colors::velocity);   // 1 s ahead
//   draw.sphere(planet, radius, debug_colors::bounds);
//   draw.axes(entity.position, entity.rotation, 2.0);
//   draw.trail(orbit, debug_colors::trail);   // fades from oldest to newest
//
// Immediate mode: nothing is kept between frames, so drawing is a matter of calling
// these each frame (after the simulation, before Render). Positions are world-space
// doubles, like everything else, and become camera-relative floats only when drawn, so
// a line across an astronomical unit is as precise as one across a room. Lines are one
// pixel wide. DepthTest::On lines are hidden by what is in front of them; Off lines are
// drawn over everything (x-ray). Colours are linear RGBA; alpha blends.
//
// A Trail keeps the last N positions of something that moves (an orbit, a ship's path)
// and is drawn with DebugDraw::trail.
#pragma once

#include <plato/core/containers/ring_buffer.hpp>
#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <span>
#include <vector>

namespace plato::render {

enum class DepthTest : u8 {
    On,  ///< hidden behind nearer surfaces (the default)
    Off, ///< drawn over everything
};

/// Linear RGBA (0-1), packed 8 bits per channel (R in the lowest byte).
[[nodiscard]] u32 pack_color(const vec4& color) noexcept;
[[nodiscard]] vec4 unpack_color(u32 packed) noexcept;

/// Colours debug views agree on, so a velocity looks like a velocity everywhere.
namespace debug_colors {
inline constexpr vec4 x_axis{0.95F, 0.2F, 0.2F, 1.0F};
inline constexpr vec4 y_axis{0.3F, 0.9F, 0.25F, 1.0F};
inline constexpr vec4 z_axis{0.25F, 0.45F, 1.0F, 1.0F};
inline constexpr vec4 velocity{0.2F, 0.95F, 0.6F, 1.0F};
inline constexpr vec4 acceleration{1.0F, 0.55F, 0.1F, 1.0F};
inline constexpr vec4 force{1.0F, 0.25F, 0.35F, 1.0F};
inline constexpr vec4 trail{0.4F, 0.75F, 1.0F, 1.0F};
inline constexpr vec4 bounds{1.0F, 0.9F, 0.3F, 0.6F};
inline constexpr vec4 selection{1.0F, 0.95F, 0.4F, 1.0F};
inline constexpr vec4 grid{0.35F, 0.4F, 0.5F, 0.25F};
inline constexpr vec4 grid_major{0.45F, 0.5F, 0.65F, 0.5F};
} // namespace debug_colors

/// The last `capacity` positions of something that moves, oldest first.
class Trail {
public:
    /// A new point is kept only if it is at least `min_spacing` (metres) from the newest,
    /// so a trail covers the same distance whatever the frame or tick rate.
    explicit Trail(usize capacity = 512, f64 min_spacing = 0.0);

    /// Adds `point` (dropping the oldest when full) unless it is too close to the
    /// newest. Returns whether it was added.
    bool add(const dvec3& point);
    void clear() noexcept { points_.clear(); }

    [[nodiscard]] usize size() const noexcept { return points_.size(); }
    [[nodiscard]] usize capacity() const noexcept { return points_.capacity(); }
    [[nodiscard]] bool empty() const noexcept { return points_.empty(); }
    [[nodiscard]] f64 min_spacing() const noexcept { return min_spacing_; }
    /// 0 is the oldest.
    [[nodiscard]] const dvec3& operator[](usize index) const noexcept { return points_[index]; }
    [[nodiscard]] const dvec3& newest() const noexcept { return points_.back(); }

private:
    RingBuffer<dvec3> points_;
    f64 min_spacing_;
};

/// One line: its ends in world space, and a colour for each end (blended between).
struct DebugLine {
    dvec3 a{0.0};
    dvec3 b{0.0};
    u32 color_a = 0;
    u32 color_b = 0;
};

class DebugDraw {
public:
    void line(const dvec3& a, const dvec3& b, const vec4& color, DepthTest depth = DepthTest::On);
    /// A line whose colour fades from `color_a` to `color_b`.
    void line(const dvec3& a, const dvec3& b, const vec4& color_a, const vec4& color_b,
              DepthTest depth = DepthTest::On);
    /// Joins the points in order; `closed` joins the last to the first.
    void polyline(std::span<const dvec3> points, const vec4& color, bool closed = false,
                  DepthTest depth = DepthTest::On);

    /// A line with a head at `to` (a fifth of the length, four fins). Nothing for a
    /// zero-length arrow.
    void arrow(const dvec3& from, const dvec3& to, const vec4& color,
               DepthTest depth = DepthTest::On);
    /// An arrow from `origin` along `value * scale`: a velocity with scale 1 s shows
    /// where it will be in a second.
    void vector(const dvec3& origin, const dvec3& value, f64 scale, const vec4& color,
                DepthTest depth = DepthTest::On);

    /// In the plane through `center` perpendicular to `normal`.
    void circle(const dvec3& center, const dvec3& normal, f64 radius, const vec4& color,
                u32 segments = 32, DepthTest depth = DepthTest::On);
    /// Three great circles, one around each axis.
    void sphere(const dvec3& center, f64 radius, const vec4& color, u32 segments = 32,
                DepthTest depth = DepthTest::On);
    /// The 12 edges of a box with these half extents, turned by `rotation`.
    void box(const dvec3& center, const dvec3& half_extents, const dquat& rotation,
             const vec4& color, DepthTest depth = DepthTest::On);
    /// x red, y green, z blue, each `size` long.
    void axes(const dvec3& origin, const dquat& rotation, f64 size,
              DepthTest depth = DepthTest::On);
    /// A square grid in the plane spanned by `u` and `v` (unit, perpendicular), centred on
    /// `center`: `half_cells` cells each way of `cell` metres, every `major_every`th line
    /// in `major_color` (0: none).
    void grid(const dvec3& center, const dvec3& u, const dvec3& v, f64 cell, u32 half_cells,
              const vec4& color, u32 major_every = 10,
              const vec4& major_color = debug_colors::grid_major, DepthTest depth = DepthTest::On);
    /// The trail as a polyline whose alpha rises from 0 at the oldest point to `color`'s
    /// at the newest.
    void trail(const Trail& trail, const vec4& color, DepthTest depth = DepthTest::On);
    /// The same, for a trail recorded in another frame: each point is turned by
    /// `rotation`, then moved by `offset` (where that frame's origin is in the one drawn
    /// in; sim::Frames::pose gives both).
    void trail(const Trail& trail, const vec4& color, const dquat& rotation, const dvec3& offset,
               DepthTest depth = DepthTest::On);

    /// Forget everything (after each frame is drawn).
    void clear() noexcept;
    [[nodiscard]] std::span<const DebugLine> lines(DepthTest depth) const noexcept;
    [[nodiscard]] usize line_count() const noexcept;

private:
    std::vector<DebugLine>& list(DepthTest depth) noexcept;

    std::vector<DebugLine> tested_;
    std::vector<DebugLine> overlay_;
};

/// Two unit vectors perpendicular to unit `axis` and to each other, (u, v, axis)
/// right-handed.
void perpendicular_basis(const dvec3& axis, dvec3& u, dvec3& v) noexcept;

} // namespace plato::render
