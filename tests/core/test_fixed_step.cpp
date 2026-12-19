#include <plato/core/fixed_step.hpp>

#include <doctest/doctest.h>

#include <limits>

#include "support/assert_capture.hpp"

using plato::FixedStepClock;
using plato::FixedStepConfig;

// 64 Hz: dt = 1/64 is exact in binary, so tick arithmetic below is exact too.
namespace {
constexpr double dt = 1.0 / 64.0;
FixedStepConfig config_64hz() {
    return {.tick_rate = 64.0, .max_ticks_per_frame = 8, .max_frame_seconds = 0.25};
}
} // namespace

TEST_CASE("whole ticks run as real time accumulates") {
    FixedStepClock clock(config_64hz());
    CHECK(clock.tick_seconds() == dt);

    auto ticks = clock.advance(dt);
    CHECK(ticks.first == 0);
    CHECK(ticks.count == 1);

    ticks = clock.advance(3 * dt);
    CHECK(ticks.first == 1);
    CHECK(ticks.count == 3);
    CHECK(clock.tick_count() == 4);
    CHECK(clock.sim_time() == 4 * dt);
}

TEST_CASE("fractions of a tick carry over and set alpha") {
    FixedStepClock clock(config_64hz());
    CHECK(clock.advance(dt / 4).count == 0);
    CHECK(clock.alpha() == 0.25);
    CHECK(clock.advance(dt / 4).count == 0);
    CHECK(clock.alpha() == 0.5);
    CHECK(clock.advance(dt / 2).count == 1);
    CHECK(clock.alpha() == 0.0);
}

TEST_CASE("long frames are clamped and the excess dropped") {
    FixedStepClock clock(config_64hz());
    clock.set_time_scale(1.0);
    // max_frame_seconds 0.25 = 16 ticks, but max_ticks_per_frame is 8.
    const auto ticks = clock.advance(1.0);
    CHECK(ticks.count == 8);
    CHECK(clock.dropped_seconds() == doctest::Approx(1.0 - 8 * dt));
    CHECK(clock.alpha() == 0.0);
}

TEST_CASE("a tick limit defers time instead of dropping it") {
    FixedStepClock clock(config_64hz());
    CHECK(clock.advance(6 * dt, 2).count == 2);
    CHECK(clock.dropped_seconds() == 0.0);
    CHECK(clock.advance(0.0).count == 4); // the owed ticks run next frame
    CHECK(clock.advance(dt, 0).count == 0);
}

TEST_CASE("pause and single step") {
    FixedStepClock clock(config_64hz());
    clock.set_paused(true);
    CHECK(clock.advance(5 * dt).count == 0);
    CHECK(clock.tick_count() == 0);

    clock.step_once();
    const auto stepped = clock.advance(5 * dt);
    CHECK(stepped.count == 1);
    CHECK(clock.advance(5 * dt).count == 0); // one step per request

    clock.set_paused(false);
    CHECK(clock.advance(2 * dt).count == 2); // paused time was not banked
}

TEST_CASE("time scale speeds up, slows down and freezes simulation") {
    FixedStepClock clock(config_64hz());
    clock.set_time_scale(2.0);
    CHECK(clock.advance(dt).count == 2);
    clock.set_time_scale(0.5);
    CHECK(clock.advance(dt).count == 0);
    CHECK(clock.advance(dt).count == 1);
    clock.set_time_scale(0.0);
    CHECK(clock.advance(dt).count == 0);
}

TEST_CASE("force_ticks ignores real time and pause") {
    FixedStepClock clock(config_64hz());
    clock.set_paused(true);
    const auto ticks = clock.force_ticks(5);
    CHECK(ticks.first == 0);
    CHECK(ticks.count == 5);
    CHECK(clock.tick_count() == 5);
}

TEST_CASE("sim_time does not drift over long runs") {
    FixedStepClock clock(FixedStepConfig{.tick_rate = 60.0});
    for (int i = 0; i < 1000; ++i) {
        (void)clock.force_ticks(1000);
    }
    CHECK(clock.tick_count() == 1'000'000);
    CHECK(clock.sim_time() == 1'000'000.0 / 60.0 * (60.0 * clock.tick_seconds()));
}

TEST_CASE("high time scales lengthen ticks instead of adding to them") {
    FixedStepClock clock(config_64hz()); // ticks lengthen above x4
    clock.set_time_scale(4.0);
    CHECK(clock.stride() == 1);
    CHECK(clock.advance(dt).count == 4);
    clock.set_time_scale(5.0);
    CHECK(clock.stride() == 2);

    clock.set_time_scale(400.0);
    const auto ticks = clock.advance(dt);
    CHECK(ticks.count == 4);
    CHECK(ticks.stride == 100);
    CHECK(ticks.dt() == 100 * dt);
    CHECK(ticks.first == 4); // numbers count ticks; times, tick lengths
    CHECK(ticks.time(0) == 4 * dt);
    CHECK(ticks.time(3) == 304 * dt);
    CHECK(clock.tick_count() == 8);
    CHECK(clock.sim_time() == 404 * dt);
    CHECK(clock.dropped_seconds() == 0.0);

    // Forced ticks are as long; a single step, always normal.
    CHECK(clock.force_ticks(2).stride == 100);
    clock.set_paused(true);
    clock.step_once();
    CHECK(clock.advance(dt).stride == 1);
    CHECK(clock.sim_time() == 605 * dt);
}

TEST_CASE("a limit on the tick's length holds the time scale back, dropping nothing") {
    FixedStepClock clock(config_64hz());
    clock.set_time_scale(1000.0);
    clock.limit_tick(10.9 * dt);
    CHECK(clock.limited());
    CHECK(clock.stride() == 10);
    CHECK(clock.running_scale() == 40.0);
    CHECK(clock.time_scale() == 1000.0); // still what is asked for
    const auto ticks = clock.advance(dt);
    CHECK(ticks.count == 4);
    CHECK(ticks.stride == 10);
    CHECK(clock.dropped_seconds() == 0.0);

    clock.limit_tick(10 * dt); // exactly ten
    CHECK(clock.stride() == 10);
    clock.limit_tick(0.0); // never shorter than a tick
    CHECK(clock.stride() == 1);
    CHECK(clock.running_scale() == 4.0);
    clock.limit_tick(std::numeric_limits<double>::infinity());
    CHECK_FALSE(clock.limited());
    CHECK(clock.stride() == 250);

    clock.set_time_scale(2.0); // within any limit
    clock.limit_tick(dt);
    CHECK_FALSE(clock.limited());
}

TEST_CASE("changing warp keeps the fraction of a tick, with no burst of ticks") {
    FixedStepClock clock(config_64hz());
    clock.set_time_scale(400.0);
    CHECK(clock.advance(dt / 8).count == 0); // half a tick 100 long
    CHECK(clock.alpha() == 0.5);
    clock.set_time_scale(1.0);
    const auto ticks = clock.advance(dt / 4);
    CHECK(ticks.count == 0); // not fifty
    CHECK(clock.alpha() == 0.75);
}

TEST_CASE("a loaded world's time is set to a whole tick; tick numbers go on") {
    FixedStepClock clock(FixedStepConfig{.tick_rate = 60.0});
    (void)clock.force_ticks(1234);
    const double saved = clock.sim_time();
    (void)clock.force_ticks(500);
    clock.set_sim_time(saved);
    CHECK(clock.sim_time() == saved);
    CHECK(clock.tick_count() == 1734);
    CHECK(clock.force_ticks(1).time(0) == saved);
}

TEST_CASE("a non-positive tick rate is rejected") {
    const plato::test::AssertCapture capture;
    const FixedStepClock clock(FixedStepConfig{.tick_rate = 0.0});
    CHECK(capture.failures().size() == 1);
}
