#pragma once

// NOVA-WebUI (NOVA-WebBake Runtime + Zero-Code Engine Binding Layer)
//
// Lets designers and players author game menus, settings screens, control remappers, and HUDs
// in plain HTML/CSS/SVG, compile them once into a tiny compressed GPU texture atlas + manifest
// (*.nui.png + *.nui.json via tools/nova_webbake.py), and run them natively inside Vulkan at
// 500+ FPS (< 0.05 ms/frame, 0 MB browser runtime bloat) wired 2-way to engine settings & controls.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/platform/input.hpp"
#include "nova/platform/window.hpp"
#include "nova/renderer/ui_overlay.hpp"
#include "nova/rhi/rhi.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nova::renderer {

// Convert platform::Key <-> human-readable key name ("W", "SPACE", "LSHIFT", "F8", ...)
[[nodiscard]] std::string web_ui_key_name(platform::Key key);
[[nodiscard]] platform::Key web_ui_key_from_name(std::string_view name) noexcept;

// Central zero-code registry: the engine registers its settings, controls, readouts, and commands ONCE.
// Any HTML element with data-nova-bind / data-nova-cmd / data-nova-key / data-nova-text connects automatically.
class WebUiBindings {
public:
    struct BoolBinding {
        std::function<bool()> get;
        std::function<void(bool)> set;
    };
    struct FloatBinding {
        std::function<f32()> get;
        std::function<void(f32)> set;
        f32 min_val = 0.0f;
        f32 max_val = 1.0f;
        f32 step = 0.05f;
        std::string fmt = "%.2f";
    };
    struct ChoiceBinding {
        std::vector<std::string> options;
        std::function<int()> get;
        std::function<void(int)> set;
    };
    struct KeyBinding {
        std::function<platform::Key()> get;
        std::function<void(platform::Key)> set;
    };
    struct StringBinding {
        std::function<std::string()> get;
        std::function<void(std::string_view)> set;
    };
    struct ListItem {
        std::string id;
        std::string title;
        std::string subtitle;    // Shown in list rows or hover tooltip
        std::string badge;       // e.g. "x12", "LVL 4", "$250"
        std::string icon_path;   // Optional PNG/JPG/BMP/TGA icon
        math::Vec4 accent{0.24f, 0.86f, 0.98f, 1.0f}; // Rarity / category color
        f32 progress01 = -1.0f;  // >= 0 draws a thin durability / quest progress bar
        bool selected = false;
        bool disabled = false;
    };
    struct ListBinding {
        std::function<std::vector<ListItem>()> get;
        std::function<void(int idx, const ListItem& item)> on_click;
        std::function<void(int from_idx, int to_idx)> on_swap; // Drag-and-drop reorder / inventory slot swap
    };
    struct MinimapBlip {
        math::Vec3 world_pos{0.0f, 0.0f, 0.0f};
        math::Vec4 color{0.96f, 0.34f, 0.30f, 1.0f};
        f32 radius = 4.0f;
        bool is_objective = false;
    };

    void bind_bool(std::string id, std::function<bool()> get, std::function<void(bool)> set);
    void bind_float(std::string id, f32 min_val, f32 max_val, f32 step, std::string fmt,
                    std::function<f32()> get, std::function<void(f32)> set);
    void bind_choice(std::string id, std::vector<std::string> options,
                     std::function<int()> get, std::function<void(int)> set);
    void bind_key(std::string id, std::function<platform::Key()> get, std::function<void(platform::Key)> set);
    void bind_string(std::string id, std::function<std::string()> get, std::function<void(std::string_view)> set);
    void bind_list(std::string id, std::function<std::vector<ListItem>()> get,
                   std::function<void(int, const ListItem&)> on_click = {},
                   std::function<void(int, int)> on_swap = {});
    void bind_texture(std::string id, std::function<rhi::TextureHandle()> get);
    void bind_text(std::string id, std::function<std::string()> get);
    void bind_image(std::string id, std::function<std::string()> get);
    void bind_cmd(std::string id, std::function<void(std::string_view arg)> fn);

    [[nodiscard]] const BoolBinding* find_bool(std::string_view id) const;
    [[nodiscard]] const FloatBinding* find_float(std::string_view id) const;
    [[nodiscard]] const ChoiceBinding* find_choice(std::string_view id) const;
    [[nodiscard]] const KeyBinding* find_key(std::string_view id) const;
    [[nodiscard]] const StringBinding* find_string(std::string_view id) const;
    [[nodiscard]] const ListBinding* find_list(std::string_view id) const;
    [[nodiscard]] rhi::TextureHandle eval_texture(std::string_view id) const;
    [[nodiscard]] std::string eval_text(std::string_view id) const;
    [[nodiscard]] std::string eval_image(std::string_view id) const;
    [[nodiscard]] bool eval_string(std::string_view id, std::string& out) const;
    bool set_string(std::string_view id, std::string_view val) const;
    // Number for a Bar/RadialBar widget: a bind_float() binding, else value_resolver. False if the id is unknown.
    [[nodiscard]] bool eval_value(std::string_view id, f32& out) const;

    // Dynamic ids that are not registered one by one (e.g. "bp.Score" = a Blueprint variable,
    // "pawn.health01", "bp.WeaponIcon"). Asked only when no explicit binding has that id.
    std::function<bool(std::string_view id, std::string& out)> text_resolver;
    std::function<bool(std::string_view id, std::string& out)> image_resolver;
    std::function<bool(std::string_view id, f32& out)> value_resolver;
    std::function<bool(std::string_view id, std::string_view val)> string_setter;
    std::function<bool(std::string_view id, std::vector<ListItem>& out)> list_resolver;
    std::function<void(std::string_view id, int idx, const ListItem& item)> list_click_handler;
    std::function<void(std::string_view id, int from_idx, int to_idx)> list_swap_handler;
    std::function<rhi::TextureHandle(std::string_view id)> texture_resolver;
    bool invoke_cmd(std::string_view full_cmd) const;

    // Persist / restore all registered bool, float, choice, and key bindings to a clean JSON file.
    bool save_json(const std::string& path) const;
    bool load_json(const std::string& path) const;

private:
    std::unordered_map<std::string, BoolBinding> bools_;
    std::unordered_map<std::string, FloatBinding> floats_;
    std::unordered_map<std::string, ChoiceBinding> choices_;
    std::unordered_map<std::string, KeyBinding> keys_;
    std::unordered_map<std::string, StringBinding> strings_;
    std::unordered_map<std::string, ListBinding> lists_;
    std::unordered_map<std::string, std::function<rhi::TextureHandle()>> textures_;
    std::unordered_map<std::string, std::function<std::string()>> texts_;
    std::unordered_map<std::string, std::function<std::string()>> images_;
    std::unordered_map<std::string, std::function<void(std::string_view)>> cmds_;
};

// Baked HTML Widget Runtime: renders a compiled *.nui.json + *.nui.png atlas over NOVA's 3D viewport.
class WebUiRuntime {
public:
    enum class WidgetKind : u8 {
        Static = 0,  // Baked art/chrome/gradient slice
        Button,      // Interactive button with baked normal/hover/active states + smooth CSS slide
        Toggle,      // Live 2-way engine bool toggle rendered in HTML slot
        Slider,      // Live 2-way engine float slider rendered in HTML slot
        Choice,      // Live 2-way engine enum selector rendered in HTML slot
        Keybind,     // Live 2-way engine key rebind button rendered in HTML slot
        Text,        // Live dynamic MSDF text slot (e.g. FPS, modal title/body)
        Bar,         // Live progress bar (data-nova-bar="pawn.health01"): health, stamina, ammo, timers
        Image,       // Live dynamic PNG/JPG/BMP/TGA image slot (data-nova-img="bp.WeaponIcon")
        NotifyFeed,  // World Notification / Toast / Killfeed stack (data-nova-notify="toast")
        WorldMarker, // Reusable 3D World-Space marker template (data-nova-world="interact")
        TextInput,   // Live interactive text input box (data-nova-input="player.name")
        RadialBar,   // Live circular/radial progress ring (data-nova-radial="pawn.stamina01")
        Grid,        // Scrollable Inventory/Shop Grid or Quest List (data-nova-grid / data-nova-list)
        ViewportTex, // Live GPU RenderTarget texture OR Tactical Radar Minimap (data-nova-viewport="minimap")
    };

    enum class EnterAnim : u8 {
        Fade = 0,
        SlideLeft,
        SlideRight,
        SlideUp,
        Pop,
    };

    // Live World Notification (Toast / Achievement / Killfeed / Objective update)
    struct WorldNotification {
        std::string channel = "toast";
        std::string title;
        std::string subtitle;
        std::string icon_path; // Optional PNG/JPG/BMP/TGA icon
        math::Vec4 accent{0.96f, 0.76f, 0.30f, 1.0f};
        f32 duration_s = 3.5f;
        f32 age_s = 0.0f;
    };

    // Live 3D World-Space UI Marker (projects 3D world position onto HUD using HTML template card)
    struct WorldMarkerInstance {
        std::string id;
        std::string template_name = "interact"; // Matches data-nova-world="<name>"
        math::Vec3 world_pos{0.0f, 0.0f, 0.0f};
        std::string title;
        std::string subtitle;
        std::string icon_path; // Optional PNG/JPG/BMP/TGA icon
        f32 progress01 = -1.0f; // >= 0 draws a live progress/health bar inside marker
        math::Vec4 accent{0.24f, 0.86f, 1.0f, 1.0f};
        bool show_distance = true;
        f32 max_distance_m = 120.0f;
        bool clamp_to_edge = false;
    };

    struct UvRect {
        f32 u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
        [[nodiscard]] bool valid() const noexcept { return (u1 > u0) && (v1 > v0); }
    };

    struct Widget {
        std::string id;
        std::string panel = "main"; // panel group: "main", "settings", "controls", "modal", ...
        WidgetKind kind = WidgetKind::Static;
        f32 x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; // Design-space rect (e.g. inside 1920x1080)
        UvRect uv_normal;
        UvRect uv_hover;
        UvRect uv_active;
        f32 hover_dx = 0.0f;        // CSS translateX on hover/active (design px)
        f32 transition_s = 0.22f;   // CSS transition duration (s)
        f32 font_size = 15.0f;      // Design-space font size for live controls/text
        math::Vec4 color{0.92f, 0.90f, 0.85f, 1.0f};
        math::Vec4 accent{0.77f, 0.68f, 0.48f, 1.0f};
        std::string label;          // Fallback/control label
        std::string cmd;            // data-nova-cmd (or legacy data-action)
        std::string bind;           // data-nova-bind / data-nova-key / data-nova-text
        std::string open_panel;     // data-nova-open
        std::string close_panel;    // data-nova-close
        std::string toggle_panel;   // data-nova-toggle
        std::string modal_title;    // Optional built-in modal title override
        std::string modal_text;     // Optional built-in modal body override
        f32 min_val = 0.0f, max_val = 1.0f, step = 0.0f;
        bool has_range = false;
        bool start_active = false;
        bool is_backdrop = false;   // Hidden when transparent_3d_bg is enabled!
        bool align_center = false;  // Horizontally center live MSDF text inside rect
        bool live_label = false;    // Render button label LIVE with 1:1 pixel-hinted native font (ZERO bitmap blur!)
        f32 label_x = 0.0f;         // Design-space X offset of live label inside button
        math::Vec4 hover_color{1.0f, 1.0f, 1.0f, 1.0f};
        f32 anchor_x = 0.5f;        // 0.0 = left edge, 0.5 = center, 1.0 = right edge
        f32 anchor_y = 0.5f;        // 0.0 = top edge,  0.5 = middle, 1.0 = bottom edge
        std::string fallback_path;  // Default PNG/JPG path for WidgetKind::Image
        u8 image_fit = 0;           // 0 = contain, 1 = cover, 2 = fill
        u8 max_items = 4;           // Max visible stacked items for WidgetKind::NotifyFeed
        bool stack_up = false;      // Stack direction for WidgetKind::NotifyFeed
        f32 item_gap = 10.0f;       // Vertical gap (design px) between stacked notifications
        // TextInput options (data-nova-input)
        std::string placeholder;    // Muted placeholder text when input value is empty
        u16 max_length = 64;        // Max character count
        // RadialBar options (data-nova-radial)
        f32 ring_thickness = 8.0f;  // Ring stroke thickness in design px
        f32 start_angle_deg = -90.0f; // Start angle in degrees (-90 = 12 o'clock clockwise)
        bool show_value = true;     // Draw centered percentage / numeric readout inside ring
        // Grid / ScrollList options (data-nova-grid / data-nova-list)
        u8 grid_cols = 4;           // 1 = vertical ScrollList (Quests/Shop), >=2 = Inventory Grid
        f32 cell_h = 68.0f;         // Row/cell height in design px
        bool allow_drag_swap = true; // Allow dragging items between slots
        // ViewportTex / Minimap options (data-nova-viewport)
        f32 minimap_range_m = 45.0f; // World radius in meters for tactical radar minimap
        bool minimap_circular = true; // Circular radar vs rounded-square tactical frame
        // UI Motion & Entrance Animation (data-nova-anim="fade|slide_left|slide_right|slide_up|pop")
        EnterAnim enter_anim = EnterAnim::Fade;

        // Live animation & scroll state (not serialized)
        f32 hover_t = 0.0f;
        f32 active_t = 0.0f;
        f32 scroll_y = 0.0f;
        f32 pulse_t = 0.0f;
        f32 shake_t = 0.0f;
    };

    // Interactive direct-manipulation Layout Editor feedback (used by NOVA Game UI Studio over 3D Viewport!)
    struct LayoutEditResult {
        bool hovered_any = false;
        bool active_drag = false;
        bool modified = false;
        int selected_idx = -1;
        platform::CursorShape cursor = platform::CursorShape::Arrow;
    };

    WebUiRuntime() = default;
    ~WebUiRuntime() = default;

    // Load a compiled *.nui.json + *.nui.png pair onto the GPU.
    bool load(rhi::Device& device, const std::string& manifest_json_path);
    // Persist the current widget layout (x, y, w, h, anchors, font_size, added widgets) directly to *.nui.json (no HTML re-bake!).
    bool save_manifest(const std::string& out_path = {}) const;
    // Run tools/nova_webbake.py on `html_path` to produce/update *.nui.json + *.nui.png and hot-load it!
    bool bake_and_load_html(rhi::Device& device, const std::string& html_path, const std::string& baker_script_path,
                            bool transparent_bg = true);
    void shutdown(rhi::Device& device);

    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] bool visible() const noexcept { return visible_; }
    void set_visible(bool v) noexcept;
    void toggle_visible() noexcept { set_visible(!visible_); }

    // Panel visibility control ("main", "settings", "controls", "modal", ...)
    void open_panel(std::string_view panel_name);
    void close_panel(std::string_view panel_name);
    void toggle_panel(std::string_view panel_name);
    [[nodiscard]] bool is_panel_open(std::string_view panel_name) const;
    // True when the baked UI has at least one widget on that panel (data-nova-panel="name").
    [[nodiscard]] bool has_panel(std::string_view panel_name) const;

    // When true, the HTML body photo backdrop is hidden so NOVA's live 3D ray-traced world shows behind the menu!
    bool transparent_3d_bg = true;
    // HUD mode: drawn over gameplay without taking the mouse / keyboard (no scrim, no ESC, no keyboard nav).
    // Panels other than "main" stay hidden until opened (e.g. by a Blueprint "Show UI Panel" node).
    bool hud_mode = false;
    // A HUD that takes mouse clicks on its open panels (game-flow menus: "pause", "victory", "gameover").
    // ESC stays with the game; the HUD never closes itself.
    bool hud_interactive = false;
    // Screen area to draw into (x, y, w, h). w == 0 -> the whole window. HUDs use the game viewport.
    math::Vec4 region{0.0f, 0.0f, 0.0f, 0.0f};
    // Optional stricter scissor/input viewport (used by Real Canvas Zoom/Pan so zoomed artboards never spill out!).
    math::Vec4 clip_region{0.0f, 0.0f, 0.0f, 0.0f};
    // Closes every panel except "main" (e.g. when Play starts again).
    void reset_panels();

    // ---- World Notifications Queue (Toasts / Killfeed / Achievements) ----
    void push_notification(WorldNotification notif);
    void push_notification(std::string title, std::string subtitle = {}, std::string channel = "toast",
                           f32 duration_s = 3.5f, std::string icon_path = {},
                           math::Vec4 accent = {0.96f, 0.76f, 0.30f, 1.0f});
    void clear_notifications(std::string_view channel = {});
    [[nodiscard]] usize active_notification_count() const noexcept { return notifications_.size(); }

    // ---- 3D World-Space Markers (Project 3D Entities -> HTML Marker Templates) ----
    void set_world_camera(const math::Mat4& view_proj, const math::Vec3& cam_pos) noexcept;
    // ---- Tactical Minimap State (player world pos, yaw radians, and entity/enemy/objective blips) ----
    void set_minimap_state(const math::Vec3& player_pos, f32 player_yaw_rad,
                           std::vector<WebUiBindings::MinimapBlip> blips);
    void clear_world_markers() noexcept { world_markers_.clear(); }
    void submit_world_marker(WorldMarkerInstance marker);
    [[nodiscard]] usize active_world_marker_count() const noexcept { return world_markers_.size(); }
    // Project a 3D point into the active UI region; returns false if behind camera (when clamp_to_edge == false).
    [[nodiscard]] bool project_world_point(const math::Vec3& world_pos, f32 ox, f32 oy, f32 sw, f32 sh,
                                           math::Vec2& out_screen, bool clamp_to_edge = false) const noexcept;

    // Dynamic modal text slots (auto-populated when clicking informational buttons like Credits/Operations)
    std::string modal_title = "MENU";
    std::string modal_body = "Select an option.";
    // Source HTML path for 1-click live re-bake
    std::string source_html_path;
    std::string manifest_path;
    std::string status_message;

    [[nodiscard]] bool wants_capture() const noexcept { return visible_ && loaded_ && !hud_mode; }
    [[nodiscard]] bool is_rebinding_key() const noexcept { return rebind_widget_idx_ >= 0; }
    [[nodiscard]] bool is_editing_text() const noexcept { return editing_input_idx_ >= 0; }
    [[nodiscard]] bool has_overlay_panel_open() const noexcept;
    [[nodiscard]] f32 open_alpha() const noexcept { return open_anim_; }
    [[nodiscard]] u32 atlas_width() const noexcept { return atlas_w_; }
    [[nodiscard]] u32 atlas_height() const noexcept { return atlas_h_; }
    [[nodiscard]] f32 design_width() const noexcept { return design_w_; }
    [[nodiscard]] f32 design_height() const noexcept { return design_h_; }
    [[nodiscard]] usize widget_count() const noexcept { return widgets_.size(); }
    [[nodiscard]] const std::vector<Widget>& widgets() const noexcept { return widgets_; }
    [[nodiscard]] Widget* widget_mut(int idx) noexcept {
        return (idx >= 0 && idx < static_cast<int>(widgets_.size())) ? &widgets_[static_cast<usize>(idx)] : nullptr;
    }
    int add_widget(Widget w);
    bool remove_widget(int idx);
    void push_layout_undo();
    bool undo_layout_edit();
    bool redo_layout_edit();
    [[nodiscard]] bool can_undo_layout() const noexcept { return !layout_undo_.empty(); }
    [[nodiscard]] bool can_redo_layout() const noexcept { return !layout_redo_.empty(); }
    [[nodiscard]] usize layout_undo_count() const noexcept { return layout_undo_.size(); }
    [[nodiscard]] usize layout_redo_count() const noexcept { return layout_redo_.size(); }
    [[nodiscard]] bool layout_dirty() const noexcept { return layout_dirty_; }
    void mark_layout_dirty(bool d = true) noexcept { layout_dirty_ = d; }
    [[nodiscard]] int edit_selected_idx() const noexcept { return edit_selected_idx_; }
    void set_edit_selected_idx(int idx) noexcept {
        edit_selected_idx_ = (idx >= 0 && idx < static_cast<int>(widgets_.size())) ? idx : -1;
    }

    // ---- UI Motion & Juice Triggers (Pulse / Impact Shake / Damage Vignette Flash) ----
    void trigger_pulse(std::string_view id_or_bind, f32 strength = 1.0f);
    void trigger_shake(std::string_view id_or_bind, f32 strength = 1.0f);
    void trigger_damage_flash(f32 strength = 1.0f) noexcept;

    // 2D Spatial Focus Navigation helper (used by Gamepad D-Pad / Stick & Keyboard directional focus)
    [[nodiscard]] int find_spatial_focus_neighbor(int current_idx, f32 dir_x, f32 dir_y,
                                                  const std::vector<int>& candidates,
                                                  u32 screen_w, u32 screen_h) const;

    // Visual direct-manipulation Layout Editor overlay (select, move, 8-handle resize, smart snap guides, anchor crosshair!)
    LayoutEditResult update_and_draw_layout_editor(UiOverlay& ui, const platform::Input& input,
                                                   u32 screen_w, u32 screen_h, bool allow_input = true);

    enum class SfxEvent : u8 { Hover = 0, Click = 1, Toggle = 2, Back = 3 };
    std::function<void(SfxEvent)> on_sfx;

    // Update hover/keyboard/mouse/slider/keybind/textinput state and draw the entire HTML UI in minimal draw calls!
    void update_and_draw(UiOverlay& ui, const platform::Input& input, const WebUiBindings& bindings,
                         u32 screen_w, u32 screen_h, f32 dt);

    [[nodiscard]] static const char* widget_kind_name(WidgetKind k) noexcept;

private:
    struct CachedImage {
        rhi::TextureHandle tex{};
        u32 width = 0;
        u32 height = 0;
        bool failed = false;
    };
    [[nodiscard]] const CachedImage* resolve_dynamic_image(std::string_view raw_path);
    void draw_fitted_image(UiOverlay& ui, const CachedImage& img, f32 x, f32 y, f32 w, f32 h,
                           u8 fit_mode, f32 alpha) const;

    rhi::Device* device_ = nullptr;
    rhi::TextureHandle atlas_tex_{};
    u32 atlas_w_ = 0, atlas_h_ = 0;
    std::string atlas_rel_path_;
    f32 design_w_ = 1920.0f, design_h_ = 1080.0f;
    bool loaded_ = false;
    bool visible_ = false;
    f32 open_anim_ = 0.0f;
    f32 caret_time_ = 0.0f;
    f32 damage_flash_ = 0.0f;
    f32 pad_nav_cd_ = 0.0f;
    bool pad_focus_ring_ = false;
    int focused_idx_ = -1;
    int dragging_slider_idx_ = -1;
    int rebind_widget_idx_ = -1;
    int editing_input_idx_ = -1;
    std::string active_nav_id_;
    std::vector<Widget> widgets_;
    std::unordered_map<std::string, bool> panel_open_;
    std::unordered_map<std::string, f32> panel_alpha_;
    std::unordered_map<std::string, CachedImage> image_cache_;
    std::unordered_map<std::string, std::string> input_fallback_values_;
    std::vector<WorldNotification> notifications_;
    std::vector<WorldMarkerInstance> world_markers_;
    math::Mat4 world_view_proj_ = math::Mat4::identity();
    math::Vec3 world_cam_pos_{0.0f, 0.0f, 0.0f};
    bool has_world_camera_ = false;
    math::Vec3 minimap_player_pos_{0.0f, 0.0f, 0.0f};
    f32 minimap_player_yaw_ = 0.0f;
    std::vector<WebUiBindings::MinimapBlip> minimap_blips_;
    // Drag-and-drop state for Grid / ScrollList slot swapping
    int drag_list_widget_idx_ = -1;
    int drag_list_item_idx_ = -1;
    f32 drag_list_start_x_ = 0.0f, drag_list_start_y_ = 0.0f;
    bool drag_list_moved_ = false;

    // Live Visual Layout Editor state
    int edit_selected_idx_ = -1;
    int edit_drag_mode_ = 0; // 0=none, 1=move, 2..9=8 handles (NW,N,NE,E,SE,S,SW,W)
    f32 edit_drag_mx0_ = 0.0f, edit_drag_my0_ = 0.0f;
    f32 edit_orig_x_ = 0.0f, edit_orig_y_ = 0.0f, edit_orig_w_ = 0.0f, edit_orig_h_ = 0.0f;
    bool edit_drag_undo_committed_ = false;
    std::vector<Widget> edit_drag_pre_snap_;
    bool layout_dirty_ = false;
    std::vector<std::vector<Widget>> layout_undo_;
    std::vector<std::vector<Widget>> layout_redo_;
};

} // namespace nova::renderer
