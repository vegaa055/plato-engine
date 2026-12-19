// FixedStepClock: turns variable real frame times into whole, fixed simulation ticks.
//
// The simulation advances in ticks of tick_seconds(). Real time only decides *how many*
// run in a frame (zero, one or several). The leftover fraction of a tick is alpha(): the
// renderer blends the previous and current simulation states by it, so motion looks
// smooth at any frame rate. ("Fix Your Timestep", G. Fiedler.)
//
//   const FrameTicks ticks = clock.advance(real_dt);
//   for (u32 i = 0; i < ticks.count; ++i) simulate(ticks.time(i), ticks.dt());
//   render(clock.alpha());
//
// Time warp (ADR 0024). A time scale up to `warp_after` runs more ticks. Beyond it there
// are no more, but longer ones: each spans `stride` tick lengths, a whole number, so
// simulated time is still a count of tick lengths and never drifts. The stride follows
// from the time scale and the limit alone, never from how fast the computer is.
//
//   time scale    1     4     8    400     (warp_after 4, 60 ticks per second)
//   ticks / s    60   240   240    240
//   stride        1     1     2    100
//
// What cannot take long ticks sets a limit (limit_tick()): the clock then runs at the
// scale that fits, running_scale(), and drops nothing.
//
// Protection against the "spiral of death": a frame longer than max_frame_seconds is
// clamped, and at most max_ticks_per_frame run per frame. Time that cannot be caught up
// is dropped (the simulation runs slower than asked) and counted in dropped_seconds().
//
// The clock never reads a clock itself: callers pass elapsed time in. That keeps it
// deterministic and testable.
#pragma once

#include <plato/core/types.hpp>

#include <limits>

namespace plato {

struct FixedStepConfig {
    f64 tick_rate = 60.0;         ///< Normal-length ticks per simulated second.
    u32 max_ticks_per_frame = 8;  ///< Beyond this, time is dropped.
    f64 max_frame_seconds = 0.25; ///< Longer real frames (breakpoints, window drags) are clamped.
    f64 warp_after = 4.0;         ///< Time scales above this lengthen ticks. At least 1.
};

/// The ticks to run this frame: numbers first .. first + count - 1, all equally long.
struct FrameTicks {
    u64 first = 0;
    u32 count = 0;
    u64 start = 0;  ///< Simulated time when the first begins, in tick lengths.
    u64 stride = 1; ///< Tick lengths each one spans.
    f64 tick_seconds = 0.0;

    /// Each one's length, s.
    [[nodiscard]] f64 dt() const noexcept { return static_cast<f64>(stride) * tick_seconds; }
    /// Simulated time at the start of the `i`th of them, s.
    [[nodiscard]] f64 time(u32 i) const noexcept {
        return static_cast<f64>(start + stride * i) * tick_seconds;
    }
};

class FixedStepClock {
public:
    static constexpr u32 no_limit = std::numeric_limits<u32>::max();

    explicit FixedStepClock(const FixedStepConfig& config = {});

    /// Feed `real_seconds` of elapsed real time. Returns the ticks to run now.
    /// `tick_limit` caps this frame's ticks without dropping time (it stays owed).
    FrameTicks advance(f64 real_seconds, u32 tick_limit = no_limit) noexcept;

    /// Run exactly `count` ticks, ignoring real time and pause, each stride() long.
    /// For headless batch runs that go as fast as possible.
    FrameTicks force_ticks(u32 count) noexcept;

    void set_paused(bool paused) noexcept;
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    /// While paused, run exactly one tick on the next advance(), of the normal length
    /// whatever the time scale.
    void step_once() noexcept { step_requested_ = true; }

    /// Simulated seconds per real second asked for (2 = double speed). Must be >= 0.
    void set_time_scale(f64 scale) noexcept;
    [[nodiscard]] f64 time_scale() const noexcept { return time_scale_; }
    /// The longest tick the simulation can take now, s; infinity: any. Ticks are never
    /// made shorter than the normal length.
    void limit_tick(f64 seconds) noexcept;
    /// Tick lengths each tick now spans.
    [[nodiscard]] u64 stride() const noexcept;
    /// The time scale it runs at: time_scale(), or less if the limit holds it back.
    [[nodiscard]] f64 running_scale() const noexcept;
    [[nodiscard]] bool limited() const noexcept { return running_scale() < time_scale_; }

    /// The normal tick length, s.
    [[nodiscard]] f64 tick_seconds() const noexcept { return dt_; }
    [[nodiscard]] f64 tick_rate() const noexcept { return config_.tick_rate; }
    /// Ticks run so far, of any length.
    [[nodiscard]] u64 tick_count() const noexcept { return tick_count_; }
    /// Simulated time after all ticks so far. Computed as a count of tick lengths times
    /// dt, so it never drifts.
    [[nodiscard]] f64 sim_time() const noexcept { return static_cast<f64>(elapsed_) * dt_; }
    /// Sets the simulated time, to the nearest whole tick length (0 or more): for a world
    /// loaded from a file. Tick numbers go on counting.
    void set_sim_time(f64 seconds) noexcept;
    /// How far real time has moved into the next tick, 0..1.
    [[nodiscard]] f64 alpha() const noexcept;
    /// Simulated seconds skipped because frames were too slow.
    [[nodiscard]] f64 dropped_seconds() const noexcept { return dropped_seconds_; }

private:
    [[nodiscard]] u64 wanted_stride() const noexcept;
    [[nodiscard]] FrameTicks take(u32 count, u64 stride) noexcept;

    FixedStepConfig config_;
    f64 dt_;
    f64 accumulator_ = 0.0;      ///< Simulated seconds owed but not yet ticked.
    u64 accumulator_stride_ = 1; ///< The stride accumulator_ was gathered at.
    u64 stride_limit_ = max_stride;
    u64 elapsed_ = 0; ///< Simulated time, in tick lengths.
    u64 tick_count_ = 0;
    f64 time_scale_ = 1.0;
    f64 dropped_seconds_ = 0.0;
    bool paused_ = false;
    bool step_requested_ = false;

    /// Two thousand years in a 60 Hz tick: far past any use, far from overflow.
    static constexpr u64 max_stride = u64{1} << 42;
};

} // namespace plato
