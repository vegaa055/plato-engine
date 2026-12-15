#include <plato/core/log.hpp>
#include <plato/core/version.hpp>
#include <plato/platform/platform.hpp>

#include <SDL3/SDL.h>
// SDL_MAIN_HANDLED: declare SDL_SetMainReady() without SDL taking over main().
#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace plato {
namespace {

// Plato's enums use the same numbering as SDL, so conversion is a cast.
static_assert(static_cast<int>(Key::A) == SDL_SCANCODE_A);
static_assert(static_cast<int>(Key::Num1) == SDL_SCANCODE_1);
static_assert(static_cast<int>(Key::Escape) == SDL_SCANCODE_ESCAPE);
static_assert(static_cast<int>(Key::Semicolon) == SDL_SCANCODE_SEMICOLON);
static_assert(static_cast<int>(Key::F12) == SDL_SCANCODE_F12);
static_assert(static_cast<int>(Key::Up) == SDL_SCANCODE_UP);
static_assert(static_cast<int>(Key::KpPeriod) == SDL_SCANCODE_KP_PERIOD);
static_assert(static_cast<int>(Key::LeftCtrl) == SDL_SCANCODE_LCTRL);
static_assert(static_cast<int>(Key::RightSuper) == SDL_SCANCODE_RGUI);
static_assert(InputState::key_count == SDL_SCANCODE_COUNT);
static_assert(static_cast<int>(MouseButton::Left) == SDL_BUTTON_LEFT);
static_assert(static_cast<int>(MouseButton::X2) == SDL_BUTTON_X2);
static_assert(static_cast<int>(GamepadButton::South) == SDL_GAMEPAD_BUTTON_SOUTH);
static_assert(static_cast<int>(GamepadButton::DpadRight) == SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
static_assert(static_cast<int>(GamepadButton::Touchpad) == SDL_GAMEPAD_BUTTON_TOUCHPAD);
static_assert(InputState::gamepad_button_count >= SDL_GAMEPAD_BUTTON_COUNT);
static_assert(static_cast<int>(GamepadAxis::LeftX) == SDL_GAMEPAD_AXIS_LEFTX);
static_assert(static_cast<int>(GamepadAxis::RightTrigger) == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
static_assert(InputState::gamepad_axis_count == SDL_GAMEPAD_AXIS_COUNT);

std::atomic<bool> g_platform_alive{false};

f32 normalize_axis(Sint16 value) noexcept {
    return std::max(-1.0F, static_cast<f32>(value) / 32767.0F);
}

} // namespace

struct Platform::Impl {
    InputState input;
    std::vector<PlatformEvent> events;
    std::unordered_map<SDL_JoystickID, SDL_Gamepad*> gamepads;
    RawEventHook raw_hook;
    bool quit = false;
    bool video = false;

    ~Impl() {
        for (const auto& [id, gamepad] : gamepads) {
            SDL_CloseGamepad(gamepad);
        }
        SDL_Quit();
        g_platform_alive.store(false);
    }

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    void handle(const SDL_Event& event);
    void handle_window(const SDL_WindowEvent& event);
    void open_gamepad(SDL_JoystickID id);
    void close_gamepad(SDL_JoystickID id);
};

Result<Platform> Platform::create(const PlatformDesc& desc) {
    if (g_platform_alive.exchange(true)) {
        return fail(ErrorCode::AlreadyExists, "a Platform already exists");
    }

    SDL_SetMainReady(); // we provide main() ourselves, not SDL_main
    const std::string version(version_string);
    SDL_SetAppMetadata(desc.app_name.c_str(), version.c_str(), "dev.plato.engine");

    SDL_InitFlags flags = SDL_INIT_EVENTS;
    if (desc.video) {
        flags |= SDL_INIT_VIDEO;
    }
    if (desc.gamepads) {
        flags |= SDL_INIT_GAMEPAD;
    }
    if (!SDL_Init(flags)) {
        g_platform_alive.store(false);
        return fail(ErrorCode::Unsupported, "SDL_Init failed: {}", SDL_GetError());
    }

    auto impl = std::make_unique<Impl>();
    impl->video = desc.video;

    const int sdl_version = SDL_GetVersion();
    const char* video_driver = desc.video ? SDL_GetCurrentVideoDriver() : nullptr;
    PLATO_LOG_INFO("Platform: SDL {}.{}.{}, video driver '{}'", SDL_VERSIONNUM_MAJOR(sdl_version),
                   SDL_VERSIONNUM_MINOR(sdl_version), SDL_VERSIONNUM_MICRO(sdl_version),
                   video_driver != nullptr ? video_driver : "none");
    return Platform(std::move(impl));
}

void sleep_precise(f64 seconds) noexcept {
    if (seconds > 0.0) {
        SDL_DelayPrecise(static_cast<Uint64>(seconds * 1e9));
    }
}

Platform::Platform(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}

Platform::~Platform() = default;
Platform::Platform(Platform&& other) noexcept = default;
Platform& Platform::operator=(Platform&& other) noexcept = default;

std::span<const PlatformEvent> Platform::poll_events() {
    Impl& impl = *impl_;
    impl.events.clear();
    impl.input.begin_frame();

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (impl.raw_hook) {
            impl.raw_hook(event);
        }
        impl.handle(event);
    }
    return impl.events;
}

const InputState& Platform::input() const noexcept {
    return impl_->input;
}

bool Platform::quit_requested() const noexcept {
    return impl_->quit;
}

bool Platform::has_video() const noexcept {
    return impl_->video;
}

void Platform::set_raw_event_hook(RawEventHook hook) {
    impl_->raw_hook = std::move(hook);
}

void Platform::Impl::handle(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_QUIT:
        quit = true;
        events.emplace_back(QuitEvent{});
        break;

    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (!event.key.repeat) {
            input.on_key(static_cast<Key>(event.key.scancode), event.key.down);
        }
        break;

    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        input.on_mouse_button(static_cast<MouseButton>(event.button.button), event.button.down);
        break;

    case SDL_EVENT_MOUSE_MOTION:
        input.on_mouse_motion(vec2(event.motion.x, event.motion.y),
                              vec2(event.motion.xrel, event.motion.yrel));
        break;

    case SDL_EVENT_MOUSE_WHEEL: {
        const f32 sign = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0F : 1.0F;
        input.on_mouse_wheel(vec2(event.wheel.x, event.wheel.y) * sign);
        break;
    }

    case SDL_EVENT_GAMEPAD_ADDED: open_gamepad(event.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_REMOVED: close_gamepad(event.gdevice.which); break;

    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        input.on_gamepad_button(event.gbutton.which,
                                static_cast<GamepadButton>(event.gbutton.button),
                                event.gbutton.down);
        break;

    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        input.on_gamepad_axis(event.gaxis.which, static_cast<GamepadAxis>(event.gaxis.axis),
                              normalize_axis(event.gaxis.value));
        break;

    default:
        if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) {
            handle_window(event.window);
        }
        break;
    }
}

void Platform::Impl::handle_window(const SDL_WindowEvent& event) {
    WindowEvent out{.window_id = event.windowID,
                    .type = WindowEventType::CloseRequested,
                    .width = 0,
                    .height = 0};
    switch (event.type) {
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: out.type = WindowEventType::CloseRequested; break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        out.type = WindowEventType::Resized;
        out.width = event.data1;
        out.height = event.data2;
        break;
    case SDL_EVENT_WINDOW_MINIMIZED: out.type = WindowEventType::Minimized; break;
    case SDL_EVENT_WINDOW_RESTORED: out.type = WindowEventType::Restored; break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: out.type = WindowEventType::FocusGained; break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        out.type = WindowEventType::FocusLost;
        input.release_all(); // keys released while unfocused never reach us
        break;
    default: return; // other window events are not interesting yet
    }
    events.emplace_back(out);
}

void Platform::Impl::open_gamepad(SDL_JoystickID id) {
    if (gamepads.contains(id)) {
        return;
    }
    SDL_Gamepad* gamepad = SDL_OpenGamepad(id);
    if (gamepad == nullptr) {
        PLATO_LOG_WARN("Could not open gamepad {}: {}", id, SDL_GetError());
        return;
    }
    gamepads.emplace(id, gamepad);
    input.on_gamepad_added(id);

    const char* name = SDL_GetGamepadName(gamepad);
    events.emplace_back(GamepadEvent{
        .gamepad_id = id, .connected = true, .name = name != nullptr ? name : "Unknown gamepad"});
}

void Platform::Impl::close_gamepad(SDL_JoystickID id) {
    const auto it = gamepads.find(id);
    if (it == gamepads.end()) {
        return;
    }
    SDL_CloseGamepad(it->second);
    gamepads.erase(it);
    input.on_gamepad_removed(id);
    events.emplace_back(GamepadEvent{.gamepad_id = id, .connected = false, .name = {}});
}

} // namespace plato
