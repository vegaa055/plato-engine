#include <plato/core/assert.hpp>
#include <plato/core/fixed_step.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace plato {

FixedStepClock::FixedStepClock(const FixedStepConfig& config)
    : config_(config)
    , dt_(1.0 / config.tick_rate) {
    PLATO_VERIFY(config.tick_rate > 0.0, "tick rate must be positive, got {}", config.tick_rate);
    PLATO_VERIFY(config.max_ticks_per_frame > 0, "max_ticks_per_frame must be at least 1");
    PLATO_VERIFY(config.warp_after >= 1.0, "warp_after must be at least 1, got {}",
                 config.warp_after);
}

u64 FixedStepClock::wanted_stride() const noexcept {
    // The least that keeps the ticks per second at or under warp_after times the rate. The
    // sliver off keeps a scale that is a whole multiple of it from rounding up.
    const f64 strides = std::ceil(time_scale_ / config_.warp_after * (1.0 - 1e-12));
    return static_cast<u64>(std::clamp(strides, 1.0, static_cast<f64>(max_stride)));
}

u64 FixedStepClock::stride() const noexcept {
    return std::min(wanted_stride(), stride_limit_);
}

f64 FixedStepClock::running_scale() const noexcept {
    return std::min(time_scale_, static_cast<f64>(stride()) * config_.warp_after);
}

void FixedStepClock::limit_tick(f64 seconds) noexcept {
    // A hair over, so that a limit of exactly n tick lengths allows n.
    const f64 strides = std::floor(seconds / dt_ * (1.0 + 1e-12));
    stride_limit_ = strides >= static_cast<f64>(max_stride) ? max_stride
                    : strides >= 1.0                        ? static_cast<u64>(strides)
                                                            : 1; // NaN too
}

void FixedStepClock::set_sim_time(f64 seconds) noexcept {
    PLATO_ASSERT(seconds >= 0.0 && std::isfinite(seconds), "simulated time must be >= 0, got {}",
                 seconds);
    elapsed_ =
        seconds > 0.0 && std::isfinite(seconds) ? static_cast<u64>(std::llround(seconds / dt_)) : 0;
}

FrameTicks FixedStepClock::take(u32 count, u64 stride) noexcept {
    const FrameTicks ticks{.first = tick_count_,
                           .count = count,
                           .start = elapsed_,
                           .stride = stride,
                           .tick_seconds = dt_};
    tick_count_ += count;
    elapsed_ += stride * count;
    return ticks;
}

FrameTicks FixedStepClock::advance(f64 real_seconds, u32 tick_limit) noexcept {
    if (tick_limit == 0) {
        return take(0, stride());
    }

    const f64 scale = running_scale();
    f64 elapsed = std::max(real_seconds, 0.0);
    if (elapsed > config_.max_frame_seconds) {
        if (!paused_) {
            dropped_seconds_ += (elapsed - config_.max_frame_seconds) * scale;
        }
        elapsed = config_.max_frame_seconds;
    }

    if (paused_) {
        const bool step = std::exchange(step_requested_, false);
        return take(step ? 1 : 0, 1);
    }

    const u64 stride = this->stride();
    if (stride != accumulator_stride_) {
        // Ticks change length: keep the same fraction of one, so nothing on screen jumps
        // and a long tick's leftover does not come due as a burst of short ones.
        accumulator_ *= static_cast<f64>(stride) / static_cast<f64>(accumulator_stride_);
        accumulator_stride_ = stride;
    }
    const f64 dt = static_cast<f64>(stride) * dt_;
    accumulator_ += elapsed * scale;
    const auto due = static_cast<u64>(std::floor(accumulator_ / dt));
    const u64 overload_cap = config_.max_ticks_per_frame;
    const u64 count = std::min({due, overload_cap, u64{tick_limit}});
    accumulator_ -= static_cast<f64>(count) * dt;

    if (due > overload_cap && count == overload_cap) {
        // Too far behind to catch up: drop whole owed ticks, keep the fraction for alpha.
        const f64 fraction = std::fmod(accumulator_, dt);
        dropped_seconds_ += accumulator_ - fraction;
        accumulator_ = fraction;
    }
    return take(static_cast<u32>(count), stride);
}

FrameTicks FixedStepClock::force_ticks(u32 count) noexcept {
    return take(count, stride());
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
    return std::clamp(accumulator_ / (static_cast<f64>(accumulator_stride_) * dt_), 0.0, 1.0);
}

} // namespace plato
