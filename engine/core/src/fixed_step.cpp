#include <plato/core/assert.hpp>
#include <plato/core/fixed_step.hpp>

#include <algorithm>
#include <cmath>

namespace plato {

FixedStepClock::FixedStepClock(const FixedStepConfig& config)
    : config_(config)
    , dt_(1.0 / config.tick_rate) {
    PLATO_VERIFY(config.tick_rate > 0.0, "tick rate must be positive, got {}", config.tick_rate);
    PLATO_VERIFY(config.max_ticks_per_frame > 0, "max_ticks_per_frame must be at least 1");
}

FrameTicks FixedStepClock::advance(f64 real_seconds, u32 tick_limit) noexcept {
    FrameTicks ticks{.first = tick_count_, .count = 0};
    if (tick_limit == 0) {
        return ticks;
    }

    f64 elapsed = std::max(real_seconds, 0.0);
    if (elapsed > config_.max_frame_seconds) {
        if (!paused_) {
            dropped_seconds_ += (elapsed - config_.max_frame_seconds) * time_scale_;
        }
        elapsed = config_.max_frame_seconds;
    }

    if (paused_) {
        if (step_requested_) {
            step_requested_ = false;
            ticks.count = 1;
            ++tick_count_;
        }
        return ticks;
    }

    accumulator_ += elapsed * time_scale_;
    const auto due = static_cast<u64>(std::floor(accumulator_ / dt_));
    const u64 overload_cap = config_.max_ticks_per_frame;
    const u64 count = std::min({due, overload_cap, u64{tick_limit}});
    accumulator_ -= static_cast<f64>(count) * dt_;

    if (due > overload_cap && count == overload_cap) {
        // Too far behind to catch up: drop whole owed ticks, keep the fraction for alpha.
        const f64 fraction = std::fmod(accumulator_, dt_);
        dropped_seconds_ += accumulator_ - fraction;
        accumulator_ = fraction;
    }

    ticks.count = static_cast<u32>(count);
    tick_count_ += count;
    return ticks;
}

FrameTicks FixedStepClock::force_ticks(u32 count) noexcept {
    const FrameTicks ticks{.first = tick_count_, .count = count};
    tick_count_ += count;
    return ticks;
}

void FixedStepClock::set_paused(bool paused) noexcept {
    paused_ = paused;
    if (!paused) {
        step_requested_ = false;
    }
}

void FixedStepClock::set_time_scale(f64 scale) noexcept {
    PLATO_ASSERT(scale >= 0.0, "time scale must be >= 0, got {}", scale);
    time_scale_ = std::max(scale, 0.0);
}

f64 FixedStepClock::alpha() const noexcept {
    return std::clamp(accumulator_ / dt_, 0.0, 1.0);
}

} // namespace plato
