// Platform tests run without a display (video = false) and feed synthetic SDL events,
// so they work on CI machines.

#include <plato/platform/platform.hpp>
#include <plato/platform/window.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <variant>
#include <vector>

using namespace plato;

namespace {

constexpr PlatformDesc headless{.app_name = "Plato tests", .video = false, .gamepads = false};

void push_key(SDL_Scancode scancode, bool down, bool repeat = false) {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = scancode;
    event.key.down = down;
    event.key.repeat = repeat;
    REQUIRE(SDL_PushEvent(&event));
}

} // namespace

TEST_CASE("only one Platform at a time") {
    auto first = Platform::create(headless);
    REQUIRE(first.has_value());

    auto second = Platform::create(headless);
    REQUIRE_FALSE(second.has_value());
    CHECK(second.error().code == ErrorCode::AlreadyExists);
}

TEST_CASE("a Platform can be created again after the first is gone") {
    {
        auto first = Platform::create(headless);
        REQUIRE(first.has_value());
    }
    auto again = Platform::create(headless);
    CHECK(again.has_value());
}

TEST_CASE("windows need a platform with video") {
    auto platform = Platform::create(headless);
    REQUIRE(platform.has_value());
    CHECK_FALSE(platform->has_video());
    const auto window = Window::create(*platform, {});
    REQUIRE_FALSE(window.has_value());
    CHECK(window.error().code == ErrorCode::Unsupported);
}

TEST_CASE("keyboard events reach the input state; repeats are ignored") {
    auto platform = Platform::create(headless);
    REQUIRE(platform.has_value());

    push_key(SDL_SCANCODE_W, true);
    (void)platform->poll_events();
    CHECK(platform->input().key_down(Key::W));
    CHECK(platform->input().key_pressed(Key::W));

    push_key(SDL_SCANCODE_W, true, /*repeat=*/true);
    (void)platform->poll_events();
    CHECK(platform->input().key_down(Key::W));
    CHECK_FALSE(platform->input().key_pressed(Key::W)); // a repeat is not a new press

    push_key(SDL_SCANCODE_W, false);
    (void)platform->poll_events();
    CHECK_FALSE(platform->input().key_down(Key::W));
    CHECK(platform->input().key_released(Key::W));
}

TEST_CASE("mouse events reach the input state") {
    auto platform = Platform::create(headless);
    REQUIRE(platform.has_value());

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 100.0F;
    motion.motion.y = 50.0F;
    motion.motion.xrel = 5.0F;
    motion.motion.yrel = -2.0F;
    REQUIRE(SDL_PushEvent(&motion));

    SDL_Event button{};
    button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    button.button.button = SDL_BUTTON_RIGHT;
    button.button.down = true;
    REQUIRE(SDL_PushEvent(&button));

    (void)platform->poll_events();
    const InputState& input = platform->input();
    CHECK(input.mouse_position() == vec2(100.0F, 50.0F));
    CHECK(input.mouse_delta() == vec2(5.0F, -2.0F));
    CHECK(input.mouse_down(MouseButton::Right));
}

TEST_CASE("quit and window events are reported") {
    auto platform = Platform::create(headless);
    REQUIRE(platform.has_value());
    push_key(SDL_SCANCODE_LSHIFT, true);
    (void)platform->poll_events();
    REQUIRE(platform->input().key_down(Key::LeftShift));

    SDL_Event focus{};
    focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    focus.window.windowID = 7;
    REQUIRE(SDL_PushEvent(&focus));
    SDL_Event resize{};
    resize.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
    resize.window.windowID = 7;
    resize.window.data1 = 1920;
    resize.window.data2 = 1080;
    REQUIRE(SDL_PushEvent(&resize));
    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    REQUIRE(SDL_PushEvent(&quit));

    const auto events = platform->poll_events();
    std::vector<WindowEvent> window_events;
    bool saw_quit = false;
    for (const PlatformEvent& event : events) {
        if (const auto* w = std::get_if<WindowEvent>(&event)) {
            window_events.push_back(*w);
        }
        saw_quit = saw_quit || std::holds_alternative<QuitEvent>(event);
    }

    REQUIRE(window_events.size() == 2);
    CHECK(window_events[0].type == WindowEventType::FocusLost);
    CHECK(window_events[0].window_id == 7);
    CHECK(window_events[1].type == WindowEventType::Resized);
    CHECK(window_events[1].width == 1920);
    CHECK(saw_quit);
    CHECK(platform->quit_requested());
    CHECK_FALSE(platform->input().key_down(Key::LeftShift)); // released on focus loss
}

TEST_CASE("the raw event hook sees every event") {
    auto platform = Platform::create(headless);
    REQUIRE(platform.has_value());
    int seen = 0;
    platform->set_raw_event_hook([&seen](const SDL_Event& event) {
        if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
            ++seen;
        }
    });
    push_key(SDL_SCANCODE_A, true);
    push_key(SDL_SCANCODE_A, false);
    (void)platform->poll_events();
    CHECK(seen == 2);
}
