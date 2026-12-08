#pragma once
// ============================================================================
// NOVA Guided Learning Engine (Live Interactive Tutorial & Coachmark System)
//
// Extensible architecture designed to teach ANY workflow in NOVA Studio:
//   1. Register any UI button/panel rect in 1 line:
//        tutorial_.register_anchor("toolbar.play", {x, y, w, h});
//   2. Fire any custom completion trigger in 1 line:
//        tutorial_.notify_event("opened_pawn_studio");
//   3. Author new courses in C++ OR drop `.json` files into `assets/tutorials/`
//      and click "Reload JSON" in the Tutorials launcher — zero recompilation!
// ============================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/renderer/ui_overlay.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nova::studio {

using math::Vec2;
using math::Vec3;
using math::Vec4;

struct TutorialRect {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;

    [[nodiscard]] bool valid() const noexcept { return w > 2.0f && h > 2.0f; }
    [[nodiscard]] bool contains(f32 px, f32 py, f32 pad = 0.0f) const noexcept {
        return valid() && px >= (x - pad) && px <= (x + w + pad) && py >= (y - pad) && py <= (y + h + pad);
    }
};

enum class TutorialGoal : u8 {
    ClickNext = 0,          // Read and press Next
    ClickAnchor,            // Click the spotlighted button/area
    EntityCountIncreased,   // Spawn any new object in the scene
    SelectionChanged,       // Select a different object
    MovedSelectedEntity,    // Move the selected object in 3D space
    EnteredPlayMode,        // Enter Play mode (F5 / Play button)
    OpenedDualViewport,     // Enable Dual 3D Viewport
    ToggledRenderMode,      // Cycle Raster / Hybrid RT / Path Tracing
    CustomEvent,            // Triggered via tutorial_.notify_event(custom_event)
};

struct TutorialStep {
    std::string id;
    std::string title;
    std::string body;
    std::string hint;
    std::string anchor_id;     // Empty = centered modal card; non-empty = live spotlight cutout
    std::string click_badge;   // e.g. "CLICK HERE!" (shown with bouncing arrow next to anchor)
    TutorialGoal goal = TutorialGoal::ClickNext;
    std::string custom_event;  // Used when goal == TutorialGoal::CustomEvent
};

struct TutorialCourse {
    std::string id;
    std::string title;
    std::string subtitle;
    std::string category = "General";
    bool from_json = false;
    std::vector<TutorialStep> steps;
};

// Lightweight live snapshot passed from Studio each frame so goals auto-detect cleanly.
struct TutorialSnapshot {
    usize entity_count = 0;
    int selected_index = -1;
    Vec3 selected_pos{0.0f, 0.0f, 0.0f};
    bool in_play_mode = false;
    bool dual_viewport_on = false;
    int render_mode_id = 0; // 0=Raster, 1=HybridRT, 2=PathTracing
};

class TutorialSystem {
public:
    TutorialSystem() {
        register_builtin_courses();
    }

    // Call at the start of every Studio UI frame before widgets register their rects.
    void begin_frame() noexcept {
        anchors_.clear();
    }

    void register_anchor(std::string_view id, TutorialRect rect) {
        if (!id.empty() && rect.valid()) {
            anchors_[std::string(id)] = rect;
        }
    }

    // Fire an arbitrary named event from anywhere in Studio (e.g. "opened_pawn_studio").
    void notify_event(std::string_view ev) {
        if (!active_ || completed_flash_ > 0.0f) return;
        const auto* st = current_step();
        if (st && st->goal == TutorialGoal::CustomEvent && st->custom_event == ev) {
            mark_step_complete();
        }
    }

    void open_launcher(const std::filesystem::path& tutorials_dir = {}) {
        if (!tutorials_dir.empty()) {
            tutorials_dir_ = tutorials_dir;
            reload_courses(tutorials_dir_);
        }
        launcher_open_ = true;
    }

    void close_launcher() noexcept { launcher_open_ = false; }
    [[nodiscard]] bool is_launcher_open() const noexcept { return launcher_open_; }
    [[nodiscard]] bool is_active() const noexcept { return active_; }
    [[nodiscard]] const std::vector<TutorialCourse>& courses() const noexcept { return courses_; }

    void start_course(usize course_idx, const TutorialSnapshot& snap) {
        if (course_idx >= courses_.size() || courses_[course_idx].steps.empty()) return;
        active_course_ = course_idx;
        step_index_ = 0;
        active_ = true;
        launcher_open_ = false;
        completed_flash_ = 0.0f;
        course_finished_ = false;
        baseline_ = snap;
        anim_time_ = 0.0f;
    }

    void stop() noexcept {
        active_ = false;
        course_finished_ = false;
        completed_flash_ = 0.0f;
    }

    void next_step(const TutorialSnapshot& snap) noexcept {
        if (!active_ || active_course_ >= courses_.size()) return;
        const auto& steps = courses_[active_course_].steps;
        if (step_index_ + 1 < steps.size()) {
            ++step_index_;
            baseline_ = snap;
            completed_flash_ = 0.0f;
        } else {
            course_finished_ = true;
            completed_flash_ = 0.0f;
        }
    }

    void prev_step(const TutorialSnapshot& snap) noexcept {
        if (!active_) return;
        course_finished_ = false;
        if (step_index_ > 0) --step_index_;
        baseline_ = snap;
        completed_flash_ = 0.0f;
    }

    // Loads built-in starter courses + any `.json` files in `dir` (zero external JSON deps).
    void reload_courses(const std::filesystem::path& dir) {
        tutorials_dir_ = dir;
        courses_.clear();
        register_builtin_courses();
        std::error_code ec;
        if (dir.empty() || !std::filesystem::exists(dir, ec)) return;
        std::vector<std::filesystem::path> json_files;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            auto ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".json") json_files.push_back(entry.path());
        }
        std::sort(json_files.begin(), json_files.end());
        for (const auto& jp : json_files) {
            TutorialCourse c;
            if (parse_course_json_file(jp, c) && !c.steps.empty()) {
                c.from_json = true;
                courses_.push_back(std::move(c));
            }
        }
    }

    // Evaluates live completion goals and draws the Launcher OR Active Spotlight + Coachmark Card.
    // Returns true if the tutorial overlay consumed the pointer click (note: clicks inside the
    // spotlighted target anchor intentionally pass through to the real Studio button!).
    bool update_and_draw(renderer::UiOverlay& ui, const TutorialSnapshot& snap,
                         f32 W, f32 H, f32 sc, f32 mx, f32 my,
                         bool lmb_press, bool esc_press, f32 dt) {
        anim_time_ += std::clamp(dt, 0.0f, 0.05f);

        if (launcher_open_) {
            return draw_launcher(ui, snap, W, H, sc, mx, my, lmb_press, esc_press);
        }
        if (!active_ || active_course_ >= courses_.size()) {
            return false;
        }
        if (esc_press) {
            stop();
            return true;
        }

        const auto& course = courses_[active_course_];
        if (course_finished_) {
            return draw_finished_card(ui, course, W, H, sc, mx, my, lmb_press);
        }

        const TutorialStep& step = course.steps[step_index_];
        const TutorialRect anchor = find_anchor(step.anchor_id);

        // Live completion check
        if (completed_flash_ > 0.0f) {
            completed_flash_ -= std::clamp(dt, 0.0f, 0.05f);
            if (completed_flash_ <= 0.0f) {
                next_step(snap);
            }
        } else {
            bool goal_met = false;
            switch (step.goal) {
            case TutorialGoal::ClickNext:
                break;
            case TutorialGoal::ClickAnchor:
                if (lmb_press && anchor.valid() && anchor.contains(mx, my, 4.0f * sc)) {
                    goal_met = true;
                }
                break;
            case TutorialGoal::EntityCountIncreased:
                if (snap.entity_count > baseline_.entity_count) goal_met = true;
                break;
            case TutorialGoal::SelectionChanged:
                if (snap.selected_index >= 0 && snap.selected_index != baseline_.selected_index) goal_met = true;
                break;
            case TutorialGoal::MovedSelectedEntity:
                if (snap.selected_index >= 0 && snap.selected_index == baseline_.selected_index) {
                    const Vec3 d = snap.selected_pos - baseline_.selected_pos;
                    if (d.x * d.x + d.y * d.y + d.z * d.z > 0.01f) goal_met = true;
                }
                break;
            case TutorialGoal::EnteredPlayMode:
                if (snap.in_play_mode) goal_met = true;
                break;
            case TutorialGoal::OpenedDualViewport:
                if (snap.dual_viewport_on) goal_met = true;
                break;
            case TutorialGoal::ToggledRenderMode:
                if (snap.render_mode_id != baseline_.render_mode_id) goal_met = true;
                break;
            case TutorialGoal::CustomEvent:
                break;
            }
            if (goal_met) {
                mark_step_complete();
            }
        }

        // 1. Draw 4-quad Spotlight Dimmer (leaves the target anchor 100% bright and clickable!)
        const Vec4 dim_col{0.02f, 0.03f, 0.06f, 0.56f};
        const f32 pad = 5.0f * sc;
        if (anchor.valid()) {
            const f32 ax0 = std::clamp(anchor.x - pad, 0.0f, W);
            const f32 ay0 = std::clamp(anchor.y - pad, 0.0f, H);
            const f32 ax1 = std::clamp(anchor.x + anchor.w + pad, 0.0f, W);
            const f32 ay1 = std::clamp(anchor.y + anchor.h + pad, 0.0f, H);
            if (ay0 > 0.0f) ui.rect(0.0f, 0.0f, W, ay0, dim_col);
            if (ay1 < H)    ui.rect(0.0f, ay1, W, H - ay1, dim_col);
            if (ax0 > 0.0f) ui.rect(0.0f, ay0, ax0, ay1 - ay0, dim_col);
            if (ax1 < W)    ui.rect(ax1, ay0, W - ax1, ay1 - ay0, dim_col);

            // Animated pulsing neon highlight ring around target control
            const f32 pulse = 0.5f + 0.5f * std::sin(anim_time_ * 6.0f);
            const Vec4 ring_col = (completed_flash_ > 0.0f)
                ? Vec4{0.20f, 0.92f, 0.54f, 0.98f}
                : Vec4{0.20f + 0.78f * pulse, 0.82f + 0.10f * pulse, 1.0f - 0.55f * pulse, 0.96f};
            const f32 expand = (2.0f + 3.0f * pulse) * sc;
            ui.rect_outline(ax0 - expand, ay0 - expand, (ax1 - ax0) + expand * 2.0f, (ay1 - ay0) + expand * 2.0f,
                            2.5f * sc, Vec4{ring_col.x, ring_col.y, ring_col.z, 0.35f});
            ui.rect_outline(ax0, ay0, ax1 - ax0, ay1 - ay0, 2.2f * sc, ring_col);

            // Bouncing "CLICK HERE!" callout badge + pointer arrow
            if (!step.click_badge.empty() && completed_flash_ <= 0.0f) {
                const f32 bounce = std::sin(anim_time_ * 7.5f) * 4.5f * sc;
                const f32 bfs = 11.5f * sc;
                const f32 bw = ui.measure_text(step.click_badge, bfs) + 20.0f * sc;
                const f32 bh = 24.0f * sc;
                const bool place_below = (ay1 + bh + 22.0f * sc < H);
                const f32 bx = std::clamp((ax0 + ax1) * 0.5f - bw * 0.5f, 10.0f * sc, W - bw - 10.0f * sc);
                const f32 by = place_below ? (ay1 + 12.0f * sc + bounce) : (ay0 - bh - 12.0f * sc - bounce);
                const Vec4 badge_bg{0.98f, 0.68f, 0.14f, 0.97f};
                const Vec4 badge_ink{0.05f, 0.06f, 0.09f, 1.0f};
                ui.rect_rounded(bx, by, bw, bh, 6.0f * sc, badge_bg, {1.0f, 0.92f, 0.60f, 0.95f}, 1.4f * sc);
                ui.text(bx + 10.0f * sc, by + (bh - bfs) * 0.5f, step.click_badge, bfs, badge_ink);
                // Pointer line connecting badge to anchor center
                const f32 tip_x = std::clamp((ax0 + ax1) * 0.5f, bx + 10.0f * sc, bx + bw - 10.0f * sc);
                const f32 line_y0 = place_below ? by : (by + bh);
                const f32 line_y1 = place_below ? (ay1 + 2.0f * sc) : (ay0 - 2.0f * sc);
                ui.line(tip_x, line_y0, tip_x, line_y1, 2.2f * sc, badge_bg);
            }
        } else {
            ui.rect(0.0f, 0.0f, W, H, {0.02f, 0.03f, 0.06f, 0.48f});
        }

        // 2. Smart auto-positioned Tutorial Instruction Card (never overlaps the spotlighted anchor!)
        const f32 cw = 368.0f * sc;
        const auto wrapped = wrap_lines(ui, step.body, 12.5f * sc, cw - 32.0f * sc);
        const f32 body_h = static_cast<f32>(std::max<usize>(1, wrapped.size())) * 17.5f * sc;
        const f32 hint_h = step.hint.empty() ? 0.0f : (26.0f * sc);
        const f32 ch = 122.0f * sc + body_h + hint_h;

        f32 cx = (W - cw) * 0.5f;
        f32 cy = (H - ch) * 0.5f;
        if (anchor.valid()) {
            const f32 gap = 22.0f * sc;
            const f32 badge_extra = step.click_badge.empty() ? 0.0f : (42.0f * sc);
            if (anchor.x + anchor.w + gap + cw <= W - 12.0f * sc) {
                cx = anchor.x + anchor.w + gap;
                cy = std::clamp(anchor.y, 52.0f * sc, std::max(52.0f * sc, H - ch - 18.0f * sc));
            } else if (anchor.x - gap - cw >= 12.0f * sc) {
                cx = anchor.x - gap - cw;
                cy = std::clamp(anchor.y, 52.0f * sc, std::max(52.0f * sc, H - ch - 18.0f * sc));
            } else if (anchor.y + anchor.h + gap + badge_extra + ch <= H - 12.0f * sc) {
                cx = std::clamp(anchor.x + anchor.w * 0.5f - cw * 0.5f, 12.0f * sc, W - cw - 12.0f * sc);
                cy = anchor.y + anchor.h + gap + badge_extra;
            } else {
                cx = std::clamp(anchor.x + anchor.w * 0.5f - cw * 0.5f, 12.0f * sc, W - cw - 12.0f * sc);
                cy = std::max(52.0f * sc, anchor.y - gap - badge_extra - ch);
            }
        }

        const Vec4 card_bg{0.075f, 0.088f, 0.118f, 0.97f};
        const Vec4 card_bd = (completed_flash_ > 0.0f)
            ? Vec4{0.20f, 0.90f, 0.52f, 0.96f}
            : Vec4{0.28f, 0.64f, 1.0f, 0.92f};
        ui.rect_rounded(cx - 2.0f * sc, cy - 2.0f * sc, cw + 4.0f * sc, ch + 4.0f * sc, 12.0f * sc,
                        {0.0f, 0.0f, 0.0f, 0.45f});
        ui.rect_rounded(cx, cy, cw, ch, 10.0f * sc, card_bg, card_bd, 1.6f * sc);

        // Header: Course name + Step counter + Close [X]
        const f32 px = cx + 16.0f * sc;
        f32 y = cy + 12.0f * sc;
        const std::string hdr = std::format("LIVE GUIDE  |  Step {} / {}", step_index_ + 1, course.steps.size());
        ui.text(px, y, hdr, 10.8f * sc, {0.42f, 0.78f, 1.0f, 1.0f});

        // Close [X] button
        const f32 cl_sz = 22.0f * sc;
        const f32 cl_x = cx + cw - cl_sz - 10.0f * sc;
        const f32 cl_y = cy + 8.0f * sc;
        const bool hov_cl = (mx >= cl_x && mx <= cl_x + cl_sz && my >= cl_y && my <= cl_y + cl_sz);
        ui.rect_rounded(cl_x, cl_y, cl_sz, cl_sz, 5.0f * sc,
                        hov_cl ? Vec4{0.85f, 0.24f, 0.28f, 0.85f} : Vec4{0.14f, 0.16f, 0.22f, 0.90f});
        ui.text(cl_x + 6.5f * sc, cl_y + 3.5f * sc, "X", 11.5f * sc, {0.92f, 0.94f, 0.98f, 1.0f});
        if (hov_cl && lmb_press) {
            stop();
            return true;
        }

        // Progress bar
        y += 18.0f * sc;
        const f32 bar_w = cw - 32.0f * sc;
        const f32 frac = static_cast<f32>(step_index_ + 1) / static_cast<f32>(std::max<usize>(1, course.steps.size()));
        ui.rect_rounded(px, y, bar_w, 4.0f * sc, 2.0f * sc, {0.14f, 0.17f, 0.24f, 1.0f});
        ui.rect_rounded(px, y, bar_w * frac, 4.0f * sc, 2.0f * sc,
                        (completed_flash_ > 0.0f) ? Vec4{0.20f, 0.90f, 0.52f, 1.0f} : Vec4{0.28f, 0.64f, 1.0f, 1.0f});
        y += 12.0f * sc;

        // Title
        ui.text(px, y, step.title, 15.0f * sc, {0.96f, 0.97f, 1.0f, 1.0f});
        y += 23.0f * sc;

        // Wrapped body text
        for (const auto& line : wrapped) {
            ui.text(px, y, line, 12.5f * sc, {0.78f, 0.83f, 0.90f, 0.98f});
            y += 17.5f * sc;
        }

        // Hint / Status pill
        if (completed_flash_ > 0.0f) {
            y += 4.0f * sc;
            ui.rect_rounded(px, y, bar_w, 22.0f * sc, 5.0f * sc, {0.10f, 0.34f, 0.20f, 0.95f}, {0.22f, 0.92f, 0.54f, 0.95f}, 1.0f * sc);
            ui.text(px + 10.0f * sc, y + 4.5f * sc, "Nice! Step complete — advancing...", 11.5f * sc, {0.72f, 1.0f, 0.84f, 1.0f});
        } else if (!step.hint.empty()) {
            y += 4.0f * sc;
            ui.rect_rounded(px, y, bar_w, 22.0f * sc, 5.0f * sc, {0.11f, 0.14f, 0.20f, 0.95f}, {0.26f, 0.34f, 0.48f, 0.85f}, 1.0f * sc);
            ui.text(px + 10.0f * sc, y + 4.5f * sc, step.hint, 11.2f * sc, {0.98f, 0.82f, 0.40f, 1.0f});
        }

        // Footer buttons: [Back]   [Courses]   [Next / Skip]
        const f32 btn_h = 28.0f * sc;
        const f32 btn_y = cy + ch - btn_h - 12.0f * sc;

        auto draw_btn = [&](f32 bx, f32 bw, std::string_view lbl, Vec4 bg, Vec4 bd, Vec4 fg) -> bool {
            const bool hov = (mx >= bx && mx <= bx + bw && my >= btn_y && my <= btn_y + btn_h);
            Vec4 fill = bg;
            if (hov) {
                fill.x = std::min(1.0f, fill.x + 0.08f);
                fill.y = std::min(1.0f, fill.y + 0.08f);
                fill.z = std::min(1.0f, fill.z + 0.08f);
            }
            ui.rect_rounded(bx, btn_y, bw, btn_h, 6.0f * sc, fill, bd, 1.1f * sc);
            const f32 fs = 12.0f * sc;
            const f32 tw = ui.measure_text(lbl, fs);
            ui.text(bx + (bw - tw) * 0.5f, btn_y + (btn_h - fs) * 0.5f, lbl, fs, fg);
            return hov && lmb_press;
        };

        if (step_index_ > 0) {
            if (draw_btn(px, 68.0f * sc, "< Back", {0.13f, 0.16f, 0.22f, 0.96f}, {0.26f, 0.32f, 0.44f, 0.90f}, {0.86f, 0.90f, 0.96f, 1.0f})) {
                prev_step(snap);
                return true;
            }
        }
        if (draw_btn(px + (step_index_ > 0 ? 74.0f * sc : 0.0f), 78.0f * sc, "Courses",
                     {0.13f, 0.16f, 0.22f, 0.96f}, {0.26f, 0.32f, 0.44f, 0.90f}, {0.74f, 0.82f, 0.92f, 1.0f})) {
            launcher_open_ = true;
            return true;
        }
        const bool is_last = (step_index_ + 1 >= course.steps.size());
        const bool interactive_wait = (step.goal != TutorialGoal::ClickNext);
        const char* next_lbl = is_last ? "Finish" : (interactive_wait ? "Skip >" : "Next >");
        const Vec4 next_bg = interactive_wait ? Vec4{0.16f, 0.22f, 0.32f, 0.98f} : Vec4{0.18f, 0.48f, 0.96f, 0.98f};
        const Vec4 next_bd = interactive_wait ? Vec4{0.34f, 0.52f, 0.80f, 0.95f} : Vec4{0.42f, 0.72f, 1.0f, 1.0f};
        if (draw_btn(cx + cw - 92.0f * sc - 16.0f * sc, 92.0f * sc, next_lbl, next_bg, next_bd, {0.98f, 0.99f, 1.0f, 1.0f})) {
            next_step(snap);
            return true;
        }

        // Consume click ONLY if inside the tutorial card itself (so the spotlighted button remains 100% clickable!)
        const bool inside_card = (mx >= cx && mx <= cx + cw && my >= cy && my <= cy + ch);
        return inside_card;
    }

private:
    void mark_step_complete() noexcept {
        completed_flash_ = 0.65f;
    }

    [[nodiscard]] const TutorialStep* current_step() const noexcept {
        if (!active_ || course_finished_ || active_course_ >= courses_.size()) return nullptr;
        const auto& s = courses_[active_course_].steps;
        return (step_index_ < s.size()) ? &s[step_index_] : nullptr;
    }

    [[nodiscard]] TutorialRect find_anchor(const std::string& id) const noexcept {
        if (id.empty()) return {};
        const auto it = anchors_.find(id);
        return (it != anchors_.end()) ? it->second : TutorialRect{};
    }

    static std::vector<std::string> wrap_lines(renderer::UiOverlay& ui, const std::string& text, f32 fs, f32 max_w) {
        std::vector<std::string> out;
        std::istringstream paragraphs(text);
        std::string para;
        while (std::getline(paragraphs, para)) {
            if (para.empty()) {
                out.emplace_back();
                continue;
            }
            std::istringstream words(para);
            std::string word, cur;
            while (words >> word) {
                std::string cand = cur.empty() ? word : (cur + " " + word);
                if (!cur.empty() && ui.measure_text(cand, fs) > max_w) {
                    out.push_back(cur);
                    cur = word;
                } else {
                    cur = std::move(cand);
                }
            }
            if (!cur.empty()) out.push_back(cur);
        }
        return out;
    }

    bool draw_finished_card(renderer::UiOverlay& ui, const TutorialCourse& course,
                            f32 W, f32 H, f32 sc, f32 mx, f32 my, bool lmb_press) {
        ui.rect(0.0f, 0.0f, W, H, {0.02f, 0.03f, 0.06f, 0.58f});
        const f32 cw = 400.0f * sc, ch = 178.0f * sc;
        const f32 cx = (W - cw) * 0.5f, cy = (H - ch) * 0.5f;
        ui.rect_rounded(cx, cy, cw, ch, 12.0f * sc, {0.07f, 0.10f, 0.12f, 0.98f}, {0.22f, 0.90f, 0.54f, 0.96f}, 2.0f * sc);
        ui.text(cx + 22.0f * sc, cy + 20.0f * sc, "TUTORIAL COMPLETE!", 16.5f * sc, {0.36f, 0.98f, 0.64f, 1.0f});
        ui.text(cx + 22.0f * sc, cy + 50.0f * sc, course.title, 14.0f * sc, {0.95f, 0.97f, 1.0f, 1.0f});
        ui.text(cx + 22.0f * sc, cy + 74.0f * sc, "You can open Learn anytime or add custom courses in", 12.0f * sc, {0.74f, 0.80f, 0.88f, 1.0f});
        ui.text(cx + 22.0f * sc, cy + 92.0f * sc, "assets/tutorials/*.json without recompiling.", 12.0f * sc, {0.50f, 0.82f, 1.0f, 1.0f});

        const f32 bh = 30.0f * sc, by = cy + ch - bh - 16.0f * sc;
        auto btn = [&](f32 bx, f32 bw, std::string_view lbl, Vec4 bg, Vec4 bd) -> bool {
            const bool hov = (mx >= bx && mx <= bx + bw && my >= by && my <= by + bh);
            ui.rect_rounded(bx, by, bw, bh, 6.0f * sc, hov ? Vec4{bg.x + 0.08f, bg.y + 0.08f, bg.z + 0.08f, 1.0f} : bg, bd, 1.2f * sc);
            const f32 fs = 12.5f * sc;
            ui.text(bx + (bw - ui.measure_text(lbl, fs)) * 0.5f, by + (bh - fs) * 0.5f, lbl, fs, {0.98f, 0.99f, 1.0f, 1.0f});
            return hov && lmb_press;
        };
        if (btn(cx + 22.0f * sc, 130.0f * sc, "More Courses", {0.14f, 0.18f, 0.25f, 0.98f}, {0.32f, 0.42f, 0.58f, 0.95f})) {
            stop();
            launcher_open_ = true;
            return true;
        }
        if (btn(cx + cw - 116.0f * sc - 22.0f * sc, 116.0f * sc, "Done", {0.16f, 0.62f, 0.36f, 0.98f}, {0.30f, 0.92f, 0.58f, 1.0f})) {
            stop();
            return true;
        }
        return true;
    }

    bool draw_launcher(renderer::UiOverlay& ui, const TutorialSnapshot& snap,
                       f32 W, f32 H, f32 sc, f32 mx, f32 my, bool lmb_press, bool esc_press) {
        if (esc_press) {
            launcher_open_ = false;
            return true;
        }
        ui.rect(0.0f, 0.0f, W, H, {0.02f, 0.03f, 0.05f, 0.66f});
        const f32 mw = std::min(620.0f * sc, W - 40.0f * sc);
        const f32 row_h = 74.0f * sc;
        const f32 mh = std::min(H - 60.0f * sc, 138.0f * sc + static_cast<f32>(courses_.size()) * (row_h + 10.0f * sc));
        const f32 mx0 = (W - mw) * 0.5f;
        const f32 my0 = (H - mh) * 0.5f;

        ui.rect_rounded(mx0, my0, mw, mh, 12.0f * sc, {0.075f, 0.088f, 0.118f, 0.98f}, {0.28f, 0.60f, 0.98f, 0.90f}, 1.6f * sc);
        ui.text(mx0 + 20.0f * sc, my0 + 16.0f * sc, "NOVA Interactive Live Tutorials", 17.0f * sc, {0.96f, 0.98f, 1.0f, 1.0f});
        ui.text(mx0 + 20.0f * sc, my0 + 40.0f * sc, "Pick a hands-on spotlight guide — or drop custom courses in assets/tutorials/*.json",
                11.8f * sc, {0.66f, 0.74f, 0.84f, 1.0f});

        // Reload JSON button
        const f32 rel_w = 104.0f * sc, rel_h = 26.0f * sc;
        const f32 rel_x = mx0 + mw - rel_w - 48.0f * sc, rel_y = my0 + 14.0f * sc;
        const bool hov_rel = (mx >= rel_x && mx <= rel_x + rel_w && my >= rel_y && my <= rel_y + rel_h);
        ui.rect_rounded(rel_x, rel_y, rel_w, rel_h, 6.0f * sc,
                        hov_rel ? Vec4{0.20f, 0.26f, 0.36f, 1.0f} : Vec4{0.13f, 0.16f, 0.22f, 1.0f},
                        {0.32f, 0.44f, 0.62f, 0.95f}, 1.0f * sc);
        ui.text(rel_x + 12.0f * sc, rel_y + 6.0f * sc, "Reload JSON", 11.5f * sc, {0.82f, 0.90f, 1.0f, 1.0f});
        if (hov_rel && lmb_press && !tutorials_dir_.empty()) {
            reload_courses(tutorials_dir_);
            return true;
        }

        // Close [X]
        const f32 cl_sz = 26.0f * sc;
        const f32 cl_x = mx0 + mw - cl_sz - 14.0f * sc, cl_y = my0 + 14.0f * sc;
        const bool hov_cl = (mx >= cl_x && mx <= cl_x + cl_sz && my >= cl_y && my <= cl_y + cl_sz);
        ui.rect_rounded(cl_x, cl_y, cl_sz, cl_sz, 6.0f * sc,
                        hov_cl ? Vec4{0.85f, 0.24f, 0.28f, 0.92f} : Vec4{0.14f, 0.16f, 0.22f, 1.0f});
        ui.text(cl_x + 8.5f * sc, cl_y + 6.0f * sc, "X", 12.0f * sc, {0.95f, 0.97f, 1.0f, 1.0f});
        if (hov_cl && lmb_press) {
            launcher_open_ = false;
            return true;
        }

        // Course Cards
        f32 cy = my0 + 68.0f * sc;
        for (usize i = 0; i < courses_.size(); ++i) {
            const auto& c = courses_[i];
            const f32 cx = mx0 + 18.0f * sc;
            const f32 cw = mw - 36.0f * sc;
            const bool hov = (mx >= cx && mx <= cx + cw && my >= cy && my <= cy + row_h);
            ui.rect_rounded(cx, cy, cw, row_h, 8.0f * sc,
                            hov ? Vec4{0.13f, 0.17f, 0.24f, 0.98f} : Vec4{0.10f, 0.12f, 0.17f, 0.98f},
                            hov ? Vec4{0.34f, 0.70f, 1.0f, 0.95f} : Vec4{0.22f, 0.28f, 0.38f, 0.85f}, 1.2f * sc);

            // Category pill
            const std::string cat = c.from_json ? ("JSON | " + c.category) : c.category;
            const f32 cat_w = ui.measure_text(cat, 10.2f * sc) + 14.0f * sc;
            const Vec4 cat_col = c.from_json ? Vec4{0.96f, 0.68f, 0.18f, 1.0f} : Vec4{0.36f, 0.78f, 1.0f, 1.0f};
            ui.rect_rounded(cx + 12.0f * sc, cy + 10.0f * sc, cat_w, 18.0f * sc, 4.0f * sc,
                            {cat_col.x * 0.22f, cat_col.y * 0.22f, cat_col.z * 0.22f, 0.95f}, cat_col, 0.9f * sc);
            ui.text(cx + 19.0f * sc, cy + 13.0f * sc, cat, 10.2f * sc, cat_col);

            const std::string st_lbl = std::format("{} steps", c.steps.size());
            ui.text(cx + 22.0f * sc + cat_w, cy + 13.0f * sc, st_lbl, 10.5f * sc, {0.62f, 0.68f, 0.78f, 1.0f});

            ui.text(cx + 12.0f * sc, cy + 33.0f * sc, c.title, 14.0f * sc, {0.96f, 0.98f, 1.0f, 1.0f});
            ui.text(cx + 12.0f * sc, cy + 52.0f * sc, c.subtitle, 11.5f * sc, {0.68f, 0.74f, 0.84f, 1.0f});

            // Start button on the right
            const f32 sbw = 96.0f * sc, sbh = 30.0f * sc;
            const f32 sbx = cx + cw - sbw - 12.0f * sc;
            const f32 sby = cy + (row_h - sbh) * 0.5f;
            ui.rect_rounded(sbx, sby, sbw, sbh, 6.0f * sc,
                            hov ? Vec4{0.20f, 0.56f, 1.0f, 1.0f} : Vec4{0.16f, 0.42f, 0.86f, 0.96f});
            const f32 fs = 12.0f * sc;
            ui.text(sbx + (sbw - ui.measure_text("Start Guide", fs)) * 0.5f, sby + (sbh - fs) * 0.5f,
                    "Start Guide", fs, {0.98f, 0.99f, 1.0f, 1.0f});

            if (hov && lmb_press) {
                start_course(i, snap);
                return true;
            }
            cy += row_h + 10.0f * sc;
        }

        // Click outside modal closes launcher
        const bool inside = (mx >= mx0 && mx <= mx0 + mw && my >= my0 && my <= my0 + mh);
        if (!inside && lmb_press) {
            launcher_open_ = false;
        }
        return true;
    }

    void register_builtin_courses() {
        // Course 1: Quick Start Interactive Tour
        {
            TutorialCourse c;
            c.id = "quickstart_tour";
            c.title = "Quick Start: Master NOVA Studio in 60 Seconds";
            c.subtitle = "Hands-on spotlight tour: Dual 3D Viewport, Transform Gizmo, Ray Tracing & Play Mode.";
            c.category = "Getting Started";
            c.steps = {
                {"welcome", "Welcome to NOVA Studio!",
                 "This live interactive guide spotlights real buttons and detects when you complete each step.\nPress Next to begin!",
                 "Tip: Press ESC anytime to exit the guide.", "", "", TutorialGoal::ClickNext, ""},
                {"dual3d", "Try the Dual 3D Viewport",
                 "Click the highlighted Dual 3D button to open a live secondary camera preview side-by-side with your work view.",
                 "Goal: Click [Dual 3D] to split the viewport.", "viewport.dual3d", "CLICK HERE!",
                 TutorialGoal::OpenedDualViewport, ""},
                {"gizmo", "Select the Move Tool",
                 "Use the Move Tool to position any selected object in 3D space with the RGB axis gizmo.",
                 "Goal: Click the highlighted Move icon (or press W).", "toolbar.move", "CLICK HERE!",
                 TutorialGoal::ClickAnchor, ""},
                {"rendermode", "Cycle Real-Time Ray Tracing",
                 "Click the top-right Render Mode badge to switch between Raster, Hybrid RT, and Path Tracing live!",
                 "Goal: Click [Hybrid RT / Raster] in the viewport.", "viewport.render_mode", "CLICK HERE!",
                 TutorialGoal::ToggledRenderMode, ""},
                {"play", "Launch Live Play Mode!",
                 "Press the green Play button to jump straight into your 3D world with real-time physics and controls.",
                 "Goal: Click [Play] (or press F5).", "toolbar.play", "CLICK PLAY!",
                 TutorialGoal::EnteredPlayMode, ""},
            };
            courses_.push_back(std::move(c));
        }

        // Course 2: Main Character Creation Workflow
        {
            TutorialCourse c;
            c.id = "main_character_guide";
            c.title = "Build Your Main Character (Player Pawn)";
            c.subtitle = "Step-by-step workflow: Import 3D Mesh, Auto-Rig, Inspector Setup & Live Play.";
            c.category = "Character";
            c.steps = {
                {"intro", "Creating a Playable Main Character",
                 "In NOVA Studio you can turn any .glb/.fbx character into a fully playable TPS/FPS hero with Auto-Rig + Pawn Studio.",
                 "Press Next to walk through the key panels.", "", "", TutorialGoal::ClickNext, ""},
                {"import", "Step 1: Import Your Character (.glb/.fbx)",
                 "Click Import 3D (or drag a .glb file into the Content Browser). Right-click any unrigged mesh to launch Auto-Rig Human PRO.",
                 "You can click Import 3D now or press Skip.", "toolbar.import", "IMPORT MESH",
                 TutorialGoal::ClickAnchor, ""},
                {"inspector", "Step 2: Configure Player Pawn in Inspector",
                 "Select a Player Pawn in Scene Hierarchy to open Pawn Studio, assign 24 Animation Slots, and tune TPS/FPS camera settings.",
                 "Look at the highlighted Inspector panel on the right.", "inspector.panel", "",
                 TutorialGoal::ClickNext, ""},
                {"hdri", "Step 3: Light Your Hero with 360 HDRI",
                 "Click HDRI in the top bar to open the 360 HDRI Studio and match sun lighting to your environment.",
                 "Goal: Click [HDRI] or press Skip.", "toolbar.hdri", "TRY HDRI!",
                 TutorialGoal::ClickAnchor, ""},
                {"test", "Step 4: Test Your Character Live!",
                 "Press Play to take control of your Main Character with WASD, Mouse look, Jump, and Sprint.",
                 "Goal: Click [Play] to test!", "toolbar.play", "PLAY NOW!",
                 TutorialGoal::EnteredPlayMode, ""},
            };
            courses_.push_back(std::move(c));
        }
    }

    // Minimal zero-dependency JSON parser for `assets/tutorials/*.json`.
    static TutorialGoal parse_goal(std::string_view s) noexcept {
        if (s == "click_anchor")           return TutorialGoal::ClickAnchor;
        if (s == "entity_count_increased") return TutorialGoal::EntityCountIncreased;
        if (s == "selection_changed")      return TutorialGoal::SelectionChanged;
        if (s == "moved_selected")         return TutorialGoal::MovedSelectedEntity;
        if (s == "entered_play_mode")      return TutorialGoal::EnteredPlayMode;
        if (s == "opened_dual_viewport")   return TutorialGoal::OpenedDualViewport;
        if (s == "toggled_render_mode")    return TutorialGoal::ToggledRenderMode;
        if (s == "custom_event")           return TutorialGoal::CustomEvent;
        return TutorialGoal::ClickNext;
    }

    static bool extract_json_string(const std::string& obj, std::string_view key, std::string& out) {
        const std::string needle = "\"" + std::string(key) + "\"";
        const usize kp = obj.find(needle);
        if (kp == std::string::npos) return false;
        const usize colon = obj.find(':', kp + needle.size());
        if (colon == std::string::npos) return false;
        const usize q0 = obj.find('"', colon + 1);
        if (q0 == std::string::npos) return false;
        std::string res;
        for (usize i = q0 + 1; i < obj.size(); ++i) {
            if (obj[i] == '\\' && i + 1 < obj.size()) {
                const char n = obj[++i];
                if (n == 'n') res.push_back('\n');
                else if (n == 't') res.push_back('\t');
                else res.push_back(n);
            } else if (obj[i] == '"') {
                out = std::move(res);
                return true;
            } else {
                res.push_back(obj[i]);
            }
        }
        return false;
    }

    static bool parse_course_json_file(const std::filesystem::path& path, TutorialCourse& out) {
        std::ifstream ifs(path);
        if (!ifs) return false;
        std::ostringstream ss;
        ss << ifs.rdbuf();
        const std::string txt = ss.str();

        const usize steps_key = txt.find("\"steps\"");
        if (steps_key == std::string::npos) return false;
        const std::string header = txt.substr(0, steps_key);
        extract_json_string(header, "id", out.id);
        extract_json_string(header, "title", out.title);
        extract_json_string(header, "subtitle", out.subtitle);
        extract_json_string(header, "category", out.category);
        if (out.id.empty()) out.id = path.stem().string();
        if (out.title.empty()) out.title = out.id;

        const usize arr0 = txt.find('[', steps_key);
        if (arr0 == std::string::npos) return false;
        usize pos = arr0 + 1;
        while (pos < txt.size()) {
            const usize ob0 = txt.find('{', pos);
            if (ob0 == std::string::npos) break;
            int depth = 0;
            bool in_str = false;
            usize ob1 = std::string::npos;
            for (usize i = ob0; i < txt.size(); ++i) {
                const char ch = txt[i];
                if (in_str) {
                    if (ch == '\\' && i + 1 < txt.size()) { ++i; continue; }
                    if (ch == '"') in_str = false;
                } else {
                    if (ch == '"') in_str = true;
                    else if (ch == '{') ++depth;
                    else if (ch == '}') {
                        if (--depth == 0) { ob1 = i; break; }
                    }
                }
            }
            if (ob1 == std::string::npos) break;
            const std::string sobj = txt.substr(ob0, ob1 - ob0 + 1);
            TutorialStep st;
            extract_json_string(sobj, "id", st.id);
            extract_json_string(sobj, "title", st.title);
            extract_json_string(sobj, "body", st.body);
            extract_json_string(sobj, "hint", st.hint);
            extract_json_string(sobj, "anchor_id", st.anchor_id);
            extract_json_string(sobj, "click_badge", st.click_badge);
            extract_json_string(sobj, "custom_event", st.custom_event);
            std::string goal_s;
            if (extract_json_string(sobj, "goal", goal_s)) {
                st.goal = parse_goal(goal_s);
            }
            if (!st.title.empty()) out.steps.push_back(std::move(st));
            pos = ob1 + 1;
        }
        return !out.steps.empty();
    }

    std::vector<TutorialCourse> courses_;
    std::unordered_map<std::string, TutorialRect> anchors_;
    std::filesystem::path tutorials_dir_;
    usize active_course_ = 0;
    usize step_index_ = 0;
    bool active_ = false;
    bool launcher_open_ = false;
    bool course_finished_ = false;
    f32 completed_flash_ = 0.0f;
    f32 anim_time_ = 0.0f;
    TutorialSnapshot baseline_{};
};

} // namespace nova::studio
