// Raw input state: what is held, pressed and released this frame.
//
// This header has no SDL dependency. The platform layer feeds it OS events through
// the on_*() functions; tests feed it synthetic events the same way. Game code should
// normally read input through an ActionMap (actions.hpp) rather than raw keys.
//
// Frame rules: begin_frame() clears this frame's edges (pressed/released) and deltas,
// then events arrive. A key pressed and released within one frame reports both
// pressed and released, so quick taps are never lost.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <array>
#include <bitset>
#include <optional>
#include <string_view>
#include <vector>

namespace plato {

// Keys are physical positions, not characters: Key::W is the key where W sits on a
// US layout, wherever the user's layout puts the letter. Values are USB HID usage
// codes (the same numbering SDL scancodes use).
// clang-format off
#define PLATO_KEY_LIST(KEY)                                                                        \
    KEY(A, 4) KEY(B, 5) KEY(C, 6) KEY(D, 7) KEY(E, 8) KEY(F, 9) KEY(G, 10) KEY(H, 11) KEY(I, 12)   \
    KEY(J, 13) KEY(K, 14) KEY(L, 15) KEY(M, 16) KEY(N, 17) KEY(O, 18) KEY(P, 19) KEY(Q, 20)        \
    KEY(R, 21) KEY(S, 22) KEY(T, 23) KEY(U, 24) KEY(V, 25) KEY(W, 26) KEY(X, 27) KEY(Y, 28)        \
    KEY(Z, 29)                                                                                     \
    KEY(Num1, 30) KEY(Num2, 31) KEY(Num3, 32) KEY(Num4, 33) KEY(Num5, 34)                          \
    KEY(Num6, 35) KEY(Num7, 36) KEY(Num8, 37) KEY(Num9, 38) KEY(Num0, 39)                          \
    KEY(Enter, 40) KEY(Escape, 41) KEY(Backspace, 42) KEY(Tab, 43) KEY(Space, 44)                  \
    KEY(Minus, 45) KEY(Equals, 46) KEY(LeftBracket, 47) KEY(RightBracket, 48) KEY(Backslash, 49)   \
    KEY(Semicolon, 51) KEY(Apostrophe, 52) KEY(Grave, 53) KEY(Comma, 54) KEY(Period, 55)           \
    KEY(Slash, 56) KEY(CapsLock, 57)                                                               \
    KEY(F1, 58) KEY(F2, 59) KEY(F3, 60) KEY(F4, 61) KEY(F5, 62) KEY(F6, 63)                        \
    KEY(F7, 64) KEY(F8, 65) KEY(F9, 66) KEY(F10, 67) KEY(F11, 68) KEY(F12, 69)                     \
    KEY(PrintScreen, 70) KEY(ScrollLock, 71) KEY(Pause, 72) KEY(Insert, 73) KEY(Home, 74)          \
    KEY(PageUp, 75) KEY(Delete, 76) KEY(End, 77) KEY(PageDown, 78)                                 \
    KEY(Right, 79) KEY(Left, 80) KEY(Down, 81) KEY(Up, 82)                                         \
    KEY(NumLock, 83) KEY(KpDivide, 84) KEY(KpMultiply, 85) KEY(KpMinus, 86) KEY(KpPlus, 87)        \
    KEY(KpEnter, 88) KEY(Kp1, 89) KEY(Kp2, 90) KEY(Kp3, 91) KEY(Kp4, 92) KEY(Kp5, 93)              \
    KEY(Kp6, 94) KEY(Kp7, 95) KEY(Kp8, 96) KEY(Kp9, 97) KEY(Kp0, 98) KEY(KpPeriod, 99)             \
    KEY(LeftCtrl, 224) KEY(LeftShift, 225) KEY(LeftAlt, 226) KEY(LeftSuper, 227)                   \
    KEY(RightCtrl, 228) KEY(RightShift, 229) KEY(RightAlt, 230) KEY(RightSuper, 231)
// clang-format on

enum class Key : u16 {
    Unknown = 0,
#define PLATO_DETAIL_KEY_ENUM(name, value) name = (value),
    PLATO_KEY_LIST(PLATO_DETAIL_KEY_ENUM)
#undef PLATO_DETAIL_KEY_ENUM
};

/// Name as written in the enum ("W", "LeftShift"), or "Unknown".
[[nodiscard]] std::string_view key_name(Key key) noexcept;
/// Inverse of key_name(), for reading bindings from data files.
[[nodiscard]] std::optional<Key> key_from_name(std::string_view name) noexcept;

enum class MouseButton : u8 { Left = 1, Middle = 2, Right = 3, X1 = 4, X2 = 5 };

/// Positional names (South = bottom face button: A on Xbox, Cross on PlayStation).
enum class GamepadButton : u8 {
    South,
    East,
    West,
    North,
    Back,
    Guide,
    Start,
    LeftStick,
    RightStick,
    LeftShoulder,
    RightShoulder,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    Misc1,
    RightPaddle1,
    LeftPaddle1,
    RightPaddle2,
    LeftPaddle2,
    Touchpad,
};

/// Sticks report -1..1 (Y positive is *down*, as SDL reports it); triggers 0..1.
enum class GamepadAxis : u8 { LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger };

/// Down/pressed/released state for a fixed set of buttons.
template <usize N>
struct ButtonStates {
    std::bitset<N> down;
    std::bitset<N> pressed;  ///< Went down this frame.
    std::bitset<N> released; ///< Went up this frame.

    void set(usize index, bool is_down) noexcept {
        if (index >= N) {
            return;
        }
        if (is_down && !down[index]) {
            pressed.set(index);
        } else if (!is_down && down[index]) {
            released.set(index);
        }
        down.set(index, is_down);
    }
    void clear_edges() noexcept {
        pressed.reset();
        released.reset();
    }
    void release_all() noexcept {
        released |= down;
        down.reset();
    }
};

class InputState {
public:
    static constexpr usize key_count = 512;
    static constexpr usize mouse_button_count = 8;
    static constexpr usize gamepad_button_count = 32;
    static constexpr usize gamepad_axis_count = 6;

    struct Gamepad {
        u32 id = 0; ///< Stable while connected; assigned by the platform layer.
        ButtonStates<gamepad_button_count> buttons;
        std::array<f32, gamepad_axis_count> axes{};
    };

    /// Start a new frame: clear pressed/released edges and per-frame deltas.
    void begin_frame() noexcept;

    // --- Event feed ------------------------------------------------------------
    void on_key(Key key, bool down) noexcept;
    void on_mouse_button(MouseButton button, bool down) noexcept;
    void on_mouse_motion(vec2 position, vec2 delta) noexcept;
    void on_mouse_wheel(vec2 delta) noexcept;
    void on_gamepad_added(u32 id);
    void on_gamepad_removed(u32 id) noexcept;
    void on_gamepad_button(u32 id, GamepadButton button, bool down) noexcept;
    void on_gamepad_axis(u32 id, GamepadAxis axis, f32 value) noexcept;
    /// Release everything held, e.g. when the window loses focus (no stuck keys).
    void release_all() noexcept;

    // --- Sharing with a UI ---------------------------------------------------------
    /// Read as if no key were held or touched this frame. For a copy handed to the
    /// game while a UI has the keyboard; held game actions see a normal release.
    void hide_keyboard() noexcept;
    /// Read as if no mouse button were held and the mouse had not moved or scrolled.
    /// The position is kept.
    void hide_mouse() noexcept;

    // --- Keyboard and mouse ----------------------------------------------------
    [[nodiscard]] bool key_down(Key key) const noexcept { return test(keys_.down, key); }
    [[nodiscard]] bool key_pressed(Key key) const noexcept { return test(keys_.pressed, key); }
    [[nodiscard]] bool key_released(Key key) const noexcept { return test(keys_.released, key); }

    [[nodiscard]] bool mouse_down(MouseButton b) const noexcept { return test(mouse_.down, b); }
    [[nodiscard]] bool mouse_pressed(MouseButton b) const noexcept {
        return test(mouse_.pressed, b);
    }
    [[nodiscard]] bool mouse_released(MouseButton b) const noexcept {
        return test(mouse_.released, b);
    }

    /// Position in window coordinates.
    [[nodiscard]] vec2 mouse_position() const noexcept { return mouse_position_; }
    /// Motion this frame (also reported in relative mouse mode).
    [[nodiscard]] vec2 mouse_delta() const noexcept { return mouse_delta_; }
    /// Wheel motion this frame; +y is away from the user.
    [[nodiscard]] vec2 wheel_delta() const noexcept { return wheel_delta_; }

    // --- Gamepads (combined: any connected pad counts) ---------------------------
    [[nodiscard]] bool gamepad_down(GamepadButton button) const noexcept;
    [[nodiscard]] bool gamepad_pressed(GamepadButton button) const noexcept;
    [[nodiscard]] bool gamepad_released(GamepadButton button) const noexcept;
    /// The value with the largest magnitude across connected pads.
    [[nodiscard]] f32 gamepad_axis(GamepadAxis axis) const noexcept;

    [[nodiscard]] const std::vector<Gamepad>& gamepads() const noexcept { return gamepads_; }

private:
    template <usize N, class Enum>
    [[nodiscard]] static bool test(const std::bitset<N>& bits, Enum value) noexcept {
        const auto index = static_cast<usize>(value);
        return index < N && bits[index];
    }

    [[nodiscard]] Gamepad* find_gamepad(u32 id) noexcept;

    ButtonStates<key_count> keys_;
    ButtonStates<mouse_button_count> mouse_;
    vec2 mouse_position_{0.0F};
    vec2 mouse_delta_{0.0F};
    vec2 wheel_delta_{0.0F};
    std::vector<Gamepad> gamepads_;
};

} // namespace plato
