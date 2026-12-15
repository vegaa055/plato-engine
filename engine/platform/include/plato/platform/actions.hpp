// Input actions: game code asks about *actions* ("ship.thrust"), never raw keys.
//
//   ActionMap actions;
//   actions.bind("ship.yaw", KeyAxisBinding{Key::A, Key::D});
//   actions.bind("ship.yaw", GamepadAxisBinding{GamepadAxis::LeftX});
//   actions.bind("app.quit", KeyBinding{Key::Escape});
//
//   // once per frame, after the platform has pumped events:
//   actions.update(platform.input());
//   if (actions.pressed("app.quit"_action)) { ... }
//   const float yaw = actions.value("ship.yaw"_action);   // -1..1
//
// Several bindings can drive one action; the one with the largest magnitude wins, so
// keyboard and gamepad work side by side. Bindings are plain data, ready to be loaded
// from asset files once reflection exists (Phase 2).
//
// Edges (pressed/released) are per *frame*. The fixed-step simulation may run zero or
// several ticks per frame, so the main loop (Phase 0.5) turns edges into commands for
// the simulation instead of letting it read them directly.
#pragma once

#include <plato/core/id.hpp>
#include <plato/core/types.hpp>
#include <plato/platform/input.hpp>

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace plato {

struct ActionIdTag {};
using ActionId = NamedId<ActionIdTag>;

namespace literals {

consteval ActionId operator""_action(const char* text, std::size_t length) {
    return ActionId(std::string_view(text, length));
}

} // namespace literals

enum class MouseAxis : u8 { X, Y, WheelX, WheelY };

/// Key held -> `scale` (default 1).
struct KeyBinding {
    Key key;
    f32 scale = 1.0F;
};

/// Two keys form an axis: negative -> -1, positive -> +1, both -> 0.
struct KeyAxisBinding {
    Key negative;
    Key positive;
};

struct MouseButtonBinding {
    MouseButton button;
};

/// Mouse motion or wheel this frame, times `scale`. Unbounded (not -1..1).
struct MouseAxisBinding {
    MouseAxis axis;
    f32 scale = 1.0F;
};

struct GamepadButtonBinding {
    GamepadButton button;
    f32 scale = 1.0F;
};

/// Stick or trigger. Values inside the deadzone read 0; the rest is rescaled to
/// start from 0 at the deadzone edge, so there is no jump.
struct GamepadAxisBinding {
    GamepadAxis axis;
    f32 scale = 1.0F;
    f32 deadzone = 0.15F;
};

using InputBinding = std::variant<KeyBinding, KeyAxisBinding, MouseButtonBinding, MouseAxisBinding,
                                  GamepadButtonBinding, GamepadAxisBinding>;

struct ActionState {
    f32 value = 0.0F;      ///< Strongest binding this frame.
    bool down = false;     ///< |value| >= ActionMap::press_threshold.
    bool pressed = false;  ///< Became down this frame (or was tapped within it).
    bool released = false; ///< Stopped being down this frame (or was tapped within it).
};

class ActionMap {
public:
    static constexpr f32 press_threshold = 0.5F;

    struct Action {
        ActionId id;
        std::string name;
        std::vector<InputBinding> bindings;
        ActionState state;
    };

    /// Add a binding, creating the action on first use. Returns the action's ID.
    ActionId bind(std::string_view name, InputBinding binding);
    /// Remove all bindings of an action (the action itself stays, reading zero).
    void unbind_all(ActionId id) noexcept;

    /// Recompute every action from this frame's input.
    void update(const InputState& input) noexcept;

    /// State of an action. Unknown actions read as all zero/false.
    [[nodiscard]] const ActionState& state(ActionId id) const noexcept;
    [[nodiscard]] f32 value(ActionId id) const noexcept { return state(id).value; }
    [[nodiscard]] bool down(ActionId id) const noexcept { return state(id).down; }
    [[nodiscard]] bool pressed(ActionId id) const noexcept { return state(id).pressed; }
    [[nodiscard]] bool released(ActionId id) const noexcept { return state(id).released; }

    [[nodiscard]] bool contains(ActionId id) const noexcept { return index_.contains(id); }
    /// Every action, for debug UI and saving bindings.
    [[nodiscard]] std::span<const Action> actions() const noexcept { return actions_; }

private:
    std::vector<Action> actions_;
    std::unordered_map<ActionId, usize> index_;
};

} // namespace plato
