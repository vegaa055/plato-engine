#include <plato/platform/input.hpp>

#include <algorithm>
#include <cmath>

namespace plato {

std::string_view key_name(Key key) noexcept {
    switch (key) {
#define PLATO_DETAIL_KEY_NAME(name, value)                                                         \
    case Key::name: return #name;
        PLATO_KEY_LIST(PLATO_DETAIL_KEY_NAME)
#undef PLATO_DETAIL_KEY_NAME
    case Key::Unknown: break;
    }
    return "Unknown";
}

std::optional<Key> key_from_name(std::string_view name) noexcept {
#define PLATO_DETAIL_KEY_FROM_NAME(key_name_token, value)                                          \
    if (name == #key_name_token) {                                                                 \
        return Key::key_name_token;                                                                \
    }
    PLATO_KEY_LIST(PLATO_DETAIL_KEY_FROM_NAME)
#undef PLATO_DETAIL_KEY_FROM_NAME
    return std::nullopt;
}

void InputState::begin_frame() noexcept {
    keys_.clear_edges();
    mouse_.clear_edges();
    for (Gamepad& pad : gamepads_) {
        pad.buttons.clear_edges();
    }
    mouse_delta_ = vec2(0.0F);
    wheel_delta_ = vec2(0.0F);
}

void InputState::on_key(Key key, bool down) noexcept {
    keys_.set(static_cast<usize>(key), down);
}

void InputState::on_mouse_button(MouseButton button, bool down) noexcept {
    mouse_.set(static_cast<usize>(button), down);
}

void InputState::on_mouse_motion(vec2 position, vec2 delta) noexcept {
    mouse_position_ = position;
    mouse_delta_ += delta;
}

void InputState::on_mouse_wheel(vec2 delta) noexcept {
    wheel_delta_ += delta;
}

void InputState::on_gamepad_added(u32 id) {
    if (find_gamepad(id) == nullptr) {
        gamepads_.push_back(Gamepad{.id = id, .buttons = {}, .axes = {}});
    }
}

void InputState::on_gamepad_removed(u32 id) noexcept {
    std::erase_if(gamepads_, [id](const Gamepad& pad) { return pad.id == id; });
}

void InputState::on_gamepad_button(u32 id, GamepadButton button, bool down) noexcept {
    if (Gamepad* pad = find_gamepad(id)) {
        pad->buttons.set(static_cast<usize>(button), down);
    }
}

void InputState::on_gamepad_axis(u32 id, GamepadAxis axis, f32 value) noexcept {
    const auto index = static_cast<usize>(axis);
    if (Gamepad* pad = find_gamepad(id); pad != nullptr && index < gamepad_axis_count) {
        pad->axes[index] = std::clamp(value, -1.0F, 1.0F);
    }
}

void InputState::release_all() noexcept {
    keys_.release_all();
    mouse_.release_all();
    for (Gamepad& pad : gamepads_) {
        pad.buttons.release_all();
        pad.axes.fill(0.0F);
    }
}

void InputState::hide_keyboard() noexcept {
    keys_ = {};
}

void InputState::hide_mouse() noexcept {
    mouse_ = {};
    mouse_delta_ = vec2(0.0F);
    wheel_delta_ = vec2(0.0F);
}

bool InputState::gamepad_down(GamepadButton button) const noexcept {
    return std::ranges::any_of(
        gamepads_, [button](const Gamepad& pad) { return test(pad.buttons.down, button); });
}

bool InputState::gamepad_pressed(GamepadButton button) const noexcept {
    return std::ranges::any_of(
        gamepads_, [button](const Gamepad& pad) { return test(pad.buttons.pressed, button); });
}

bool InputState::gamepad_released(GamepadButton button) const noexcept {
    return std::ranges::any_of(
        gamepads_, [button](const Gamepad& pad) { return test(pad.buttons.released, button); });
}

f32 InputState::gamepad_axis(GamepadAxis axis) const noexcept {
    const auto index = static_cast<usize>(axis);
    f32 strongest = 0.0F;
    if (index >= gamepad_axis_count) {
        return strongest;
    }
    for (const Gamepad& pad : gamepads_) {
        if (std::abs(pad.axes[index]) > std::abs(strongest)) {
            strongest = pad.axes[index];
        }
    }
    return strongest;
}

InputState::Gamepad* InputState::find_gamepad(u32 id) noexcept {
    const auto it =
        std::ranges::find_if(gamepads_, [id](const Gamepad& pad) { return pad.id == id; });
    return it == gamepads_.end() ? nullptr : &*it;
}

} // namespace plato
