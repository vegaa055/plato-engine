// The main loop: one variable-rate frame loop driving a fixed-step simulation.
//
// Each frame:
//   1. pump OS events                    (platform)
//   2. app.update(frame)                 once: read input, queue commands, control the clock
//   3. app.simulate(tick) x 0..N         fixed dt (longer at high time warp), deterministic
//   4. app.render(frame)                 once, with frame.alpha for interpolation
//                                        (skipped when headless or minimized)
//   5. pace the frame                    sleep until the next frame is due
//
// The simulation sees only ticks and whatever update() handed it. Input edges
// ("pressed this frame") must not be read from simulate(): a frame can run zero or
// several ticks, so an edge would be missed or seen twice. update() turns edges into
// commands; the next tick consumes them exactly once. Held inputs (thrust axes) are
// sampled into a controls struct that every tick reads.
//
// Headless mode runs without rendering, either as fast as possible (batch runs,
// tests) or paced to real time.
#pragma once

#include <plato/core/fixed_step.hpp>
#include <plato/core/types.hpp>
#include <plato/platform/input.hpp>
#include <plato/platform/platform.hpp>

#include <span>

namespace plato {

class MainLoop;

enum class LoopMode : u8 {
    Windowed, ///< update + simulate + render, paced to max_frame_rate.
    Headless, ///< update + simulate only.
};

enum class HeadlessPacing : u8 {
    AsFastAsPossible, ///< Ticks run back to back in batches of headless_batch_ticks.
    RealTime,         ///< One simulated second per real second (times the time scale).
};

struct MainLoopConfig {
    FixedStepConfig step{};
    LoopMode mode = LoopMode::Windowed;
    HeadlessPacing headless_pacing = HeadlessPacing::AsFastAsPossible;
    u32 headless_batch_ticks = 64; ///< Ticks per frame when running as fast as possible.
    f64 max_frame_rate = 240.0;    ///< Frame cap when not headless-fast; 0 = uncapped.
    f64 minimized_frame_rate = 20.0;
    bool quit_on_window_close = true;
    u64 max_frames = 0; ///< Stop after this many frames (0 = no limit).
    u64 max_ticks = 0;  ///< Stop once the clock reaches this many ticks (0 = no limit).
};

/// Per-frame context for update() and render().
struct Frame {
    MainLoop& loop; ///< Control: request_quit(), clock() (pause, step, time scale).
    u64 index;      ///< Frame number, from 0.
    f64 real_dt;    ///< Real seconds since the previous frame.
    f64 alpha;      ///< In render(): blend factor between the last two sim states.
    std::span<const PlatformEvent> events;
    const InputState& input;
};

/// One fixed simulation step.
struct Tick {
    u64 index;     ///< Tick number, from 0.
    f64 dt;        ///< Its length, s: normal_dt, or a whole multiple of it at high warp.
    f64 time;      ///< Simulated time at its *start*.
    f64 normal_dt; ///< 1 / tick rate.
};

class Application {
public:
    Application() = default;
    virtual ~Application() = default;
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
    Application(Application&&) = delete;
    Application& operator=(Application&&) = delete;

    /// Once per frame, after OS events and before simulation. The place to tell the clock
    /// the longest tick the simulation can take (FixedStepClock::limit_tick).
    virtual void update(const Frame& /*frame*/) {}
    /// Once per fixed tick. Deterministic: depends only on prior state and commands.
    virtual void simulate(const Tick& tick) = 0;
    /// Once per frame after simulation, unless headless or minimized.
    virtual void render(const Frame& /*frame*/) {}
};

/// Rolling performance numbers, refreshed about twice a second.
struct LoopStats {
    f64 frames_per_second = 0.0;
    f64 ticks_per_second = 0.0;
    f64 time_scale = 0.0;    ///< Simulated seconds per real second, as achieved.
    f64 frame_work_ms = 0.0; ///< Average time spent in a frame, excluding the pacing sleep.
    f64 tick_ms = 0.0;       ///< Average time spent in one simulate() call.
};

/// What a finished run did.
struct RunSummary {
    u64 frames = 0;
    u64 ticks = 0;
    f64 sim_seconds = 0.0;
    f64 real_seconds = 0.0;
};

class MainLoop {
public:
    explicit MainLoop(Platform& platform, const MainLoopConfig& config = {});

    /// Runs until a quit request, a window close (if configured), or a frame/tick limit.
    RunSummary run(Application& app);

    /// Finish the current frame, then stop.
    void request_quit() noexcept { quit_requested_ = true; }

    [[nodiscard]] FixedStepClock& clock() noexcept { return clock_; }
    [[nodiscard]] const FixedStepClock& clock() const noexcept { return clock_; }
    [[nodiscard]] const LoopStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const MainLoopConfig& config() const noexcept { return config_; }
    [[nodiscard]] bool headless() const noexcept { return config_.mode == LoopMode::Headless; }

private:
    void handle_events(std::span<const PlatformEvent> events) noexcept;
    [[nodiscard]] FrameTicks next_ticks(f64 real_dt) noexcept;
    [[nodiscard]] f64 target_frame_seconds() const noexcept;
    void update_stats(f64 real_dt, f64 work_seconds, const FrameTicks& ticks,
                      f64 tick_seconds) noexcept;

    Platform& platform_;
    MainLoopConfig config_;
    FixedStepClock clock_;
    LoopStats stats_;
    bool quit_requested_ = false;
    bool minimized_ = false;

    struct StatsWindow {
        f64 real_seconds = 0.0;
        f64 work_seconds = 0.0;
        f64 tick_seconds = 0.0;
        f64 sim_seconds = 0.0;
        u64 frames = 0;
        u64 ticks = 0;
    } window_;
};

} // namespace plato
