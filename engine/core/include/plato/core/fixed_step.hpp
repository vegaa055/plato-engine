// FixedStepClock: turns variable real frame times into whole, fixed simulation ticks.
//
// The simulation always advances by exactly tick_seconds(). Real time only decides
// *how many* ticks run in a frame (zero, one or several). The leftover fraction of a
// tick is alpha(): the renderer blends the previous and current simulation states by
// it, so motion looks smooth at any frame rate. ("Fix Your Timestep", G. Fiedler.)
//
//   const FrameTicks ticks = clock.advance(real_dt);
//   for (u32 i = 0; i < ticks.count; ++i) simulate(ticks.first + i, clock.tick_seconds());
//   render(clock.alpha());
//
// Protection against the "spiral of death": a frame longer than max_frame_seconds is
// clamped, and at most max_ticks_per_frame run per frame. Time that cannot be caught up
// is dropped (the simulation runs slower than real time) and counted in dropped_seconds().
//
// The clock never reads a clock itself: callers pass elapsed time in. That keeps it
// deterministic and testable.
#pragma once

#include <plato/core/types.hpp>

#include <limits>

namespace plato {

struct FixedStepConfig {
    f64 tick_rate = 60.0;         ///< Simulation ticks per simulated second.
    u32 max_ticks_per_frame = 8;  ///< Beyond this, time is dropped.
    f64 max_frame_seconds = 0.25; ///< Longer real frames (breakpoints, window drags) are clamped.
};

/// The ticks to run this frame: indices first .. first + count - 1.
struct FrameTicks {
    u64 first = 0;
    u32 count = 0;
};

class FixedStepClock {
public:
    static constexpr u32 no_limit = std::numeric_limits<u32>::max();

    explicit FixedStepClock(const FixedStepConfig& config = {});

    /// Feed `real_seconds` of elapsed real time. Returns the ticks to run now.
    /// `tick_limit` caps this frame's ticks without dropping time (it stays owed).
    FrameTicks advance(f64 real_seconds, u32 tick_limit = no_limit) noexcept;

    /// Run exactly `count` ticks, ignoring real time, pause and time scale.
    /// For headless batch runs that go as fast as possible.
    FrameTicks force_ticks(u32 count) noexcept;

    void set_paused(bool paused) noexcept;
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    /// While paused, run exactly one tick on the next advance().
    void step_once() noexcept { step_requested_ = true; }

    /// Simulated seconds per real second (2 = double speed). Must be >= 0.
    void set_time_scale(f64 scale) noexcept;
    [[nodiscard]] f64 time_scale() const noexcept { return time_scale_; }

    [[nodiscard]] f64 tick_seconds() const noexcept { return dt_; }
    [[nodiscard]] f64 tick_rate() const noexcept { return config_.tick_rate; }
    [[nodiscard]] u64 tick_count() const noexcept { return tick_count_; }
    /// Simulated time after all ticks so far. Computed as count * dt, so it never drifts.
    [[nodiscard]] f64 sim_time() const noexcept { return static_cast<f64>(tick_count_) * dt_; }
    /// How far real time has moved into the next tick, 0..1.
    [[nodiscard]] f64 alpha() const noexcept;
    /// Simulated seconds skipped because frames were too slow.
    [[nodiscard]] f64 dropped_seconds() const noexcept { return dropped_seconds_; }

private:
    FixedStepConfig config_;
    f64 dt_;
    f64 accumulator_ = 0.0; ///< Simulated seconds owed but not yet ticked.
    u64 tick_count_ = 0;
    f64 time_scale_ = 1.0;
    f64 dropped_seconds_ = 0.0;
    bool paused_ = false;
    bool step_requested_ = false;
};

} // namespace plato
