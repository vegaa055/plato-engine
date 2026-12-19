// Patched conics (ADR 0023): the path of something small among bodies on fixed orbits,
// as a chain of two-body orbits.
//
// Only one body pulls at a time: the one whose sphere of influence (`extent`) the craft is
// in. Where the path crosses into another sphere it goes on as a conic about that body,
// from the same position and velocity.
//
// An approximation: on a flight to the Moon it is within 2% of full N-body gravity until
// it gets there, but a close fly-by multiplies any error, and days after one it is
// only a sketch. Fly such a path with plato.GravitySystem (nbody.hpp) if it must be right.
//
// It is solved, not stepped: no error of its own grows with time, and the path is the same
// however far apart the times it is asked for are. What takes work is looking for moons on
// the way: a path that could meet one is searched from end to end, some tens of steps an
// orbit.
//
//   CelestialSystem system;                                   // a planet and its moon
//   const i32 planet = system.add({.gm = ...}).value();
//   const i32 moon = system.add({.parent = planet, ...}).value();
//   ConicPath path = begin_path(system, planet, state, now);
//   extend_path(system, path, now + 1.0_day);
//   const ConicSegment& then = path.at(now + 1.0_h);          // about which body
//   then.at(now + 1.0_h);                                     // the state, relative to it
//
// A craft enters a sphere at its extent and leaves it at FrameTree::leave_factor extents,
// the rule reference frames use, so one on the edge does not flicker between two.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/sim/frame_tree.hpp>
#include <plato/sim/orbit.hpp>

#include <vector>

namespace plato::sim {

/// A body that pulls, on a fixed orbit about its parent.
struct CelestialBody {
    i32 parent = -1;  ///< index in its system, or -1: a root, which stays where it is
    f64 gm = 0.0;     ///< m^3/s^2
    f64 radius = 0.0; ///< of its surface, m: a path that comes down to it ends. 0: a point
    f64 extent = 0.0; ///< its sphere of influence, m. 0: never entered or left
    dquat orientation{1.0, 0.0, 0.0, 0.0}; ///< its axes in its parent's; they do not turn
    OrbitalElements orbit{};               ///< about its parent, in the parent's axes
    f64 orbit_gm = 0.0;                    ///< of the pair: usually the parent's and its own
    f64 epoch = 0.0;                       ///< s: the time of the orbit's mean anomaly

    bool operator==(const CelestialBody&) const = default;
};

class CelestialSystem {
public:
    /// Adds a body and gives its index; its parent must be in already. Fails on a bad
    /// parent or orbit, a gm not above 0, or a negative size.
    Result<i32> add(const CelestialBody& body);

    [[nodiscard]] const std::vector<CelestialBody>& bodies() const noexcept { return bodies_; }
    [[nodiscard]] const CelestialBody& body(i32 index) const;
    [[nodiscard]] i32 root_of(i32 index) const;

    /// A body relative to its parent, in the parent's axes; a root is at rest at 0.
    [[nodiscard]] StateVector state(i32 index, f64 time) const;
    /// Something measured relative to `from`, relative to `to` (of the same root) at
    /// `time`. Goes no further up than the body both are under, so near bodies far from
    /// their root stay exact.
    [[nodiscard]] StateVector convert(const StateVector& state, i32 from, i32 to, f64 time) const;
    /// `from`'s axes in `to`'s.
    [[nodiscard]] dquat orientation(i32 from, i32 to) const;

    bool operator==(const CelestialSystem&) const = default;

private:
    [[nodiscard]] i32 common_ancestor(i32 a, i32 b) const;

    std::vector<CelestialBody> bodies_;
};

enum class SegmentEnd : u8 {
    Open,   ///< as far as it has been worked out
    Enters, ///< the sphere of influence of `next`, a child of its body
    Leaves, ///< its body's sphere, for `next`, the body's parent
    Impact, ///< its body's surface: the path ends
};

/// A stretch of a path about one body.
struct ConicSegment {
    i32 body = 0;
    f64 start = 0.0; ///< s; the orbit's times count from here
    f64 end = 0.0;
    f64 searched = 0.0; ///< s; no child's sphere is entered before this (extend_path)
    Conic orbit{};      ///< relative to the body, in its axes
    SegmentEnd ending = SegmentEnd::Open;
    i32 next = -1; ///< the body of the segment after it; -1: none

    [[nodiscard]] StateVector at(f64 time) const { return orbit.at(time - start); }
};

struct ConicPath {
    std::vector<ConicSegment> segments; ///< in time order, each starting where one ended

    [[nodiscard]] bool empty() const noexcept { return segments.empty(); }
    [[nodiscard]] f64 end() const { return segments.back().end; }
    /// Whether it ends at a surface, so no later than end().
    [[nodiscard]] bool impacts() const {
        return !empty() && segments.back().ending == SegmentEnd::Impact;
    }
    /// The segment something is on at `time` (the first or last for a time outside the
    /// path). The later of two at the moment between them.
    [[nodiscard]] const ConicSegment& at(f64 time) const;
    /// Drops the segments that ended by `time`, but never the last.
    void forget_before(f64 time);
};

/// A path from `state` (relative to `body`, in its axes) at `time`; extend_path() works it
/// out.
[[nodiscard]] ConicPath begin_path(const CelestialSystem& system, i32 body,
                                   const StateVector& state, f64 time);
/// Works a path out as far as `until`, or to its impact, or until it has `max_segments`.
/// What is there already is kept: many short calls build the path one long call does,
/// bit for bit, so a craft flies the same path at any time warp.
void extend_path(const CelestialSystem& system, ConicPath& path, f64 until,
                 usize max_segments = 64);

} // namespace plato::sim
