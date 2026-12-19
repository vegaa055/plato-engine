#include <plato/core/assert.hpp>
#include <plato/sim/patched_conics.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>

namespace plato::sim {

namespace {

/// How near a sphere (in its extents) counts as at it.
constexpr f64 arrival = 1e-10;

/// How long, at the least, until the craft on `segment` can be within `child`'s extent, from
/// `time`: 0 if it is, infinity if it never can.
f64 time_to_meet(const CelestialSystem& system, const ConicSegment& segment, i32 child, f64 time) {
    constexpr f64 never = std::numeric_limits<f64>::infinity();
    const CelestialBody& body = system.body(child);
    const Conic& craft = segment.orbit;
    const f64 a = body.orbit.semi_major_axis;
    const f64 e = body.orbit.eccentricity;
    const f64 nearest = a * (1.0 - e);
    const f64 furthest = e < 1.0 ? a * (1.0 + e) : never;
    if (craft.apoapsis() < nearest - body.extent || craft.periapsis() > furthest + body.extent) {
        return never; // the two orbits keep clear of each other
    }
    const dvec3 at = segment.at(time).position;
    const f64 gap = glm::length(at - system.state(child, time).position) - body.extent;
    if (!std::isfinite(gap)) {
        return never;
    }
    if (gap <= arrival * body.extent) {
        return 0.0;
    }
    const f64 child_speed = std::sqrt(body.orbit_gm * (2.0 / nearest - 1.0 / a)); // at its most
    // Until the craft has fallen to half its distance it goes no faster than it would there.
    const f64 r = glm::length(at);
    const f64 low = std::max(craft.periapsis(), 0.5 * r);
    const f64 speed = craft.speed_at(low);
    const f64 step = gap / (speed + child_speed);
    return low > craft.periapsis() ? std::min(step, 0.5 * r / speed) : step;
}

/// The first child whose sphere the craft on `segment` enters before `until`, and when.
/// Never misses one: each step is no longer than the two could take to meet. The steps
/// start at the segment's start and go on from `searched`, wherever `until` was before:
/// the answer is the same, bit for bit, however many calls it takes to reach it.
struct Entry {
    i32 child = -1;
    f64 time = 0.0;
};
std::optional<Entry> next_entry(const CelestialSystem& system, ConicSegment& segment, f64 until) {
    const i32 count = static_cast<i32>(system.bodies().size());
    while (segment.searched < until) {
        f64 step = std::numeric_limits<f64>::infinity();
        i32 nearest = -1;
        for (i32 child = segment.body + 1; child < count; ++child) {
            if (system.body(child).parent == segment.body && system.body(child).extent > 0.0) {
                const f64 time = time_to_meet(system, segment, child, segment.searched);
                if (time < step) {
                    step = time;
                    nearest = child;
                }
            }
        }
        if (nearest < 0) {
            return std::nullopt; // none it can meet
        }
        if (!(segment.searched + step > segment.searched)) {
            // There, or as near as the clock can tell.
            return Entry{.child = nearest, .time = segment.searched};
        }
        segment.searched += step;
    }
    return std::nullopt;
}

/// When the craft is down at its body's surface.
std::optional<f64> time_of_impact(const ConicSegment& segment, f64 radius) {
    if (!(radius > 0.0)) {
        return std::nullopt;
    }
    const Conic& orbit = segment.orbit;
    const StateVector now = segment.at(segment.start);
    const bool climbing = glm::dot(now.position, now.velocity) > 0.0 && orbit.apoapsis() > radius;
    if (glm::length(now.position) <= radius && !climbing) {
        return segment.start;
    }
    const auto crossing = orbit.next_crossing(radius, Conic::Crossing::Inbound, 0.0);
    return crossing ? std::optional(*crossing + segment.start) : std::nullopt;
}

/// When it is out of its body's sphere.
std::optional<f64> time_of_leaving(const ConicSegment& segment, f64 radius) {
    if (glm::length(segment.at(segment.start).position) >= radius) {
        return segment.start;
    }
    const auto crossing = segment.orbit.next_crossing(radius, Conic::Crossing::Outbound, 0.0);
    return crossing ? std::optional(*crossing + segment.start) : std::nullopt;
}

} // namespace

// --- CelestialSystem -------------------------------------------------------------------

Result<i32> CelestialSystem::add(const CelestialBody& body) {
    if (body.parent < -1 || body.parent >= static_cast<i32>(bodies_.size())) {
        return fail(ErrorCode::InvalidArgument, "a celestial body's parent must be added first");
    }
    if (!(body.gm > 0.0) || !std::isfinite(body.gm)) {
        return fail(ErrorCode::InvalidArgument, "a celestial body's gm must be above 0, not {}",
                    body.gm);
    }
    if (!(body.radius >= 0.0) || !(body.extent >= 0.0)) {
        return fail(ErrorCode::InvalidArgument,
                    "a celestial body's radius and extent must be 0 or more");
    }
    if (body.parent >= 0) {
        if (auto valid = body.orbit.validate(); !valid) {
            return std::unexpected(std::move(valid.error()));
        }
        if (!(body.orbit_gm > 0.0) || !std::isfinite(body.orbit_gm)) {
            return fail(ErrorCode::InvalidArgument,
                        "a celestial body's orbit_gm must be above 0, not {}", body.orbit_gm);
        }
    }
    bodies_.push_back(body);
    // Rounded in a file, it would stretch everything it turns.
    bodies_.back().orientation = glm::normalize(body.orientation);
    return static_cast<i32>(bodies_.size()) - 1;
}

const CelestialBody& CelestialSystem::body(i32 index) const {
    PLATO_ASSERT(index >= 0 && static_cast<usize>(index) < bodies_.size(),
                 "no such celestial body");
    return bodies_[static_cast<usize>(index)];
}

i32 CelestialSystem::root_of(i32 index) const {
    while (body(index).parent >= 0) {
        index = body(index).parent;
    }
    return index;
}

StateVector CelestialSystem::state(i32 index, f64 time) const {
    const CelestialBody& of = body(index);
    return of.parent < 0 ? StateVector{} : state_of(of.orbit, of.orbit_gm, time - of.epoch);
}

i32 CelestialSystem::common_ancestor(i32 a, i32 b) const {
    // Parents come before children: the higher index is never the other's ancestor.
    while (a != b) {
        i32& later = a > b ? a : b;
        later = body(later).parent;
        PLATO_ASSERT(later >= 0, "the two bodies have different roots");
    }
    return a;
}

StateVector CelestialSystem::convert(const StateVector& state, i32 from, i32 to, f64 time) const {
    const i32 meeting = common_ancestor(from, to);
    // Up from `from`, and `to`'s own place seen from the same body.
    const auto lifted = [this, meeting, time](StateVector at, i32 index) {
        for (; index != meeting; index = body(index).parent) {
            const StateVector own = this->state(index, time);
            const dquat& turn = body(index).orientation;
            at = {.position = own.position + turn * at.position,
                  .velocity = own.velocity + turn * at.velocity};
        }
        return at;
    };
    const StateVector at = lifted(state, from);
    const StateVector origin = lifted({}, to);
    const dquat back = orientation(meeting, to);
    return {.position = back * (at.position - origin.position),
            .velocity = back * (at.velocity - origin.velocity)};
}

dquat CelestialSystem::orientation(i32 from, i32 to) const {
    const i32 meeting = common_ancestor(from, to);
    const auto lifted = [this, meeting](i32 index) {
        dquat axes(1.0, 0.0, 0.0, 0.0);
        for (; index != meeting; index = body(index).parent) {
            axes = body(index).orientation * axes;
        }
        return axes;
    };
    return glm::conjugate(lifted(to)) * lifted(from);
}

// --- ConicPath -------------------------------------------------------------------------

const ConicSegment& ConicPath::at(f64 time) const {
    PLATO_ASSERT(!empty(), "a path has at least one segment");
    const auto after = std::ranges::upper_bound(segments, time, {}, &ConicSegment::start);
    return after == segments.begin() ? segments.front() : *std::prev(after);
}

void ConicPath::forget_before(f64 time) {
    if (segments.size() < 2) {
        return;
    }
    const auto last = std::prev(segments.end());
    segments.erase(segments.begin(),
                   std::find_if(segments.begin(), last, [time](const ConicSegment& segment) {
                       return segment.end > time;
                   }));
}

ConicPath begin_path(const CelestialSystem& system, i32 body, const StateVector& state, f64 time) {
    ConicPath path;
    path.segments.push_back({.body = body,
                             .start = time,
                             .end = time,
                             .searched = time,
                             .orbit = Conic(state, system.body(body).gm),
                             .ending = SegmentEnd::Open,
                             .next = -1});
    return path;
}

void extend_path(const CelestialSystem& system, ConicPath& path, f64 until, usize max_segments) {
    while (!path.empty() && path.segments.back().ending == SegmentEnd::Open &&
           path.segments.back().end < until) {
        ConicSegment& last = path.segments.back();
        const CelestialBody& body = system.body(last.body);

        // The first thing to happen, if anything does by then. Each is worked out from the
        // segment's start, not from how far the path had got: see next_entry().
        f64 first = until;
        SegmentEnd ending = SegmentEnd::Open;
        i32 next = -1;
        const auto consider = [&](std::optional<f64> time, SegmentEnd what, i32 where) {
            if (time && *time < first) {
                first = *time;
                ending = what;
                next = where;
            }
        };
        consider(time_of_impact(last, body.radius), SegmentEnd::Impact, -1);
        if (body.parent >= 0 && body.extent > 0.0) {
            consider(time_of_leaving(last, body.extent * FrameTree::leave_factor),
                     SegmentEnd::Leaves, body.parent);
        }
        if (const auto entry = next_entry(system, last, first)) {
            consider(entry->time, SegmentEnd::Enters, entry->child);
        }

        last.end = first;
        if (next >= 0 && path.segments.size() >= max_segments) {
            return; // full: it goes on from here when there is room
        }
        last.ending = ending;
        last.next = next;
        if (next < 0) {
            return; // as far as asked, or down
        }
        const StateVector there = system.convert(last.at(first), last.body, next, first);
        if (!(last.end > last.start)) { // it began inside the other sphere
            path.segments.pop_back();
        }
        path.segments.push_back(begin_path(system, next, there, first).segments.front());
    }
}

} // namespace plato::sim
