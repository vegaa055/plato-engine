// Two-body orbits (ADR 0023): conics about a point mass, and the numbers around them.
//
//   Conic            where something is on its orbit at any time, from one known state.
//                    Every kind (ellipse, parabola, hyperbola) by one set of formulas.
//   OrbitalElements  an orbit as astronomers write it: size, shape, orientation, place.
//                    state_of() and elements_of() turn them into a state and back.
//   sphere_of_influence(), hill_radius(), lagrange_points()
//
// Everything is relative to the attracting body, in axes that do not turn. `gm` is the
// gravitational parameter of the pair: G (M + m), or just the big one's when the other is
// small.
//
// Axes. The engine is right-handed and y-up, so elements are measured from a frame's x-z
// plane: north is +y, longitudes are counted from +x, toward -z (counterclockwise seen
// from the north). Elements in astronomers' tables (z-up: ecliptic or equatorial) go in
// unchanged; a vector from such data (x, y, z) is (x, z, -y) here.
//
// Angles are radians, as everywhere.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/sim/frame_tree.hpp>

#include <array>
#include <optional>

namespace plato::sim {

/// plato.OrbitalElements: the classical (Keplerian) elements, at some epoch.
struct OrbitalElements {
    f64 semi_major_axis = 1.0;       ///< m; negative for a hyperbola
    f64 eccentricity = 0.0;          ///< below 1: an ellipse; above: a hyperbola (never exactly 1)
    f64 inclination = 0.0;           ///< of the orbit to the x-z plane, 0 to pi
    f64 ascending_node = 0.0;        ///< longitude at which it crosses that plane going north
    f64 argument_of_periapsis = 0.0; ///< from the ascending node to periapsis
    /// Where on the orbit: 0 at periapsis, growing steadily with time. 2 pi an orbit on an
    /// ellipse; on a hyperbola e sinh H - H.
    f64 mean_anomaly = 0.0;

    /// Finite; a and 1 - e not 0 and of the same sign; e not negative.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const OrbitalElements&) const = default;
};

/// The state at the elements' epoch.
[[nodiscard]] StateVector state_of(const OrbitalElements& elements, f64 gm);
/// The state `since_epoch` seconds after it. No error builds up: each call starts from the
/// elements.
[[nodiscard]] StateVector state_of(const OrbitalElements& elements, f64 gm, f64 since_epoch);
/// The elements of the orbit through `state`. Where an angle has no meaning it is 0: the
/// node of an orbit in the x-z plane, the periapsis of a circle (angles then count from
/// the next one along). Fails for a straight-line orbit and for a parabola, which have no
/// such elements; Conic takes both.
[[nodiscard]] Result<OrbitalElements> elements_of(const StateVector& state, f64 gm);

/// Radians a second of mean anomaly: sqrt(gm / |a|^3).
[[nodiscard]] f64 mean_motion(f64 semi_major_axis, f64 gm) noexcept;
/// Kepler's equation, M = E - e sin E, solved for E. 0 <= e < 1; any M (E stays within pi
/// of it).
[[nodiscard]] f64 eccentric_anomaly(f64 mean_anomaly, f64 eccentricity) noexcept;
/// Its hyperbolic twin, M = e sinh H - H, solved for H. e > 1.
[[nodiscard]] f64 hyperbolic_anomaly(f64 mean_anomaly, f64 eccentricity) noexcept;

/// An orbit through a known state: the path of something only one point mass pulls.
///
/// Times are seconds from that state. Positions come from universal variables (Stumpff
/// functions), so an orbit close to a parabola, or exactly one, is no special case. A
/// straight fall (no sideways speed) works until it reaches the centre, where nothing does.
class Conic {
public:
    Conic() = default;
    Conic(const StateVector& state, f64 gm);

    [[nodiscard]] const StateVector& start() const noexcept { return start_; }
    [[nodiscard]] f64 gm() const noexcept { return gm_; }
    [[nodiscard]] f64 eccentricity() const noexcept { return eccentricity_; }
    /// Whether it comes round again (an ellipse).
    [[nodiscard]] bool closed() const noexcept { return alpha_ > 0.0; }
    /// 1 / the semi-major axis: 0 for a parabola, negative for a hyperbola.
    [[nodiscard]] f64 inverse_semi_major_axis() const noexcept { return alpha_; }
    [[nodiscard]] f64 periapsis() const noexcept { return periapsis_; }
    [[nodiscard]] f64 apoapsis() const noexcept; ///< infinite if it is not closed
    [[nodiscard]] f64 period() const noexcept;   ///< s; infinite if it is not closed
    /// v^2 / 2 - gm / r, J/kg.
    [[nodiscard]] f64 energy() const noexcept { return -0.5 * gm_ * alpha_; }
    /// The speed at distance `radius` (which the orbit must reach).
    [[nodiscard]] f64 speed_at(f64 radius) const noexcept;

    /// The state `time` seconds after (or before) the start.
    [[nodiscard]] StateVector at(f64 time) const;

    /// A point of the path, by its universal anomaly: the parameter that spreads points
    /// evenly round an orbit for drawing (equal steps of eccentric anomaly). 0 at the
    /// start; it grows with time.
    struct Point {
        f64 time = 0.0;
        StateVector state{};
    };
    [[nodiscard]] f64 anomaly_at(f64 time) const;
    [[nodiscard]] Point at_anomaly(f64 anomaly) const;
    /// How far the anomaly goes in one orbit; infinite if it is not closed.
    [[nodiscard]] f64 anomaly_per_orbit() const noexcept;

    enum class Crossing : u8 { Outbound, Inbound };
    /// The first time at or after `from` at which the distance passes `radius` in that
    /// direction. None if it never does.
    [[nodiscard]] std::optional<f64> next_crossing(f64 radius, Crossing direction, f64 from) const;

private:
    StateVector start_{};
    f64 gm_ = 1.0;
    f64 radius_ = 0.0; ///< at the start
    f64 sigma_ = 0.0;  ///< r . v / sqrt(gm) at the start
    f64 alpha_ = 0.0;  ///< 1 / a
    f64 eccentricity_ = 0.0;
    f64 periapsis_ = 0.0;
    f64 since_periapsis_ = 0.0; ///< s, at the start (negative: still falling to it)
};

/// The radius within which a body of `gm` orbiting one of `primary_gm` at semi-major axis
/// `a` is the better centre to reckon from: a (m / M)^(2/5) (Laplace).
[[nodiscard]] f64 sphere_of_influence(f64 semi_major_axis, f64 gm, f64 primary_gm) noexcept;
/// The radius within which it can hold satellites of its own: a (1 - e) (m / 3M)^(1/3).
[[nodiscard]] f64 hill_radius(f64 semi_major_axis, f64 eccentricity, f64 gm,
                              f64 primary_gm) noexcept;

/// L1 to L5 of a body at `secondary` relative to its primary: where something small would
/// keep pace with them. Relative to the primary too. L1 is between the two, L2 beyond the
/// secondary, L3 behind the primary, L4 60 degrees ahead and L5 60 behind. Exact for an
/// eccentric pair as well: the five grow and shrink with it.
[[nodiscard]] std::array<StateVector, 5> lagrange_points(const StateVector& secondary,
                                                         f64 primary_gm, f64 secondary_gm);
/// Whether something at L4 or L5 stays near it: the lighter body must have less than about
/// 1/26 of their mass (Routh). L1, L2 and L3 are never stable.
[[nodiscard]] bool triangular_points_stable(f64 primary_gm, f64 secondary_gm) noexcept;

} // namespace plato::sim
