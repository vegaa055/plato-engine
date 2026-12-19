#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>
#include <plato/runtime/main_loop.hpp>

#include <algorithm>
#include <variant>

namespace plato {
namespace {

constexpr f64 stats_interval_seconds = 0.5;

} // namespace

MainLoop::MainLoop(Platform& platform, const MainLoopConfig& config)
    : platform_(platform)
    , config_(config)
    , clock_(config.step) {}

RunSummary MainLoop::run(Application& app) {
    quit_requested_ = false;
    const Stopwatch run_timer;
    Stopwatch frame_timer;
    RunSummary summary;
    u64 tick_lengths = 0;

    while (!quit_requested_) {
        const f64 real_dt = frame_timer.lap_seconds();
        const Stopwatch work_timer;

        const auto events = [&] {
            PLATO_PROFILE_ZONE("Poll events");
            return platform_.poll_events();
        }();
        handle_events(events);
        if (quit_requested_) {
            break;
        }

        Frame frame{.loop = *this,
                    .index = summary.frames,
                    .real_dt = real_dt,
                    .alpha = clock_.alpha(),
                    .events = events,
                    .input = platform_.input()};
        {
            PLATO_PROFILE_ZONE("Update");
            app.update(frame);
        }
        if (quit_requested_) {
            break;
        }

        const FrameTicks ticks = next_ticks(real_dt);
        const Stopwatch tick_timer;
        for (u32 i = 0; i < ticks.count; ++i) {
            PLATO_PROFILE_ZONE("Simulate");
            app.simulate(Tick{.index = ticks.first + i,
                              .dt = ticks.dt(),
                              .time = ticks.time(i),
                              .normal_dt = ticks.tick_seconds});
        }
        const f64 tick_seconds = tick_timer.elapsed_seconds();
        summary.ticks += ticks.count;
        tick_lengths += ticks.stride * ticks.count;

        if (!headless() && !minimized_) {
            PLATO_PROFILE_ZONE("Render");
            frame.alpha = clock_.alpha();
            app.render(frame);
        }

        ++summary.frames;
        update_stats(real_dt, work_timer.elapsed_seconds(), ticks, tick_seconds);

        if ((config_.max_frames != 0 && summary.frames >= config_.max_frames) ||
            (config_.max_ticks != 0 && clock_.tick_count() >= config_.max_ticks)) {
            break;
        }

        // Sleep until the next frame is due, measured from the start of this frame.
        {
            PLATO_PROFILE_ZONE("Frame pacing sleep");
            sleep_precise(target_frame_seconds() - frame_timer.elapsed_seconds());
        }
        PLATO_PROFILE_FRAME();
    }

    summary.sim_seconds = static_cast<f64>(tick_lengths) * clock_.tick_seconds();
    summary.real_seconds = run_timer.elapsed_seconds();
    return summary;
}

void MainLoop::handle_events(std::span<const PlatformEvent> events) noexcept {
    for (const PlatformEvent& event : events) {
        if (std::holds_alternative<QuitEvent>(event)) {
            quit_requested_ = true;
        } else if (const auto* window = std::get_if<WindowEvent>(&event)) {
            switch (window->type) {
            case WindowEventType::CloseRequested:
                quit_requested_ = quit_requested_ || config_.quit_on_window_close;
                break;
            case WindowEventType::Minimized: minimized_ = true; break;
            case WindowEventType::Restored: minimized_ = false; break;
            default: break;
            }
        }
    }
}

FrameTicks MainLoop::next_ticks(f64 real_dt) noexcept {
    u32 limit = FixedStepClock::no_limit;
    if (config_.max_ticks != 0) {
        const u64 remaining =
            config_.max_ticks > clock_.tick_count() ? config_.max_ticks - clock_.tick_count() : 0;
        limit = static_cast<u32>(std::min<u64>(remaining, FixedStepClock::no_limit));
    }

    if (headless() && config_.headless_pacing == HeadlessPacing::AsFastAsPossible) {
        if (clock_.paused()) {
            return clock_.advance(0.0, limit); // honours single steps
        }
        return clock_.force_ticks(std::min(config_.headless_batch_ticks, limit));
    }
    return clock_.advance(real_dt, limit);
}

f64 MainLoop::target_frame_seconds() const noexcept {
    if (headless()) {
        if (config_.headless_pacing == HeadlessPacing::AsFastAsPossible && !clock_.paused()) {
            return 0.0;
        }
        // Real-time headless: wake once per tick so ticks are spread evenly.
        return clock_.tick_seconds();
    }
    const f64 rate = minimized_ ? config_.minimized_frame_rate : config_.max_frame_rate;
    return rate > 0.0 ? 1.0 / rate : 0.0;
}

void MainLoop::update_stats(f64 real_dt, f64 work_seconds, const FrameTicks& ticks,
                            f64 tick_seconds) noexcept {
    window_.real_seconds += real_dt;
    window_.work_seconds += work_seconds;
    window_.tick_seconds += tick_seconds;
    window_.frames += 1;
    window_.ticks += ticks.count;
    window_.sim_seconds += ticks.dt() * ticks.count;

    if (window_.real_seconds < stats_interval_seconds) {
        return;
    }
    const auto frames = static_cast<f64>(window_.frames);
    stats_.frames_per_second = frames / window_.real_seconds;
    stats_.ticks_per_second = static_cast<f64>(window_.ticks) / window_.real_seconds;
    stats_.time_scale = window_.sim_seconds / window_.real_seconds;
    stats_.frame_work_ms = 1000.0 * window_.work_seconds / frames;
    stats_.tick_ms =
        window_.ticks > 0 ? 1000.0 * window_.tick_seconds / static_cast<f64>(window_.ticks) : 0.0;
    window_ = {};
}

} // namespace plato
