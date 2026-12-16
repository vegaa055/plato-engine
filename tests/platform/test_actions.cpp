#include <plato/platform/actions.hpp>

#include <doctest/doctest.h>

using namespace plato;
using namespace plato::literals;

TEST_CASE("a key binding drives down, pressed and released") {
    ActionMap actions;
    const ActionId jump = actions.bind("jump", KeyBinding{.key = Key::Space});
    CHECK(jump == "jump"_action);

    InputState input;
    input.begin_frame();
    input.on_key(Key::Space, true);
    actions.update(input);
    CHECK(actions.down(jump));
    CHECK(actions.pressed(jump));
    CHECK(actions.value(jump) == 1.0F);

    input.begin_frame();
    actions.update(input);
    CHECK(actions.down(jump));
    CHECK_FALSE(actions.pressed(jump));

    input.begin_frame();
    input.on_key(Key::Space, false);
    actions.update(input);
    CHECK_FALSE(actions.down(jump));
    CHECK(actions.released(jump));
}

TEST_CASE("a tap within one frame is not lost") {
    ActionMap actions;
    const ActionId fire = actions.bind("fire", MouseButtonBinding{.button = MouseButton::Left});

    InputState input;
    input.begin_frame();
    input.on_mouse_button(MouseButton::Left, true);
    input.on_mouse_button(MouseButton::Left, false);
    actions.update(input);
    CHECK(actions.pressed(fire));
    CHECK(actions.released(fire));
    CHECK_FALSE(actions.down(fire));
}

TEST_CASE("key axis bindings") {
    ActionMap actions;
    const ActionId yaw =
        actions.bind("yaw", KeyAxisBinding{.negative = Key::A, .positive = Key::D});
    InputState input;

    input.on_key(Key::A, true);
    actions.update(input);
    CHECK(actions.value(yaw) == -1.0F);

    input.on_key(Key::D, true); // both held: cancel out
    actions.update(input);
    CHECK(actions.value(yaw) == 0.0F);

    input.on_key(Key::A, false);
    actions.update(input);
    CHECK(actions.value(yaw) == 1.0F);
}

TEST_CASE("the strongest binding wins") {
    ActionMap actions;
    actions.bind("thrust", KeyBinding{.key = Key::W});
    const ActionId thrust = actions.bind(
        "thrust",
        GamepadAxisBinding{.axis = GamepadAxis::RightTrigger, .scale = 1.0F, .deadzone = 0.0F});

    InputState input;
    input.on_gamepad_added(1);
    input.on_gamepad_axis(1, GamepadAxis::RightTrigger, 0.3F);
    actions.update(input);
    CHECK(actions.value(thrust) == doctest::Approx(0.3F));
    CHECK_FALSE(actions.down(thrust)); // below the press threshold

    input.on_key(Key::W, true);
    actions.update(input);
    CHECK(actions.value(thrust) == 1.0F);
    CHECK(actions.down(thrust));
}

TEST_CASE("gamepad deadzone is rescaled without a jump") {
    ActionMap actions;
    const ActionId steer = actions.bind(
        "steer", GamepadAxisBinding{.axis = GamepadAxis::LeftX, .scale = 1.0F, .deadzone = 0.15F});
    const ActionId pitch = actions.bind(
        "pitch", GamepadAxisBinding{.axis = GamepadAxis::LeftY, .scale = -1.0F, .deadzone = 0.15F});
    InputState input;
    input.on_gamepad_added(1);

    input.on_gamepad_axis(1, GamepadAxis::LeftX, 0.1F);
    actions.update(input);
    CHECK(actions.value(steer) == 0.0F);

    input.on_gamepad_axis(1, GamepadAxis::LeftX, 0.575F); // (0.575 - 0.15) / 0.85
    actions.update(input);
    CHECK(actions.value(steer) == doctest::Approx(0.5F));

    input.on_gamepad_axis(1, GamepadAxis::LeftX, -1.0F);
    input.on_gamepad_axis(1, GamepadAxis::LeftY, -1.0F); // stick fully up
    actions.update(input);
    CHECK(actions.value(steer) == doctest::Approx(-1.0F));
    CHECK(actions.value(pitch) == doctest::Approx(1.0F)); // flipped by scale
}

TEST_CASE("mouse axis bindings are scaled and unbounded") {
    ActionMap actions;
    const ActionId look =
        actions.bind("look", MouseAxisBinding{.axis = MouseAxis::X, .scale = 0.5F});
    InputState input;
    input.begin_frame();
    input.on_mouse_motion(vec2(0.0F), vec2(40.0F, 0.0F));
    actions.update(input);
    CHECK(actions.value(look) == 20.0F);

    input.begin_frame(); // no motion this frame
    actions.update(input);
    CHECK(actions.value(look) == 0.0F);
}

TEST_CASE("unknown actions read as zero; unbinding silences an action") {
    ActionMap actions;
    CHECK_FALSE(actions.contains("missing"_action));
    CHECK(actions.value("missing"_action) == 0.0F);
    CHECK_FALSE(actions.pressed("missing"_action));

    const ActionId boost = actions.bind("boost", KeyBinding{.key = Key::LeftShift});
    InputState input;
    input.on_key(Key::LeftShift, true);
    actions.unbind_all(boost);
    actions.update(input);
    CHECK(actions.contains(boost));
    CHECK_FALSE(actions.down(boost));
    REQUIRE(actions.actions().size() == 1);
    CHECK(actions.actions()[0].name == "boost");
}

TEST_CASE("hiding a device from actions releases what it held, cleanly") {
    // How the sandbox shares input with the debug UI: the game's actions read a copy
    // with the UI's devices hidden.
    ActionMap actions;
    const ActionId fire = actions.bind("fire", MouseButtonBinding{.button = MouseButton::Left});
    const ActionId walk = actions.bind("walk", KeyBinding{.key = Key::W});
    const ActionId look = actions.bind("look", MouseAxisBinding{.axis = MouseAxis::X});

    InputState input;
    input.begin_frame();
    input.on_key(Key::W, true);
    input.on_mouse_button(MouseButton::Left, true);
    input.on_mouse_motion(vec2(100.0F, 50.0F), vec2(7.0F, 0.0F));
    actions.update(input);
    CHECK(actions.down(walk));
    CHECK(actions.down(fire));
    CHECK(actions.value(look) == 7.0F);

    // The UI takes the mouse: the game sees the button released and no motion, but
    // keeps the keyboard.
    InputState game = input;
    game.hide_mouse();
    actions.update(game);
    CHECK(actions.released(fire));
    CHECK_FALSE(actions.down(fire));
    CHECK(actions.value(look) == 0.0F);
    CHECK(actions.down(walk));
    CHECK(game.mouse_position() == input.mouse_position()); // position kept

    // And the keyboard.
    game.hide_keyboard();
    actions.update(game);
    CHECK(actions.released(walk));
    CHECK_FALSE(game.key_down(Key::W));
    CHECK(input.key_down(Key::W)); // the original is untouched
}
