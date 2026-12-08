#pragma once

// NOVA Craft Native 2K Vulkan UI & 3D Gizmo Overlay Renderer
// - Zero external UI framework dependencies; runs directly through nova::rhi::Device
// - NOVA Obsidian AAA design tokens (UiTheme v2), anti-aliased shapes, soft elevation shadows
// - Crisp TrueType anti-aliased font atlas (Segoe UI / Consolas via stb_truetype, fallback to stb_easy_font)
// - Supports sleek rounded dark-glass panels, real PBR texture thumbnails, interactive sliders & 3D viewport gizmos

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/renderer/model.hpp"
#include "nova/rhi/rhi.hpp"

#include <array>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nova::renderer {

// =====================================================================================================
// NOVA OBSIDIAN — AAA Editor Design System (theme v2)
// -----------------------------------------------------------------------------------------------------
// Principles
//   1. Neutral graphite surfaces, ONE brand accent. Colour is reserved for meaning (selection, status,
//      domain), never decoration. Domain hues (camera / render / fx) appear only as 2px indicators.
//   2. Elevation by luminance, not by outlines: chrome < panel < card < hover. Hairlines are 8.5% white.
//   3. Contrast targets WCAG 2.2 AAA (>= 7:1) for all readable text on its intended surface:
//        text  on panel 16.0 : 1   | on card 14.2 : 1   | on hover 12.5 : 1
//        muted on panel  9.3 : 1   | on card  8.3 : 1   | on hover  7.3 : 1
//        on_accent ink on accent 7.3 : 1 | on positive 10.3 : 1 | on warning 11.9 : 1 | on danger 7.2 : 1
//      text_disabled (3.3 : 1) is intentionally below AA — disabled controls are exempt.
//   4. One type scale (caption 10.5 / label 11.5 / body 12 / title 13.5). Labels are truncated with
//      an ellipsis, never shrunk.
//   5. Every interactive control has 4 visible states: idle, hover, pressed, selected (+ disabled).
// Values are display-referred sRGB (the overlay writes straight to the back buffer).
// The ten v1 token names are preserved (and listed first) so existing call sites keep compiling.
// =====================================================================================================
struct UiTheme {
    // ---- v1 tokens (names & order preserved)
    math::Vec4 panel;         // docked panels (outliner, inspector)
    math::Vec4 card;          // control fill: buttons, rows, chips
    math::Vec4 card_hover;    // control hover / raised segment
    math::Vec4 border;        // 1px hairline
    math::Vec4 accent;        // brand accent: selection, primary action, focus
    math::Vec4 positive;      // play / success / ON
    math::Vec4 warning;       // sun / unsaved / caution
    math::Vec4 danger;        // exit / delete / OFF
    math::Vec4 text;          // primary text
    math::Vec4 muted_text;    // labels & secondary text (AAA on panel/card/hover)

    // ---- v2 surface tokens
    math::Vec4 chrome;        // app bar, tab rails, project hub backdrop (darkest surface)
    math::Vec4 panel_header;  // section headers inside panels
    math::Vec4 card_pressed;  // control pressed
    math::Vec4 well;          // inset fields: slider tracks, toggle off, input backgrounds
    math::Vec4 selected;      // selected row / selected tab surface (accent-tinted)
    math::Vec4 border_strong; // hover hairline, popover edges

    // ---- v2 accent / ink tokens
    math::Vec4 accent_hover;
    math::Vec4 accent_pressed;
    math::Vec4 on_accent;     // ink used on ANY solid semantic fill (accent/positive/warning/danger/domain)
    math::Vec4 text_disabled;

    // ---- v2 elevation
    math::Vec4 shadow;        // drop shadow colour for popovers, dialogs, docked panels
    math::Vec4 scrim;         // modal backdrop

    // ---- v2 domain indicators (inspector workspaces)
    math::Vec4 domain_camera;
    math::Vec4 domain_render;
    math::Vec4 domain_fx;

    // ---- v2 metrics (multiply by UI scale)
    f32 radius_sm;            // chips, pills inside rows
    f32 radius_md;            // buttons, fields
    f32 radius_lg;            // panels, popovers, dialogs
    f32 control_h;            // default control height
    f32 font_caption;
    f32 font_label;
    f32 font_body;
    f32 font_title;

    // ---- v3 tokens (defaulted: every theme inherits them unless it overrides)
    // Spacing scale on a 4 px grid — use these instead of ad-hoc offsets.
    f32 space_xs = 4.0f;      // icon-to-label, chip padding
    f32 space_sm = 8.0f;      // inside a row / control padding
    f32 space_md = 12.0f;     // between rows inside a section
    f32 space_lg = 16.0f;     // between sections / panel padding
    f32 row_h    = 24.0f;     // property row height (label + value)
    // Axis colours (X red, Y green, Z blue) — shared by vectors, gizmo and RGB channels.
    math::Vec4 axis_x{0.902f, 0.341f, 0.341f, 1.0f}; // #E65757
    math::Vec4 axis_y{0.459f, 0.776f, 0.345f, 1.0f}; // #75C658
    math::Vec4 axis_z{0.345f, 0.588f, 0.941f, 1.0f}; // #5896F0
    math::Vec4 domain_script{0.902f, 0.471f, 0.706f, 1.0f}; // Lua / scripting
    math::Vec4 domain_physics{0.941f, 0.580f, 0.239f, 1.0f}; // destruction / rigid bodies
    math::Vec4 accent_text{0.520f, 0.725f, 0.878f, 1.0f}; // readable accent on dark surfaces
    math::Vec4 positive_text{0.486f, 0.812f, 0.624f, 1.0f}; // readable success/active text on dark surfaces
};

inline constexpr UiTheme kNovaAaaTheme{
    .panel         = {0.071f, 0.078f, 0.094f, 0.98f}, // #121418 graphite
    .card          = {0.114f, 0.125f, 0.149f, 1.00f}, // #1D2026
    .card_hover    = {0.149f, 0.165f, 0.196f, 1.00f}, // #262A32
    .border        = {1.000f, 1.000f, 1.000f, 0.085f}, // 8.5% white hairline
    .accent        = {0.330f, 0.620f, 1.000f, 1.00f}, // #54A0FF NOVA azure
    .positive      = {0.204f, 0.827f, 0.600f, 1.00f}, // #34D399
    .warning       = {0.984f, 0.749f, 0.302f, 1.00f}, // #FBBF4D
    .danger        = {1.000f, 0.420f, 0.440f, 1.00f}, // #FF6B70
    .text          = {0.929f, 0.937f, 0.953f, 1.00f}, // #EDEFF3
    .muted_text    = {0.700f, 0.725f, 0.770f, 1.00f}, // #B3B9C4

    .chrome        = {0.043f, 0.047f, 0.059f, 1.00f}, // #0B0C0F
    .panel_header  = {0.090f, 0.102f, 0.122f, 1.00f}, // #171A1F
    .card_pressed  = {0.082f, 0.090f, 0.106f, 1.00f}, // #15171B
    .well          = {0.047f, 0.051f, 0.063f, 1.00f}, // #0C0D10
    .selected      = {0.110f, 0.180f, 0.290f, 1.00f}, // #1C2E4A
    .border_strong = {1.000f, 1.000f, 1.000f, 0.180f},

    .accent_hover   = {0.450f, 0.700f, 1.000f, 1.00f}, // #73B3FF
    .accent_pressed = {0.360f, 0.640f, 1.000f, 1.00f}, // #4085EB
    .on_accent      = {0.024f, 0.039f, 0.071f, 1.00f}, // #060A12 ink
    .text_disabled  = {0.384f, 0.408f, 0.459f, 1.00f}, // #626875

    .shadow        = {0.000f, 0.000f, 0.000f, 0.50f},
    .scrim         = {0.012f, 0.016f, 0.024f, 0.72f},

    .domain_camera = {0.663f, 0.545f, 1.000f, 1.00f}, // #A98BFF
    .domain_render = {0.957f, 0.447f, 0.714f, 1.00f}, // #F472B6
    .domain_fx     = {0.176f, 0.831f, 0.749f, 1.00f}, // #2DD4BF

    .radius_sm     = 4.0f,
    .radius_md     = 6.0f,
    .radius_lg     = 10.0f,
    .control_h     = 26.0f,
    .font_caption  = 10.5f,
    .font_label    = 11.5f,
    .font_body     = 12.0f,
    .font_title    = 13.5f,
};

// =====================================================================================================
// NOVA STUDIO 1.0 — Exact Deep-Navy Theme (100/100 bit-exact sRGB tokens from nova-studio.html)
//   --bg:#080d16  --panel:#0e1624  --panel2:#111b2c  --panel3:#16223a
//   --line:#1d2b44  --line2:#26385a  --text:#e6edf7  --muted:#8c9bb5
//   Classic palette retained for reference and a future theme selector.
// =====================================================================================================
inline constexpr UiTheme kNovaClassicStudioTheme{
    .panel         = {0.0549f, 0.0863f, 0.1412f, 1.00f}, // #0e1624
    .card          = {0.0863f, 0.1333f, 0.2275f, 1.00f}, // #16223a
    .card_hover    = {0.1137f, 0.1725f, 0.2902f, 1.00f}, // #1d2c4a
    .border        = {0.1137f, 0.1686f, 0.2667f, 1.00f}, // #1d2b44
    .accent        = {0.1843f, 0.4824f, 1.0000f, 1.00f}, // #2f7bff
    .positive      = {0.1216f, 0.6157f, 0.3333f, 1.00f}, // #1f9d55
    .warning       = {0.9608f, 0.7529f, 0.2902f, 1.00f}, // #f5c04a
    .danger        = {0.8627f, 0.2745f, 0.2745f, 1.00f}, // #dc4646
    .text          = {0.9020f, 0.9294f, 0.9686f, 1.00f}, // #e6edf7
    .muted_text    = {0.5490f, 0.6078f, 0.7098f, 1.00f}, // #8c9bb5

    .chrome        = {0.0314f, 0.0510f, 0.0863f, 1.00f}, // #080d16
    .panel_header  = {0.0667f, 0.1059f, 0.1725f, 1.00f}, // #111b2c
    .card_pressed  = {0.0745f, 0.1255f, 0.2275f, 1.00f}, // #13203a
    .well          = {0.0392f, 0.0667f, 0.1137f, 1.00f}, // #0a111d
    .selected      = {0.1098f, 0.1922f, 0.3373f, 1.00f}, // #1c3156
    .border_strong = {0.1490f, 0.2196f, 0.3529f, 1.00f}, // #26385a

    .accent_hover   = {0.2510f, 0.5294f, 1.0000f, 1.00f}, // #4087ff
    .accent_pressed = {0.1098f, 0.3725f, 0.8784f, 1.00f}, // #1c5fe0
    .on_accent      = {0.9686f, 0.9804f, 1.0000f, 1.00f}, // #f7faff crisp white
    .text_disabled  = {0.3500f, 0.4100f, 0.5200f, 1.00f},

    .shadow        = {0.0000f, 0.0100f, 0.0300f, 0.55f},
    .scrim         = {0.0157f, 0.0275f, 0.0471f, 0.76f},

    .domain_camera = {0.6630f, 0.5450f, 1.0000f, 1.00f},
    .domain_render = {0.9570f, 0.4470f, 0.7140f, 1.00f},
    .domain_fx     = {0.1760f, 0.8310f, 0.7490f, 1.00f},

    .radius_sm     = 5.0f,
    .radius_md     = 7.0f,
    .radius_lg     = 10.0f,
    .control_h     = 28.0f,
    .font_caption  = 11.0f,
    .font_label    = 12.5f,
    .font_body     = 13.0f,
    .font_title    = 14.0f,
};

// NOVA Studio: neutral layered surfaces and a restrained blue for focus and primary actions.
// Status colours are semantic; viewport gizmo axis colours remain unchanged.
inline constexpr UiTheme kNovaStudioTheme = [] {
    UiTheme t = kNovaClassicStudioTheme;
    t.chrome         = {0.0471f, 0.0627f, 0.0706f, 1.0f}; // #0c1012
    t.panel          = {0.0784f, 0.0980f, 0.1098f, 1.0f}; // #14191c
    t.panel_header   = {0.0941f, 0.1176f, 0.1294f, 1.0f}; // #181e21
    t.well           = {0.0549f, 0.0706f, 0.0784f, 1.0f}; // #0e1214
    t.card           = {0.1412f, 0.1765f, 0.1922f, 1.0f}; // #242d31
    t.card_hover     = {0.1804f, 0.2196f, 0.2392f, 1.0f}; // #2e383d
    t.card_pressed   = {0.1020f, 0.1333f, 0.1490f, 1.0f}; // #1a2226
    t.selected       = {0.1255f, 0.2157f, 0.2667f, 1.0f}; // #203744
    t.border         = {0.2118f, 0.2549f, 0.2745f, 1.0f}; // #364146
    t.border_strong  = {0.3451f, 0.4078f, 0.4275f, 1.0f}; // #58686d
    t.accent         = {0.2118f, 0.4431f, 0.6275f, 1.0f}; // #3671a0
    t.accent_hover   = {0.1961f, 0.4471f, 0.6314f, 1.0f}; // #3272a1
    t.accent_pressed = {0.1333f, 0.3333f, 0.4980f, 1.0f}; // #22557f
    t.positive       = {0.1490f, 0.4863f, 0.3373f, 1.0f}; // #267c56
    t.warning        = {0.9490f, 0.7529f, 0.3686f, 1.0f}; // #f2c05e
    t.danger         = {0.7059f, 0.2314f, 0.2784f, 1.0f}; // #b43b47
    t.text           = {0.9294f, 0.9412f, 0.9490f, 1.0f}; // #edf0f2
    t.muted_text     = {0.6627f, 0.7020f, 0.7176f, 1.0f}; // #a9b3b7
    t.on_accent      = {0.9686f, 0.9804f, 0.9843f, 1.0f}; // #f7fafb
    t.text_disabled  = {0.3804f, 0.4353f, 0.4549f, 1.0f}; // #616f74
    t.accent_text    = {0.5137f, 0.7255f, 0.8784f, 1.0f}; // #83b9e0
    return t;
}();

// ---- Colour helpers (constexpr, allocation-free)
// Centre a measured span inside a control; use size zero for a centre-point icon.
[[nodiscard]] constexpr f32 ui_centered_axis(f32 start, f32 extent, f32 size) noexcept {
    return start + (extent - size) * 0.5f;
}

[[nodiscard]] constexpr math::Vec4 ui_alpha(const math::Vec4& c, f32 a) noexcept {
    return math::Vec4{c.x, c.y, c.z, a};
}
// Linear blend a -> b by t in [0,1]; alpha is blended too.
[[nodiscard]] constexpr math::Vec4 ui_mix(const math::Vec4& a, const math::Vec4& b, f32 t) noexcept {
    return math::Vec4{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}
// Opaque blend that keeps a's alpha (tinting a surface with an accent).
[[nodiscard]] constexpr math::Vec4 ui_tint(const math::Vec4& surface, const math::Vec4& accent, f32 t) noexcept {
    return math::Vec4{surface.x + (accent.x - surface.x) * t, surface.y + (accent.y - surface.y) * t,
                      surface.z + (accent.z - surface.z) * t, surface.w};
}
// Move towards white (t > 0) or black (t < 0), alpha preserved.
[[nodiscard]] constexpr math::Vec4 ui_shade(const math::Vec4& c, f32 t) noexcept {
    return t >= 0.0f ? math::Vec4{c.x + (1.0f - c.x) * t, c.y + (1.0f - c.y) * t, c.z + (1.0f - c.z) * t, c.w}
                     : math::Vec4{c.x * (1.0f + t), c.y * (1.0f + t), c.z * (1.0f + t), c.w};
}

enum class UiIcon : u8 {
    Move = 0,
    Rotate,
    Scale,
    Camera,
    Sun,
    Cube,
    Render,
    Physics,
    Eye,
    EyeOff,
    Lock,
    Play,
    Close,
    ChevronDown,
    ChevronRight,
    Grid,
    Layers,
    Plus,
    Reset,
    Focus,
    Folder,
    FolderPlus,
    Import,
    Back,
    Forward,
    Search,
    GridView,
    ListView,
    SelectCursor,
    Build,
    Material,
    Audio,
    Script,
    Scene,
    Snap,
    Settings,
    Cloud,
    Trash,
    Rename,
    Gamepad,
    Expand,
    Document,
    Save,
};

struct UiVertex {
    f32 x = 0, y = 0;
    f32 u = 0, v = 0;
    f32 r = 1, g = 1, b = 1, a = 1;
};

// Loads any PNG/JPG/BMP/TGA image from disk into RGBA8 ImageData (for OS drag-and-drop into NOVA Craft).
[[nodiscard]] bool load_image_file(const std::string& path, ImageData& out);

class UiOverlay {
public:
    explicit UiOverlay(rhi::Device& device);
    ~UiOverlay();
    UiOverlay(const UiOverlay&) = delete;
    UiOverlay& operator=(const UiOverlay&) = delete;

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] rhi::Device& device() noexcept { return device_; }

    void begin(u32 screen_width, u32 screen_height);

    // Hardware GPU scissor clipping stack for smooth scrollable panels (nested clips intersect)
    void push_clip(f32 x, f32 y, f32 w, f32 h);
    void pop_clip();

    // Solid, gradient & rounded UI primitives (coordinates in back-buffer pixels, origin top-left)
    void rect(f32 x, f32 y, f32 w, f32 h, const math::Vec4& col);
    void rect_gradient(f32 x, f32 y, f32 w, f32 h, const math::Vec4& top_col, const math::Vec4& bot_col);
    void rect_gradient_h(f32 x, f32 y, f32 w, f32 h, const math::Vec4& left_col, const math::Vec4& right_col);
    void rect_outline(f32 x, f32 y, f32 w, f32 h, f32 thickness, const math::Vec4& col);
    // Anti-aliased rounded rect (1px analytic-style feather on the outer edge, adaptive corner tessellation)
    void rect_rounded(f32 x, f32 y, f32 w, f32 h, f32 radius, const math::Vec4& fill,
                      const math::Vec4& border = {0, 0, 0, 0}, f32 border_w = 1.0f);
    // Soft elevation shadow: solid core fading to transparent over `blur` px (draw BEFORE the surface)
    void rect_shadow(f32 x, f32 y, f32 w, f32 h, f32 radius, f32 blur, const math::Vec4& col);
    void textured_rect(f32 x, f32 y, f32 w, f32 h, rhi::TextureHandle tex,
                       const math::Vec4& tint = {1, 1, 1, 1});
    void textured_rect_uv(f32 x, f32 y, f32 w, f32 h, rhi::TextureHandle tex,
                          f32 u0, f32 v0, f32 u1, f32 v1,
                          const math::Vec4& tint = {1, 1, 1, 1});
    void line(f32 x0, f32 y0, f32 x1, f32 y1, f32 thickness, const math::Vec4& col);
    void circle_filled(f32 cx, f32 cy, f32 r, const math::Vec4& col, int segments = 20);
    void circle_outline(f32 cx, f32 cy, f32 r, f32 thickness, const math::Vec4& col, int segments = 32);
    void triangle(f32 x0, f32 y0, f32 x1, f32 y1, f32 x2, f32 y2, const math::Vec4& col);

    // Crisp resolution-independent monochrome vector icons (UE5 Slate / NOVA Studio style)
    void icon(UiIcon id, f32 cx, f32 cy, f32 size, const math::Vec4& col);

    // Layered gold gradient folder icon matching nova-studio.html (#ffd56a -> #f0b43a)
    void draw_folder(f32 x, f32 y, f32 w, f32 h,
                     const math::Vec4& top_col = {1.000f, 0.835f, 0.416f, 1.0f},
                     const math::Vec4& bot_col = {0.941f, 0.706f, 0.227f, 1.0f});

    // Cyan-to-blue gradient NOVA 'N' logo mark matching nova-studio.html (#3be0ff -> #2f5bff)
    void draw_nova_logo(f32 x, f32 y, f32 size);

    // Crisp TrueType text rendering (auto-shapes connected Arabic RTL + BiDi when UTF-8 contains Arabic!)
    void text(f32 x, f32 y, std::string_view str, f32 size_px, const math::Vec4& col);
    [[nodiscard]] f32 measure_text(std::string_view str, f32 size_px) const noexcept;

    // Arabic contextual shaping + BiDi RTL reordering (Presentation Forms-B + Lam-Alef ligatures)
    [[nodiscard]] static bool contains_arabic(std::string_view utf8) noexcept;
    [[nodiscard]] static std::vector<u32> shape_arabic_rtl_codepoints(std::string_view utf8);
    [[nodiscard]] static std::string shape_arabic_rtl_utf8(std::string_view utf8);

    // Flushes all queued quads & text onto the back buffer (preserving the 3D scene via load_color = true)
    void render(rhi::CommandList& cmd);

private:
    struct ClipRect {
        i32 x = 0, y = 0;
        u32 w = 0, h = 0;
        bool operator==(const ClipRect&) const noexcept = default;
    };

    enum class BatchMode : u8 {
        Standard = 0, // RGBA / Hinted GDI 1:1 Text / Thumbnails / Analytic AA Geometry
        Sdf      = 1, // Single-Channel Analytic SDF Icon Atlas
        Msdf     = 2, // 3-Channel MSDF Display Typography
    };

    struct Batch {
        rhi::TextureHandle texture;
        ClipRect clip;
        u32 index_offset = 0;
        u32 index_count = 0;
        BatchMode mode = BatchMode::Standard;
        f32 px_range = 0.0f;
    };

    struct Glyph {
        f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        f32 u0 = 0, v0 = 0, u1 = 0, v1 = 0;
        f32 advance = 10.0f;
    };

    struct UvBox {
        f32 u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    };

    struct FontFace {
        rhi::TextureHandle tex;
        Glyph glyphs[96]{};   // x0,y0,x1,y1 in whole pixels relative to pen/baseline; advance in whole pixels
        f32 ascent = 0.0f;    // pixels from requested text top (y) to baseline
    };

    void ensure_batch(rhi::TextureHandle tex, BatchMode mode = BatchMode::Standard, f32 px_range = 0.0f);
    void push_quad(f32 x0, f32 y0, f32 x1, f32 y1, f32 u0, f32 v0, f32 u1, f32 v1, const math::Vec4& col);
    void bake_font();
    [[nodiscard]] const FontFace* face_for(f32 size_px) const;
    bool bake_face(int key_px, bool semibold, FontFace& out) const;
    void stitch_rings(const std::vector<math::Vec2>& a, const math::Vec4& ca,
                      const std::vector<math::Vec2>& b, const math::Vec4& cb);

    rhi::Device& device_;
    bool valid_ = false;
    u32 screen_w_ = 1280;
    u32 screen_h_ = 720;
    rhi::ShaderHandle vs_;
    rhi::ShaderHandle fs_;
    rhi::PipelineHandle pipeline_;
    rhi::TextureHandle white_tex_;
    bool has_ttf_ = false;

    // NOVA UI Rendering v2: Analytic SDF Icon Atlas (43 icons) + 3-Channel MSDF Display Font
    rhi::TextureHandle sdf_icon_tex_;
    std::array<UvBox, 43> sdf_icon_uvs_{};
    rhi::TextureHandle msdf_font_tex_;
    Glyph msdf_glyphs_[96]{};
    f32 msdf_base_px_ = 1.0f;
    f32 msdf_ascent_ = 0.8f;
    bool has_msdf_ = false;

    // Arabic Presentation Forms-B + Arabic digits/punctuation TrueType atlas (Segoe UI / Tahoma / Arial)
    rhi::TextureHandle arabic_font_tex_;
    std::unordered_map<u32, Glyph> arabic_glyphs_;
    f32 arabic_base_px_ = 32.0f;
    f32 arabic_ascent_ = 25.0f;
    bool has_arabic_font_ = false;

    mutable std::unordered_map<int, FontFace> faces_; // key = key_px * 2 + (semibold ? 1 : 0)
    f32 cap_ratio_regular_ = 0.70f;
    f32 cap_ratio_semibold_ = 0.70f;
    std::vector<u8> ttf_regular_;
    std::vector<u8> ttf_semibold_;
    bool use_gdi_ = false;

    // Per-frame dynamic vertex/index buffers (+ per-slot content hash for zero-upload idle UI frames)
    std::vector<rhi::BufferHandle> vbufs_;
    std::vector<rhi::BufferHandle> ibufs_;
    std::vector<usize> vbuf_caps_;
    std::vector<usize> ibuf_caps_;
    std::vector<u64> slot_geo_hash_;
    std::vector<usize> slot_vcount_;
    std::vector<usize> slot_icount_;
    u32 frame_idx_ = 0;

    std::vector<UiVertex> vertices_;
    std::vector<u32> indices_;
    std::vector<Batch> batches_;
    std::vector<ClipRect> clip_stack_;
};

} // namespace nova::renderer
