// Platform: owns the OS layer (SDL3) for the life of the program.
//
//   auto platform = Platform::create().value();
//   auto window = Window::create(platform, {.title = "Sandbox"}).value();
//   while (!platform.quit_requested()) {
//       for (const PlatformEvent& event : platform.poll_events()) { ... }
//       actions.update(platform.input());
//       ...
//   }
//
// Only one Platform may exist at a time. With `video = false` no display is needed
// (headless runs, tests); windows then cannot be created.
//
// SDL types appear only as forward declarations here: modules above the platform
// layer do not depend on SDL. The renderer gets at the SDL window through
// Window::sdl_window() to create its Vulkan surface.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/platform/input.hpp>

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <variant>

union SDL_Event; // NOLINT(readability-identifier-naming): SDL's own name

namespace plato {

struct PlatformDesc {
    std::string app_name = "Plato Engine";
    bool video = true;    ///< Windows and display. Off for headless runs.
    bool gamepads = true; ///< Gamepad support.
};

/// The user or OS asked the application to quit (last window closed, Ctrl+C, logout).
struct QuitEvent {};

enum class WindowEventType : u8 {
    CloseRequested,
    Resized, ///< Size in *pixels* changed; width/height are the new pixel size.
    Minimized,
    Restored,
    FocusGained,
    FocusLost,
};

struct WindowEvent {
    u32 window_id = 0;
    WindowEventType type = WindowEventType::CloseRequested;
    i32 width = 0;
    i32 height = 0;
};

struct GamepadEvent {
    u32 gamepad_id = 0;
    bool connected = false;
    std::string name;
};

using PlatformEvent = std::variant<QuitEvent, WindowEvent, GamepadEvent>;

/// Sees every raw SDL event before Plato handles it (used by the ImGui backend).
using RawEventHook = std::function<void(const SDL_Event&)>;

/// Sleep with sub-millisecond accuracy (plain sleeps on Windows can overshoot by
/// ~15 ms). Used for frame pacing. Non-positive durations return immediately.
void sleep_precise(f64 seconds) noexcept;

class Platform {
public:
    [[nodiscard]] static Result<Platform> create(const PlatformDesc& desc = {});

    ~Platform();
    Platform(Platform&& other) noexcept;
    Platform& operator=(Platform&& other) noexcept;
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;

    /// Drain all pending OS events. Call once per frame: starts a new input frame,
    /// applies the events to input(), and returns the non-input events.
    /// The span is valid until the next call.
    std::span<const PlatformEvent> poll_events();

    [[nodiscard]] const InputState& input() const noexcept;
    /// Becomes true on a QuitEvent and stays true.
    [[nodiscard]] bool quit_requested() const noexcept;
    [[nodiscard]] bool has_video() const noexcept;

    void set_raw_event_hook(RawEventHook hook);

private:
    struct Impl;
    explicit Platform(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace plato
