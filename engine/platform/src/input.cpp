#include "nova/platform/input.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace nova::platform {

void Input::begin_frame() noexcept {
    prev_keys_ = keys_;
    prev_buttons_ = buttons_;
    pressed_this_frame_.fill(false);
    repeated_keys_.fill(false);
    double_clicked_.fill(false);
    button_pressed_frame_.fill(false);
    button_released_frame_.fill(false);
    mouse_dx_ = mouse_dy_ = wheel_ = 0;
    text_input_.clear();
    dropped_files_.clear();
    prev_pad_down_ = pad_down_;
    pad_pressed_frame_.fill(false);
    pad_released_frame_.fill(false);
    prev_vkeys_ = vkeys_;
    prev_vbuttons_ = vbuttons_;
    vkey_pressed_.fill(false);
    vbutton_pressed_.fill(false);
    vbutton_released_.fill(false);
}

void Input::on_text_input(std::string_view utf8) {
    if (!utf8.empty()) {
        text_input_.append(utf8);
    }
}

void Input::on_file_drop(std::string path) {
    if (!path.empty()) {
        dropped_files_.push_back(std::move(path));
    }
}

void Input::on_key(Key key, bool down, bool repeat) noexcept {
    if (key != Key::Unknown) {
        const usize idx = index(key);
        if (down) {
            if (repeat) {
                repeated_keys_[idx] = true;
            } else if (!keys_[idx]) {
                pressed_this_frame_[idx] = true;
            }
        }
        keys_[idx] = down;
    }
}

void Input::on_mouse_button(MouseButton button, bool down, u8 clicks) noexcept {
    const usize idx = index(button);
    if (down && !buttons_[idx]) button_pressed_frame_[idx] = true;
    if (!down && buttons_[idx]) button_released_frame_[idx] = true;
    buttons_[idx] = down;
    if (down && clicks >= 2u) {
        double_clicked_[index(button)] = true;
    }
}

void Input::on_mouse_move(f32 x, f32 y, f32 dx, f32 dy) noexcept {
    mouse_x_ = x;
    mouse_y_ = y;
    mouse_dx_ += dx;
    mouse_dy_ += dy;
}

void Input::on_mouse_wheel(f32 dy) noexcept { wheel_ += dy; }

void Input::reset() noexcept {
    keys_.fill(false);
    pressed_this_frame_.fill(false);
    repeated_keys_.fill(false);
    buttons_.fill(false);
    button_pressed_frame_.fill(false);
    button_released_frame_.fill(false);
    pad_down_.fill(false);
    pad_pressed_frame_.fill(false);
    pad_released_frame_.fill(false);
    pad_axes_.fill(0.0f);
    vkeys_.fill(false);
    vkey_pressed_.fill(false);
    vbuttons_.fill(false);
    vbutton_pressed_.fill(false);
    vbutton_released_.fill(false);
}

// ---- Gamepad ----------------------------------------------------------------------------------------------------

void Input::on_pad_connected(bool connected, std::string_view name) {
    pad_connected_ = connected;
    pad_name_ = connected ? std::string(name) : std::string{};
    if (!connected) {
        for (usize i = 0; i < kPadButtonCount; ++i) {
            if (pad_down_[i]) pad_released_frame_[i] = true;
        }
        pad_down_.fill(false);
        pad_axes_.fill(0.0f);
    }
}

void Input::on_pad_button(PadButton b, bool down) noexcept {
    const usize i = index(b);
    if (down && !pad_down_[i]) pad_pressed_frame_[i] = true;
    if (!down && pad_down_[i]) pad_released_frame_[i] = true;
    pad_down_[i] = down;
}

void Input::on_pad_axis(PadAxis a, f32 value) noexcept {
    const bool trigger = a == PadAxis::LeftTrigger || a == PadAxis::RightTrigger;
    const f32 v = trigger ? std::clamp(value, 0.0f, 1.0f) : std::clamp(value, -1.0f, 1.0f);
    pad_axes_[index(a)] = v;
    if (trigger) {
        const PadButton b = a == PadAxis::LeftTrigger ? PadButton::LeftTrigger : PadButton::RightTrigger;
        // Hysteresis, so a trigger resting near half travel does not chatter.
        if (!pad_down_[index(b)] && v > 0.55f) on_pad_button(b, true);
        else if (pad_down_[index(b)] && v < 0.35f) on_pad_button(b, false);
    }
}

void Input::apply_pad_mapping(const PadMapping& map, bool enabled) noexcept {
    vkeys_.fill(false);
    vbuttons_.fill(false);
    if (!enabled) return;
    for (usize i = 0; i < kPadButtonCount; ++i) {
        const PadBind& b = map.buttons[i];
        if (b.key != Key::Unknown) {
            const usize k = index(b.key);
            vkeys_[k] = vkeys_[k] || pad_down_[i];
            vkey_pressed_[k] = vkey_pressed_[k] || pad_pressed_frame_[i];
        }
        if (b.mouse != MouseButton::Count) {
            const usize m = index(b.mouse);
            vbuttons_[m] = vbuttons_[m] || pad_down_[i];
            vbutton_pressed_[m] = vbutton_pressed_[m] || pad_pressed_frame_[i];
            vbutton_released_[m] = vbutton_released_[m] || pad_released_frame_[i];
        }
    }
}

void Input::pad_stick(bool right_stick, f32 deadzone, f32& x, f32& y) const noexcept {
    const f32 rx = pad_axes_[index(right_stick ? PadAxis::RightX : PadAxis::LeftX)];
    const f32 ry = -pad_axes_[index(right_stick ? PadAxis::RightY : PadAxis::LeftY)];
    const f32 dz = std::clamp(deadzone, 0.0f, 0.9f);
    const f32 mag = std::sqrt(rx * rx + ry * ry);
    if (mag <= dz || mag < 1e-6f) {
        x = 0.0f;
        y = 0.0f;
        return;
    }
    const f32 s = std::min(1.0f, (mag - dz) / (1.0f - dz)) / mag;
    x = rx * s;
    y = ry * s;
}

PadMapping PadMapping::defaults() noexcept {
    PadMapping m{};
    auto key = [&](PadButton b, Key k) { m.buttons[static_cast<usize>(b)].key = k; };
    auto mouse = [&](PadButton b, MouseButton mb) { m.buttons[static_cast<usize>(b)].mouse = mb; };
    key(PadButton::South, Key::Space);        // jump
    key(PadButton::East, Key::C);             // crouch / slide
    key(PadButton::West, Key::R);             // reload
    key(PadButton::North, Key::E);            // interact
    key(PadButton::LeftShoulder, Key::Q);     // shoulder swap
    key(PadButton::RightShoulder, Key::Num1); // draw / holster
    key(PadButton::LeftStick, Key::LeftShift);// sprint
    key(PadButton::RightStick, Key::V);       // FPS <-> TPS
    key(PadButton::Start, Key::F8);           // game menu
    mouse(PadButton::LeftTrigger, MouseButton::Right); // aim
    mouse(PadButton::RightTrigger, MouseButton::Left); // fire
    return m;
}

// ---- Names (settings files, Lua, UI) -----------------------------------------------------------------------------

namespace {

constexpr std::string_view kKeyNames[] = {
    "Unknown",
    "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T", "U", "V",
    "W", "X", "Y", "Z",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
    "Numpad0", "Numpad1", "Numpad2", "Numpad3", "Numpad4", "Numpad5", "Numpad6", "Numpad7", "Numpad8", "Numpad9",
    "NumpadDecimal",
    "Escape", "Enter", "Tab", "Backspace", "Delete", "Space", "Minus", "Equal",
    "Left", "Right", "Up", "Down", "Home", "End",
    "LeftShift", "RightShift", "LeftCtrl", "RightCtrl", "LeftAlt", "RightAlt",
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
};
static_assert(std::size(kKeyNames) == static_cast<usize>(Key::Count), "kKeyNames must list every Key");

constexpr std::string_view kMouseNames[] = {"Mouse Left", "Mouse Right", "Mouse Middle", "Mouse X1", "Mouse X2"};
static_assert(std::size(kMouseNames) == static_cast<usize>(MouseButton::Count), "kMouseNames must list every button");

constexpr std::string_view kPadNames[] = {
    "A", "B", "X", "Y", "Back", "Start", "Guide", "L3", "R3", "LB", "RB",
    "DpadUp", "DpadDown", "DpadLeft", "DpadRight", "LT", "RT",
};
static_assert(std::size(kPadNames) == kPadButtonCount, "kPadNames must list every PadButton");

// Upper case without spaces, '_' and '-'.
std::string norm_name(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == ' ' || c == '_' || c == '-') continue;
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return out;
}

template <usize N>
bool find_name(const std::string_view (&names)[N], std::string_view want_norm, usize& out) {
    for (usize i = 0; i < N; ++i) {
        if (norm_name(names[i]) == want_norm) {
            out = i;
            return true;
        }
    }
    return false;
}

} // namespace

std::string_view key_name(Key key) noexcept {
    const usize i = static_cast<usize>(key);
    return i < std::size(kKeyNames) ? kKeyNames[i] : kKeyNames[0];
}

bool key_from_name(std::string_view name, Key& out) noexcept {
    try {
        std::string n = norm_name(name);
        if (n == "ESC") n = "ESCAPE";
        else if (n == "RETURN") n = "ENTER";
        else if (n == "SHIFT" || n == "LSHIFT") n = "LEFTSHIFT";
        else if (n == "CTRL" || n == "LCTRL") n = "LEFTCTRL";
        else if (n == "ALT" || n == "LALT") n = "LEFTALT";
        else if (n == "DEL") n = "DELETE";
        else if (n.size() == 4 && n.starts_with("NUM") && n[3] >= '0' && n[3] <= '9') n = n.substr(3);
        usize i = 0;
        if (n.empty() || n == "UNKNOWN" || !find_name(kKeyNames, n, i)) return false;
        out = static_cast<Key>(i);
        return true;
    } catch (...) {
        return false;
    }
}

std::string_view mouse_button_name(MouseButton b) noexcept {
    const usize i = static_cast<usize>(b);
    return i < std::size(kMouseNames) ? kMouseNames[i] : std::string_view{"-"};
}

bool mouse_button_from_name(std::string_view name, MouseButton& out) noexcept {
    try {
        std::string n = norm_name(name);
        if (n == "LMB") n = "MOUSELEFT";
        else if (n == "RMB") n = "MOUSERIGHT";
        else if (n == "MMB") n = "MOUSEMIDDLE";
        usize i = 0;
        if (!find_name(kMouseNames, n, i)) return false;
        out = static_cast<MouseButton>(i);
        return true;
    } catch (...) {
        return false;
    }
}

std::string_view pad_button_name(PadButton b) noexcept {
    const usize i = static_cast<usize>(b);
    return i < std::size(kPadNames) ? kPadNames[i] : std::string_view{"-"};
}

bool pad_button_from_name(std::string_view name, PadButton& out) noexcept {
    try {
        std::string n = norm_name(name);
        if (n.starts_with("PAD")) n = n.substr(3);
        else if (n.starts_with("GAMEPAD")) n = n.substr(7);
        if (n == "UP" || n == "DUP") n = "DPADUP";
        else if (n == "DOWN" || n == "DDOWN") n = "DPADDOWN";
        else if (n == "LEFT" || n == "DLEFT") n = "DPADLEFT";
        else if (n == "RIGHT" || n == "DRIGHT") n = "DPADRIGHT";
        else if (n == "SELECT" || n == "VIEW" || n == "SHARE") n = "BACK";
        else if (n == "MENU" || n == "OPTIONS") n = "START";
        else if (n == "SOUTH" || n == "CROSS") n = "A";
        else if (n == "EAST" || n == "CIRCLE") n = "B";
        else if (n == "WEST" || n == "SQUARE") n = "X";
        else if (n == "NORTH" || n == "TRIANGLE") n = "Y";
        else if (n == "L1") n = "LB";
        else if (n == "R1") n = "RB";
        else if (n == "L2") n = "LT";
        else if (n == "R2") n = "RT";
        usize i = 0;
        if (!find_name(kPadNames, n, i)) return false;
        out = static_cast<PadButton>(i);
        return true;
    } catch (...) {
        return false;
    }
}

std::string pad_bind_name(const PadBind& b) {
    if (b.key != Key::Unknown) return std::string(key_name(b.key));
    if (b.mouse != MouseButton::Count) return std::string(mouse_button_name(b.mouse));
    return "-";
}

std::string pad_mapping_to_text(const PadMapping& map) {
    std::string out = "# NOVA gamepad mapping: <pad button> = <key or mouse button>, '-' = nothing\n";
    for (usize i = 0; i < kPadButtonCount; ++i) {
        out += std::string(kPadNames[i]) + " = " + pad_bind_name(map.buttons[i]) + "\n";
    }
    out += "look_speed = " + std::to_string(map.look_speed) + "\n";
    out += "deadzone = " + std::to_string(map.deadzone) + "\n";
    out += std::string("invert_y = ") + (map.invert_y ? "1" : "0") + "\n";
    return out;
}

void pad_mapping_from_text(std::string_view text, PadMapping& map) {
    const auto trim = [](std::string_view s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
        return s;
    };
    const auto to_f32 = [](std::string_view s, f32& v) {
        try {
            v = std::stof(std::string(s));
            return std::isfinite(v);
        } catch (...) {
            return false;
        }
    };
    while (!text.empty()) {
        const usize nl = text.find('\n');
        std::string_view line = trim(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (line.empty() || line.front() == '#') continue;
        const usize eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view k = trim(line.substr(0, eq));
        const std::string_view v = trim(line.substr(eq + 1));
        f32 num = 0.0f;
        if (k == "look_speed") {
            if (to_f32(v, num)) map.look_speed = std::clamp(num, 0.05f, 5.0f);
        } else if (k == "deadzone") {
            if (to_f32(v, num)) map.deadzone = std::clamp(num, 0.0f, 0.9f);
        } else if (k == "invert_y") {
            map.invert_y = v == "1" || v == "true";
        } else {
            PadButton b{};
            PadBind bind{};
            if (pad_button_from_name(k, b) && pad_bind_from_name(v, bind)) map.buttons[static_cast<usize>(b)] = bind;
        }
    }
}

bool pad_bind_from_name(std::string_view name, PadBind& out) noexcept {
    out = {};
    if (name.empty() || name == "-") return true;
    MouseButton mb{};
    if (mouse_button_from_name(name, mb)) {
        out.mouse = mb;
        return true;
    }
    Key k{};
    if (key_from_name(name, k)) {
        out.key = k;
        return true;
    }
    return false;
}

} // namespace nova::platform
