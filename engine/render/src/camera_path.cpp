#include <plato/render/camera_path.hpp>

#include <algorithm>
#include <cmath>

namespace plato::render {
namespace {

f64 smoothstep(f64 x) noexcept {
    const f64 t = std::clamp(x, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

} // namespace

dvec3 ZoomView::eye() const noexcept {
    return target + orientation * dvec3(0.0, 0.0, distance);
}

f64 zoom_share(f64 from, f64 to, f64 distance, f64 turn) noexcept {
    // Smooth in the distance itself, not its logarithm: the move then starts small beside
    // the distance, and ends without a jolt.
    if (std::abs(to - from) <= 1e-6 * std::max(from, to)) {
        return std::clamp(turn, 0.0, 1.0);
    }
    return smoothstep((distance - from) / (to - from));
}

ZoomView zoom_between(const ZoomView& from, const ZoomView& to, f64 distance, f64 turn) noexcept {
    const f64 share = zoom_share(from.distance, to.distance, distance, turn);
    ZoomView view;
    // From the nearer end, so that its coordinates' precision is kept.
    view.target = share < 0.5 ? from.target + (to.target - from.target) * share
                              : to.target + (from.target - to.target) * (1.0 - share);
    view.orientation = glm::normalize(glm::slerp(from.orientation, to.orientation, turn));
    view.distance = distance;
    return view;
}

f64 smooth_curve(std::span<const f64> times, std::span<const f64> values, f64 time) noexcept {
    const usize count = std::min(times.size(), values.size());
    if (count == 0) {
        return 0.0;
    }
    if (count == 1 || !(time > times[0])) {
        return values[0];
    }
    if (time >= times[count - 1]) {
        return values[count - 1];
    }
    usize i = 0;
    while (time >= times[i + 1]) {
        ++i;
    }
    const auto rise = [&](usize k) {
        return (values[k + 1] - values[k]) / (times[k + 1] - times[k]);
    };
    // The slope at a point: the harmonic mean of its two sides', level where they turn.
    const auto slope = [&](usize k) {
        if (k == 0 || k == count - 1) {
            return 0.0;
        }
        const f64 before = rise(k - 1);
        const f64 after = rise(k);
        if (before * after <= 0.0) {
            return 0.0;
        }
        const f64 h0 = times[k] - times[k - 1];
        const f64 h1 = times[k + 1] - times[k];
        return 3.0 * (h0 + h1) / ((2.0 * h1 + h0) / before + (h1 + 2.0 * h0) / after);
    };
    const f64 width = times[i + 1] - times[i];
    const f64 t = (time - times[i]) / width;
    const f64 t2 = t * t;
    const f64 t3 = t2 * t;
    return (2.0 * t3 - 3.0 * t2 + 1.0) * values[i] + (t3 - 2.0 * t2 + t) * width * slope(i) +
           (3.0 * t2 - 2.0 * t3) * values[i + 1] + (t3 - t2) * width * slope(i + 1);
}

} // namespace plato::render
