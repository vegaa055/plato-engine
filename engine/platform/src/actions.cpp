#include <plato/core/assert.hpp>
#include <plato/platform/actions.hpp>

#include <cmath>

namespace plato {
namespace {

struct Sample {
    f32 value = 0.0F;
    bool tapped = false; ///< Went down and up again within this frame.
};

template <class... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};

f32 apply_deadzone(f32 raw, f32 deadzone) noexcept {
    const f32 magnitude = std::abs(raw);
    if (magnitude <= deadzone || deadzone >= 1.0F) {
        return 0.0F;
    }
    return std::copysign((magnitude - deadzone) / (1.0F - deadzone), raw);
}

Sample sample(const InputBinding& binding, const InputState& input) noexcept {
    return std::visit(
        Overloaded{
            [&](const KeyBinding& b) {
                return Sample{input.key_down(b.key) ? b.scale : 0.0F,
                              input.key_pressed(b.key) && !input.key_down(b.key)};
            },
            [&](const KeyAxisBinding& b) {
                const f32 positive = input.key_down(b.positive) ? 1.0F : 0.0F;
                const f32 negative = input.key_down(b.negative) ? 1.0F : 0.0F;
                return Sample{positive - negative, false};
            },
            [&](const MouseButtonBinding& b) {
                return Sample{input.mouse_down(b.button) ? 1.0F : 0.0F,
                              input.mouse_pressed(b.button) && !input.mouse_down(b.button)};
            },
            [&](const MouseAxisBinding& b) {
                f32 raw = 0.0F;
                switch (b.axis) {
                case MouseAxis::X: raw = input.mouse_delta().x; break;
                case MouseAxis::Y: raw = input.mouse_delta().y; break;
                case MouseAxis::WheelX: raw = input.wheel_delta().x; break;
                case MouseAxis::WheelY: raw = input.wheel_delta().y; break;
                }
                return Sample{raw * b.scale, false};
            },
            [&](const GamepadButtonBinding& b) {
                return Sample{input.gamepad_down(b.button) ? b.scale : 0.0F,
                              input.gamepad_pressed(b.button) && !input.gamepad_down(b.button)};
            },
            [&](const GamepadAxisBinding& b) {
                return Sample{apply_deadzone(input.gamepad_axis(b.axis), b.deadzone) * b.scale,
                              false};
            },
        },
        binding);
}

const ActionState& empty_state() noexcept {
    static const ActionState state{};
    return state;
}

} // namespace

ActionId ActionMap::bind(std::string_view name, InputBinding binding) {
    const ActionId id(name);
    if (const auto it = index_.find(id); it != index_.end()) {
        Action& action = actions_[it->second];
        PLATO_VERIFY(action.name == name, "action names '{}' and '{}' hash to the same id",
                     action.name, name);
        action.bindings.push_back(binding);
        return id;
    }
    index_.emplace(id, actions_.size());
    actions_.push_back(
        Action{.id = id, .name = std::string(name), .bindings = {binding}, .state = {}});
    return id;
}

void ActionMap::unbind_all(ActionId id) noexcept {
    if (const auto it = index_.find(id); it != index_.end()) {
        actions_[it->second].bindings.clear();
    }
}

void ActionMap::update(const InputState& input) noexcept {
    for (Action& action : actions_) {
        f32 strongest = 0.0F;
        bool tapped = false;
        for (const InputBinding& binding : action.bindings) {
            const Sample s = sample(binding, input);
            if (std::abs(s.value) > std::abs(strongest)) {
                strongest = s.value;
            }
            tapped = tapped || s.tapped;
        }

        ActionState& state = action.state;
        const bool was_down = state.down;
        state.value = strongest;
        state.down = std::abs(strongest) >= press_threshold;
        state.pressed = (state.down && !was_down) || (tapped && !was_down);
        state.released = (!state.down && was_down) || (tapped && !state.down);
    }
}

const ActionState& ActionMap::state(ActionId id) const noexcept {
    const auto it = index_.find(id);
    return it == index_.end() ? empty_state() : actions_[it->second].state;
}

} // namespace plato
