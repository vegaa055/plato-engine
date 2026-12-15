// Sandbox: the interactive test-bed.
//
// A tiny Newtonian "ship" (no friction: it keeps drifting) simulated at a fixed 60 Hz
// and steered by input actions. The camera follows the ship over a procedural starfield
// (three parallax layers and a nebula, drawn by a Slang shader); the deep-space colour
// leans toward the ship's direction of travel, and its numbers are in the window title.
// It demonstrates the main-loop pattern:
//   - held inputs (thrust) are sampled once per frame into a controls value,
//   - one-off presses (boost, reset) become commands the next tick consumes once,
//   - render interpolates between the last two simulation states with alpha.
//
//   sandbox                        windowed
//   sandbox --headless             no window: 10 simulated seconds of full thrust,
//                                  as fast as possible, checked against the exact answer
//   sandbox --headless --realtime  same, paced to real time
//   sandbox --ticks N | --frames N stop after N ticks / frames
//
// Rendering options (windowed):
//   --gpu N | --gpu NAME | --gpu integrated   choose a GPU (default: the fastest)
//   --validation | --no-validation           Vulkan validation (default: on in Debug)
//   --no-sync-validation                     skip the barrier checks (faster)
//   --no-vsync                               present as fast as possible (V toggles)
//   --frames-in-flight N                     1-4, default 2
//   --resize-stress                          resize, minimize and restore the window
//                                            and toggle vsync on a schedule, to test
//                                            swapchain rebuilds (use with --frames N)
//   --no-hot-reload                          don't watch shader sources
//
// Shader hot reload: while the sandbox runs, edit engine/render/shaders/*.slang and save;
// the starfield updates within a second. A compile error is logged and the previous
// shader kept.
//
// A windowed run exits with a failure code if the validation layer reported errors.

#include <plato/core/log.hpp>
#include <plato/core/math.hpp>
#include <plato/core/units.hpp>
#include <plato/core/version.hpp>
#include <plato/platform/actions.hpp>
#include <plato/platform/platform.hpp>
#include <plato/platform/window.hpp>
#include <plato/render/renderer.hpp>
#include <plato/runtime/main_loop.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace plato;
using namespace plato::literals;

// --- Command line ----------------------------------------------------------------

#if defined(NDEBUG)
constexpr bool validation_by_default = false;
#else
constexpr bool validation_by_default = true;
#endif

struct Options {
    bool headless = false;
    bool realtime = false;
    u64 ticks = 0;
    u64 frames = 0;
    bool validation = validation_by_default;
    bool sync_validation = true;
    bool vsync = true;
    u32 frames_in_flight = 2;
    bool resize_stress = false;
    bool hot_reload = true;
    std::string gpu;
};

std::optional<u64> parse_count(std::string_view text) {
    u64 value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value == 0) {
        return std::nullopt;
    }
    return value;
}

Options parse_options(std::span<char*> args) {
    Options options;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg(args[i]);
        const bool has_value = i + 1 < args.size();
        if (arg == "--headless") {
            options.headless = true;
        } else if (arg == "--realtime") {
            options.realtime = true;
        } else if (arg == "--validation" || arg == "--no-validation") {
            options.validation = arg == "--validation";
        } else if (arg == "--no-sync-validation") {
            options.sync_validation = false;
        } else if (arg == "--no-vsync") {
            options.vsync = false;
        } else if (arg == "--gpu" && has_value) {
            options.gpu = args[++i];
        } else if (arg == "--resize-stress") {
            options.resize_stress = true;
        } else if (arg == "--no-hot-reload") {
            options.hot_reload = false;
        } else if (arg == "--frames-in-flight" && has_value) {
            const std::string_view text(args[++i]);
            if (const auto count = parse_count(text); count && *count <= 4) {
                options.frames_in_flight = static_cast<u32>(*count);
            } else {
                PLATO_LOG_WARN("Ignoring invalid --frames-in-flight value '{}' (1-4)", text);
            }
        } else if ((arg == "--ticks" || arg == "--frames") && has_value) {
            const std::string_view text(args[++i]);
            if (const auto count = parse_count(text)) {
                (arg == "--ticks" ? options.ticks : options.frames) = *count;
            } else {
                PLATO_LOG_WARN("Ignoring invalid {} value '{}'", arg, text);
            }
        } else {
            PLATO_LOG_WARN("Ignoring unknown argument '{}'", arg);
        }
    }
    return options;
}

// --- Input -----------------------------------------------------------------------

constexpr ActionId quit_action = "app.quit"_action;
constexpr ActionId pause_action = "sim.pause"_action;
constexpr ActionId step_action = "sim.step"_action;
constexpr ActionId faster_action = "sim.faster"_action;
constexpr ActionId slower_action = "sim.slower"_action;
constexpr ActionId reset_action = "ship.reset"_action;
constexpr ActionId boost_action = "ship.boost"_action;
constexpr ActionId thrust_x_action = "ship.thrust_x"_action;
constexpr ActionId thrust_y_action = "ship.thrust_y"_action;
constexpr ActionId vsync_action = "render.vsync"_action;

ActionMap make_actions() {
    ActionMap actions;
    actions.bind("app.quit", KeyBinding{.key = Key::Escape});
    actions.bind("app.quit", GamepadButtonBinding{.button = GamepadButton::Back});
    actions.bind("sim.pause", KeyBinding{.key = Key::P});
    actions.bind("sim.pause", GamepadButtonBinding{.button = GamepadButton::Start});
    actions.bind("sim.step", KeyBinding{.key = Key::Period});
    actions.bind("sim.faster", KeyBinding{.key = Key::RightBracket});
    actions.bind("sim.slower", KeyBinding{.key = Key::LeftBracket});
    actions.bind("render.vsync", KeyBinding{.key = Key::V});
    actions.bind("ship.reset", KeyBinding{.key = Key::R});
    actions.bind("ship.boost", KeyBinding{.key = Key::Space});
    actions.bind("ship.boost", GamepadButtonBinding{.button = GamepadButton::South});
    actions.bind("ship.thrust_x", KeyAxisBinding{.negative = Key::A, .positive = Key::D});
    actions.bind("ship.thrust_x", GamepadAxisBinding{.axis = GamepadAxis::LeftX});
    actions.bind("ship.thrust_y", KeyAxisBinding{.negative = Key::S, .positive = Key::W});
    // SDL reports stick-up as negative Y; flip it so "forward" is positive.
    actions.bind("ship.thrust_y", GamepadAxisBinding{.axis = GamepadAxis::LeftY, .scale = -1.0F});
    return actions;
}

// --- Resize stress test -------------------------------------------------------------

/// Drives the window through resizes, minimize/restore and vsync changes, a few frames
/// apart, so every swapchain-rebuild path runs many times under validation.
class ResizeStress {
public:
    void step(Window& window, render::Renderer& renderer, u64 frame) {
        if (frame % frames_per_step != 0) {
            return;
        }
        const u64 k = frame / frames_per_step;
        if (window.minimized()) {
            window.restore();
            ++restores_;
        } else if (k % 8 == 7) {
            window.minimize();
            ++minimizes_;
        } else if (k % 13 == 6) {
            renderer.set_vsync(!renderer.vsync());
            ++vsync_toggles_;
        } else {
            window.set_size(sizes[k % sizes.size()]);
            ++resizes_;
        }
    }

    void report() const {
        PLATO_LOG_INFO("Resize stress: {} resizes, {} minimizes, {} restores, {} vsync toggles",
                       resizes_, minimizes_, restores_, vsync_toggles_);
    }

private:
    static constexpr u64 frames_per_step = 4;
    static constexpr std::array sizes{ivec2(1280, 720), ivec2(640, 360),  ivec2(1600, 900),
                                      ivec2(320, 200),  ivec2(1024, 768), ivec2(800, 800),
                                      ivec2(1920, 400), ivec2(400, 1000)};
    u32 resizes_ = 0;
    u32 minimizes_ = 0;
    u32 restores_ = 0;
    u32 vsync_toggles_ = 0;
};

// --- The simulated ship ----------------------------------------------------------

constexpr f64 ship_mass = 1.0_tonne;
constexpr f64 max_thrust = 2000.0; // newtons -> 2 m/s^2 at full thrust
constexpr f64 boost_delta_v = 10.0_mps;

struct ShipState {
    dvec3 position{0.0};
    dvec3 velocity{0.0};
};

enum class ShipCommand : u8 { Boost, Reset };

class SandboxApp final : public Application {
public:
    SandboxApp(Window* window, render::Renderer* renderer, ActionMap actions, bool scripted,
               std::optional<ResizeStress> stress)
        : window_(window)
        , renderer_(renderer)
        , actions_(std::move(actions))
        , scripted_(scripted)
        , stress_(stress) {}

    void update(const Frame& frame) override {
        if (scripted_) {
            thrust_ = dvec3(1.0, 0.0, 0.0); // headless run: full thrust along +x
            return;
        }

        actions_.update(frame.input);
        FixedStepClock& clock = frame.loop.clock();

        if (actions_.pressed(quit_action)) {
            frame.loop.request_quit();
        }
        if (actions_.pressed(pause_action)) {
            clock.set_paused(!clock.paused());
            PLATO_LOG_INFO("Simulation {}", clock.paused() ? "paused" : "resumed");
        }
        if (actions_.pressed(step_action) && clock.paused()) {
            clock.step_once();
        }
        if (renderer_ != nullptr && actions_.pressed(vsync_action)) {
            renderer_->set_vsync(!renderer_->vsync());
            PLATO_LOG_INFO("Vsync {}", renderer_->vsync() ? "on" : "off");
        }
        if (stress_ && window_ != nullptr && renderer_ != nullptr) {
            stress_->step(*window_, *renderer_, frame.index);
        }
        if (actions_.pressed(faster_action) || actions_.pressed(slower_action)) {
            const f64 factor = actions_.pressed(faster_action) ? 2.0 : 0.5;
            clock.set_time_scale(std::clamp(clock.time_scale() * factor, 1.0 / 16.0, 64.0));
            PLATO_LOG_INFO("Time scale x{}", clock.time_scale());
        }

        // Edges become commands, consumed exactly once by the next tick.
        if (actions_.pressed(boost_action)) {
            commands_.push_back(ShipCommand::Boost);
        }
        if (actions_.pressed(reset_action)) {
            commands_.push_back(ShipCommand::Reset);
        }

        // Held input is sampled; every tick this frame reads the same value.
        thrust_ = dvec3(static_cast<f64>(actions_.value(thrust_x_action)),
                        static_cast<f64>(actions_.value(thrust_y_action)), 0.0);
        if (glm::length(thrust_) > 1.0) {
            thrust_ = glm::normalize(thrust_);
        }
    }

    void simulate(const Tick& tick) override {
        for (const ShipCommand command : commands_) {
            switch (command) {
            case ShipCommand::Boost: {
                const dvec3 direction =
                    glm::length(thrust_) > 0.0 ? glm::normalize(thrust_) : dvec3(0.0, 1.0, 0.0);
                current_.velocity += direction * boost_delta_v;
                break;
            }
            case ShipCommand::Reset: current_ = {}; break;
            }
        }
        commands_.clear();

        // Semi-implicit (symplectic) Euler: velocity first, then position.
        previous_ = current_;
        const dvec3 acceleration = thrust_ * (max_thrust / ship_mass);
        current_.velocity += acceleration * tick.dt;
        current_.position += current_.velocity * tick.dt;
    }

    void render(const Frame& frame) override {
        // Interpolate between the last two ticks for smooth display at any frame rate.
        const dvec3 shown = glm::mix(previous_.position, current_.position, frame.alpha);
        const dvec3 velocity = glm::mix(previous_.velocity, current_.velocity, frame.alpha);

        if (renderer_ != nullptr) {
            // The camera rides with the ship, so the stars stream past as it drifts.
            const auto drawn = renderer_->draw({.camera_position = shown,
                                                .time = frame.loop.clock().sim_time(),
                                                .background_color = space_color(velocity),
                                                .nebula_tint = {0.20F, 0.08F, 0.30F, 0.5F}});
            if (!drawn) {
                PLATO_LOG_FATAL("Rendering failed: {}", drawn.error());
                render_failed_ = true;
                frame.loop.request_quit();
                return;
            }
        }

        title_timer_ += frame.real_dt;
        if (window_ == nullptr || title_timer_ < 0.1) {
            return; // ten title updates a second is plenty
        }
        title_timer_ = 0.0;
        const FixedStepClock& clock = frame.loop.clock();
        const LoopStats& stats = frame.loop.stats();
        const std::string status =
            clock.paused() ? " [paused]" : std::format(" x{}", clock.time_scale());
        window_->set_title(std::format(
            "Plato sandbox | t {:.2f} s{} | pos ({:+.1f}, {:+.1f}) m | vel ({:+.1f}, {:+.1f}) m/s "
            "| {:.0f} fps, {:.0f} ticks/s",
            clock.sim_time(), status, shown.x, shown.y, current_.velocity.x, current_.velocity.y,
            stats.frames_per_second, stats.ticks_per_second));
    }

    [[nodiscard]] const ShipState& state() const noexcept { return current_; }
    [[nodiscard]] bool render_failed() const noexcept { return render_failed_; }
    [[nodiscard]] const std::optional<ResizeStress>& stress() const noexcept { return stress_; }

private:
    /// Deep-space navy at rest; the faster the ship goes, the more the colour leans
    /// toward its direction of travel (red/green from x/y). Kept dark so the stars stand
    /// out. Linear RGB.
    static vec4 space_color(const dvec3& velocity) {
        const vec3 rest(0.004F, 0.006F, 0.02F);
        const f64 speed = glm::length(velocity);
        if (speed < 1e-9) {
            return {rest, 1.0F};
        }
        const dvec3 direction = velocity / speed;
        const vec3 heading(static_cast<f32>(0.5 + 0.5 * direction.x),
                           static_cast<f32>(0.5 + 0.5 * direction.y), 0.6F);
        const auto amount = static_cast<f32>(1.0 - std::exp(-speed / 25.0));
        return {glm::mix(rest, heading * 0.06F, amount), 1.0F};
    }

    Window* window_;
    render::Renderer* renderer_;
    bool render_failed_ = false;
    ActionMap actions_;
    bool scripted_;
    std::optional<ResizeStress> stress_;
    dvec3 thrust_{0.0}; ///< -1..1 per axis, sampled each frame.
    std::vector<ShipCommand> commands_;
    ShipState previous_;
    ShipState current_;
    f64 title_timer_ = 0.0;
};

/// The headless run is constant acceleration from rest: x(t) = a t^2 / 2 exactly.
/// Semi-implicit Euler overshoots by a * dt * t / 2, a known, first-order error.
void report_headless_check(const ShipState& state, const RunSummary& summary, f64 dt) {
    const f64 a = max_thrust / ship_mass;
    const f64 t = summary.sim_seconds;
    const f64 exact = 0.5 * a * t * t;
    const f64 predicted_error = 0.5 * a * dt * t;
    PLATO_LOG_INFO("Headless check after {:.2f} simulated s:", t);
    PLATO_LOG_INFO("  position x  {:.6f} m   exact {:.6f} m   error {:+.6f} m", state.position.x,
                   exact, state.position.x - exact);
    PLATO_LOG_INFO("  expected Euler error {:+.6f} m; velocity {:.6f} m/s (exact {:.6f})",
                   predicted_error, state.velocity.x, a * t);
}

} // namespace

int main(int argc, char** argv) {
    log::add_console_sink();
    const Options options = parse_options(std::span(argv, static_cast<std::size_t>(argc)));
    PLATO_LOG_INFO("Plato Engine {} sandbox ({})", version_string,
                   options.headless ? "headless" : "windowed");

    auto platform = Platform::create(
        {.app_name = "Plato sandbox", .video = !options.headless, .gamepads = !options.headless});
    if (!platform) {
        PLATO_LOG_FATAL("Could not start the platform layer: {}", platform.error());
        return EXIT_FAILURE;
    }

    std::optional<Window> window;
    if (!options.headless) {
        auto created = Window::create(*platform, {.title = "Plato sandbox", .vulkan = true});
        if (!created) {
            PLATO_LOG_FATAL("Could not open a window: {}", created.error());
            return EXIT_FAILURE;
        }
        window.emplace(std::move(*created));
    }

    std::optional<render::Renderer> renderer;
    if (window) {
        auto created = render::Renderer::create(
            *window, {.device = {.app_name = "Plato sandbox",
                                 .validation = options.validation,
                                 .synchronization_validation = options.sync_validation,
                                 .gpu = rhi::parse_gpu_preference(options.gpu)},
                      .vsync = options.vsync,
                      .frames_in_flight = options.frames_in_flight,
                      .shader_directory = {},
                      .shader_hot_reload = options.hot_reload});
        if (!created) {
            PLATO_LOG_FATAL("Could not start the renderer: {}", created.error());
            return EXIT_FAILURE;
        }
        renderer.emplace(std::move(*created));
        PLATO_LOG_INFO("Controls: WASD / left stick thrust, Space boost, R reset, P pause,");
        PLATO_LOG_INFO("          . single step, [ ] time scale, V vsync, Esc quit");
    }

    const MainLoopConfig config{
        .mode = options.headless ? LoopMode::Headless : LoopMode::Windowed,
        .headless_pacing =
            options.realtime ? HeadlessPacing::RealTime : HeadlessPacing::AsFastAsPossible,
        .max_frames = options.frames,
        .max_ticks = options.ticks != 0 ? options.ticks : (options.headless ? 600 : 0),
    };
    MainLoop loop(*platform, config);
    SandboxApp app(window ? &*window : nullptr, renderer ? &*renderer : nullptr, make_actions(),
                   options.headless,
                   options.resize_stress && window ? std::optional<ResizeStress>(ResizeStress{})
                                                   : std::nullopt);

    const RunSummary summary = loop.run(app);
    PLATO_LOG_INFO("Ran {} frames and {} ticks: {:.2f} simulated s in {:.3f} real s",
                   summary.frames, summary.ticks, summary.sim_seconds, summary.real_seconds);
    if (options.headless) {
        report_headless_check(app.state(), summary, loop.clock().tick_seconds());
    }

    bool ok = !app.render_failed();
    if (renderer) {
        const rhi::ValidationCounts counts = renderer->device().validation_counts();
        const render::RendererStats stats = renderer->stats();
        PLATO_LOG_INFO("Presented {} frames, skipped {}, {} swapchain rebuilds, {} frames in "
                       "flight, {} deletions pending",
                       stats.frames_presented, stats.frames_skipped, stats.swapchain_rebuilds,
                       stats.frames_in_flight, stats.pending_deletions);
        PLATO_LOG_INFO("Shader reloads: {} applied, {} rejected", stats.shader_reloads,
                       stats.failed_shader_reloads);
        if (app.stress()) {
            app.stress()->report();
        }
        if (renderer->device().validation_enabled()) {
            PLATO_LOG_INFO("Validation: {} errors, {} warnings", counts.errors, counts.warnings);
            ok = ok && counts.errors == 0;
        }
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
