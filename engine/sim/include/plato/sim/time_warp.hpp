// Time warp (ADR 0024): the longest tick the simulation can take.
//
// At high time warp ticks get longer (FixedStepClock). Motion that is solved, such as an
// orbit on rails, is exact at any length. Motion that is stepped must take more steps in a
// longer tick, so there is a length past which a tick would hold the program up. Each such
// part of the simulation says what that is, before the clock hands out a frame's ticks:
//
//   WarpLimit limit = gravity_warp_limit(world, clock.tick_seconds());
//   limit.tighten(...);                        // and the next part's
//   clock.limit_tick(limit.longest_tick);
//
// A limit is worked out from the work to be done (bodies, sources, steps), never from how
// long it took: the same world gives the same limits on any machine.
#pragma once

#include <plato/core/types.hpp>

#include <limits>
#include <string>

namespace plato::sim {

struct WarpLimit {
    f64 longest_tick = std::numeric_limits<f64>::infinity(); ///< s
    std::string what; ///< whose limit it is, for people; empty: there is none

    /// Takes `other` if it is the shorter.
    void tighten(const WarpLimit& other) {
        if (other.longest_tick < longest_tick) {
            *this = other;
        }
    }
};

} // namespace plato::sim
