// Sandbox: the interactive test-bed.
//
// Phase 0.4: opens a window, maps keyboard/mouse/gamepad input to actions and shows
// them in the window title (there is no renderer yet). The fixed-step main loop
// arrives in Phase 0.5.
//
//   sandbox              run until Esc or the window is closed
//   sandbox --frames N   exit after N frames (smoke test)

#include <plato/core/log.hpp>
#include <plato/core/version.hpp>
#include <plato/platform/actions.hpp>
#include <plato/platform/platform.hpp>
#include <plato/platform/window.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <variant>

namespace {

using namespace plato;
using namespace plato::literals;

constexpr ActionId quit_action = "app.quit"_action;
constexpr ActionId capture_mouse_action = "camera.capture_mouse"_action;
constexpr ActionId move_x_action = "camera.move_x"_action;
constexpr ActionId move_y_action = "camera.move_y"_action;
constexpr ActionId look_x_action = "camera.look_x"_action;
constexpr ActionId look_y_action = "camera.look_y"_action;

void bind_default_actions(ActionMap& actions) {
    actions.bind("app.quit", KeyBinding{.key = Key::Escape});
    actions.bind("app.quit", GamepadButtonBinding{.button = GamepadButton::Back});

    actions.bind("camera.capture_mouse", MouseButtonBinding{.button = MouseButton::Right});
    actions.bind("camera.capture_mouse", KeyBinding{.key = Key::Tab});

    actions.bind("camera.move_x", KeyAxisBinding{.negative = Key::A, .positive = Key::D});
    actions.bind("camera.move_x", GamepadAxisBinding{.axis = GamepadAxis::LeftX});
    actions.bind("camera.move_y", KeyAxisBinding{.negative = Key::S, .positive = Key::W});
    // SDL reports stick-up as negative Y; flip it so "forward" is positive.
    actions.bind("camera.move_y", GamepadAxisBinding{.axis = GamepadAxis::LeftY, .scale = -1.0F});

    actions.bind("camera.look_x", MouseAxisBinding{.axis = MouseAxis::X, .scale = 0.2F});
    actions.bind("camera.look_x", GamepadAxisBinding{.axis = GamepadAxis::RightX, .scale = 4.0F});
    actions.bind("camera.look_y", MouseAxisBinding{.axis = MouseAxis::Y, .scale = 0.2F});
    actions.bind("camera.look_y", GamepadAxisBinding{.axis = GamepadAxis::RightY, .scale = 4.0F});
}

std::optional<long> parse_frame_limit(std::span<char*> args) {
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (std::string_view(args[i]) == "--frames") {
            const std::string_view text(args[i + 1]);
            long frames = 0;
            const auto [end, error] =
                std::from_chars(text.data(), text.data() + text.size(), frames);
            if (error == std::errc{} && end == text.data() + text.size() && frames > 0) {
                return frames;
            }
            PLATO_LOG_WARN("Ignoring invalid --frames value '{}'", text);
        }
    }
    return std::nullopt;
}

void log_event(const PlatformEvent& event) {
    if (const auto* window_event = std::get_if<WindowEvent>(&event)) {
        if (window_event->type == WindowEventType::Resized) {
            PLATO_LOG_INFO("Window resized to {}x{} pixels", window_event->width,
                           window_event->height);
        }
    } else if (const auto* pad = std::get_if<GamepadEvent>(&event)) {
        if (pad->connected) {
            PLATO_LOG_INFO("Gamepad connected: {}", pad->name);
        } else {
            PLATO_LOG_INFO("Gamepad {} disconnected", pad->gamepad_id);
        }
    }
}

bool is_close_request(const PlatformEvent& event) {
    if (std::holds_alternative<QuitEvent>(event)) {
        return true;
    }
    const auto* window_event = std::get_if<WindowEvent>(&event);
    return window_event != nullptr && window_event->type == WindowEventType::CloseRequested;
}

} // namespace

int main(int argc, char** argv) {
    log::add_console_sink();
    PLATO_LOG_INFO("Plato Engine {} sandbox", version_string);

    const auto frame_limit = parse_frame_limit(std::span(argv, static_cast<std::size_t>(argc)));

    auto platform = Platform::create();
    if (!platform) {
        PLATO_LOG_FATAL("Could not start the platform layer: {}", platform.error());
        return EXIT_FAILURE;
    }
    auto window = Window::create(*platform, {.title = "Plato Engine sandbox"});
    if (!window) {
        PLATO_LOG_FATAL("Could not open a window: {}", window.error());
        return EXIT_FAILURE;
    }

    ActionMap actions;
    bind_default_actions(actions);
    PLATO_LOG_INFO("Controls: WASD or left stick to move, mouse or right stick to look,");
    PLATO_LOG_INFO("          right mouse button or Tab to capture the mouse, Esc to quit");

    f32 yaw_degrees = 0.0F;
    f32 pitch_degrees = 0.0F;
    long frame = 0;
    bool running = true;

    while (running) {
        for (const PlatformEvent& event : platform->poll_events()) {
            log_event(event);
            if (is_close_request(event)) {
                running = false;
            }
        }

        actions.update(platform->input());
        for (const ActionMap::Action& action : actions.actions()) {
            if (action.state.pressed) {
                PLATO_LOG_DEBUG("Action '{}' pressed", action.name);
            }
        }

        if (actions.pressed(quit_action)) {
            running = false;
        }
        if (actions.pressed(capture_mouse_action)) {
            window->set_relative_mouse_mode(!window->relative_mouse_mode());
            PLATO_LOG_INFO("Mouse {}", window->relative_mouse_mode() ? "captured" : "released");
        }

        yaw_degrees += actions.value(look_x_action);
        pitch_degrees = std::clamp(pitch_degrees - actions.value(look_y_action), -89.0F, 89.0F);
        window->set_title(
            std::format("Plato sandbox | move ({:+.2f}, {:+.2f}) | yaw {:.0f} pitch {:.0f}",
                        actions.value(move_x_action), actions.value(move_y_action), yaw_degrees,
                        pitch_degrees));

        ++frame;
        if (frame_limit && frame >= *frame_limit) {
            PLATO_LOG_INFO("Frame limit {} reached", *frame_limit);
            running = false;
        }

        // Placeholder pacing; the real fixed-step loop comes in Phase 0.5.
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    PLATO_LOG_INFO("Sandbox finished after {} frames", frame);
    return EXIT_SUCCESS;
}
