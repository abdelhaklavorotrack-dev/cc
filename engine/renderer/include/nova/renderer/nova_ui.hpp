#pragma once

// NOVA UI Core v2 — "Obsidian" AAA Immediate-Mode Layout & Widget Framework
// Built directly on top of nova::renderer::UiOverlay (zero external dependencies).
//
// Design rules (see UiTheme in ui_overlay.hpp):
// - Neutral graphite hierarchy + ONE accent. Colour only encodes meaning (selection, status, domain).
// - Every control renders idle / hover / pressed / selected / disabled states.
// - Labels never shrink: they truncate with an ellipsis and expose the full text through the tooltip.
// - Solid buttons use `theme.on_accent` ink; check contrast for each semantic colour and surface.
//
// Features:
// - GPU scissor-clipped scrollable containers (begin_scroll / end_scroll) with hover-aware scrollbar
// - Auto-advancing vertical layout cursor
// - Button kinds (Primary / Secondary / Ghost / Danger / Positive / Tab), icon buttons, segmented controls,
//   2-column property sliders, switches, collapsible sections, captions, badges, panel frames, tooltips.

#include "nova/platform/input.hpp"
#include "nova/platform/window.hpp"
#include "nova/renderer/ui_overlay.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>

namespace nova::renderer {

enum class UiDragKind : u8 {
    None = 0,
    AssetFile,
    AssetFolder,
    Prefab,
    HierarchyEntity,
};

struct UiDragPayload {
    UiDragKind kind = UiDragKind::None;
    std::string label;
    std::filesystem::path path;
    int index = -1;
    u64 guid = 0;
    bool active() const noexcept { return kind != UiDragKind::None; }
    void clear() {
        kind = UiDragKind::None;
        label.clear();
        path.clear();
        index = -1;
        guid = 0;
    }
};

enum class UiButtonKind : u8 {
    Secondary = 0, // neutral filled control (default)
    Primary,       // solid accent fill + ink text: the ONE main action of a region
    Ghost,         // no fill until hovered: toolbars, row actions
    Danger,        // solid danger fill: exit / delete
    Positive,      // solid positive fill: play / confirm
    Tab,           // ghost tab with 2px underline indicator when selected
};

// Truncate `s` with "..." so it fits `max_w` at size `fs` (keeps the type scale consistent).
[[nodiscard]] inline std::string ui_fit_label(const UiOverlay& ui, std::string_view s, f32 fs, f32 max_w) {
    if (ui.measure_text(s, fs) <= max_w) return std::string(s);
    const f32 ell = ui.measure_text("...", fs);
    // Binary search on UTF-8 code-point boundaries: O(log n) measurements instead of one per removed byte,
    // and never cuts a multi-byte character in half (which produced invalid UTF-8 / tofu glyphs).
    auto boundary = [&](usize i) {
        while (i > 0 && i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0u) == 0x80u) --i;
        return i;
    };
    usize lo = 0, hi = s.size();
    while (lo < hi) {
        const usize mid = boundary((lo + hi + 1) / 2);
        if (mid <= lo) { // no code-point boundary strictly inside (lo, hi]: step to the next one
            usize nxt = lo + 1;
            while (nxt < hi && (static_cast<unsigned char>(s[nxt]) & 0xC0u) == 0x80u) ++nxt;
            if (nxt <= hi && ui.measure_text(s.substr(0, nxt), fs) + ell <= max_w) lo = nxt; else hi = lo;
            continue;
        }
        if (ui.measure_text(s.substr(0, mid), fs) + ell <= max_w) lo = mid; else hi = mid - 1;
    }
    std::string out(s.substr(0, boundary(lo)));
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? std::string{} : out + "...";
}

// ---- Universal "type an exact number" editing for every slider in the editor.
// Double-click (or right-click) a slider -> it turns into a text box. Enter / click-away = apply, Esc = cancel.
struct SliderTypeEdit {
    u32 id = 0;           // slider currently being typed into (0 = none)
    bool fresh = false;   // first typed character replaces the whole text
    std::string buf;
    u32 press_id = 0;     // slider that received the last plain press (to undo the jump of a double-click)
    f32 press_val = 0.0f;
};

// Returns true while the slider is in typing mode (caller must skip drag + normal drawing and return `changed`).
inline bool ui_slider_type_edit(UiOverlay& ui, const UiTheme& theme, f32 sc, f32 mx, f32 my, bool blocked,
                                bool lmb_press, bool dbl_click, bool rmb_press, const platform::Input& inp,
                                u32& focused_text, u32& active_slider, SliderTypeEdit& st, u32 id,
                                f32 x, f32 y, f32 w, f32 h, f32& val, f32 lo, f32 hi, bool& changed) {
    const bool hov = !blocked && mx >= x && mx <= x + w && my >= y && my <= y + h;
    if (st.id != id) {
        if (hov && lmb_press && !dbl_click) { st.press_id = id; st.press_val = val; }
        if (hov && (dbl_click || rmb_press) && (focused_text == 0u || focused_text == id)) {
            if (dbl_click && st.press_id == id && std::abs(val - st.press_val) > 1e-6f) {
                val = st.press_val;   // the first click of the double-click already moved it: restore
                changed = true;
            }
            char b[48];
            std::snprintf(b, sizeof(b), "%.4f", static_cast<double>(val));
            std::string t = b;
            if (t.find('.') != std::string::npos) {
                while (!t.empty() && t.back() == '0') t.pop_back();
                if (!t.empty() && t.back() == '.') t.pop_back();
            }
            st.id = id; st.buf = t.empty() ? "0" : t; st.fresh = true;
            focused_text = id; active_slider = 0u;
            return true;
        }
        return false;
    }
    bool commit = false, cancel = false;
    if (focused_text != id) commit = true;                       // focus stolen by another field
    else if (inp.was_pressed(platform::Key::Escape)) cancel = true;
    else if (inp.was_pressed(platform::Key::Enter)) commit = true;
    else if (lmb_press && !hov) commit = true;                   // click away applies
    else {
        if (inp.was_pressed_or_repeat(platform::Key::Backspace)) {
            if (st.fresh) st.buf.clear(); else if (!st.buf.empty()) st.buf.pop_back();
            st.fresh = false;
        }
        for (unsigned char c : inp.text_input()) {
            const bool ok = (c >= '0' && c <= '9') || c == '.' || c == ',' || c == '-' || c == '+' || c == 'e' || c == 'E';
            if (!ok || st.buf.size() >= 24u) continue;
            if (st.fresh) { st.buf.clear(); st.fresh = false; }
            st.buf.push_back(c == ',' ? '.' : static_cast<char>(c));
        }
    }
    if (commit || cancel) {
        if (commit) {
            char* ep = nullptr;
            const f32 parsed = std::strtof(st.buf.c_str(), &ep);
            if (ep != st.buf.c_str() && std::isfinite(parsed)) {
                const f32 nv = std::clamp(parsed, lo, hi);
                if (std::abs(nv - val) > 1e-7f) { val = nv; changed = true; }
            }
        }
        if (focused_text == id) focused_text = 0u;
        st.id = 0u; st.press_id = 0u;
        return false;
    }
    const f32 r = theme.radius_sm * sc;
    ui.rect_rounded(x, y, w, h, r, theme.well, theme.accent, 1.0f * sc);
    const f32 fs = std::min(14.0f * sc, h * 0.62f);
    const f32 ty = y + (h - fs) * 0.5f;
    const f32 tw = ui.measure_text(st.buf, fs);
    const f32 tx = x + w - tw - 9.0f * sc;
    if (st.fresh) ui.rect(tx - 2.0f * sc, y + 3.0f * sc, tw + 4.0f * sc, h - 6.0f * sc,
                          math::Vec4{theme.accent.x, theme.accent.y, theme.accent.z, 0.30f});
    ui.text(tx, ty, st.buf, fs, theme.text);
    ui.text(x + 9.0f * sc, ty, "type value", fs * 0.85f, theme.muted_text);
    if (!st.fresh) ui.rect(tx + tw + 1.0f * sc, y + 4.0f * sc, 1.5f * sc, h - 8.0f * sc, theme.accent);
    return true;
}

struct UiCtx {
    // NOTE: the first 11 members are aggregate-initialised positionally by nova_craft.hpp — keep order.
    UiOverlay& ui;
    f32 sc = 1.0f;
    f32 screen_w = 1280.0f;
    f32 screen_h = 720.0f;
    f32 mx = 0.0f;
    f32 my = 0.0f;
    bool lmb_down = false;
    bool lmb_press = false;
    f32 wheel = 0.0f;
    bool blocked = false;
    u32& active_slider;
    const UiTheme& theme = kNovaStudioTheme;
    // Set by the host after construction: left button went up this frame. Buttons fire on release over the
    // same button that was pressed (drag off to cancel), like every desktop toolkit.
    bool lmb_release = false;
    // Set by the host: enables double-click / right-click "type an exact number" on every property_slider.
    SliderTypeEdit* slider_edit = nullptr;
    const platform::Input* slider_inp = nullptr;
    u32* slider_focus = nullptr;
    bool slider_dbl = false;
    bool slider_rmb = false;
    // Set by the host: top edge (px) of the free work area below menus/toolbars. Floating windows are clamped and
    // edge-snapped below it so they never cover the toolbar. 0 = legacy 44 px * sc.
    f32 float_top = 0.0f;

    // ---- Property search (Inspector search bar). The host sets `filter` to the lower-case query while it draws
    // one panel and clears it afterwards. While set, collapsing_section() shows ONLY sections whose title, static
    // keyword index (`filter_keywords`) or learned widget labels (`filter_learned`) contain every word of the
    // query, and shows them forced open. Labels of every widget drawn inside an open section are learned while
    // the filter is empty, so a section can be found by any property it contains.
    std::string_view filter;
    std::string_view (*filter_keywords)(std::string_view title) noexcept = nullptr;
    std::unordered_map<std::string, std::string>* filter_learned = nullptr;
    std::string filter_section; // title of the section whose body is being drawn ("" = none)
    int filter_hits = 0;        // sections shown for the current query (host shows "no results" when 0)

    // Case-insensitive: does `hay` contain `needle_lower` (already lower-case)?
    [[nodiscard]] static bool ci_contains(std::string_view hay, std::string_view needle_lower) noexcept {
        if (needle_lower.empty()) return true;
        if (needle_lower.size() > hay.size()) return false;
        for (usize i = 0; i + needle_lower.size() <= hay.size(); ++i) {
            usize k = 0;
            while (k < needle_lower.size()) {
                unsigned char c = static_cast<unsigned char>(hay[i + k]);
                if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
                if (c != static_cast<unsigned char>(needle_lower[k])) break;
                ++k;
            }
            if (k == needle_lower.size()) return true;
        }
        return false;
    }
    // Every space-separated word of `query_lower` must appear in at least one of the texts.
    [[nodiscard]] static bool query_matches(std::string_view query_lower, std::string_view a,
                                            std::string_view b = {}, std::string_view c = {}) noexcept {
        usize i = 0;
        bool any = false;
        while (i < query_lower.size()) {
            while (i < query_lower.size() && query_lower[i] == ' ') ++i;
            usize j = i;
            while (j < query_lower.size() && query_lower[j] != ' ') ++j;
            if (j > i) {
                const std::string_view word = query_lower.substr(i, j - i);
                if (!ci_contains(a, word) && !ci_contains(b, word) && !ci_contains(c, word)) return false;
                any = true;
            }
            i = j;
        }
        return any || query_lower.empty();
    }
    [[nodiscard]] bool filter_match_section(std::string_view title) const {
        std::string_view kw = filter_keywords ? filter_keywords(title) : std::string_view{};
        std::string_view learned;
        if (filter_learned) {
            const auto it = filter_learned->find(std::string(title));
            if (it != filter_learned->end()) learned = it->second;
        }
        return query_matches(filter, title, kw, learned);
    }
    // Remember a widget label as a search keyword of the section it is drawn in.
    void filter_learn(std::string_view label) {
        if (!filter_learned || filter_section.empty() || !filter.empty() || label.empty()) return;
        std::string& words = (*filter_learned)[filter_section];
        if (words.size() > 4096u || ci_contains(words, label)) return;
        if (!words.empty()) words.push_back(' ');
        for (unsigned char c : label) words.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c));
    }

    // Stable id for a button from its label and rect (high bit keeps it apart from slider / field ids).
    [[nodiscard]] static u32 button_id(f32 bx, f32 by, f32 bw, f32 bh, std::string_view label) noexcept {
        u32 h = 2166136261u;
        auto mix = [&](u32 v) { h = (h ^ v) * 16777619u; };
        for (unsigned char c : label) mix(c);
        mix(static_cast<u32>(static_cast<i32>(std::lround(bx))));
        mix(static_cast<u32>(static_cast<i32>(std::lround(by))));
        mix(static_cast<u32>(static_cast<i32>(std::lround(bw))));
        mix(static_cast<u32>(static_cast<i32>(std::lround(bh))));
        return h | 0x80000000u;
    }
    // Press arms the button, release over it fires; releasing elsewhere disarms.
    bool click_on_release(u32 id, bool hov) noexcept {
        if (hov && lmb_press) active_slider = id;
        const bool fire = hov && lmb_release && active_slider == id;
        if (lmb_release && active_slider == id) active_slider = 0;
        return fire;
    }

    // Auto-layout cursor state inside the current scroll / panel container
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 260.0f;

    // Active scroll region state
    bool in_scroll = false;
    f32 scroll_x = 0.0f;
    f32 scroll_y0 = 0.0f;
    f32 scroll_w = 0.0f;
    f32 scroll_h = 0.0f;
    f32 scroll_start_y = 0.0f;
    f32* scroll_offset_ptr = nullptr;

    // Deferred hover tooltip & FrostEd-style Inspector Context Help
    std::string tooltip_text;
    f32 tooltip_x = 0.0f;
    f32 tooltip_y = 0.0f;
    std::string help_title;
    std::string help_desc;
    platform::CursorShape desired_cursor = platform::CursorShape::Arrow;

    void request_cursor(platform::CursorShape c) noexcept {
        if (c != platform::CursorShape::Arrow) desired_cursor = c;
    }

    void set_help(std::string_view title, std::string_view desc) {
        if (!title.empty()) {
            filter_learn(title);
            help_title = std::string(title);
            help_desc = std::string(desc);
        }
    }

    [[nodiscard]] bool hit_rect(f32 rx, f32 ry, f32 rw, f32 rh) const noexcept {
        if (blocked) return false;
        if (in_scroll && (my < scroll_y0 || my > scroll_y0 + scroll_h || mx < scroll_x || mx > scroll_x + scroll_w)) {
            return false;
        }
        return mx >= rx && mx <= rx + rw && my >= ry && my <= ry + rh;
    }

    void set_tooltip(std::string_view tip) {
        if (!tip.empty()) {
            tooltip_text = std::string(tip);
            tooltip_x = mx + 14.0f * sc;
            tooltip_y = my + 18.0f * sc;
        }
    }

    // Vertically centred text baseline helper (font metrics are cap-height normalised by UiOverlay).
    [[nodiscard]] f32 text_y(f32 box_y, f32 box_h, f32 fs) const noexcept {
        return ui_centered_axis(box_y, box_h, fs) - 1.0f * sc;
    }

    // ---- Scrollable Auto-Layout Container (GPU Scissor Clipped)
    void begin_scroll(f32 rx, f32 ry, f32 rw, f32 rh, f32& scroll_offset) {
        in_scroll = true;
        scroll_x = rx;
        scroll_y0 = ry;
        scroll_w = rw;
        scroll_h = rh;
        scroll_offset_ptr = &scroll_offset;
        filter_section.clear();
        x = rx;
        w = rw - 10.0f * sc; // gutter for the slim scrollbar
        y = ry - scroll_offset;
        scroll_start_y = y;
        ui.push_clip(rx, ry, rw, rh);
    }

    void end_scroll() {
        filter_section.clear();
        if (!in_scroll) return;
        ui.pop_clip();
        const f32 content_h = (y - scroll_start_y) + 12.0f * sc;
        const f32 max_scroll = std::max(0.0f, content_h - scroll_h);
        if (scroll_offset_ptr) {
            const bool over = !blocked && mx >= scroll_x && mx <= scroll_x + scroll_w &&
                              my >= scroll_y0 && my <= scroll_y0 + scroll_h;
            if (over && std::abs(wheel) > 0.01f) {
                *scroll_offset_ptr -= wheel * 42.0f * sc;
            }
            *scroll_offset_ptr = std::clamp(*scroll_offset_ptr, 0.0f, max_scroll);

            // Overlay scrollbar: invisible track, thumb brightens while the pointer is over the region.
            if (max_scroll > 2.0f) {
                const f32 sb_w = (over ? 5.0f : 3.0f) * sc;
                const f32 sb_x = scroll_x + scroll_w - sb_w - 1.5f * sc;
                const f32 ratio = std::clamp(scroll_h / std::max(content_h, 1.0f), 0.10f, 1.0f);
                const f32 thumb_h = std::max(28.0f * sc, scroll_h * ratio);
                const f32 frac = (*scroll_offset_ptr) / max_scroll;
                const f32 thumb_y = scroll_y0 + frac * (scroll_h - thumb_h);
                ui.rect_rounded(sb_x, thumb_y, sb_w, thumb_h, sb_w * 0.5f,
                                ui_alpha(theme.text, over ? 0.34f : 0.16f));
            }
        }
        in_scroll = false;
        scroll_offset_ptr = nullptr;
    }

    void spacing(f32 px) { y += px * sc; }

    void separator() {
        y += 5.0f * sc;
        ui.rect(x, y, w, 1.0f * sc, theme.border);
        y += 6.0f * sc;
    }

    // ---- Small uppercase group caption ("TRANSFORM", "LENS") — structure without boxes
    void caption(std::string_view label) {
        const f32 fs = theme.font_caption * sc;
        y += 4.0f * sc;
        ui.text(x + 2.0f * sc, y, label, fs, theme.muted_text);
        y += fs + 7.0f * sc;
    }

    // ---- Docked panel / popover surface with soft elevation
    void panel_frame(f32 px, f32 py, f32 pw, f32 ph, bool popover = false) const {
        const f32 r = theme.radius_lg * sc;
        ui.rect_shadow(px, py + (popover ? 6.0f : 2.0f) * sc, pw, ph, r, (popover ? 22.0f : 12.0f) * sc,
                       ui_alpha(theme.shadow, popover ? 0.55f : 0.35f));
        ui.rect_rounded(px, py, pw, ph, r, popover ? theme.card : theme.panel,
                        popover ? theme.border_strong : theme.border, 1.0f * sc);
    }

    // ---- Status / count badge. Returns the badge width so callers can chain them.
    f32 badge_at(f32 bx, f32 by, std::string_view label, const math::Vec4& col, bool solid = false) const {
        const f32 fs = theme.font_caption * sc;
        const f32 bh = 17.0f * sc;
        const f32 bw = ui.measure_text(label, fs) + 12.0f * sc;
        ui.rect_rounded(bx, by, bw, bh, bh * 0.5f, solid ? col : ui_tint(theme.card, col, 0.16f),
                        solid ? math::Vec4{0, 0, 0, 0} : ui_alpha(col, 0.45f), 1.0f * sc);
        ui.text(bx + 6.0f * sc, text_y(by, bh, fs), label, fs, solid ? theme.on_accent : col);
        return bw;
    }

    // ---- UE5 Details Collapsible Accordion Section (flat header, accent tick when open)
    bool collapsing_section(std::string_view title, UiIcon ic, bool& open_state, const math::Vec4& accent) {
        // Search active: non-matching sections vanish, matching ones are shown expanded (the user's
        // open/closed choice is kept and comes back when the search is cleared).
        const bool filtering = !filter.empty();
        filter_section.clear();
        if (filtering && !filter_match_section(title)) return false;
        if (filtering) ++filter_hits;
        bool forced_open = true;
        bool& open = filtering ? forced_open : open_state;
        const f32 h = 28.0f * sc;
        const bool hov = hit_rect(x, y, w, h);
        const bool down = hov && lmb_down;
        const math::Vec4 bg = down ? theme.card_pressed : (hov ? theme.card : theme.panel_header);
        ui.rect_rounded(x, y, w, h, theme.radius_md * sc, bg);
        if (open) ui.rect_rounded(x, y + 6.0f * sc, 2.0f * sc, h - 12.0f * sc, 1.0f * sc, accent);
        ui.icon(open ? UiIcon::ChevronDown : UiIcon::ChevronRight, x + 14.0f * sc, y + h * 0.5f, 10.0f * sc,
                hov ? theme.text : theme.muted_text);
        ui.icon(ic, x + 30.0f * sc, y + h * 0.5f, 12.5f * sc, open ? accent : theme.muted_text);
        const f32 fs = theme.font_body * sc;
        ui.text(x + 43.0f * sc, text_y(y, h, fs), ui_fit_label(ui, title, fs, w - 50.0f * sc), fs,
                (open || hov) ? theme.text : theme.muted_text);
        if (hov && lmb_press && !filtering) open = !open;
        y += h + (open ? 8.0f * sc : 4.0f * sc);
        if (open) filter_section = std::string(title);
        return open;
    }

    // ---- Core button renderer: every button in the editor goes through here.
    // Pass a non-zero `stable_id` for buttons whose label or rect changes every frame (e.g. live SPP counters)
    // so press -> release matches reliably instead of dropping clicks when the label text updates mid-click.
    bool button_kind(f32 bx, f32 by, f32 bw, f32 bh, std::string_view label, UiButtonKind kind,
                     bool selected = false, const math::Vec4& accent = kNovaAaaTheme.accent,
                     f32 font_sz = 0.0f, std::string_view tip = {}, bool disabled = false,
                     u32 stable_id = 0u) {
        const bool hov = !disabled && hit_rect(bx, by, bw, bh);
        const bool down = hov && lmb_down;
        const f32 r = theme.radius_md * sc;
        const f32 fs = (font_sz > 0.0f ? font_sz : theme.font_label) * sc;
        const f32 pad = theme.space_sm * sc;
        const std::string fitted = ui_fit_label(ui, label, fs, std::max(4.0f, bw - pad * 2.0f));
        filter_learn(label);
        if (hov) set_tooltip(!tip.empty() ? tip : (fitted.size() != label.size() ? label : std::string_view{}));

        math::Vec4 fill{0, 0, 0, 0};
        math::Vec4 edge{0, 0, 0, 0};
        math::Vec4 ink = theme.text;
        bool underline = false;
        bool bevel = false;

        const bool solid = kind == UiButtonKind::Primary || kind == UiButtonKind::Danger ||
                           kind == UiButtonKind::Positive;
        if (disabled) {
            fill = ui_alpha(theme.card, 0.55f);
            edge = theme.border;
            ink = theme.text_disabled;
        } else if (solid) {
            const math::Vec4 base = kind == UiButtonKind::Danger   ? theme.danger
                                  : kind == UiButtonKind::Positive ? theme.positive
                                                                   : accent;
            // Darken hover so the light label keeps contrast on semantic fills.
            fill = down ? base : (hov ? ui_shade(base, -0.10f) : base);
            ink = theme.on_accent;
            bevel = !down;
        } else if (kind == UiButtonKind::Ghost || kind == UiButtonKind::Tab) {
            if (selected) fill = kind == UiButtonKind::Tab ? theme.card_hover : ui_tint(theme.card, accent, 0.18f);
            else if (down) fill = theme.card_pressed;
            else if (hov) fill = theme.card_hover;
            ink = (selected || hov) ? theme.text : theme.muted_text;
            underline = selected && kind == UiButtonKind::Tab;
            if (selected && kind == UiButtonKind::Ghost) edge = ui_alpha(accent, 0.55f);
        } else { // Secondary
            if (selected) {
                fill = down ? ui_tint(theme.card_pressed, accent, 0.18f) : ui_tint(theme.card, accent, hov ? 0.24f : 0.18f);
                edge = ui_alpha(accent, 0.80f);
                underline = true;
            } else {
                fill = down ? theme.card_pressed : (hov ? theme.card_hover : theme.card);
                edge = hov ? theme.border_strong : theme.border;
            }
            ink = theme.text;
        }

        if (solid && !disabled && !down) {
            ui.rect_shadow(bx, by + 1.5f * sc, bw, bh, r, 6.0f * sc, ui_alpha(theme.shadow, 0.40f));
        }
        ui.rect_rounded(bx, by, bw, bh, r, fill, edge, 1.0f * sc);
        if (bevel) { // 1px top highlight: tactile, reads as "pressable" without gradients
            ui.rect(bx + r, by + 1.0f * sc, bw - 2.0f * r, 1.0f * sc, math::Vec4{1.0f, 1.0f, 1.0f, 0.22f});
        }
        if (underline) {
            ui.rect_rounded(bx + 6.0f * sc, by + bh - 3.0f * sc, bw - 12.0f * sc, 2.0f * sc, 1.0f * sc, accent);
        }
        const f32 tw = ui.measure_text(fitted, fs);
        ui.text(ui_centered_axis(bx, bw, tw), text_y(by, bh, fs) + (down ? 0.5f * sc : 0.0f), fitted, fs, ink);
        const u32 wid = (stable_id != 0u) ? (stable_id | 0x80000000u) : button_id(bx, by, bw, bh, label);
        return click_on_release(wid, hov);
    }

    // ---- Legacy API (unchanged signature): neutral button, `active` = selected state.
    bool button_at(f32 bx, f32 by, f32 bw, f32 bh, std::string_view label, bool active,
                   const math::Vec4& accent, f32 font_sz = 0.0f, std::string_view tip = {},
                   u32 stable_id = 0u) {
        return button_kind(bx, by, bw, bh, label, UiButtonKind::Secondary, active, accent, font_sz, tip, false, stable_id);
    }

    // ---- Icon-only button (vertical inspector tab strip & viewport tool rail)
    bool icon_button(f32 bx, f32 by, f32 bw, f32 bh, UiIcon ic, bool active,
                     const math::Vec4& accent, std::string_view tip = {}) {
        const bool hov = hit_rect(bx, by, bw, bh);
        const bool down = hov && lmb_down;
        if (hov && !tip.empty()) set_tooltip(tip);
        const f32 r = theme.radius_md * sc;
        if (active) {
            ui.rect_rounded(bx, by, bw, bh, r, ui_tint(theme.card, accent, hov ? 0.24f : 0.18f));
            ui.rect_rounded(bx - 4.0f * sc, by + 7.0f * sc, 2.0f * sc, bh - 14.0f * sc, 1.0f * sc, accent);
        } else if (down) {
            ui.rect_rounded(bx, by, bw, bh, r, theme.card_pressed);
        } else if (hov) {
            ui.rect_rounded(bx, by, bw, bh, r, theme.card_hover);
        }
        ui.icon(ic, ui_centered_axis(bx, bw, 0.0f), ui_centered_axis(by, bh, 0.0f), std::min(bw, bh) * 0.50f,
                (active || hov) ? theme.text : theme.muted_text);
        return click_on_release((button_id(bx, by, bw, bh, tip) ^ (static_cast<u32>(ic) * 2654435761u)) | 0x80000000u, hov);
    }

    // ---- UE5 Details 2-Column Property Slider (Label 40% | inset value field 60%)
    bool property_slider(u32 id, std::string_view label, f32& val, f32 lo, f32 hi,
                         const math::Vec4& accent, const char* fmt = "%.2f") {
        filter_learn(label);
        const f32 h = 24.0f * sc;
        const f32 lw = w * 0.41f;
        const f32 sx = x + lw;
        const f32 sw = w - lw;
        const f32 lfs = theme.font_label * sc;

        const bool hov = hit_rect(sx, y, sw, h);
        const bool row_hov = hit_rect(x, y, w, h);
        if (slider_edit && slider_inp && slider_focus) {
            bool ch = false;
            if (hov || slider_edit->id == id) {
                const f32 lfs0 = theme.font_label * sc;
                ui.text(x + 2.0f * sc, text_y(y, h, lfs0), ui_fit_label(ui, label, lfs0, lw - 8.0f * sc), lfs0, theme.text);
                const bool typing = ui_slider_type_edit(ui, theme, sc, mx, my, blocked, lmb_press, slider_dbl, slider_rmb,
                                                        *slider_inp, *slider_focus, active_slider, *slider_edit, id,
                                                        sx, y, sw, h, val, lo, hi, ch);
                if (typing) { y += h + 5.0f * sc; return ch; }
                if (ch) { y += h + 5.0f * sc; return true; }
            }
        }
        if (hov && lmb_press) active_slider = id;
        const bool dragging = active_slider == id && lmb_down;
        ui.text(x + 2.0f * sc, text_y(y, h, lfs), ui_fit_label(ui, label, lfs, lw - 8.0f * sc), lfs,
                (row_hov || dragging) ? theme.text : theme.muted_text);

        bool changed = false;
        if (dragging) {
            const f32 t = std::clamp((mx - sx) / std::max(sw, 1.0f), 0.0f, 1.0f);
            const f32 nv = lo + t * (hi - lo);
            if (std::abs(nv - val) > 1e-6f) {
                val = nv;
                changed = true;
            }
        }
        const f32 frac = std::clamp((val - lo) / std::max(hi - lo, 1e-6f), 0.0f, 1.0f);
        const f32 r = theme.radius_sm * sc;
        ui.rect_rounded(sx, y, sw, h, r, theme.well,
                        dragging ? accent : (hov ? theme.border_strong : theme.border), 1.0f * sc);
        if (frac > 0.003f) {
            const f32 fw = std::max(2.0f * sc, (sw - 2.0f * sc) * frac);
            ui.rect_rounded(sx + 1.0f * sc, y + 1.0f * sc, fw, h - 2.0f * sc, std::max(0.0f, r - 1.0f * sc),
                            ui_tint(theme.well, accent, dragging ? 0.42f : (hov ? 0.34f : 0.28f)));
            ui.rect(sx + 1.0f * sc + fw - 2.0f * sc, y + 4.0f * sc, 2.0f * sc, h - 8.0f * sc, accent);
        }
        char buf[48];
        std::snprintf(buf, sizeof(buf), fmt, val);
        const f32 vfs = theme.font_label * sc;
        const f32 tw = ui.measure_text(buf, vfs);
        ui.text(sx + sw - tw - 7.0f * sc, text_y(y, h, vfs), buf, vfs, theme.text);
        y += h + 5.0f * sc;
        return changed;
    }

    // ---- UE5 Details 2-Column Switch Row (whole row is clickable)
    bool toggle_row(std::string_view label, bool& val, const math::Vec4& accent) {
        filter_learn(label);
        const f32 h = 24.0f * sc;
        const f32 tw_ = 32.0f * sc;
        const f32 th = 18.0f * sc;
        const f32 tx = x + w - tw_;
        const f32 ty = y + (h - th) * 0.5f;
        const f32 lfs = theme.font_label * sc;
        const bool hov = hit_rect(x, y, w, h);
        ui.text(x + 2.0f * sc, text_y(y, h, lfs), ui_fit_label(ui, label, lfs, w - tw_ - 12.0f * sc), lfs,
                hov ? theme.text : theme.muted_text);
        const math::Vec4 track = val ? (hov ? ui_shade(accent, 0.12f) : accent) : (hov ? theme.card_hover : theme.well);
        ui.rect_rounded(tx, ty, tw_, th, th * 0.5f, track,
                        val ? math::Vec4{0, 0, 0, 0} : theme.border_strong, 1.0f * sc);
        const f32 kr = th * 0.5f - 3.0f * sc;
        const f32 kx = val ? (tx + tw_ - th * 0.5f) : (tx + th * 0.5f);
        ui.circle_filled(kx, ty + th * 0.5f, kr, val ? theme.on_accent : theme.muted_text, 20);
        y += h + 5.0f * sc;
        if (hov && lmb_press) {
            val = !val;
            return true;
        }
        return false;
    }

    // ---- Segmented control: one inset well, selected segment is raised (auto-advances y)
    int segmented_row(std::initializer_list<std::string_view> labels, int active_idx,
                      const math::Vec4& accent, f32 height = 24.0f, f32 font_sz = 0.0f) {
        const int n = static_cast<int>(labels.size());
        if (n <= 0) return -1;
        const f32 bh = height * sc;
        const f32 inset = 2.0f * sc;
        const f32 r = theme.radius_md * sc;
        ui.rect_rounded(x, y, w, bh, r, theme.well, theme.border, 1.0f * sc);
        const f32 seg_w = (w - inset * 2.0f) / static_cast<f32>(n);
        const f32 fs = (font_sz > 0.0f ? font_sz : theme.font_label) * sc;
        int clicked = -1;
        int i = 0;
        for (std::string_view lbl : labels) {
            filter_learn(lbl);
            const f32 sx = x + inset + seg_w * static_cast<f32>(i);
            const f32 sy = y + inset;
            const f32 sh = bh - inset * 2.0f;
            const bool sel = i == active_idx;
            const bool hov = hit_rect(sx, sy, seg_w, sh);
            if (sel) {
                ui.rect_rounded(sx, sy, seg_w, sh, r - inset, theme.card_hover, ui_alpha(accent, 0.55f), 1.0f * sc);
            } else if (hov) {
                ui.rect_rounded(sx, sy, seg_w, sh, r - inset, lmb_down ? theme.card_pressed : theme.card);
            }
            if (!sel && i > 0 && (i - 1) != active_idx) { // hairline divider between idle segments
                ui.rect(sx, sy + 4.0f * sc, 1.0f * sc, sh - 8.0f * sc, theme.border);
            }
            const std::string fitted = ui_fit_label(ui, lbl, fs, seg_w - 8.0f * sc);
            if (hov && fitted.size() != lbl.size()) set_tooltip(lbl);
            const f32 tw = ui.measure_text(fitted, fs);
            ui.text(sx + (seg_w - tw) * 0.5f, text_y(sy, sh, fs), fitted, fs,
                    (sel || hov) ? theme.text : theme.muted_text);
            if (hov && lmb_press) clicked = i;
            ++i;
        }
        y += bh + 6.0f * sc;
        return clicked;
    }

    // ---- Interactive Text Input / Search Box (returns true if text changed, sets committed=true on Enter)
    bool text_input_box(u32 id, f32 bx, f32 by, f32 bw, f32 bh, std::string& text_val,
                        std::string_view placeholder, const platform::Input& inp, u32& focused_id,
                        bool show_search_icon = false, bool* out_committed = nullptr, f32 time_sec = 0.0f) {
        if (out_committed) *out_committed = false;
        const bool hov = hit_rect(bx, by, bw, bh);
        if (lmb_press) {
            if (hov) focused_id = id;
            else if (focused_id == id) focused_id = 0;
        }
        const bool focused = (focused_id == id);
        bool changed = false;
        if (focused) {
            if (inp.was_pressed(platform::Key::Escape)) {
                if (show_search_icon && !text_val.empty()) {
                    text_val.clear();
                    changed = true;
                } else {
                    focused_id = 0;
                }
            } else if (inp.was_pressed(platform::Key::Enter)) {
                if (out_committed) *out_committed = true;
                focused_id = 0;
            } else {
                const bool ctrl = inp.is_down(platform::Key::LeftCtrl) || inp.is_down(platform::Key::RightCtrl);
                if (ctrl && inp.was_pressed(platform::Key::A)) {
                    text_val.clear();
                    changed = true;
                }
                if (inp.was_pressed_or_repeat(platform::Key::Backspace) && !text_val.empty()) {
                    text_val.pop_back();
                    changed = true;
                }
                for (unsigned char c : inp.text_input()) {
                    if (c >= 32u && c < 127u && text_val.size() < 128u) {
                        text_val.push_back(static_cast<char>(c));
                        changed = true;
                    }
                }
            }
        }

        const f32 r = theme.radius_md * sc;
        const math::Vec4 bd = focused ? theme.accent : (hov ? theme.border_strong : theme.border_strong);
        ui.rect_rounded(bx, by, bw, bh, r, theme.well, bd, 1.0f * sc);

        f32 tx = bx + 10.0f * sc;
        if (show_search_icon) {
            ui.icon(UiIcon::Search, bx + 15.0f * sc, by + bh * 0.5f, 13.0f * sc,
                    focused ? theme.accent : theme.muted_text);
            tx = bx + 28.0f * sc;
        }
        const f32 fs = theme.font_label * sc;
        const f32 clear_w = (!text_val.empty() && show_search_icon) ? 20.0f * sc : 0.0f;
        const f32 avail_w = std::max(12.0f * sc, (bx + bw - 8.0f * sc - clear_w) - tx);
        ui.push_clip(tx - 1.0f, by + 1.0f, avail_w + 4.0f, bh - 2.0f);
        if (text_val.empty() && !focused) {
            ui.text(tx, text_y(by, bh, fs), placeholder, fs, theme.muted_text);
        } else {
            const f32 full_w = ui.measure_text(text_val, fs);
            const f32 shift_x = full_w > avail_w - 4.0f * sc ? (full_w - (avail_w - 4.0f * sc)) : 0.0f;
            ui.text(tx - shift_x, text_y(by, bh, fs), text_val, fs, theme.text);
            if (focused && (std::fmod(time_sec, 1.0f) < 0.55f || time_sec == 0.0f)) {
                const f32 caret_x = tx + full_w - shift_x + 1.0f * sc;
                ui.rect(caret_x, by + 5.0f * sc, 1.5f * sc, bh - 10.0f * sc, theme.accent);
            }
        }
        ui.pop_clip();
        if (!text_val.empty() && show_search_icon) {
            const f32 cx_b = bx + bw - 18.0f * sc;
            const bool chov = hit_rect(cx_b - 2.0f * sc, by + 2.0f * sc, 18.0f * sc, bh - 4.0f * sc);
            ui.icon(UiIcon::Close, cx_b + 6.0f * sc, by + bh * 0.5f, 9.0f * sc,
                    chov ? theme.text : theme.muted_text);
            if (chov && lmb_press) {
                text_val.clear();
                changed = true;
            }
        }
        return changed;
    }

    // ---- FrostEd / NOVA Studio Dual-Mode Numeric Field (Click to type exact float, OR drag horizontally to scrub!)
    bool numeric_field(u32 id, f32 bx, f32 by, f32 bw, f32 bh, std::string_view axis_lbl, const math::Vec4& axis_col,
                       f32& value, f32 drag_speed, f32 vmin, f32 vmax, const char* fmt,
                       const platform::Input& inp, u32& focused_id, std::string& edit_buf, u32& edit_buf_id,
                       f32 time_sec = 0.0f, std::string_view help_t = {}, std::string_view help_d = {}) {
        const bool hov = hit_rect(bx, by, bw, bh);
        if (hov && !help_t.empty()) set_help(help_t, help_d);

        bool changed = false;
        const bool is_focused = (focused_id == id);
        // Per-field edit state (only one numeric field is ever pressed / typed into at a time).
        static f32 s_press_x = 0.0f;       // mouse X at press: a click only becomes a scrub after moving > 4 px
        static bool s_scrub_started = false;
        static bool s_fresh = false;       // text is "selected": the first typed character replaces it

        // Start scrub or click-to-edit on LMB press
        if (hov && lmb_press && !is_focused) {
            active_slider = id;
            s_press_x = mx;
            s_scrub_started = false;
            edit_buf_id = id;
            char tmp[32]{};
            std::snprintf(tmp, sizeof(tmp), fmt, value);
            edit_buf = tmp;
        }

        // Scrubbing while dragging horizontally (switches to text-typing if user clicks cleanly without dragging!)
        const bool scrubbing = (active_slider == id && lmb_down && !is_focused);
        if (scrubbing) {
            // Hand tremor / sub-pixel jitter must NOT cancel a click (it used to, so typing never opened).
            if (!s_scrub_started && std::abs(mx - s_press_x) > 4.0f * sc) s_scrub_started = true;
            const f32 dx = s_scrub_started ? inp.mouse_dx() : 0.0f;
            if (s_scrub_started && std::abs(dx) > 0.05f) {
                const bool fine = inp.is_down(platform::Key::LeftShift) || inp.is_down(platform::Key::RightShift);
                const f32 nv = std::clamp(value + dx * drag_speed * (fine ? 0.15f : 1.0f), vmin, vmax);
                if (std::abs(nv - value) > 1e-6f) {
                    value = nv;
                    changed = true;
                }
                edit_buf_id = 0; // mark as scrubbed so release doesn't open text edit
            }
        }
        if (active_slider == id && !lmb_down && !is_focused) {
            if (edit_buf_id == id && hov) {
                focused_id = id; // clean click -> enter exact numeric typing mode!
                s_fresh = true;  // whole value pre-selected: just type the new number
            }
            active_slider = 0;
        }

        // Text editing mode when focused
        if (focused_id == id) {
            if (lmb_press && !hov) {
                // Commit on click outside
                char* endp = nullptr;
                const f32 parsed = std::strtof(edit_buf.c_str(), &endp);
                if (endp && endp != edit_buf.c_str() && std::isfinite(parsed)) {
                    const f32 nv = std::clamp(parsed, vmin, vmax);
                    if (std::abs(nv - value) > 1e-6f) { value = nv; changed = true; }
                }
                focused_id = 0;
            } else if (inp.was_pressed(platform::Key::Escape)) {
                focused_id = 0;
            } else if (inp.was_pressed(platform::Key::Enter)) {
                char* endp = nullptr;
                const f32 parsed = std::strtof(edit_buf.c_str(), &endp);
                if (endp && endp != edit_buf.c_str() && std::isfinite(parsed)) {
                    const f32 nv = std::clamp(parsed, vmin, vmax);
                    if (std::abs(nv - value) > 1e-6f) { value = nv; changed = true; }
                }
                focused_id = 0;
            } else {
                const bool ctrl = inp.is_down(platform::Key::LeftCtrl) || inp.is_down(platform::Key::RightCtrl);
                if (ctrl && inp.was_pressed(platform::Key::A)) { edit_buf.clear(); s_fresh = false; }
                if (inp.was_pressed_or_repeat(platform::Key::Backspace)) {
                    if (s_fresh) edit_buf.clear();
                    else if (!edit_buf.empty()) edit_buf.pop_back();
                    s_fresh = false;
                }
                for (unsigned char c : inp.text_input()) {
                    const bool ok = (c >= '0' && c <= '9') || c == '.' || c == ',' || c == '-' || c == '+';
                    if (!ok || edit_buf.size() >= 16u) continue;
                    if (s_fresh) { edit_buf.clear(); s_fresh = false; }   // typing replaces the selected old value
                    edit_buf.push_back(c == ',' ? '.' : static_cast<char>(c));
                }
            }
        }

        const f32 r = theme.radius_sm * sc;
        const bool active_st = (focused_id == id || scrubbing);
        ui.rect_rounded(bx, by, bw, bh, r, theme.well,
                        active_st ? theme.accent : (hov ? theme.border_strong : theme.border), 1.0f * sc);

        f32 val_x = bx + 7.0f * sc;
        if (!axis_lbl.empty()) {
            const f32 afs = theme.font_label * sc;
            ui.text(bx + 6.0f * sc, text_y(by, bh, afs), axis_lbl, afs, axis_col);
            val_x = bx + 19.0f * sc;
        }
        char vbuf[32]{};
        std::snprintf(vbuf, sizeof(vbuf), fmt, value);
        const std::string_view shown = (focused_id == id) ? std::string_view(edit_buf) : std::string_view(vbuf);
        const f32 vfs = theme.font_label * sc;
        const f32 avail = std::max(8.0f * sc, (bx + bw - 5.0f * sc) - val_x);
        ui.push_clip(val_x - 1.0f, by + 1.0f, avail + 3.0f, bh - 2.0f);
        if (focused_id == id && s_fresh) {   // "selected" highlight behind the old value
            ui.rect(val_x - 1.0f * sc, by + 3.0f * sc, ui.measure_text(shown, vfs) + 3.0f * sc, bh - 6.0f * sc,
                    math::Vec4{theme.accent.x, theme.accent.y, theme.accent.z, 0.32f});
        }
        ui.text(val_x, text_y(by, bh, vfs), shown, vfs, theme.text);
        if (focused_id == id && !s_fresh && (std::fmod(time_sec, 1.0f) < 0.55f || time_sec == 0.0f)) {
            const f32 cw = ui.measure_text(shown, vfs);
            ui.rect(val_x + cw + 1.0f * sc, by + 4.0f * sc, 1.5f * sc, bh - 8.0f * sc, theme.accent);
        }
        ui.pop_clip();
        return changed;
    }

    // ---- Lightweight Floating Draggable & 8-Edge Resizable Studio Window (FrostEd / UE5 Z-Ordered Panels!)
    struct FloatingWindowState {
        u32 id = 0;
        bool open = false;
        bool minimized = false;
        f32 x = 260.0f;
        f32 y = 140.0f;
        f32 w = 320.0f;
        f32 h = 390.0f;
        f32 scroll = 0.0f;
        u32 z_order = 0;
        f32 min_w = 210.0f;
        f32 min_h = 150.0f;
        bool dragging = false;
        math::Vec2 drag_offset{0.0f, 0.0f};
        u8 resize_mask = 0; // bit0=L, bit1=R, bit2=T, bit3=B
        math::Vec4 resize_start_rect{0.0f, 0.0f, 0.0f, 0.0f};
        math::Vec2 resize_start_mouse{0.0f, 0.0f};
        f32 body_clip_y0 = 0.0f;
        f32 body_clip_h = 0.0f;
        f32 body_start_y = 0.0f;
        f32 footer_reserved_h = 0.0f;

        // Chrome-style Tab Docking & Side-by-Side Split Embedding!
        bool docked = false;
        bool embedded_active = false;
        math::Vec4 embedded_rect{0.0f, 0.0f, 0.0f, 0.0f};
        bool req_dock_tab = false;
        bool req_dock_split = false;
        // False until the host has given the window a real position (first open or restored layout);
        // the constructor x/y are only fallbacks.
        bool placed = false;
        [[nodiscard]] f32 active_height(f32 scale) const noexcept {
            return minimized ? (30.0f * scale) : (h * scale);
        }
        [[nodiscard]] bool is_interacting() const noexcept {
            return open && !docked && (dragging || resize_mask != 0);
        }
        [[nodiscard]] bool contains(f32 px, f32 py, f32 scale) const noexcept {
            if (!open) return false;
            if (docked) {
                if (!embedded_active) return false;
                return px >= embedded_rect.x && px <= embedded_rect.x + embedded_rect.z &&
                       py >= embedded_rect.y && py <= embedded_rect.y + embedded_rect.w;
            }
            if (dragging || resize_mask != 0) return true;
            const f32 pad = 5.0f * scale;
            const f32 ww = w * scale;
            const f32 hh = active_height(scale);
            return px >= x - pad && px <= x + ww + pad && py >= y - pad && py <= y + hh + pad;
        }
    };

    // Renders floating OR Chrome-docked window chrome (shadow, border, draggable titlebar, 8-edge resize, auto-scroll body).
    // Returns true if the body should be populated (call end_floating_window(win) when done).
    bool begin_floating_window(FloatingWindowState& win, std::string_view title, UiIcon ic,
                               const math::Vec4& accent, u32& top_z_counter, bool is_topmost,
                               bool lmb_dbl = false, f32 footer_h_unscaled = 0.0f) {
        if (!win.open) return false;
        if (win.docked) {
            if (!win.embedded_active || win.embedded_rect.z < 40.0f || win.embedded_rect.w < 40.0f) return false;
            const f32 inv_sc = 1.0f / std::max(sc, 0.25f);
            win.x = win.embedded_rect.x;
            win.y = win.embedded_rect.y;
            win.w = win.embedded_rect.z * inv_sc;
            win.h = win.embedded_rect.w * inv_sc;
            win.dragging = false;
            win.resize_mask = 0;
            win.minimized = false;
            const f32 ww = win.embedded_rect.z;
            const f32 hh = win.embedded_rect.w;
            ui.rect(win.x, win.y, ww, hh, theme.panel);
            ui.rect_outline(win.x, win.y, ww, hh, 1.0f * sc, theme.border);
            const f32 pad = 10.0f * sc;
            win.footer_reserved_h = footer_h_unscaled * sc;
            win.body_clip_y0 = win.y + 2.0f * sc;
            win.body_clip_h = std::max(24.0f * sc, hh - win.footer_reserved_h - 6.0f * sc);
            ui.push_clip(win.x + 2.0f * sc, win.body_clip_y0, ww - 4.0f * sc, win.body_clip_h);
            x = win.x + pad;
            y = win.body_clip_y0 + 7.0f * sc - win.scroll;
            win.body_start_y = y;
            w = ww - pad * 2.0f - 6.0f * sc;
            return true;
        }
        const f32 top_min = (float_top > 0.0f) ? float_top : 44.0f * sc;
        const f32 min_ww = win.min_w * sc;
        const f32 min_hh = win.min_h * sc;
        const f32 max_ww = std::max(min_ww, screen_w - 20.0f * sc);
        // Tallest window that still fits between the work-area top and the status bar.
        const f32 max_hh = std::max(min_hh, screen_h - std::max(84.0f * sc, top_min + 30.0f * sc));
        f32 ww = std::clamp(win.w * sc, min_ww, max_ww);
        const f32 hdr_h = 30.0f * sc;
        f32 full_h = std::clamp(win.h * sc, min_hh, max_hh);
        f32 total_h = win.minimized ? hdr_h : full_h;

        // Clamp inside the free work area (below the host's toolbar row when float_top is set)
        win.x = std::clamp(win.x, 6.0f * sc, std::max(6.0f * sc, screen_w - ww - 6.0f * sc));
        win.y = std::clamp(win.y, top_min, std::max(top_min, screen_h - hdr_h - 28.0f * sc));

        // 8-Direction Resize Hit-Testing (edges 7px, corners 14px!)
        u8 hover_mask = 0;
        if (!blocked && !win.minimized && !win.dragging) {
            const f32 edge = 7.0f * sc;
            const f32 corner = 15.0f * sc;
            const bool in_outer = (mx >= win.x - edge && mx <= win.x + ww + edge &&
                                   my >= win.y - edge && my <= win.y + total_h + edge);
            if (in_outer) {
                const bool L = (mx <= win.x + edge);
                const bool R = (mx >= win.x + ww - edge);
                const bool T = (my <= win.y + edge * 0.7f);
                const bool B = (my >= win.y + total_h - edge);
                const bool cL = (mx <= win.x + corner);
                const bool cR = (mx >= win.x + ww - corner);
                const bool cT = (my <= win.y + corner);
                const bool cB = (my >= win.y + total_h - corner);
                if ((B && cR) || (R && cB))      hover_mask = 2 | 8; // BR
                else if ((B && cL) || (L && cB)) hover_mask = 1 | 8; // BL
                else if ((T && cR) || (R && cT)) hover_mask = 2 | 4; // TR
                else if ((T && cL) || (L && cT)) hover_mask = 1 | 4; // TL
                else if (R) hover_mask = 2;
                else if (L) hover_mask = 1;
                else if (B) hover_mask = 8;
                else if (T) hover_mask = 4;
            }
        }

        const bool over_win = !blocked && (mx >= win.x && mx <= win.x + ww && my >= win.y && my <= win.y + total_h);
        const bool over_hdr = !blocked && (hover_mask == 0) &&
                              (mx >= win.x && mx <= win.x + ww && my >= win.y && my <= win.y + hdr_h);
        if ((over_win || hover_mask != 0) && lmb_press) {
            win.z_order = ++top_z_counter;
        }

        const f32 btn_sz = 22.0f * sc;
        const f32 cls_x = win.x + ww - btn_sz - 5.0f * sc;
        const f32 min_x = cls_x - btn_sz - 3.0f * sc;
        const f32 spl_x = min_x - btn_sz - 3.0f * sc;
        const f32 tab_x = spl_x - btn_sz - 3.0f * sc;
        const f32 btn_y = win.y + (hdr_h - btn_sz) * 0.5f;
        const bool hov_cls = !blocked && (mx >= cls_x && mx <= cls_x + btn_sz && my >= btn_y && my <= btn_y + btn_sz);
        const bool hov_min = !blocked && (mx >= min_x && mx <= min_x + btn_sz && my >= btn_y && my <= btn_y + btn_sz);
        const bool hov_spl = !blocked && (mx >= spl_x && mx <= spl_x + btn_sz && my >= btn_y && my <= btn_y + btn_sz);
        const bool hov_tab = !blocked && (mx >= tab_x && mx <= tab_x + btn_sz && my >= btn_y && my <= btn_y + btn_sz);
        const bool hov_any_btn = hov_cls || hov_min || hov_spl || hov_tab;

        // Begin 8-edge resize OR titlebar drag
        if (!lmb_down) {
            win.dragging = false;
            win.resize_mask = 0;
        }
        if (hover_mask != 0 && !hov_any_btn && lmb_press) {
            win.resize_mask = hover_mask;
            win.resize_start_rect = {win.x, win.y, ww, full_h};
            win.resize_start_mouse = {mx, my};
        } else if (over_hdr && !hov_any_btn) {
            if (lmb_dbl) {
                win.minimized = !win.minimized;
                win.dragging = false;
            } else if (lmb_press) {
                win.dragging = true;
                win.drag_offset = {mx - win.x, my - win.y};
            }
        }

        // Apply Live Smooth 8-Edge Resize (1:1 cursor tracking, respects min/max & screen bounds!)
        if (win.resize_mask != 0 && lmb_down) {
            const f32 dx = mx - win.resize_start_mouse.x;
            const f32 dy = my - win.resize_start_mouse.y;
            f32 nx = win.resize_start_rect.x;
            f32 ny = win.resize_start_rect.y;
            f32 nw = win.resize_start_rect.z;
            f32 nh = win.resize_start_rect.w;
            if (win.resize_mask & 2) { // Right
                nw = std::clamp(win.resize_start_rect.z + dx, min_ww, screen_w - nx - 6.0f * sc);
            }
            if (win.resize_mask & 1) { // Left
                const f32 right_edge = win.resize_start_rect.x + win.resize_start_rect.z;
                nx = std::clamp(win.resize_start_rect.x + dx, 6.0f * sc, right_edge - min_ww);
                nw = right_edge - nx;
            }
            if (win.resize_mask & 8) { // Bottom
                nh = std::clamp(win.resize_start_rect.w + dy, min_hh, screen_h - ny - 28.0f * sc);
            }
            if (win.resize_mask & 4) { // Top
                const f32 bot_edge = win.resize_start_rect.y + win.resize_start_rect.w;
                ny = std::clamp(win.resize_start_rect.y + dy, top_min, std::max(top_min, bot_edge - min_hh));
                nh = bot_edge - ny;
            }
            win.x = nx;
            win.y = ny;
            ww = nw;
            full_h = nh;
            total_h = full_h;
            win.w = ww / std::max(sc, 0.25f);
            win.h = full_h / std::max(sc, 0.25f);
        } else if (win.dragging && lmb_down) {
            f32 nx = std::clamp(mx - win.drag_offset.x, 6.0f * sc, std::max(6.0f * sc, screen_w - ww - 6.0f * sc));
            f32 ny = std::clamp(my - win.drag_offset.y, top_min, std::max(top_min, screen_h - hdr_h - 28.0f * sc));
            // Subtle 10px magnetic snap to screen edges for crisp studio alignment!
            const f32 snap_px = 10.0f * sc;
            if (std::abs(nx - 6.0f * sc) < snap_px) nx = 6.0f * sc;
            if (std::abs((nx + ww) - (screen_w - 6.0f * sc)) < snap_px) nx = screen_w - ww - 6.0f * sc;
            const f32 snap_top = (float_top > 0.0f) ? float_top : 92.0f * sc;
            if (std::abs(ny - snap_top) < snap_px) ny = snap_top;
            win.x = nx;
            win.y = ny;
        }

        // Request Native OS Cursor Shape!
        const u8 active_mask = win.resize_mask != 0 ? win.resize_mask : hover_mask;
        if (active_mask != 0) {
            if (active_mask == (1 | 4) || active_mask == (2 | 8))      request_cursor(platform::CursorShape::ResizeNWSE);
            else if (active_mask == (2 | 4) || active_mask == (1 | 8)) request_cursor(platform::CursorShape::ResizeNESW);
            else if (active_mask & (1 | 2))                            request_cursor(platform::CursorShape::ResizeEW);
            else                                                       request_cursor(platform::CursorShape::ResizeNS);
        } else if (win.dragging) {
            request_cursor(platform::CursorShape::Move);
        }

        // Window Frame + Soft Drop Shadow
        const f32 rad = theme.radius_lg * sc;
        ui.rect_shadow(win.x, win.y + 6.0f * sc, ww, total_h, rad, 24.0f * sc, ui_alpha(theme.shadow, 0.62f));
        ui.rect_rounded(win.x, win.y, ww, total_h, rad, ui_alpha(theme.panel, 0.96f),
                        (active_mask != 0 || win.dragging) ? theme.accent
                                                           : (is_topmost ? ui_alpha(accent, 0.72f) : theme.border_strong),
                        (active_mask != 0 || win.dragging) ? 1.5f * sc : 1.15f * sc);

        // Glowing Accent Bar along hovered/active Resize Edge!
        if (active_mask != 0) {
            const math::Vec4 ec = ui_alpha(theme.accent, 0.90f);
            if (active_mask & 1) ui.rect(win.x, win.y + rad, 2.5f * sc, total_h - rad * 2.0f, ec);
            if (active_mask & 2) ui.rect(win.x + ww - 2.5f * sc, win.y + rad, 2.5f * sc, total_h - rad * 2.0f, ec);
            if (active_mask & 4) ui.rect(win.x + rad, win.y, ww - rad * 2.0f, 2.5f * sc, ec);
            if (active_mask & 8) ui.rect(win.x + rad, win.y + total_h - 2.5f * sc, ww - rad * 2.0f, 2.5f * sc, ec);
        }

        // Title Bar
        ui.rect_rounded(win.x + 1.0f * sc, win.y + 1.0f * sc, ww - 2.0f * sc, hdr_h - 1.0f * sc,
                        std::max(2.0f * sc, rad - 1.0f * sc),
                        win.dragging ? theme.selected : theme.panel_header);
        ui.rect(win.x + 1.0f * sc, win.y + hdr_h - 1.0f * sc, ww - 2.0f * sc, 1.0f * sc, theme.border);
        ui.icon(ic, win.x + 15.0f * sc, win.y + hdr_h * 0.5f, 13.0f * sc, accent);
        const f32 tfs = theme.font_body * sc;
        const f32 cls_x2 = win.x + ww - btn_sz - 5.0f * sc;
        const f32 min_x2 = cls_x2 - btn_sz - 3.0f * sc;
        const f32 spl_x2 = min_x2 - btn_sz - 3.0f * sc;
        const f32 tab_x2 = spl_x2 - btn_sz - 3.0f * sc;
        const f32 btn_y2 = win.y + (hdr_h - btn_sz) * 0.5f;
        ui.text(win.x + 28.0f * sc, text_y(win.y, hdr_h, tfs),
                ui_fit_label(ui, title, tfs, std::max(24.0f * sc, (tab_x2 - win.x) - 34.0f * sc)),
                tfs, theme.text);

        // Dock into Chrome Tab Bar Button
        if (hov_tab) {
            ui.rect_rounded(tab_x2, btn_y2, btn_sz, btn_sz, 5.0f * sc, theme.card_hover);
            set_tooltip("Dock into Chrome Tab Bar");
        }
        {
            const f32 ix = tab_x2 + 5.0f * sc, iy = btn_y2 + 6.0f * sc, iw = btn_sz - 10.0f * sc, ih = btn_sz - 12.0f * sc;
            const math::Vec4 ic_c = hov_tab ? theme.accent : theme.muted_text;
            ui.rect_outline(ix, iy, iw, ih, 1.2f * sc, ic_c);
            ui.rect(ix + 1.0f * sc, iy + 1.0f * sc, iw * 0.45f, 3.0f * sc, ic_c);
        }
        if (hov_tab && lmb_press) { win.req_dock_tab = true; }

        // Dock Side-by-Side Split Button
        if (hov_spl) {
            ui.rect_rounded(spl_x2, btn_y2, btn_sz, btn_sz, 5.0f * sc, theme.card_hover);
            set_tooltip("Snap Side-by-Side Next to 3D Viewport");
        }
        {
            const f32 ix = spl_x2 + 5.0f * sc, iy = btn_y2 + 6.0f * sc, iw = btn_sz - 10.0f * sc, ih = btn_sz - 12.0f * sc;
            const math::Vec4 ic_c = hov_spl ? theme.accent : theme.muted_text;
            ui.rect_outline(ix, iy, iw, ih, 1.2f * sc, ic_c);
            ui.line(ix + iw * 0.5f, iy, ix + iw * 0.5f, iy + ih, 1.2f * sc, ic_c);
        }
        if (hov_spl && lmb_press) { win.req_dock_split = true; }

        // Collapse / Expand Button
        if (hov_min) ui.rect_rounded(min_x2, btn_y2, btn_sz, btn_sz, 5.0f * sc, theme.card_hover);
        ui.icon(win.minimized ? UiIcon::ChevronRight : UiIcon::ChevronDown,
                min_x2 + btn_sz * 0.5f, btn_y2 + btn_sz * 0.5f, 10.5f * sc, hov_min ? theme.text : theme.muted_text);
        if (hov_min && lmb_press) win.minimized = !win.minimized;

        // Close Button
        if (hov_cls) ui.rect_rounded(cls_x2, btn_y2, btn_sz, btn_sz, 5.0f * sc, math::Vec4{0.7529f, 0.2235f, 0.1686f, 1.0f});
        ui.icon(UiIcon::Close, cls_x2 + btn_sz * 0.5f, btn_y2 + btn_sz * 0.5f, 10.5f * sc,
                hov_cls ? theme.on_accent : theme.muted_text);
        if (hov_cls && lmb_press) {
            win.open = false;
            win.dragging = false;
            win.resize_mask = 0;
            return false;
        }

        if (win.minimized) return false;

        const f32 pad = 10.0f * sc;
        win.footer_reserved_h = footer_h_unscaled * sc;
        win.body_clip_y0 = win.y + hdr_h + 1.0f * sc;
        win.body_clip_h = std::max(24.0f * sc, full_h - hdr_h - win.footer_reserved_h - 4.0f * sc);
        ui.push_clip(win.x + 2.0f * sc, win.body_clip_y0, ww - 4.0f * sc, win.body_clip_h);
        x = win.x + pad;
        y = win.body_clip_y0 + 7.0f * sc - win.scroll;
        win.body_start_y = y;
        w = ww - pad * 2.0f - 6.0f * sc; // room for slim overlay scrollbar
        return true;
    }

    void end_floating_window(FloatingWindowState& win) const {
        ui.pop_clip();
        const f32 ww = win.w * sc;
        const f32 hh = win.h * sc;
        // Smooth Auto-Scroll when resized smaller than contents!
        const f32 content_h = (y - win.body_start_y) + 14.0f * sc;
        const f32 max_scroll = std::max(0.0f, content_h - win.body_clip_h);
        const bool over_body = !blocked && (mx >= win.x && mx <= win.x + ww &&
                                            my >= win.body_clip_y0 && my <= win.body_clip_y0 + win.body_clip_h);
        if (over_body && std::abs(wheel) > 0.01f) {
            win.scroll -= wheel * 38.0f * sc;
        }
        win.scroll = std::clamp(win.scroll, 0.0f, max_scroll);
        if (max_scroll > 2.0f) {
            const f32 sb_w = (over_body ? 4.5f : 2.8f) * sc;
            const f32 sb_x = win.x + ww - sb_w - 3.0f * sc;
            const f32 ratio = std::clamp(win.body_clip_h / std::max(content_h, 1.0f), 0.12f, 1.0f);
            const f32 thumb_h = std::max(22.0f * sc, win.body_clip_h * ratio);
            const f32 thumb_y = win.body_clip_y0 + (win.scroll / max_scroll) * (win.body_clip_h - thumb_h);
            ui.rect_rounded(sb_x, thumb_y, sb_w, thumb_h, sb_w * 0.5f,
                            ui_alpha(theme.text, over_body ? 0.36f : 0.18f));
        }
        // Crisp Diagonal Resize Grip in Bottom-Right Corner (floating windows only)!
        if (!win.docked) {
            const f32 gx = win.x + ww - 4.0f * sc;
            const f32 gy = win.y + hh - 4.0f * sc;
            const math::Vec4 gc = (win.resize_mask == (2 | 8)) ? theme.accent : ui_alpha(theme.muted_text, 0.55f);
            ui.line(gx - 8.5f * sc, gy, gx, gy - 8.5f * sc, 1.25f * sc, gc);
            ui.line(gx - 4.5f * sc, gy, gx, gy - 4.5f * sc, 1.25f * sc, gc);
        }
    }

    // ---- Deferred hover tooltip on top of all panels (elevated card, no accent noise)
    void draw_tooltip() const {
        if (tooltip_text.empty()) return;
        const f32 fs = theme.font_label * sc;
        const f32 tw = ui.measure_text(tooltip_text, fs);
        const f32 pw = tw + 18.0f * sc;
        const f32 ph = 26.0f * sc;
        const f32 tx = std::clamp(tooltip_x, 6.0f * sc, std::max(6.0f * sc, screen_w - pw - 6.0f * sc));
        const f32 ty = std::clamp(tooltip_y, 6.0f * sc, std::max(6.0f * sc, screen_h - ph - 6.0f * sc));
        ui.rect_shadow(tx, ty + 4.0f * sc, pw, ph, theme.radius_md * sc, 14.0f * sc, ui_alpha(theme.shadow, 0.55f));
        ui.rect_rounded(tx, ty, pw, ph, theme.radius_md * sc, theme.card_hover, theme.border_strong, 1.0f * sc);
        ui.text(tx + 9.0f * sc, text_y(ty, ph, fs), tooltip_text, fs, theme.text);
    }
};

} // namespace nova::renderer
