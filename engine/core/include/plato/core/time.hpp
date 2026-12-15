// Real (wall) time measurement for profiling, frame pacing and logging.
//
// Simulation time is a separate concept owned by the sim module. Code inside a
// simulation step must never read real time, or runs stop being reproducible.
#pragma once

#include <plato/core/types.hpp>

#include <chrono>

namespace plato {

using SteadyClock = std::chrono::steady_clock;

class Stopwatch {
public:
    Stopwatch() noexcept
        : start_(SteadyClock::now()) {}

    void reset() noexcept { start_ = SteadyClock::now(); }

    [[nodiscard]] f64 elapsed_seconds() const noexcept {
        return std::chrono::duration<f64>(SteadyClock::now() - start_).count();
    }

    /// Elapsed seconds since the last reset or lap, then restart.
    f64 lap_seconds() noexcept {
        const auto now = SteadyClock::now();
        const f64 elapsed = std::chrono::duration<f64>(now - start_).count();
        start_ = now;
        return elapsed;
    }

private:
    SteadyClock::time_point start_;
};

} // namespace plato
