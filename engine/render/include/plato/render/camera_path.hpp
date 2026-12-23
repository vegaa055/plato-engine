// Camera paths from millimetres to the width of the solar system, without a corner or a jump.
//
// A view is what it looks at, from how far away and along which direction. Going from one
// view to the next, the distance goes evenly in powers of ten (its logarithm is what a curve
// is laid through), so every scale gets its share of the time. What is looked at moves only
// as the distance grows to the size of the step: from a ship to the planet's centre while the
// planet comes into view, not while the camera is still beside the ship.
//
// Positions near either end keep the precision of coordinates about that end: give both views
// in the axes and about the origin of the frame the nearer one is in.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <span>

namespace plato::render {

/// A view of `target` from `distance` metres (above 0), along the camera's -z.
struct ZoomView {
    dvec3 target{0.0};
    dquat orientation{1.0, 0.0, 0.0, 0.0}; ///< the camera's
    f64 distance = 1.0;

    /// Where the camera is.
    [[nodiscard]] dvec3 eye() const noexcept;
};

/// How far what is looked at has moved from `from`'s target to `to`'s once the camera is
/// `distance` away: 0 at the first distance, 1 at the second, by `turn` (0 to 1) if the two
/// are the same.
[[nodiscard]] f64 zoom_share(f64 from, f64 to, f64 distance, f64 turn) noexcept;

/// The view on the way from `from` to `to`, `distance` away, turned by `turn` (0 to 1) of
/// the way round.
[[nodiscard]] ZoomView zoom_between(const ZoomView& from, const ZoomView& to, f64 distance,
                                    f64 turn) noexcept;

/// A smooth curve through the points (times[i], values[i]) at `time`, times rising: its slope
/// does not jump, it does not overshoot, and it is level at both ends (Fritsch and Carlson's
/// monotone cubic). Before the first and after the last: their values.
[[nodiscard]] f64 smooth_curve(std::span<const f64> times, std::span<const f64> values,
                               f64 time) noexcept;

} // namespace plato::render
