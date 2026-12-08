#pragma once

#include "nova/core/types.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace nova::platform {

// Backend-independent key codes (physical layout, US names).
enum class Key : u16 {
    Unknown = 0,
    A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
    Numpad0, Numpad1, Numpad2, Numpad3, Numpad4, Numpad5, Numpad6, Numpad7, Numpad8, Numpad9, NumpadDecimal,
    Escape, Enter, Tab, Backspace, Delete, Space, Minus, Equal,
    Left, Right, Up, Down, Home, End,
    LeftShift, RightShift, LeftCtrl, RightCtrl, LeftAlt, RightAlt,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Count
};

enum class MouseButton : u8 { Left, Right, Middle, X1, X2, Count };

// Gamepad buttons (Xbox layout names: South = A, East = B, West = X, North = Y). The triggers are also buttons,
// pressed past half travel, so they can be mapped like any other button.
enum class PadButton : u8 {
    South, East, West, North, Back, Start, Guide, LeftStick, RightStick, LeftShoulder, RightShoulder,
    DpadUp, DpadDown, DpadLeft, DpadRight, LeftTrigger, RightTrigger, Count
};
enum class PadAxis : u8 { LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger, Count };

inline constexpr usize kPadButtonCount = static_cast<usize>(PadButton::Count);
inline constexpr usize kPadAxisCount = static_cast<usize>(PadAxis::Count);

// What one gamepad button acts as during Play: a key, a mouse button, or nothing.
struct PadBind {
    Key key = Key::Unknown;
    MouseButton mouse = MouseButton::Count; // Count = no mouse button
    [[nodiscard]] bool empty() const noexcept { return key == Key::Unknown && mouse == MouseButton::Count; }
};

// Gamepad -> keyboard / mouse mapping. While it is enabled (Play), a mapped button makes Input report its key or
// mouse button as held, so every keyboard-driven system (pawn, Blueprint key events, Lua is_key_down) also runs
// from the pad. Sticks are read separately (Input::pad_stick) for analog movement and look.
struct PadMapping {
    std::array<PadBind, kPadButtonCount> buttons{};
    f32 look_speed = 1.0f;  // right stick look multiplier
    f32 deadzone = 0.18f;   // radial stick deadzone (0..0.9)
    bool invert_y = false;  // right stick vertical
    [[nodiscard]] static PadMapping defaults() noexcept;
};

[[nodiscard]] std::string_view key_name(Key key) noexcept;                     // "W", "Space", "LeftShift", "F5"...
[[nodiscard]] bool key_from_name(std::string_view name, Key& out) noexcept;    // ignores case, spaces, '_' and '-'
[[nodiscard]] std::string_view mouse_button_name(MouseButton b) noexcept;      // "Mouse Left"...
[[nodiscard]] bool mouse_button_from_name(std::string_view name, MouseButton& out) noexcept;
[[nodiscard]] std::string_view pad_button_name(PadButton b) noexcept;          // "A", "B", "LB", "RT", "Start"...
[[nodiscard]] bool pad_button_from_name(std::string_view name, PadButton& out) noexcept;
[[nodiscard]] std::string pad_bind_name(const PadBind& b);                      // "Space", "Mouse Left", "-"
[[nodiscard]] bool pad_bind_from_name(std::string_view name, PadBind& out) noexcept; // "-" or "" = empty

// Plain-text settings file: one "Name = Value" per line ("A = Space", "RT = Mouse Left", "look_speed = 1.2",
// "deadzone = 0.18", "invert_y = 0"). Unknown lines are skipped; buttons the text does not name keep their value.
[[nodiscard]] std::string pad_mapping_to_text(const PadMapping& map);
void pad_mapping_from_text(std::string_view text, PadMapping& map);

// Per-frame input snapshot. Backends feed events between begin_frame() calls;
// gameplay code only reads it.
class Input {
public:
    // Promotes current state to "previous" and clears per-frame deltas. Call once per frame
    // before pumping events.
    void begin_frame() noexcept;

    void on_key(Key key, bool down, bool repeat = false) noexcept;
    void on_mouse_button(MouseButton button, bool down, u8 clicks = 1) noexcept;
    void on_mouse_move(f32 x, f32 y, f32 dx, f32 dy) noexcept;
    void on_mouse_wheel(f32 dy) noexcept;
    void on_text_input(std::string_view utf8);
    void on_file_drop(std::string path);
    void reset() noexcept; // e.g. on focus loss, so keys do not stick

    // ---- Gamepad (one active pad) ----
    void on_pad_connected(bool connected, std::string_view name);
    void on_pad_button(PadButton b, bool down) noexcept;
    void on_pad_axis(PadAxis a, f32 value) noexcept; // sticks -1..1 (+Y = down, as SDL), triggers 0..1
    // Call once per frame after the events: mapped pad buttons then report as their key / mouse button.
    // `enabled` false (editor) turns the mapping off; pad queries keep working either way.
    void apply_pad_mapping(const PadMapping& map, bool enabled) noexcept;

    [[nodiscard]] bool pad_connected() const noexcept { return pad_connected_; }
    [[nodiscard]] const std::string& pad_name() const noexcept { return pad_name_; }
    [[nodiscard]] bool is_down(PadButton b) const noexcept { return pad_down_[index(b)]; }
    [[nodiscard]] bool was_pressed(PadButton b) const noexcept {
        return pad_pressed_frame_[index(b)] || (pad_down_[index(b)] && !prev_pad_down_[index(b)]);
    }
    [[nodiscard]] bool was_released(PadButton b) const noexcept {
        return pad_released_frame_[index(b)] || (!pad_down_[index(b)] && prev_pad_down_[index(b)]);
    }
    [[nodiscard]] f32 pad_axis(PadAxis a) const noexcept { return pad_axes_[index(a)]; }
    // A stick with a radial deadzone, rescaled so it still reaches 1 at full tilt. +Y = up / forward.
    void pad_stick(bool right_stick, f32 deadzone, f32& x, f32& y) const noexcept;

    [[nodiscard]] bool is_down(Key key) const noexcept { return keys_[index(key)] || vkeys_[index(key)]; }
    [[nodiscard]] bool was_pressed(Key key) const noexcept {
        const usize i = index(key);
        return pressed_this_frame_[i] || vkey_pressed_[i] || (is_down(key) && !prev_keys_[i] && !prev_vkeys_[i]);
    }
    [[nodiscard]] bool was_pressed_or_repeat(Key key) const noexcept {
        return was_pressed(key) || repeated_keys_[index(key)];
    }
    [[nodiscard]] bool was_released(Key key) const noexcept {
        const usize i = index(key);
        return !is_down(key) && (prev_keys_[i] || prev_vkeys_[i]);
    }

    [[nodiscard]] bool is_down(MouseButton b) const noexcept { return buttons_[index(b)] || vbuttons_[index(b)]; }
    // Edge flags are latched from events, so a press + release that both land inside one frame
    // (fast click, touchpad tap, automation) still reports was_pressed AND was_released that frame.
    [[nodiscard]] bool was_pressed(MouseButton b) const noexcept {
        const usize i = index(b);
        return button_pressed_frame_[i] || vbutton_pressed_[i] || (is_down(b) && !prev_buttons_[i] && !prev_vbuttons_[i]);
    }
    [[nodiscard]] bool was_double_clicked(MouseButton b) const noexcept { return double_clicked_[index(b)]; }
    [[nodiscard]] bool was_released(MouseButton b) const noexcept {
        const usize i = index(b);
        return button_released_frame_[i] || vbutton_released_[i] || (!is_down(b) && (prev_buttons_[i] || prev_vbuttons_[i]));
    }

    [[nodiscard]] f32 mouse_x() const noexcept { return mouse_x_; }
    [[nodiscard]] f32 mouse_y() const noexcept { return mouse_y_; }
    [[nodiscard]] f32 mouse_dx() const noexcept { return mouse_dx_; }
    [[nodiscard]] f32 mouse_dy() const noexcept { return mouse_dy_; }
    [[nodiscard]] f32 wheel_delta() const noexcept { return wheel_; }
    [[nodiscard]] const std::string& text_input() const noexcept { return text_input_; }
    [[nodiscard]] const std::vector<std::string>& dropped_files() const noexcept { return dropped_files_; }

private:
    static constexpr usize kKeyCount = static_cast<usize>(Key::Count);
    static constexpr usize kButtonCount = static_cast<usize>(MouseButton::Count);
    static constexpr usize index(Key k) noexcept { return static_cast<usize>(k) < kKeyCount ? static_cast<usize>(k) : 0; }
    static constexpr usize index(MouseButton b) noexcept {
        return static_cast<usize>(b) < kButtonCount ? static_cast<usize>(b) : 0;
    }
    static constexpr usize index(PadButton b) noexcept {
        return static_cast<usize>(b) < kPadButtonCount ? static_cast<usize>(b) : 0;
    }
    static constexpr usize index(PadAxis a) noexcept {
        return static_cast<usize>(a) < kPadAxisCount ? static_cast<usize>(a) : 0;
    }

    std::array<bool, kKeyCount> keys_{};
    std::array<bool, kKeyCount> prev_keys_{};
    std::array<bool, kKeyCount> pressed_this_frame_{};
    std::array<bool, kKeyCount> repeated_keys_{};
    std::array<bool, kButtonCount> buttons_{};
    std::array<bool, kButtonCount> prev_buttons_{};
    std::array<bool, kButtonCount> double_clicked_{};
    std::array<bool, kButtonCount> button_pressed_frame_{};
    std::array<bool, kButtonCount> button_released_frame_{};
    // Gamepad state and the keys / mouse buttons it holds through the mapping ("virtual").
    bool pad_connected_ = false;
    std::string pad_name_;
    std::array<bool, kPadButtonCount> pad_down_{};
    std::array<bool, kPadButtonCount> prev_pad_down_{};
    std::array<bool, kPadButtonCount> pad_pressed_frame_{};
    std::array<bool, kPadButtonCount> pad_released_frame_{};
    std::array<f32, kPadAxisCount> pad_axes_{};
    std::array<bool, kKeyCount> vkeys_{};
    std::array<bool, kKeyCount> prev_vkeys_{};
    std::array<bool, kKeyCount> vkey_pressed_{};
    std::array<bool, kButtonCount> vbuttons_{};
    std::array<bool, kButtonCount> prev_vbuttons_{};
    std::array<bool, kButtonCount> vbutton_pressed_{};
    std::array<bool, kButtonCount> vbutton_released_{};
    f32 mouse_x_ = 0, mouse_y_ = 0, mouse_dx_ = 0, mouse_dy_ = 0, wheel_ = 0;
    std::string text_input_;
    std::vector<std::string> dropped_files_;
};

} // namespace nova::platform
