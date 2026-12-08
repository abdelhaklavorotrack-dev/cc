#pragma once
// ============================================================================
// NOVA Command Palette (Ctrl+K) — Instant Studio Search & Action Launcher
//
// Blender F3 / VS Code Ctrl+K style command runner:
//   - Press Ctrl+K (or click the Search chip in the top bar) from anywhere in Editor mode
//   - Type any keyword ("character", "anim", "rig", "water", "dual", "rt", "learn", ...)
//   - Up/Down + Enter (or Click) runs any tool, studio window, spawner, or view instantly!
// ============================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/platform/input.hpp"
#include "nova/renderer/ui_overlay.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace nova::studio {

using math::Vec4;

struct PaletteCommand {
    std::string title;
    std::string category;   // "Studio", "Create", "Anim", "Render", "Viewport", "Physics", "Learn"
    std::string keywords;   // space-separated extra search terms
    std::string shortcut;   // e.g. "F5", "Shift+F1"
    std::function<void()> action;
};

class CommandPalette {
public:
    void open() {
        open_ = true;
        query_.clear();
        selected_ = 0;
        scroll_ = 0;
        blink_t_ = 0.0f;
    }

    void close() noexcept {
        open_ = false;
    }

    void toggle() {
        if (open_) close();
        else open();
    }

    [[nodiscard]] bool is_open() const noexcept { return open_; }

    // Draws the Command Palette and processes typing/navigation/execution.
    // Returns true when open (consuming input so nothing clicks through).
    bool update_and_draw(renderer::UiOverlay& ui, const platform::Input& input,
                         const std::vector<PaletteCommand>& commands,
                         f32 W, f32 H, f32 sc, f32 mx, f32 my, bool lmb_press, f32 dt) {
        if (!open_) return false;
        blink_t_ += std::clamp(dt, 0.0f, 0.05f);

        if (input.was_pressed(platform::Key::Escape)) {
            close();
            return true;
        }

        // Capture live keyboard text input (ignore Ctrl combos like Ctrl+K itself)
        const bool ctrl_held = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
        if (!ctrl_held) {
            for (char ch : input.text_input()) {
                if (ch >= 32 && ch < 127 && query_.size() < 48) {
                    query_.push_back(ch);
                    selected_ = 0;
                    scroll_ = 0;
                }
            }
        }
        if (input.was_pressed_or_repeat(platform::Key::Backspace) && !query_.empty()) {
            query_.pop_back();
            selected_ = 0;
            scroll_ = 0;
        }

        // Multi-token fuzzy filter + ranking
        struct Match { usize idx; int score; };
        std::vector<Match> matches;
        matches.reserve(commands.size());
        const auto tokens = split_lower_tokens(query_);
        for (usize i = 0; i < commands.size(); ++i) {
            const int sc_val = score_command(commands[i], tokens);
            if (sc_val >= 0) matches.push_back({i, sc_val});
        }
        if (!tokens.empty()) {
            std::stable_sort(matches.begin(), matches.end(), [](const Match& a, const Match& b) {
                return a.score > b.score;
            });
        }

        const int n_vis_max = 9;
        const int total = static_cast<int>(matches.size());
        if (total == 0) {
            selected_ = 0;
            scroll_ = 0;
        } else {
            if (input.was_pressed_or_repeat(platform::Key::Down)) {
                selected_ = (selected_ + 1) % total;
            }
            if (input.was_pressed_or_repeat(platform::Key::Up)) {
                selected_ = (selected_ + total - 1) % total;
            }
            if (std::abs(input.wheel_delta()) > 0.01f) {
                scroll_ -= static_cast<int>(std::round(input.wheel_delta() * 2.0f));
            }
            selected_ = std::clamp(selected_, 0, total - 1);
            if (selected_ < scroll_) scroll_ = selected_;
            if (selected_ >= scroll_ + n_vis_max) scroll_ = selected_ - n_vis_max + 1;
            scroll_ = std::clamp(scroll_, 0, std::max(0, total - n_vis_max));
        }

        // Enter runs the highlighted command immediately
        if (input.was_pressed(platform::Key::Enter) && total > 0 && selected_ >= 0 && selected_ < total) {
            const auto fn = commands[matches[static_cast<usize>(selected_)].idx].action;
            close();
            if (fn) fn();
            return true;
        }

        // ---- Visual Backdrop + Floating Glass Card ----
        ui.rect(0.0f, 0.0f, W, H, {0.015f, 0.022f, 0.038f, 0.54f});

        const f32 pw = std::min(580.0f * sc, W - 36.0f * sc);
        const f32 search_h = 44.0f * sc;
        const f32 row_h = 36.0f * sc;
        const f32 foot_h = 26.0f * sc;
        const int shown_rows = std::max(1, std::min(total, n_vis_max));
        const f32 ph = search_h + 10.0f * sc + static_cast<f32>(shown_rows) * row_h + 8.0f * sc + foot_h;
        const f32 px = (W - pw) * 0.5f;
        const f32 py = std::clamp(H * 0.13f, 48.0f * sc, std::max(48.0f * sc, H - ph - 24.0f * sc));

        ui.rect_rounded(px - 3.0f * sc, py - 3.0f * sc, pw + 6.0f * sc, ph + 6.0f * sc, 13.0f * sc, {0.0f, 0.0f, 0.0f, 0.45f});
        ui.rect_rounded(px, py, pw, ph, 11.0f * sc, {0.075f, 0.088f, 0.118f, 0.98f}, {0.30f, 0.64f, 1.0f, 0.88f}, 1.5f * sc);

        // Search Input Row
        ui.icon(renderer::UiIcon::Search, px + 22.0f * sc, py + search_h * 0.5f, 15.0f * sc, {0.42f, 0.78f, 1.0f, 1.0f});
        const f32 qfs = 14.0f * sc;
        const f32 qx = px + 40.0f * sc;
        const f32 qy = py + (search_h - qfs) * 0.5f;
        if (query_.empty()) {
            ui.text(qx, qy, "Search tools, studios, objects, views... (Ctrl+K)", qfs, {0.50f, 0.56f, 0.66f, 0.95f});
        } else {
            ui.text(qx, qy, query_, qfs, {0.96f, 0.98f, 1.0f, 1.0f});
        }
        // Blinking caret
        if (std::fmod(blink_t_, 1.0f) < 0.55f) {
            const f32 cx_cur = qx + ui.measure_text(query_, qfs) + 1.5f * sc;
            ui.rect(cx_cur, py + 11.0f * sc, 1.8f * sc, search_h - 22.0f * sc, {0.42f, 0.80f, 1.0f, 0.95f});
        }
        ui.rect(px + 10.0f * sc, py + search_h, pw - 20.0f * sc, 1.0f * sc, {0.20f, 0.25f, 0.34f, 0.90f});

        // Results List
        f32 ry = py + search_h + 6.0f * sc;
        if (total == 0) {
            ui.text(px + 20.0f * sc, ry + 10.0f * sc,
                    std::format("No commands match \"{}\"", query_), 12.5f * sc, {0.62f, 0.68f, 0.78f, 1.0f});
        } else {
            const int end_i = std::min(total, scroll_ + n_vis_max);
            for (int mi = scroll_; mi < end_i; ++mi) {
                const auto& cmd = commands[matches[static_cast<usize>(mi)].idx];
                const f32 rx = px + 8.0f * sc;
                const f32 rw = pw - 16.0f * sc;
                const bool hov = (mx >= rx && mx <= rx + rw && my >= ry && my <= ry + row_h - 2.0f * sc);
                if (hov && (std::abs(input.mouse_dx()) > 0.2f || std::abs(input.mouse_dy()) > 0.2f)) {
                    selected_ = mi;
                }
                const bool sel = (mi == selected_);
                if (sel || hov) {
                    ui.rect_rounded(rx, ry, rw, row_h - 2.0f * sc, 6.0f * sc,
                                    sel ? Vec4{0.15f, 0.26f, 0.44f, 0.95f} : Vec4{0.11f, 0.14f, 0.20f, 0.92f},
                                    sel ? Vec4{0.36f, 0.72f, 1.0f, 0.85f} : Vec4{0.20f, 0.26f, 0.36f, 0.6f}, 1.0f * sc);
                }

                // Category badge
                const Vec4 ccol = category_color(cmd.category);
                const f32 cfs = 10.2f * sc;
                const f32 cw_b = 64.0f * sc;
                const f32 ch_b = 20.0f * sc;
                ui.rect_rounded(rx + 8.0f * sc, ry + (row_h - 2.0f * sc - ch_b) * 0.5f, cw_b, ch_b, 4.0f * sc,
                                {ccol.x * 0.22f, ccol.y * 0.22f, ccol.z * 0.22f, 0.95f}, ccol, 0.9f * sc);
                const f32 ctw = ui.measure_text(cmd.category, cfs);
                ui.text(rx + 8.0f * sc + (cw_b - ctw) * 0.5f, ry + (row_h - 2.0f * sc - cfs) * 0.5f,
                        cmd.category, cfs, ccol);

                // Command Title
                const f32 tfs = 12.6f * sc;
                ui.text(rx + cw_b + 18.0f * sc, ry + (row_h - 2.0f * sc - tfs) * 0.5f,
                        cmd.title, tfs, sel ? Vec4{0.98f, 0.99f, 1.0f, 1.0f} : Vec4{0.84f, 0.88f, 0.94f, 1.0f});

                // Right-aligned Shortcut Chip
                if (!cmd.shortcut.empty()) {
                    const f32 sfs = 10.5f * sc;
                    const f32 sw_b = ui.measure_text(cmd.shortcut, sfs) + 12.0f * sc;
                    const f32 sx = rx + rw - sw_b - 8.0f * sc;
                    const f32 sy = ry + (row_h - 2.0f * sc - 20.0f * sc) * 0.5f;
                    ui.rect_rounded(sx, sy, sw_b, 20.0f * sc, 4.0f * sc, {0.10f, 0.12f, 0.17f, 0.95f}, {0.26f, 0.32f, 0.42f, 0.9f}, 0.9f * sc);
                    ui.text(sx + 6.0f * sc, sy + (20.0f * sc - sfs) * 0.5f, cmd.shortcut, sfs, {0.68f, 0.76f, 0.88f, 1.0f});
                }

                if (hov && lmb_press) {
                    const auto fn = cmd.action;
                    close();
                    if (fn) fn();
                    return true;
                }
                ry += row_h;
            }
        }

        // Footer bar
        const f32 fy = py + ph - foot_h;
        ui.rect(px + 10.0f * sc, fy, pw - 20.0f * sc, 1.0f * sc, {0.18f, 0.22f, 0.30f, 0.85f});
        ui.text(px + 14.0f * sc, fy + 6.0f * sc,
                std::format("Up/Down: Move   |   Enter: Run   |   Esc: Close   |   {} commands", total),
                10.4f * sc, {0.56f, 0.62f, 0.72f, 1.0f});

        // Click outside closes palette
        const bool inside = (mx >= px && mx <= px + pw && my >= py && my <= py + ph);
        if (!inside && lmb_press) {
            close();
        }
        return true;
    }

private:
    static std::string to_lower(std::string_view s) {
        std::string r(s);
        for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return r;
    }

    static std::vector<std::string> split_lower_tokens(const std::string& q) {
        std::vector<std::string> out;
        std::istringstream ss(to_lower(q));
        std::string w;
        while (ss >> w) out.push_back(std::move(w));
        return out;
    }

    static int score_command(const PaletteCommand& c, const std::vector<std::string>& tokens) {
        if (tokens.empty()) return 10;
        const std::string tl = to_lower(c.title);
        const std::string cl = to_lower(c.category);
        const std::string kl = to_lower(c.keywords);
        int score = 0;
        for (const auto& t : tokens) {
            const usize pt = tl.find(t);
            const usize pc = cl.find(t);
            const usize pk = kl.find(t);
            if (pt == std::string::npos && pc == std::string::npos && pk == std::string::npos) {
                return -1;
            }
            if (pt == 0) score += 40;
            else if (pt != std::string::npos) score += 20;
            if (pc != std::string::npos) score += 12;
            if (pk != std::string::npos) score += 8;
        }
        return score;
    }

    static Vec4 category_color(std::string_view cat) noexcept {
        if (cat == "Create")   return {0.26f, 0.88f, 0.52f, 1.0f};
        if (cat == "Anim")     return {0.20f, 0.88f, 0.96f, 1.0f};
        if (cat == "Studio")   return {0.34f, 0.68f, 1.00f, 1.0f};
        if (cat == "Render")   return {0.98f, 0.72f, 0.22f, 1.0f};
        if (cat == "Viewport") return {0.72f, 0.48f, 1.00f, 1.0f};
        if (cat == "Physics")  return {0.96f, 0.42f, 0.38f, 1.0f};
        if (cat == "Learn")    return {0.42f, 0.94f, 0.78f, 1.0f};
        return {0.65f, 0.72f, 0.82f, 1.0f};
    }

    bool open_ = false;
    std::string query_;
    int selected_ = 0;
    int scroll_ = 0;
    f32 blink_t_ = 0.0f;
};

} // namespace nova::studio
