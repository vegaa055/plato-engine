// Main loop tests run headless (no display) on a platform without video.

#include <plato/runtime/main_loop.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <vector>

using namespace plato;

namespace {

constexpr PlatformDesc no_display{.app_name = "Plato tests", .video = false, .gamepads = false};

class RecordingApp : public Application {
public:
    u64 quit_at_frame = 0; ///< 0 = never
    u64 updates = 0;
    u64 renders = 0;
    std::vector<u64> tick_indices;
    std::vector<f64> tick_dts;
    std::vector<f64> alphas;

    void update(const Frame& frame) override {
        ++updates;
        if (quit_at_frame != 0 && frame.index == quit_at_frame) {
            frame.loop.request_quit();
        }
    }
    void simulate(const Tick& tick) override {
        tick_indices.push_back(tick.index);
        tick_dts.push_back(tick.dt);
    }
    void render(const Frame& frame) override {
        ++renders;
        alphas.push_back(frame.alpha);
    }
};

/// A falling body: deterministic state to compare between runs.
class FallingBodyApp : public Application {
public:
    dvec3 position{0.0, 1000.0, 0.0};
    dvec3 velocity{3.0, 0.0, 0.0};

    void simulate(const Tick& tick) override {
        velocity += dvec3(0.0, -9.81, 0.0) * tick.dt;
        position += velocity * tick.dt;
    }
};

} // namespace

TEST_CASE("headless runs exactly max_ticks consecutive ticks and never renders") {
    auto platform = Platform::create(no_display);
    REQUIRE(platform.has_value());

    MainLoop loop(*platform, {.step = {.tick_rate = 50.0},
                              .mode = LoopMode::Headless,
                              .headless_batch_ticks = 7,
                              .max_ticks = 100});
    RecordingApp app;
    const RunSummary summary = loop.run(app);

    CHECK(summary.ticks == 100);
    CHECK(summary.frames == 15); // ceil(100 / 7)
    CHECK(summary.sim_seconds == doctest::Approx(2.0));
    CHECK(app.updates == 15);
    CHECK(app.renders == 0);
    REQUIRE(app.tick_indices.size() == 100);
    for (std::size_t i = 0; i < app.tick_indices.size(); ++i) {
        CHECK(app.tick_indices[i] == i);
        CHECK(app.tick_dts[i] == 1.0 / 50.0);
    }
}

TEST_CASE("at high warp ticks are long, and each knows its time and the normal length") {
    auto platform = Platform::create(no_display);
    REQUIRE(platform.has_value());

    MainLoop loop(*platform, {.step = {.tick_rate = 64.0},
                              .mode = LoopMode::Headless,
                              .headless_batch_ticks = 4,
                              .max_ticks = 10});
    loop.clock().set_sim_time(100.0);
    loop.clock().set_time_scale(40.0);
    class App : public Application {
    public:
        f64 expected = 100.0;
        void update(const Frame& frame) override {
            if (frame.index == 2) { // after 8 ticks: what can be taken has changed
                frame.loop.clock().limit_tick(2.0 / 64.0);
            }
        }
        void simulate(const Tick& tick) override {
            CHECK(tick.time == expected);
            CHECK(tick.normal_dt == 1.0 / 64.0);
            CHECK(tick.dt == (tick.index < 8 ? 10.0 : 2.0) / 64.0);
            expected += tick.dt;
        }
    } app;
    const RunSummary summary = loop.run(app);
    CHECK(summary.ticks == 10);
    CHECK(summary.sim_seconds == 84.0 / 64.0); // what it ran, not what the clock shows
    CHECK(loop.clock().sim_time() == app.expected);
}

TEST_CASE("request_quit from update stops before that frame simulates") {
    auto platform = Platform::create(no_display);
    REQUIRE(platform.has_value());

    MainLoop loop(*platform, {.mode = LoopMode::Headless, .headless_batch_ticks = 4});
    RecordingApp app;
    app.quit_at_frame = 3;
    const RunSummary summary = loop.run(app);

    CHECK(summary.frames == 3);
    CHECK(summary.ticks == 12);
    CHECK(app.updates == 4);
}

TEST_CASE("an OS quit request ends the run") {
    auto platform = Platform::create(no_display);
    REQUIRE(platform.has_value());

    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    REQUIRE(SDL_PushEvent(&quit));

    MainLoop loop(*platform, {.mode = LoopMode::Headless, .max_ticks = 1000});
    RecordingApp app;
    const RunSummary summary = loop.run(app);
    CHECK(summary.frames == 0);
    CHECK(app.tick_indices.empty());
}

TEST_CASE("windowed mode renders every frame with alpha in [0, 1]") {
    auto platform = Platform::create(no_display);
    REQUIRE(platform.has_value());

    MainLoop loop(*platform, {.mode = LoopMode::Windowed, .max_frame_rate = 0.0, .max_frames = 5});
    RecordingApp app;
    const RunSummary summary = loop.run(app);

    CHECK(summary.frames == 5);
    CHECK(app.renders == 5);
    for (const f64 alpha : app.alphas) {
        CHECK(alpha >= 0.0);
        CHECK(alpha <= 1.0);
    }
}

TEST_CASE("a paused headless run advances only on single steps") {
    auto platform = Platform::create(no_display);
    REQUIRE(platform.has_value());

    class SteppingApp : public RecordingApp {
    public:
        void update(const Frame& frame) override {
            RecordingApp::update(frame);
            frame.loop.clock().set_paused(true);
            if (frame.index % 2 == 0) {
                frame.loop.clock().step_once();
            }
        }
    };

    MainLoop loop(*platform,
                  {.step = {.tick_rate = 1000.0}, .mode = LoopMode::Headless, .max_frames = 6});
    SteppingApp app;
    const RunSummary summary = loop.run(app);
    CHECK(summary.frames == 6);
    CHECK(summary.ticks == 3); // frames 0, 2 and 4 stepped
}

TEST_CASE("identical runs produce bit-identical simulation state") {
    auto platform = Platform::create(no_display);
    REQUIRE(platform.has_value());

    const MainLoopConfig config{
        .mode = LoopMode::Headless, .headless_batch_ticks = 13, .max_ticks = 6000};
    FallingBodyApp first;
    FallingBodyApp second;
    {
        MainLoop loop(*platform, config);
        (void)loop.run(first);
    }
    {
        MainLoop loop(*platform, config);
        (void)loop.run(second);
    }
    CHECK(first.position.x == second.position.x);
    CHECK(first.position.y == second.position.y);
    CHECK(first.velocity.y == second.velocity.y);
}
