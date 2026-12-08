#pragma once

#include "nova/core/types.hpp"
#include "nova/platform/input.hpp"

#include <memory>
#include <string>

namespace nova::platform {

enum class Backend : u8 {
    Default,  // SDL3 when built with it, otherwise Headless
    Headless, // no OS window; for tests, CI and dedicated servers
    SDL3,
};

struct WindowDesc {
    std::string title = "NOVA Engine";
    u32 width = 1280;
    u32 height = 720;
    bool resizable = true;
    bool vulkan = true; // create the OS window with Vulkan surface support
    bool hidden = false; // start hidden until splash screen finishes loading
    bool borderless_chrome = false; // custom studio title bar with native SDL3 hit-test drag/resize
    Backend backend = Backend::Default;
};

struct WindowSize {
    u32 width = 0;
    u32 height = 0;
};

enum class CursorShape : u8 {
    Arrow = 0,
    ResizeEW,
    ResizeNS,
    ResizeNWSE,
    ResizeNESW,
    Move,
    Hand,
    IBeam,
};

class Window {
public:
    virtual ~Window() = default;

    // Pumps OS events into `input`. Returns false once the window has been asked to close.
    virtual bool poll_events(Input& input) = 0;
    [[nodiscard]] virtual WindowSize size() const noexcept = 0;
    [[nodiscard]] virtual bool should_close() const noexcept = 0;
    virtual void request_close() noexcept = 0;
    // Clears a pending OS close request so the application can ask about unsaved work.
    virtual void cancel_close_request() noexcept = 0;
    virtual void set_title(const std::string& title) = 0;
    [[nodiscard]] virtual Backend backend() const noexcept = 0;
    // Backend window handle (SDL_Window* for SDL3, nullptr for Headless). For the RHI only.
    [[nodiscard]] virtual void* native_handle() const noexcept = 0;
    // FPS-style mouse: hides the cursor and reports unbounded relative motion. No-op when headless.
    virtual void set_mouse_captured(bool /*captured*/) {}
    virtual void minimize() {}
    virtual void show() {}
    virtual void toggle_maximize() {}
    virtual void toggle_fullscreen() {}
    virtual void set_title_bar_drag_region(f32 /*x0_px*/, f32 /*x1_px*/, f32 /*height_px*/) {}
    virtual void set_cursor(CursorShape /*shape*/) {}
    [[nodiscard]] virtual bool is_fullscreen() const noexcept { return false; }
    [[nodiscard]] virtual bool is_maximized() const noexcept { return false; }
    // OS display scale for this window (1.0 = 100 %, 1.5 = 150 % in Windows display settings).
    [[nodiscard]] virtual f32 display_scale() const noexcept { return 1.0f; }
};

// Returns nullptr (and logs) if the requested backend is unavailable or creation fails.
[[nodiscard]] std::unique_ptr<Window> create_window(const WindowDesc& desc);
[[nodiscard]] bool backend_available(Backend backend) noexcept;

} // namespace nova::platform
