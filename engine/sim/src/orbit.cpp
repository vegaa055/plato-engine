#include <plato/sim/orbit.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace plato::sim {

namespace {

constexpr f64 pi = std::numbers::pi;
constexpr f64 two_pi = 2.0 * std::numbers::pi;
constexpr f64 infinity = std::numeric_limits<f64>::infinity();
/// Eccentricities and sines of inclination below this are rounding: a circle, a flat orbit.
constexpr f64 negligible = 1e-14;

/// Stumpff's C(z) = (1 - cos sqrt z) / z, and its continuation through 0 to negative z.
f64 stumpff_c(f64 z) {
    if (z == 0.0) {
        return 0.5;
    }
    // By the half angle, which loses no digits near 0.
    const f64 half = z > 0.0 ? std::sin(0.5 * std::sqrt(z)) : std::sinh(0.5 * std::sqrt(-z));
    return 2.0 * half * half / std::abs(z);
}

/// Stumpff's S(z) = (sqrt z - sin sqrt z) / sqrt z^3, likewise.
f64 stumpff_s(f64 z) {
    if (z > 1.0) {
        const f64 s = std::sqrt(z);
        return (s - std::sin(s)) / (s * s * s);
    }
    if (z < -1.0) {
        const f64 s = std::sqrt(-z);
        return (std::sinh(s) - s) / (s * s * s);
    }
    // The difference loses digits near 0: the series, sum of (-z)^k / (2k + 3)!.
    f64 sum = 1.0;
    for (u32 k = 9; k >= 1; --k) {
        const f64 n = 2.0 * k;
        sum = 1.0 - z * sum / ((n + 2.0) * (n + 3.0));
    }
    return sum / 6.0;
}

/// A root of an increasing function within [low, high] by Newton's method, halving the
/// bracket whenever a step would leave it. `f` gives {value, slope}.
template <class F>
f64 solve_increasing(F&& f, f64 low, f64 high, f64 guess) {
    f64 x = std::clamp(guess, low, high);
    for (u32 i = 0; i < 200; ++i) {
        const auto [value, slope] = f(x);
        if (value == 0.0) {
            return x;
        }
        if (value < 0.0) {
            low = x;
        } else { // also when it overflowed: the root is far below
            high = x;
        }
        f64 next = x - value / slope;
        if (!(next > low && next < high)) {
            next = 0.5 * (low + high);
        }
        if (std::abs(next - x) <= 2e-16 * std::abs(next) || next == low || next == high) {
            return next;
        }
        x = next;
    }
    return x;
}

struct ValueAndSlope {
    f64 value;
    f64 slope;
};

/// In [0, 2 pi).
f64 wrapped(f64 angle) {
    angle = std::fmod(angle, two_pi);
    if (angle < 0.0) {
        angle += two_pi;
    }
    return angle < two_pi ? angle : 0.0;
}

/// Between astronomers' axes (z north) and the engine's (y north).
dvec3 to_engine(const dvec3& v) {
    return {v.x, v.z, -v.y};
}
dvec3 to_astronomical(const dvec3& v) {
    return {v.x, -v.z, v.y};
}

/// M from E, without losing digits near a parabola: (1 - e) E + e (E - sin E).
f64 mean_from_eccentric(f64 anomaly, f64 e) {
    return (1.0 - e) * anomaly + e * anomaly * anomaly * anomaly * stumpff_s(anomaly * anomaly);
}

/// M from H: (e - 1) H + e (sinh H - H).
f64 mean_from_hyperbolic(f64 anomaly, f64 e) {
    return (e - 1.0) * anomaly + e * anomaly * anomaly * anomaly * stumpff_s(-anomaly * anomaly);
}

StateVector state_at_mean_anomaly(const OrbitalElements& elements, f64 gm, f64 mean) {
    const f64 e = elements.eccentricity;
    const f64 a = std::abs(elements.semi_major_axis);
    const f64 speed = std::sqrt(gm / a);
    const f64 minor = std::sqrt(std::abs(1.0 - e) * (1.0 + e)); // b / a
    // In the orbit's plane: x toward periapsis, y a quarter turn on.
    f64 x = 0.0;
    f64 y = 0.0;
    f64 vx = 0.0;
    f64 vy = 0.0;
    if (e < 1.0) {
        const f64 anomaly = eccentric_anomaly(mean, e);
        const f64 sine = std::sin(anomaly);
        const f64 half = std::sin(0.5 * anomaly);
        const f64 drop = 2.0 * half * half; // 1 - cos E, exactly near periapsis
        const f64 r = (1.0 - e) + e * drop; // in units of a
        x = a * ((1.0 - e) - drop);
        y = a * minor * sine;
        vx = -speed * sine / r;
        vy = speed * minor * (1.0 - drop) / r;
    } else {
        const f64 anomaly = hyperbolic_anomaly(mean, e);
        const f64 sine = std::sinh(anomaly);
        const f64 half = std::sinh(0.5 * anomaly);
        const f64 rise = 2.0 * half * half; // cosh H - 1
        const f64 r = (e - 1.0) + e * rise;
        x = a * ((e - 1.0) - rise);
        y = a * minor * sine;
        vx = -speed * sine / r;
        vy = speed * minor * (1.0 + rise) / r;
    }
    const f64 cos_node = std::cos(elements.ascending_node);
    const f64 sin_node = std::sin(elements.ascending_node);
    const f64 cos_i = std::cos(elements.inclination);
    const f64 sin_i = std::sin(elements.inclination);
    const f64 cos_w = std::cos(elements.argument_of_periapsis);
    const f64 sin_w = std::sin(elements.argument_of_periapsis);
    const dvec3 toward_periapsis =
        to_engine({cos_node * cos_w - sin_node * sin_w * cos_i,
                   sin_node * cos_w + cos_node * sin_w * cos_i, sin_w * sin_i});
    const dvec3 quarter_on =
        to_engine({-cos_node * sin_w - sin_node * cos_w * cos_i,
                   -sin_node * sin_w + cos_node * cos_w * cos_i, cos_w * sin_i});
    return {.position = toward_periapsis * x + quarter_on * y,
            .velocity = toward_periapsis * vx + quarter_on * vy};
}

} // namespace

// --- Elements --------------------------------------------------------------------------

Result<> OrbitalElements::validate() const {
    for (const f64 value : {semi_major_axis, eccentricity, inclination, ascending_node,
                            argument_of_periapsis, mean_anomaly}) {
        if (!std::isfinite(value)) {
            return fail(ErrorCode::InvalidData, "orbital elements must be finite");
        }
    }
    if (!(eccentricity >= 0.0) || eccentricity == 1.0) {
        return fail(ErrorCode::InvalidData,
                    "eccentricity must be 0 or more and not exactly 1 (a parabola), not {}",
                    eccentricity);
    }
    if (eccentricity < 1.0 ? !(semi_major_axis > 0.0) : !(semi_major_axis < 0.0)) {
        return fail(ErrorCode::InvalidData,
                    "semi_major_axis must be above 0 for an ellipse and below 0 for a "
                    "hyperbola (eccentricity {}), not {}",
                    eccentricity, semi_major_axis);
    }
    return {};
}

StateVector state_of(const OrbitalElements& elements, f64 gm) {
    return state_at_mean_anomaly(elements, gm, elements.mean_anomaly);
}

StateVector state_of(const OrbitalElements& elements, f64 gm, f64 since_epoch) {
    const f64 turned = mean_motion(elements.semi_major_axis, gm) * since_epoch;
    return state_at_mean_anomaly(elements, gm, elements.mean_anomaly + turned);
}

Result<OrbitalElements> elements_of(const StateVector& state, f64 gm) {
    const dvec3 position = to_astronomical(state.position);
    const dvec3 velocity = to_astronomical(state.velocity);
    const dvec3 momentum = glm::cross(position, velocity);
    const f64 r = glm::length(position);
    const f64 h = glm::length(momentum);
    if (!(gm > 0.0) || !std::isfinite(r) || !std::isfinite(h)) {
        return fail(ErrorCode::InvalidArgument, "elements_of: gm must be above 0, and the "
                                                "state finite");
    }
    if (!(h > negligible * r * glm::length(velocity))) {
        return fail(ErrorCode::InvalidArgument, "elements_of: a straight-line orbit has none");
    }
    const f64 alpha = 2.0 / r - glm::dot(velocity, velocity) / gm;
    if (std::abs(alpha * r) < 1e-12) {
        return fail(ErrorCode::InvalidArgument, "elements_of: a parabola has none");
    }

    OrbitalElements elements;
    elements.semi_major_axis = 1.0 / alpha;
    const f64 radial = glm::dot(position, velocity); // r . v
    const f64 p = h * h / gm;                        // the semi-latus rectum
    const bool ellipse = alpha > 0.0;
    // e cos E and e sin E, or e cosh H and e sinh H.
    const f64 even = 1.0 - alpha * r;
    const f64 odd = radial * std::sqrt(std::abs(alpha) / gm);
    f64 e = ellipse ? std::hypot(even, odd) : std::sqrt(1.0 - alpha * p);

    // Orientation, by atan2 throughout: an acos would lose half the digits near 0.
    const f64 sideways = std::hypot(momentum.x, momentum.y);
    dvec3 node(1.0, 0.0, 0.0); // toward the ascending node
    if (sideways > negligible * h) {
        node = dvec3(-momentum.y, momentum.x, 0.0) / sideways;
        elements.inclination = std::atan2(sideways, momentum.z);
        elements.ascending_node = wrapped(std::atan2(momentum.x, -momentum.y));
    } else {
        elements.inclination = momentum.z > 0.0 ? 0.0 : pi;
    }
    const dvec3 past_node = glm::cross(momentum / h, node); // a quarter turn on from it
    // From the node to where it is.
    const f64 latitude = std::atan2(glm::dot(position, past_node), glm::dot(position, node));

    if (ellipse && e < negligible) {
        elements.eccentricity = 0.0;
        elements.mean_anomaly = wrapped(latitude);
        return elements;
    }
    if (ellipse && e >= 1.0) { // rounding, on an ellipse all but straight
        e = std::sqrt(std::max(0.0, 1.0 - alpha * p));
    }
    elements.eccentricity = e;
    const f64 true_anomaly = std::atan2(std::sqrt(p / gm) * radial / r, p / r - 1.0);
    elements.argument_of_periapsis = wrapped(latitude - true_anomaly);
    elements.mean_anomaly = ellipse ? wrapped(mean_from_eccentric(std::atan2(odd, even), e))
                                    : mean_from_hyperbolic(std::asinh(odd / e), e);
    return elements;
}

// --- Kepler's equation -----------------------------------------------------------------

f64 mean_motion(f64 semi_major_axis, f64 gm) noexcept {
    const f64 a = std::abs(semi_major_axis);
    return std::sqrt(gm / a) / a;
}

f64 eccentric_anomaly(f64 mean_anomaly, f64 eccentricity) noexcept {
    const f64 e = eccentricity;
    const f64 turn = std::remainder(mean_anomaly, two_pi); // in [-pi, pi]
    const f64 m = std::abs(turn);
    const f64 solved = solve_increasing(
        [e, m](f64 x) {
            const f64 half = std::sin(0.5 * x);
            return ValueAndSlope{mean_from_eccentric(x, e) - m, (1.0 - e) + 2.0 * e * half * half};
        },
        m, std::min(m + e, pi), m + 0.85 * e * std::min(1.0, m));
    return std::copysign(solved, turn) + (mean_anomaly - turn);
}

f64 hyperbolic_anomaly(f64 mean_anomaly, f64 eccentricity) noexcept {
    const f64 e = eccentricity;
    const f64 m = std::abs(mean_anomaly);
    // (e - 1) sinh H <= M <= e sinh H.
    const f64 low = std::asinh(m / e);
    const f64 high = std::asinh(m / (e - 1.0));
    const f64 solved = solve_increasing(
        [e, m](f64 x) {
            const f64 half = std::sinh(0.5 * x);
            return ValueAndSlope{mean_from_hyperbolic(x, e) - m, (e - 1.0) + 2.0 * e * half * half};
        },
        low, high, std::min(high, std::cbrt(6.0 * m / e)));
    return std::copysign(solved, mean_anomaly);
}

// --- Conic -----------------------------------------------------------------------------

Conic::Conic(const StateVector& state, f64 gm)
    : start_(state)
    , gm_(gm)
    , radius_(glm::length(state.position))
    , sigma_(glm::dot(state.position, state.velocity) / std::sqrt(gm))
    , alpha_(2.0 / radius_ - glm::dot(state.velocity, state.velocity) / gm) {
    if (std::abs(alpha_ * radius_) < 1e-15) {
        alpha_ = 0.0; // rounding: a parabola
    }
    const dvec3 momentum = glm::cross(state.position, state.velocity);
    const f64 p = glm::dot(momentum, momentum) / gm;
    const f64 even = 1.0 - alpha_ * radius_;
    eccentricity_ =
        alpha_ > 0.0 ? std::hypot(even, sigma_ * std::sqrt(alpha_)) : std::sqrt(1.0 - alpha_ * p);
    periapsis_ = p / (1.0 + eccentricity_);
    // The universal anomaly since periapsis, then the time.
    f64 anomaly = sigma_;
    if (alpha_ > 0.0) {
        const f64 root = std::sqrt(alpha_);
        anomaly = std::atan2(sigma_ * root, even) / root;
    } else if (alpha_ < 0.0) {
        const f64 root = std::sqrt(-alpha_);
        anomaly = std::asinh(sigma_ * root / eccentricity_) / root;
    }
    since_periapsis_ = (periapsis_ * anomaly + eccentricity_ * anomaly * anomaly * anomaly *
                                                   stumpff_s(alpha_ * anomaly * anomaly)) /
                       std::sqrt(gm_);
}

f64 Conic::apoapsis() const noexcept {
    return closed() ? (1.0 + eccentricity_) / alpha_ : infinity;
}

f64 Conic::period() const noexcept {
    return closed() ? two_pi / (alpha_ * std::sqrt(alpha_ * gm_)) : infinity;
}

f64 Conic::speed_at(f64 radius) const noexcept {
    return std::sqrt(std::max(0.0, gm_ * (2.0 / radius - alpha_)));
}

f64 Conic::anomaly_per_orbit() const noexcept {
    return closed() ? two_pi / std::sqrt(alpha_) : infinity;
}

f64 Conic::anomaly_at(f64 time) const {
    f64 before = 0.0; // the anomaly of whole orbits
    if (closed()) {
        const f64 orbits = std::round(time / period());
        time -= orbits * period();
        before = orbits * anomaly_per_orbit();
    }
    if (time == 0.0) {
        return before;
    }
    const f64 sign = std::copysign(1.0, time);
    const f64 target = std::sqrt(gm_) * std::abs(time);
    const f64 sigma = sigma_ * sign; // backward in time, the path seen in reverse
    const f64 lean = 1.0 - alpha_ * radius_;
    // Time is the distance integrated over the anomaly, and the distance is never less
    // than periapsis: that bounds the anomaly.
    f64 high = periapsis_ > 0.0 ? target / periapsis_ : infinity;
    high = std::min(high, anomaly_per_orbit());
    if (!std::isfinite(high)) {
        high = 1e154; // a straight, open path: its square is still finite
    }
    f64 guess = closed() ? alpha_ * target : target / radius_;
    if (alpha_ < 0.0) { // far out on a hyperbola it grows as the log of the time
        const f64 root = std::sqrt(-alpha_);
        const f64 ratio = -2.0 * alpha_ * target * root / (sigma * root + lean);
        if (ratio > 2.0) {
            guess = std::min(guess, std::log(ratio) / root);
        }
    }
    const f64 solved = solve_increasing(
        [&](f64 x) {
            const f64 z = alpha_ * x * x;
            const f64 c = stumpff_c(z);
            const f64 s = stumpff_s(z);
            const f64 value = sigma * x * x * c + lean * x * x * x * s + radius_ * x - target;
            const f64 slope = sigma * x * (1.0 - z * s) + lean * x * x * c + radius_;
            return ValueAndSlope{value, slope};
        },
        0.0, high, guess);
    return before + sign * solved;
}

Conic::Point Conic::at_anomaly(f64 anomaly) const {
    const f64 square = anomaly * anomaly;
    const f64 z = alpha_ * square;
    const f64 c = stumpff_c(z);
    const f64 s = stumpff_s(z);
    const f64 lean = 1.0 - alpha_ * radius_;
    const f64 root_gm = std::sqrt(gm_);
    const f64 cubic = square * anomaly * s;
    Point point;
    point.time = (sigma_ * square * c + lean * cubic + radius_ * anomaly) / root_gm;
    // Lagrange's coefficients: the state is this much of the start's position and velocity.
    const f64 f = 1.0 - square * c / radius_;
    const f64 g = (radius_ * anomaly + sigma_ * square * c - alpha_ * radius_ * cubic) / root_gm;
    point.state.position = start_.position * f + start_.velocity * g;
    const f64 r = glm::length(point.state.position);
    const f64 f_rate = root_gm * (z * s - 1.0) * anomaly / (r * radius_);
    const f64 g_rate = 1.0 - square * c / r;
    point.state.velocity = start_.position * f_rate + start_.velocity * g_rate;
    return point;
}

StateVector Conic::at(f64 time) const {
    if (time == 0.0) {
        return start_;
    }
    if (closed()) { // whole orbits change nothing
        time -= std::round(time / period()) * period();
    }
    return at_anomaly(anomaly_at(time)).state;
}

std::optional<f64> Conic::next_crossing(f64 radius, Crossing direction, f64 from) const {
    if (!(radius > periapsis_) || !(radius < apoapsis()) || !(eccentricity_ > 0.0)) {
        return std::nullopt;
    }
    // r = periapsis + e x^2 C(alpha x^2) with x the anomaly since periapsis: solved for x.
    const f64 rise = (radius - periapsis_) / eccentricity_;
    f64 anomaly = std::sqrt(2.0 * rise);
    if (alpha_ > 0.0) {
        anomaly =
            2.0 * std::asin(std::min(1.0, std::sqrt(0.5 * alpha_ * rise))) / std::sqrt(alpha_);
    } else if (alpha_ < 0.0) {
        anomaly = 2.0 * std::asinh(std::sqrt(-0.5 * alpha_ * rise)) / std::sqrt(-alpha_);
    }
    const f64 to_there = (periapsis_ * anomaly + eccentricity_ * anomaly * anomaly * anomaly *
                                                     stumpff_s(alpha_ * anomaly * anomaly)) /
                         std::sqrt(gm_);
    const f64 first = (direction == Crossing::Outbound ? to_there : -to_there) - since_periapsis_;
    // A crossing a rounding error before `from` is at `from`: something placed on the
    // radius, or a search that stopped just short of it.
    const f64 slack = 1e-12 * (std::abs(from) + std::abs(since_periapsis_) + to_there);
    f64 time = first;
    if (closed()) {
        time += std::ceil((from - slack - first) / period()) * period();
    } else if (time < from - slack) {
        return std::nullopt;
    }
    return std::max(time, from);
}

// --- Spheres of influence and Lagrange points ------------------------------------------

f64 sphere_of_influence(f64 semi_major_axis, f64 gm, f64 primary_gm) noexcept {
    return std::abs(semi_major_axis) * std::pow(gm / primary_gm, 0.4);
}

f64 hill_radius(f64 semi_major_axis, f64 eccentricity, f64 gm, f64 primary_gm) noexcept {
    return std::abs(semi_major_axis * (1.0 - eccentricity)) * std::cbrt(gm / (3.0 * primary_gm));
}

std::array<StateVector, 5> lagrange_points(const StateVector& secondary, f64 primary_gm,
                                           f64 secondary_gm) {
    const f64 mu = secondary_gm / (primary_gm + secondary_gm);
    // The balance of both pulls and the turning, along the line through the two, in units
    // of their separation. Written in the distance from the nearer one, so a tiny secondary
    // loses no digits. Each falls from +infinity through one root.
    const auto root_of = [](auto&& falling, f64 low, f64 high) {
        while (true) {
            const f64 middle = 0.5 * (low + high);
            if (middle <= low || middle >= high) {
                return middle;
            }
            (falling(middle) > 0.0 ? low : high) = middle;
        }
    };
    const f64 inner = root_of(
        [mu](f64 d) {
            return mu / (d * d) - d - (1.0 - mu) * d * (2.0 - d) / ((1.0 - d) * (1.0 - d));
        },
        0.0, 1.0);
    const f64 outer = root_of(
        [mu](f64 d) {
            return mu / (d * d) - d - (1.0 - mu) * d * (2.0 + d) / ((1.0 + d) * (1.0 + d));
        },
        0.0, 1.0);
    const f64 behind = root_of(
        [mu](f64 d) { return (1.0 - mu) / (d * d) + mu / ((1.0 + d) * (1.0 + d)) - mu - d; }, 0.0,
        2.0);

    const auto scaled = [&secondary](f64 by) {
        return StateVector{.position = secondary.position * by,
                           .velocity = secondary.velocity * by};
    };
    const dvec3 momentum = glm::cross(secondary.position, secondary.velocity);
    const f64 h = glm::length(momentum);
    const dvec3 axis = h > 0.0 ? momentum / h : dvec3(0.0, 1.0, 0.0);
    const auto turned = [&secondary, &axis](f64 angle) {
        const dquat turn = glm::angleAxis(angle, axis);
        return StateVector{.position = turn * secondary.position,
                           .velocity = turn * secondary.velocity};
    };
    return {scaled(1.0 - inner), scaled(1.0 + outer), scaled(-behind), turned(pi / 3.0),
            turned(-pi / 3.0)};
}

bool triangular_points_stable(f64 primary_gm, f64 secondary_gm) noexcept {
    // 27 m M < (m + M)^2.
    const f64 total = primary_gm + secondary_gm;
    return 27.0 * primary_gm * secondary_gm < total * total;
}

} // namespace plato::sim
