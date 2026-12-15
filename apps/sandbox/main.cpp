// Sandbox: the interactive test-bed.
//
// Phase 0.5: a tiny Newtonian "ship" (no friction: it keeps drifting) simulated at a
// fixed 60 Hz, steered by input actions, shown in the window title until a renderer
// exists. It demonstrates the main-loop pattern:
//   - held inputs (thrust) are sampled once per frame into a controls value,
//   - one-off presses (boost, reset) become commands the next tick consumes once,
//   - render interpolates between the last two simulation states with alpha.
//
//   sandbox                        windowed
//   sandbox --headless             no window: 10 simulated seconds of full thrust,
//                                  as fast as possible, checked against the exact answer
//   sandbox --headless --realtime  same, paced to real time
//   sandbox --ticks N | --frames N stop after N ticks / frames

#include <plato/core/log.hpp>
#include <plato/core/math.hpp>
#include <plato/core/units.hpp>
#include <plato/core/version.hpp>
#include <plato/platform/actions.hpp>
#include <plato/platform/platform.hpp>
#include <plato/platform/window.hpp>
#include <plato/runtime/main_loop.hpp>

#include <algorithm>
#include <charconv>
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

struct Options {
    bool headless = false;
    bool realtime = false;
    u64 ticks = 0;
    u64 frames = 0;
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

ActionMap make_actions() {
    ActionMap actions;
    actions.bind("app.quit", KeyBinding{.key = Key::Escape});
    actions.bind("app.quit", GamepadButtonBinding{.button = GamepadButton::Back});
    actions.bind("sim.pause", KeyBinding{.key = Key::P});
    actions.bind("sim.pause", GamepadButtonBinding{.button = GamepadButton::Start});
    actions.bind("sim.step", KeyBinding{.key = Key::Period});
    actions.bind("sim.faster", KeyBinding{.key = Key::RightBracket});
    actions.bind("sim.slower", KeyBinding{.key = Key::LeftBracket});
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
    SandboxApp(Window* window, ActionMap actions, bool scripted)
        : window_(window)
        , actions_(std::move(actions))
        , scripted_(scripted) {}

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
        title_timer_ += frame.real_dt;
        if (window_ == nullptr || title_timer_ < 0.1) {
            return; // the title is our only "display"; ten updates a second is plenty
        }
        title_timer_ = 0.0;

        // Interpolate between the last two ticks for smooth display at any frame rate.
        const dvec3 shown = glm::mix(previous_.position, current_.position, frame.alpha);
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

private:
    Window* window_;
    ActionMap actions_;
    bool scripted_;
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
        auto created = Window::create(*platform, {.title = "Plato sandbox"});
        if (!created) {
            PLATO_LOG_FATAL("Could not open a window: {}", created.error());
            return EXIT_FAILURE;
        }
        window.emplace(std::move(*created));
        PLATO_LOG_INFO("Controls: WASD / left stick thrust, Space boost, R reset, P pause,");
        PLATO_LOG_INFO("          . single step, [ ] time scale, Esc quit");
    }

    const MainLoopConfig config{
        .mode = options.headless ? LoopMode::Headless : LoopMode::Windowed,
        .headless_pacing =
            options.realtime ? HeadlessPacing::RealTime : HeadlessPacing::AsFastAsPossible,
        .max_frames = options.frames,
        .max_ticks = options.ticks != 0 ? options.ticks : (options.headless ? 600 : 0),
    };
    MainLoop loop(*platform, config);
    SandboxApp app(window ? &*window : nullptr, make_actions(), options.headless);

    const RunSummary summary = loop.run(app);
    PLATO_LOG_INFO("Ran {} frames and {} ticks: {:.2f} simulated s in {:.3f} real s",
                   summary.frames, summary.ticks, summary.sim_seconds, summary.real_seconds);
    if (options.headless) {
        report_headless_check(app.state(), summary, loop.clock().tick_seconds());
    }
    return EXIT_SUCCESS;
}
