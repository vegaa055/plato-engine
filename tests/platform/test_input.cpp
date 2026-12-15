#include <plato/platform/input.hpp>

#include <doctest/doctest.h>

using plato::GamepadAxis;
using plato::GamepadButton;
using plato::InputState;
using plato::Key;
using plato::MouseButton;
using plato::vec2;

TEST_CASE("key edges last one frame; held state persists") {
    InputState input;
    input.begin_frame();
    input.on_key(Key::W, true);
    CHECK(input.key_down(Key::W));
    CHECK(input.key_pressed(Key::W));
    CHECK_FALSE(input.key_released(Key::W));

    input.begin_frame(); // still held, no new edge
    CHECK(input.key_down(Key::W));
    CHECK_FALSE(input.key_pressed(Key::W));

    input.begin_frame();
    input.on_key(Key::W, false);
    CHECK_FALSE(input.key_down(Key::W));
    CHECK(input.key_released(Key::W));
}

TEST_CASE("a tap within one frame reports both edges") {
    InputState input;
    input.begin_frame();
    input.on_key(Key::Space, true);
    input.on_key(Key::Space, false);
    CHECK_FALSE(input.key_down(Key::Space));
    CHECK(input.key_pressed(Key::Space));
    CHECK(input.key_released(Key::Space));
}

TEST_CASE("out-of-range keys are ignored") {
    InputState input;
    input.on_key(static_cast<Key>(9999), true);
    CHECK_FALSE(input.key_down(static_cast<Key>(9999)));
}

TEST_CASE("mouse motion and wheel accumulate per frame") {
    InputState input;
    input.begin_frame();
    input.on_mouse_motion(vec2(10.0F, 20.0F), vec2(1.0F, 2.0F));
    input.on_mouse_motion(vec2(13.0F, 24.0F), vec2(3.0F, 4.0F));
    input.on_mouse_wheel(vec2(0.0F, 1.0F));
    input.on_mouse_button(MouseButton::Right, true);

    CHECK(input.mouse_position() == vec2(13.0F, 24.0F));
    CHECK(input.mouse_delta() == vec2(4.0F, 6.0F));
    CHECK(input.wheel_delta().y == 1.0F);
    CHECK(input.mouse_pressed(MouseButton::Right));

    input.begin_frame();
    CHECK(input.mouse_delta() == vec2(0.0F));
    CHECK(input.wheel_delta() == vec2(0.0F));
    CHECK(input.mouse_position() == vec2(13.0F, 24.0F)); // position is kept
    CHECK(input.mouse_down(MouseButton::Right));
}

TEST_CASE("gamepads combine: any button, strongest axis") {
    InputState input;
    input.on_gamepad_added(1);
    input.on_gamepad_added(2);
    input.on_gamepad_added(2); // duplicate add is ignored
    REQUIRE(input.gamepads().size() == 2);

    input.on_gamepad_axis(1, GamepadAxis::LeftX, 0.3F);
    input.on_gamepad_axis(2, GamepadAxis::LeftX, -0.8F);
    CHECK(input.gamepad_axis(GamepadAxis::LeftX) == doctest::Approx(-0.8F));

    input.on_gamepad_button(2, GamepadButton::South, true);
    CHECK(input.gamepad_down(GamepadButton::South));
    CHECK(input.gamepad_pressed(GamepadButton::South));

    input.on_gamepad_removed(2);
    CHECK_FALSE(input.gamepad_down(GamepadButton::South));
    CHECK(input.gamepad_axis(GamepadAxis::LeftX) == doctest::Approx(0.3F));

    input.on_gamepad_button(99, GamepadButton::North, true); // unknown pad: ignored
    CHECK_FALSE(input.gamepad_down(GamepadButton::North));
}

TEST_CASE("release_all prevents stuck keys after focus loss") {
    InputState input;
    input.on_gamepad_added(1);
    input.on_key(Key::LeftShift, true);
    input.on_mouse_button(MouseButton::Left, true);
    input.on_gamepad_axis(1, GamepadAxis::RightTrigger, 1.0F);

    input.begin_frame();
    input.release_all();
    CHECK_FALSE(input.key_down(Key::LeftShift));
    CHECK(input.key_released(Key::LeftShift));
    CHECK_FALSE(input.mouse_down(MouseButton::Left));
    CHECK(input.gamepad_axis(GamepadAxis::RightTrigger) == 0.0F);
}

TEST_CASE("key names round trip") {
    CHECK(plato::key_name(Key::W) == "W");
    CHECK(plato::key_name(Key::X) == "X");
    CHECK(plato::key_name(Key::LeftShift) == "LeftShift");
    CHECK(plato::key_name(Key::Unknown) == "Unknown");
    CHECK(plato::key_from_name("Escape") == Key::Escape);
    CHECK(plato::key_from_name("KpEnter") == Key::KpEnter);
    CHECK_FALSE(plato::key_from_name("NotAKey").has_value());
}
