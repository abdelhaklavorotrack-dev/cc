#include "backends.hpp"

#include "nova/core/log.hpp"

#include <SDL3/SDL.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>

namespace nova::platform::detail {
namespace {

// SDL_Init/SDL_Quit are global; reference-count them across windows.
std::atomic<int> g_sdl_users{0};
bool g_sdl_gamepad = false;

bool acquire_sdl() {
    if (g_sdl_users.fetch_add(1) == 0) {
#ifdef _WIN32
        // Enable native Per-Monitor-V2 DPI awareness so Windows DWM never bilinearly blurs the swapchain/UI!
        if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
            using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
            if (auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"))) {
                fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            } else {
                SetProcessDPIAware();
            }
        }
#endif
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            NOVA_ERROR("Platform", "SDL_InitSubSystem(VIDEO) failed: {}", SDL_GetError());
            g_sdl_users.fetch_sub(1);
            return false;
        }
        // Gamepads are optional: a failure only means no pad input.
        g_sdl_gamepad = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if (!g_sdl_gamepad) {
            NOVA_WARN("Platform", "SDL_InitSubSystem(GAMEPAD) failed: {}", SDL_GetError());
        }
    }
    return true;
}

void release_sdl() {
    if (g_sdl_users.fetch_sub(1) == 1) {
        if (g_sdl_gamepad) {
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            g_sdl_gamepad = false;
        }
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        SDL_Quit();
    }
}

Key translate(SDL_Scancode sc) noexcept {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) {
        return static_cast<Key>(static_cast<u16>(Key::A) + (sc - SDL_SCANCODE_A));
    }
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) {
        return static_cast<Key>(static_cast<u16>(Key::Num1) + (sc - SDL_SCANCODE_1));
    }
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) {
        return static_cast<Key>(static_cast<u16>(Key::Numpad1) + (sc - SDL_SCANCODE_KP_1));
    }
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) {
        return static_cast<Key>(static_cast<u16>(Key::F1) + (sc - SDL_SCANCODE_F1));
    }
    switch (sc) {
    case SDL_SCANCODE_0: return Key::Num0;
    case SDL_SCANCODE_KP_0: return Key::Numpad0;
    case SDL_SCANCODE_KP_PERIOD: return Key::NumpadDecimal;
    case SDL_SCANCODE_ESCAPE: return Key::Escape;
    case SDL_SCANCODE_RETURN: return Key::Enter;
    case SDL_SCANCODE_TAB: return Key::Tab;
    case SDL_SCANCODE_BACKSPACE: return Key::Backspace;
    case SDL_SCANCODE_DELETE: return Key::Delete;
    case SDL_SCANCODE_SPACE: return Key::Space;
    case SDL_SCANCODE_MINUS: return Key::Minus;
    case SDL_SCANCODE_EQUALS: return Key::Equal;
    case SDL_SCANCODE_LEFT: return Key::Left;
    case SDL_SCANCODE_RIGHT: return Key::Right;
    case SDL_SCANCODE_UP: return Key::Up;
    case SDL_SCANCODE_DOWN: return Key::Down;
    case SDL_SCANCODE_HOME: return Key::Home;
    case SDL_SCANCODE_END: return Key::End;
    case SDL_SCANCODE_LSHIFT: return Key::LeftShift;
    case SDL_SCANCODE_RSHIFT: return Key::RightShift;
    case SDL_SCANCODE_LCTRL: return Key::LeftCtrl;
    case SDL_SCANCODE_RCTRL: return Key::RightCtrl;
    case SDL_SCANCODE_LALT: return Key::LeftAlt;
    case SDL_SCANCODE_RALT: return Key::RightAlt;
    default: return Key::Unknown;
    }
}

Key translate_shortcut_letter(const SDL_KeyboardEvent& ke) noexcept {
    if (ke.key >= 'a' && ke.key <= 'z') {
        return static_cast<Key>(static_cast<u16>(Key::A) + static_cast<u16>(ke.key - 'a'));
    }
    if (ke.key >= 'A' && ke.key <= 'Z') {
        return static_cast<Key>(static_cast<u16>(Key::A) + static_cast<u16>(ke.key - 'A'));
    }
#ifdef _WIN32
    // Non-Latin layouts (e.g. Arabic 101 QWERTY / Arabic 102 AZERTY): resolve the active layout's
    // Windows Virtual-Key from the hardware scan code so Ctrl+Z / Ctrl+Y / Ctrl+S work in EVERY layout!
    if (ke.raw != 0u) {
        const UINT vk = MapVirtualKeyW(static_cast<UINT>(ke.raw & 0xFFu), MAPVK_VSC_TO_VK);
        if (vk >= 'A' && vk <= 'Z') {
            return static_cast<Key>(static_cast<u16>(Key::A) + static_cast<u16>(vk - 'A'));
        }
    }
#endif
    return Key::Unknown;
}

bool translate(Uint8 sdl_button, MouseButton& out) noexcept {
    switch (sdl_button) {
    case SDL_BUTTON_LEFT: out = MouseButton::Left; return true;
    case SDL_BUTTON_RIGHT: out = MouseButton::Right; return true;
    case SDL_BUTTON_MIDDLE: out = MouseButton::Middle; return true;
    case SDL_BUTTON_X1: out = MouseButton::X1; return true;
    case SDL_BUTTON_X2: out = MouseButton::X2; return true;
    default: return false;
    }
}

bool translate(SDL_GamepadButton b, PadButton& out) noexcept {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH: out = PadButton::South; return true;
    case SDL_GAMEPAD_BUTTON_EAST: out = PadButton::East; return true;
    case SDL_GAMEPAD_BUTTON_WEST: out = PadButton::West; return true;
    case SDL_GAMEPAD_BUTTON_NORTH: out = PadButton::North; return true;
    case SDL_GAMEPAD_BUTTON_BACK: out = PadButton::Back; return true;
    case SDL_GAMEPAD_BUTTON_GUIDE: out = PadButton::Guide; return true;
    case SDL_GAMEPAD_BUTTON_START: out = PadButton::Start; return true;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: out = PadButton::LeftStick; return true;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: out = PadButton::RightStick; return true;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: out = PadButton::LeftShoulder; return true;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: out = PadButton::RightShoulder; return true;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: out = PadButton::DpadUp; return true;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: out = PadButton::DpadDown; return true;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: out = PadButton::DpadLeft; return true;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: out = PadButton::DpadRight; return true;
    default: return false;
    }
}

bool translate(SDL_GamepadAxis a, PadAxis& out) noexcept {
    switch (a) {
    case SDL_GAMEPAD_AXIS_LEFTX: out = PadAxis::LeftX; return true;
    case SDL_GAMEPAD_AXIS_LEFTY: out = PadAxis::LeftY; return true;
    case SDL_GAMEPAD_AXIS_RIGHTX: out = PadAxis::RightX; return true;
    case SDL_GAMEPAD_AXIS_RIGHTY: out = PadAxis::RightY; return true;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: out = PadAxis::LeftTrigger; return true;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: out = PadAxis::RightTrigger; return true;
    default: return false;
    }
}

class Sdl3Window final : public Window {
public:
    explicit Sdl3Window(SDL_Window* window, bool custom_chrome)
        : window_(window), custom_chrome_(custom_chrome) {
        SDL_StartTextInput(window_);
        if (custom_chrome_) {
            SDL_SetWindowHitTest(window_, &Sdl3Window::hit_test_cb, this);
        }
#ifdef _WIN32
        if (HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(
                SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))) {
            HINSTANCE hinst = GetModuleHandleW(nullptr);
            HICON h_big = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                                        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
            HICON h_sml = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                                        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
            if (h_big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(h_big));
            if (h_sml) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(h_sml));
        }
#endif
    }
    ~Sdl3Window() override {
        if (pad_) SDL_CloseGamepad(pad_);
        for (SDL_Cursor* c : cursors_) {
            if (c) SDL_DestroyCursor(c);
        }
        if (custom_chrome_) {
            SDL_SetWindowHitTest(window_, nullptr, nullptr);
        }
        SDL_StopTextInput(window_);
        SDL_DestroyWindow(window_);
        release_sdl();
    }

    void set_title_bar_drag_region(f32 x0_px, f32 x1_px, f32 height_px) override {
        drag_x0_px_ = x0_px;
        drag_x1_px_ = x1_px;
        drag_h_px_  = height_px;
    }

    bool poll_events(Input& input) override {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED: close_requested_ = true; break;
            case SDL_EVENT_KEY_DOWN: {
                const usize sc_idx = static_cast<usize>(e.key.scancode);
                Key mapped = translate(e.key.scancode);
                const bool ctrl_mod = (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
                if (ctrl_mod) {
                    const Key logical = translate_shortcut_letter(e.key);
                    if (logical != Key::Unknown) {
                        mapped = logical;
                    }
                }
                if (sc_idx < active_scancode_key_.size()) {
                    active_scancode_key_[sc_idx] = mapped;
                }
                input.on_key(mapped, true, e.key.repeat != 0);
                break;
            }
            case SDL_EVENT_KEY_UP: {
                const usize sc_idx = static_cast<usize>(e.key.scancode);
                Key mapped = translate(e.key.scancode);
                if (sc_idx < active_scancode_key_.size() && active_scancode_key_[sc_idx] != Key::Unknown) {
                    mapped = active_scancode_key_[sc_idx];
                    active_scancode_key_[sc_idx] = Key::Unknown;
                }
                input.on_key(mapped, false, false);
                break;
            }
            case SDL_EVENT_TEXT_INPUT:
                if (e.text.text) {
                    input.on_text_input(e.text.text);
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                MouseButton b;
                if (translate(e.button.button, b)) {
                    input.on_mouse_button(b, e.type == SDL_EVENT_MOUSE_BUTTON_DOWN, e.button.clicks);
                }
                break;
            }
            case SDL_EVENT_MOUSE_MOTION: {
                const f32 density = SDL_GetWindowPixelDensity(window_);
                const f32 scale = density > 0.0f ? density : 1.0f;
                input.on_mouse_move(e.motion.x * scale, e.motion.y * scale, e.motion.xrel, e.motion.yrel);
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL: input.on_mouse_wheel(e.wheel.y); break;
            case SDL_EVENT_DROP_FILE:
                if (e.drop.data) {
                    input.on_file_drop(e.drop.data);
                }
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                active_scancode_key_.fill(Key::Unknown);
                input.reset();
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                if (!pad_) open_pad(e.gdevice.which, input);
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                if (pad_ && e.gdevice.which == pad_id_) {
                    SDL_CloseGamepad(pad_);
                    pad_ = nullptr;
                    pad_id_ = 0;
                    input.on_pad_connected(false, {});
                    // Fall back to another pad that is still plugged in.
                    int count = 0;
                    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
                        if (count > 0) open_pad(ids[0], input);
                        SDL_free(ids);
                    }
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP: {
                PadButton b{};
                if (pad_ && e.gbutton.which == pad_id_ &&
                    translate(static_cast<SDL_GamepadButton>(e.gbutton.button), b)) {
                    input.on_pad_button(b, e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
                }
                break;
            }
            case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
                PadAxis a{};
                if (pad_ && e.gaxis.which == pad_id_ && translate(static_cast<SDL_GamepadAxis>(e.gaxis.axis), a)) {
                    input.on_pad_axis(a, static_cast<f32>(e.gaxis.value) / 32767.0f);
                }
                break;
            }
            default: break;
            }
        }
        return !close_requested_;
    }

    WindowSize size() const noexcept override {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        return {static_cast<u32>(w), static_cast<u32>(h)};
    }
    bool should_close() const noexcept override { return close_requested_; }
    void request_close() noexcept override { close_requested_ = true; }
    void cancel_close_request() noexcept override { close_requested_ = false; }
    void set_title(const std::string& title) override { SDL_SetWindowTitle(window_, title.c_str()); }
    Backend backend() const noexcept override { return Backend::SDL3; }
    void* native_handle() const noexcept override { return window_; }
    void set_mouse_captured(bool captured) override { SDL_SetWindowRelativeMouseMode(window_, captured); }
    void set_cursor(CursorShape shape) override {
        if (shape == active_cursor_) return;
        active_cursor_ = shape;
        const usize idx = static_cast<usize>(shape);
        if (idx >= cursors_.size()) return;
        if (!cursors_[idx]) {
            SDL_SystemCursor sc = SDL_SYSTEM_CURSOR_DEFAULT;
            switch (shape) {
                case CursorShape::ResizeEW:   sc = SDL_SYSTEM_CURSOR_EW_RESIZE; break;
                case CursorShape::ResizeNS:   sc = SDL_SYSTEM_CURSOR_NS_RESIZE; break;
                case CursorShape::ResizeNWSE: sc = SDL_SYSTEM_CURSOR_NWSE_RESIZE; break;
                case CursorShape::ResizeNESW: sc = SDL_SYSTEM_CURSOR_NESW_RESIZE; break;
                case CursorShape::Move:       sc = SDL_SYSTEM_CURSOR_MOVE; break;
                case CursorShape::Hand:       sc = SDL_SYSTEM_CURSOR_POINTER; break;
                case CursorShape::IBeam:      sc = SDL_SYSTEM_CURSOR_TEXT; break;
                case CursorShape::Arrow:
                default:                      sc = SDL_SYSTEM_CURSOR_DEFAULT; break;
            }
            cursors_[idx] = SDL_CreateSystemCursor(sc);
        }
        if (cursors_[idx]) {
            SDL_SetCursor(cursors_[idx]);
        }
    }
    void minimize() override { SDL_MinimizeWindow(window_); }
    void show() override {
        SDL_ShowWindow(window_);
        SDL_RaiseWindow(window_);
    }
    void toggle_maximize() override {
        if (is_fullscreen()) {
            SDL_SetWindowFullscreen(window_, false);
        }
        if (is_maximized()) {
            SDL_RestoreWindow(window_);
        } else {
            SDL_MaximizeWindow(window_);
        }
    }
    void toggle_fullscreen() override {
        SDL_SetWindowFullscreen(window_, !is_fullscreen());
    }
    bool is_fullscreen() const noexcept override {
        return (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
    }
    f32 display_scale() const noexcept override {
        const float s = window_ ? SDL_GetWindowDisplayScale(window_) : 0.0f;
        return (s > 0.25f && s < 8.0f) ? static_cast<f32>(s) : 1.0f;
    }
    bool is_maximized() const noexcept override {
        return (SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED) != 0;
    }

private:
    static SDL_HitTestResult SDLCALL hit_test_cb(SDL_Window* win, const SDL_Point* area, void* data) {
        const auto* self = static_cast<const Sdl3Window*>(data);
        if (!self || !area || self->is_fullscreen()) return SDL_HITTEST_NORMAL;
        int w = 0, h = 0;
        SDL_GetWindowSize(win, &w, &h);
        const f32 density = SDL_GetWindowPixelDensity(win);
        const f32 scale = density > 0.0f ? density : 1.0f;
        const int x = area->x;
        const int y = area->y;

        if (!self->is_maximized()) {
            constexpr int kBorder = 8;
            constexpr int kCorner = 15;
            const bool L  = x < kBorder;
            const bool R  = x >= w - kBorder;
            const bool T  = y < kBorder;
            const bool B  = y >= h - kBorder;
            const bool cL = x < kCorner;
            const bool cR = x >= w - kCorner;
            const bool cT = y < kCorner;
            const bool cB = y >= h - kCorner;
            if ((T && cL) || (L && cT)) return SDL_HITTEST_RESIZE_TOPLEFT;
            if ((T && cR) || (R && cT)) return SDL_HITTEST_RESIZE_TOPRIGHT;
            if ((B && cL) || (L && cB)) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
            if ((B && cR) || (R && cB)) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
            if (T) return SDL_HITTEST_RESIZE_TOP;
            if (B) return SDL_HITTEST_RESIZE_BOTTOM;
            if (L) return SDL_HITTEST_RESIZE_LEFT;
            if (R) return SDL_HITTEST_RESIZE_RIGHT;
        }

        const f32 px = static_cast<f32>(x) * scale;
        const f32 py = static_cast<f32>(y) * scale;
        if (self->drag_h_px_ > 0.0f && py >= 0.0f && py <= self->drag_h_px_ &&
            px >= self->drag_x0_px_ && px <= self->drag_x1_px_) {
            return SDL_HITTEST_DRAGGABLE;
        }
        return SDL_HITTEST_NORMAL;
    }

    void open_pad(SDL_JoystickID id, Input& input) {
        pad_ = SDL_OpenGamepad(id);
        if (!pad_) {
            NOVA_WARN("Platform", "SDL_OpenGamepad failed: {}", SDL_GetError());
            return;
        }
        pad_id_ = id;
        const char* nm = SDL_GetGamepadName(pad_);
        input.on_pad_connected(true, nm ? nm : "Gamepad");
        NOVA_INFO("Platform", "Gamepad connected: {}", nm ? nm : "Gamepad");
    }

    SDL_Window* window_;
    SDL_Gamepad* pad_ = nullptr;
    SDL_JoystickID pad_id_ = 0;
    bool custom_chrome_ = false;
    bool close_requested_ = false;
    CursorShape active_cursor_ = CursorShape::Arrow;
    std::array<SDL_Cursor*, 8> cursors_{};
    std::array<Key, SDL_SCANCODE_COUNT> active_scancode_key_{};
    f32 drag_x0_px_ = 0.0f;
    f32 drag_x1_px_ = 0.0f;
    f32 drag_h_px_ = 0.0f;
};

} // namespace

std::unique_ptr<Window> create_sdl3_window(const WindowDesc& desc) {
    if (!acquire_sdl()) {
        return nullptr;
    }
    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY |
                            (desc.resizable ? SDL_WINDOW_RESIZABLE : 0) |
                            (desc.borderless_chrome ? SDL_WINDOW_BORDERLESS : 0) |
                            (desc.hidden ? SDL_WINDOW_HIDDEN : 0);
    int w = static_cast<int>(desc.width);
    int h = static_cast<int>(desc.height);

    // Keep windowed mode comfortably inside the desktop usable area (so titlebar & taskbar stay accessible;
    // Fullscreen is always an explicit user choice via the FS button or F11).
    SDL_Rect usable{};
    const SDL_DisplayID display = SDL_GetPrimaryDisplay();
    if (display != 0 && SDL_GetDisplayUsableBounds(display, &usable) && usable.w > 320 && usable.h > 240) {
        if (w >= usable.w || h >= usable.h) {
            w = std::min(w, std::max(960, usable.w - 48));
            h = std::min(h, std::max(540, usable.h - 72));
        }
    }

    SDL_Window* window = SDL_CreateWindow(desc.title.c_str(), w, h, flags | (desc.vulkan ? SDL_WINDOW_VULKAN : 0));
    if (!window && desc.vulkan) {
        // Keeps the window usable on machines without a Vulkan loader; the RHI will report it.
        NOVA_WARN("Platform", "Vulkan window creation failed ({}); retrying without Vulkan", SDL_GetError());
        window = SDL_CreateWindow(desc.title.c_str(), w, h, flags);
    }
    if (!window) {
        NOVA_ERROR("Platform", "SDL_CreateWindow failed: {}", SDL_GetError());
        release_sdl();
        return nullptr;
    }
    NOVA_INFO("Platform", "SDL3 window {}x{} (video driver: {}, custom_chrome: {})",
              w, h, SDL_GetCurrentVideoDriver(), desc.borderless_chrome ? "on" : "off");
    return std::make_unique<Sdl3Window>(window, desc.borderless_chrome);
}

} // namespace nova::platform::detail
