        // =====================================================================
        // TAB 4: VISUAL ANIMATION STATE MACHINE GRAPH + LIVE 2D BLENDSPACE PAD
        // =====================================================================
        } else if (pawn_ui_.active_tab == 4) {
            auto& anim = pawn_sys_.animator;
            auto& states = anim.states();
            auto& trans = anim.transitions();
            if (states.empty()) anim.build_default_state_machine();

            const f32 insp_w = std::clamp(cw * 0.30f, 276.0f * sc, 336.0f * sc);
            const f32 canvas_w = std::max(240.0f * sc, cw - insp_w - 8.0f * sc);
            const f32 canvas_x = cx;
            const f32 canvas_y = body_y;
            const f32 canvas_h = body_h;
            const f32 insp_x = canvas_x + canvas_w + 8.0f * sc;

            // ---- 1. Top Mini-Toolbar above Anim Graph Canvas ----
            const f32 tb_h = 34.0f * sc;
            ui.rect_rounded(canvas_x, canvas_y, canvas_w, tb_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            f32 tbx = canvas_x + 6.0f * sc;
            const f32 tby = canvas_y + 4.0f * sc;
            const f32 tbbh = tb_h - 8.0f * sc;

            if (pill_btn(tbx, tby, 68.0f * sc, tbbh, "+ State", false, col_green, 11.2f)) {
                gameplay::AnimStateNode ns{};
                ns.name = "Custom_" + std::to_string(states.size());
                ns.slot = gameplay::AnimSlot::Idle;
                ns.graph_pos = {(-pawn_ui_.ag_pan.x + canvas_w * 0.35f) / std::max(pawn_ui_.ag_zoom * sc, 0.2f),
                                (-pawn_ui_.ag_pan.y + canvas_h * 0.35f) / std::max(pawn_ui_.ag_zoom * sc, 0.2f)};
                pawn_ui_.ag_selected_state = anim.add_state(std::move(ns));
                pawn_ui_.ag_selected_trans = -1;
                scene_dirty = true;
            }
            tbx += 73.0f * sc;
            if (pill_btn(tbx, tby, 84.0f * sc, tbbh, "+ New Clip", true, col_cyan, 11.2f)) {
                if (!anim.has_character()) {
                    toast("Load a Character .glb in Character tab first before authoring a new clip!");
                } else {
                    const gameplay::AnimSlot target_slot =
                        (pawn_ui_.ag_selected_state >= 0 && static_cast<usize>(pawn_ui_.ag_selected_state) < states.size())
                            ? states[static_cast<usize>(pawn_ui_.ag_selected_state)].slot
                            : gameplay::AnimSlot::Custom1;
                    const std::string cname = std::format("Authored_{}", anim.clips().size() + 1);
                    const i32 new_ci = anim.create_blank_clip(cname, 1.20f, target_slot);
                    if (new_ci >= 0) {
                        pawn_ui_.preview_slot = static_cast<int>(target_slot);
                        pawn_ui_.ag_pad_live = false;
                        scene_dirty = true;
                        start_pose_editor();
                        toast("Created '" + cname + "' (1.2s) — Pose with W/E + K (Onion Skin ON)!");
                    }
                }
            }
            tbx += 89.0f * sc;
            if (pill_btn(tbx, tby, 82.0f * sc, tbbh, "Auto-Layout", false, col_accent, 11.0f)) {
                anim.auto_layout_state_machine();
                pawn_ui_.ag_pan = {96.0f, 28.0f};
                pawn_ui_.ag_zoom = 0.86f;
                scene_dirty = true;
            }
            tbx += 87.0f * sc;
            if (pill_btn(tbx, tby, 70.0f * sc, tbbh,
                         pawn_ui_.ag_show_all_links ? "All Links" : "Clean",
                         !pawn_ui_.ag_show_all_links, col_accent, 10.8f)) {
                pawn_ui_.ag_show_all_links = !pawn_ui_.ag_show_all_links;
            }
            tbx += 75.0f * sc;
            if (pill_btn(tbx, tby, 62.0f * sc, tbbh,
                         pawn_ui_.ag_show_labels ? "Labels" : "UE5 Dots",
                         !pawn_ui_.ag_show_labels, col_cyan, 10.6f)) {
                pawn_ui_.ag_show_labels = !pawn_ui_.ag_show_labels;
            }
            tbx += 67.0f * sc;
            if (pill_btn(tbx, tby, 52.0f * sc, tbbh, "Reset", false, col_amber, 10.8f)) {
                anim.build_default_state_machine();
                pawn_ui_.ag_pan = {96.0f, 28.0f};
                pawn_ui_.ag_zoom = 0.86f;
                pawn_ui_.ag_selected_state = 0;
                pawn_ui_.ag_selected_trans = -1;
                scene_dirty = true;
                toast("Reset Animation State Machine to clean 3-tier layout");
            }
            tbx += 59.0f * sc;
            if (pill_btn(tbx, tby, 24.0f * sc, tbbh, "-", false, col_muted, 12.0f)) {
                pawn_ui_.ag_zoom = std::clamp(pawn_ui_.ag_zoom - 0.10f, 0.45f, 1.55f);
            }
            tbx += 27.0f * sc;
            if (pill_btn(tbx, tby, 44.0f * sc, tbbh, std::format("{:.0f}%", pawn_ui_.ag_zoom * 100.0f), false, col_muted, 10.4f)) {
                pawn_ui_.ag_zoom = 0.86f;
                pawn_ui_.ag_pan = {96.0f, 28.0f};
            }
            tbx += 47.0f * sc;
            if (pill_btn(tbx, tby, 24.0f * sc, tbbh, "+", false, col_muted, 12.0f)) {
                pawn_ui_.ag_zoom = std::clamp(pawn_ui_.ag_zoom + 0.10f, 0.45f, 1.55f);
            }
            tbx += 28.0f * sc;

            // Right-aligned live active state badge on canvas toolbar
            const std::string live_lbl = std::format("Active: {}", pawn_sys_.state.active_state_name);
            const f32 lw_b = ui.measure_text(live_lbl, 11.2f * sc);
            if (tbx + 12.0f * sc + lw_b < canvas_x + canvas_w - 8.0f * sc) {
                ui.text(canvas_x + canvas_w - lw_b - 10.0f * sc, uictx.text_y(tby, tbbh, 11.2f * sc),
                        live_lbl, 11.2f * sc, col_amber);
            }

            // ---- 2. Interactive AAA State Machine Canvas (leaves 116px below for Live Clip Notifies Track!) ----
            const f32 notify_h = 116.0f * sc;
            const f32 gx0 = canvas_x;
            const f32 gy0 = canvas_y + tb_h + 4.0f * sc;
            const f32 gw = canvas_w;
            const f32 gh = std::max(140.0f * sc, canvas_h - tb_h - notify_h - 10.0f * sc);
            ui.rect_rounded(gx0, gy0, gw, gh, 7.0f * sc, Vec4{0.035f, 0.047f, 0.072f, 0.99f}, col_border, 1.0f * sc);
            ui.push_clip(gx0 + 1.0f, gy0 + 1.0f, gw - 2.0f, gh - 2.0f);

            const f32 mm_w = 138.0f * sc;
            const f32 mm_h = 84.0f * sc;
            const f32 mm_x = gx0 + gw - mm_w - 12.0f * sc;
            const f32 mm_y = gy0 + 12.0f * sc;
            const bool over_minimap = (gw > 360.0f * sc && gh > 180.0f * sc) && hit(mm_x, mm_y, mm_w, mm_h);
            const bool over_canvas = hit(gx0, gy0, gw, gh) && !over_minimap;
            const f32 z = pawn_ui_.ag_zoom * sc;

            // Pan canvas with RMB or MMB drag
            const bool pan_down = rmb_d || input.is_down(platform::MouseButton::Middle);
            if (over_canvas && (input.was_pressed(platform::MouseButton::Right) || input.was_pressed(platform::MouseButton::Middle))) {
                pawn_ui_.ag_panning = true;
                pawn_ui_.ag_pan_anchor = {mx - pawn_ui_.ag_pan.x, my - pawn_ui_.ag_pan.y};
            }
            if (!pan_down) pawn_ui_.ag_panning = false;
            if (pawn_ui_.ag_panning) {
                pawn_ui_.ag_pan = {mx - pawn_ui_.ag_pan_anchor.x, my - pawn_ui_.ag_pan_anchor.y};
            }
            if (over_canvas && std::abs(input.wheel_delta()) > 0.01f) {
                pawn_ui_.ag_zoom = std::clamp(pawn_ui_.ag_zoom + input.wheel_delta() * 0.08f, 0.45f, 1.55f);
            }

            // Crisp minor + major blueprint studio grid
            const f32 minor_step = std::max(14.0f, 24.0f * z);
            const f32 major_step = minor_step * 5.0f;
            auto draw_grid_lines = [&](f32 step, const Vec4& gc) {
                f32 ox = std::fmod(pawn_ui_.ag_pan.x, step);
                if (ox < 0.0f) ox += step;
                f32 oy = std::fmod(pawn_ui_.ag_pan.y, step);
                if (oy < 0.0f) oy += step;
                for (f32 x = gx0 + ox; x < gx0 + gw; x += step) ui.line(x, gy0, x, gy0 + gh, 1.0f, gc);
                for (f32 y = gy0 + oy; y < gy0 + gh; y += step) ui.line(gx0, y, gx0 + gw, y, 1.0f, gc);
            };
            draw_grid_lines(minor_step, Vec4{0.55f, 0.72f, 1.0f, 0.026f});
            draw_grid_lines(major_step, Vec4{0.55f, 0.72f, 1.0f, 0.062f});

            auto to_scr = [&](Vec2 gp) -> Vec2 {
                return {gx0 + pawn_ui_.ag_pan.x + gp.x * z, gy0 + pawn_ui_.ag_pan.y + gp.y * z};
            };

            const f32 node_w = 152.0f * z;
            const f32 node_h = 88.0f * z;
            const Vec2 idle_scr = !states.empty() ? to_scr(states[0].graph_pos) : to_scr({80.0f, 220.0f});
            const f32 entry_w = 72.0f * z;
            const f32 entry_h = 32.0f * z;
            const Vec2 entry_pos{idle_scr.x - entry_w - 36.0f * z, idle_scr.y + (node_h - entry_h) * 0.5f};

            const f32 any_w = 72.0f * z;
            const f32 any_h = 26.0f * z;
            const Vec2 any_pos{entry_pos.x, entry_pos.y + entry_h + 18.0f * z};

            auto state_rect_pos = [&](int idx) -> Vec2 {
                if (idx == -1) return any_pos;
                return to_scr(states[static_cast<usize>(idx)].graph_pos);
            };
            auto state_dims = [&](int idx) -> Vec2 {
                if (idx == -1) return {any_w, any_h};
                return {node_w, node_h};
            };
            auto state_center = [&](int idx) -> Vec2 {
                const Vec2 p = state_rect_pos(idx);
                const Vec2 d = state_dims(idx);
                return {p.x + d.x * 0.5f, p.y + d.y * 0.5f};
            };
            auto state_out_port = [&](int idx) -> Vec2 {
                const Vec2 p = state_rect_pos(idx);
                const Vec2 d = state_dims(idx);
                return {p.x + d.x, p.y + d.y * 0.5f};
            };

            // Pre-check which state card is hovered so its secondary shortcuts smoothly reveal on hover
            int hovered_state = -2;
            if (over_canvas) {
                if (hit(any_pos.x, any_pos.y, any_w, any_h)) hovered_state = -1;
                for (usize si = 0; si < states.size(); ++si) {
                    const Vec2 np = to_scr(states[si].graph_pos);
                    if (hit(np.x, np.y, node_w, node_h)) {
                        hovered_state = static_cast<int>(si);
                        break;
                    }
                }
            }

            // Crisp filled triangle arrowhead helper
            auto draw_arrowhead = [&](Vec2 tip, Vec2 dir, f32 sz, const Vec4& col) {
                const Vec2 perp{-dir.y, dir.x};
                const Vec2 b0{tip.x - dir.x * sz + perp.x * (sz * 0.52f), tip.y - dir.y * sz + perp.y * (sz * 0.52f)};
                const Vec2 b1{tip.x - dir.x * sz - perp.x * (sz * 0.52f), tip.y - dir.y * sz - perp.y * (sz * 0.52f)};
                ui.triangle(tip.x, tip.y, b0.x, b0.y, b1.x, b1.y, col);
            };

            // Draw polyline with smooth rounded 90-degree corners
            auto draw_rounded_ortho = [&](const Vec2* pts, int count, f32 radius, f32 thick, const Vec4& col,
                                          bool glow, const Vec4& glow_col) {
                if (count < 2) return;
                auto draw_seg = [&](Vec2 a, Vec2 b) {
                    if (glow) ui.line(a.x, a.y, b.x, b.y, thick + 3.6f * sc, glow_col);
                    ui.line(a.x, a.y, b.x, b.y, thick, col);
                };
                if (count == 2) {
                    draw_seg(pts[0], pts[1]);
                    return;
                }
                Vec2 cur = pts[0];
                for (int i = 1; i < count - 1; ++i) {
                    const Vec2 prev_p = pts[i - 1];
                    const Vec2 corner = pts[i];
                    const Vec2 next_p = pts[i + 1];
                    const f32 l0 = std::hypot(corner.x - prev_p.x, corner.y - prev_p.y);
                    const f32 l1 = std::hypot(next_p.x - corner.x, next_p.y - corner.y);
                    const f32 rr = std::min({radius, l0 * 0.45f, l1 * 0.45f});
                    if (rr < 1.5f) {
                        draw_seg(cur, corner);
                        cur = corner;
                        continue;
                    }
                    const Vec2 d0{(corner.x - prev_p.x) / l0, (corner.y - prev_p.y) / l0};
                    const Vec2 d1{(next_p.x - corner.x) / l1, (next_p.y - corner.y) / l1};
                    const Vec2 c_in{corner.x - d0.x * rr, corner.y - d0.y * rr};
                    const Vec2 c_out{corner.x + d1.x * rr, corner.y + d1.y * rr};
                    draw_seg(cur, c_in);
                    // Smooth quadratic arc across the corner
                    Vec2 ap = c_in;
                    for (int s = 1; s <= 5; ++s) {
                        const f32 t = static_cast<f32>(s) / 5.0f;
                        const f32 u = 1.0f - t;
                        const Vec2 q{u * u * c_in.x + 2.0f * u * t * corner.x + t * t * c_out.x,
                                     u * u * c_in.y + 2.0f * u * t * corner.y + t * t * c_out.y};
                        draw_seg(ap, q);
                        ap = q;
                    }
                    cur = c_out;
                }
                draw_seg(cur, pts[count - 1]);
            };

            // Check if a straight horizontal/vertical segment crosses any other state node box
            auto seg_hits_other_node = [&](Vec2 a, Vec2 b, int skip_a, int skip_b) -> bool {
                const f32 minx = std::min(a.x, b.x), maxx = std::max(a.x, b.x);
                const f32 miny = std::min(a.y, b.y), maxy = std::max(a.y, b.y);
                const f32 pad = 6.0f * z;
                for (usize si = 0; si < states.size(); ++si) {
                    if (static_cast<int>(si) == skip_a || static_cast<int>(si) == skip_b) continue;
                    const Vec2 np = to_scr(states[si].graph_pos);
                    if (maxx >= np.x - pad && minx <= np.x + node_w + pad &&
                        maxy >= np.y - pad && miny <= np.y + node_h + pad) {
                        return true;
                    }
                }
                return false;
            };

            // Determine whether a transition is part of the clean primary visual backbone
            auto is_primary_edge = [&](const gameplay::AnimTransitionRule& r) -> bool {
                if (r.from_state < 0) return false;
                if (r.from_state >= 11 || r.to_state >= 11) return true; // user-added custom states always visible
                const auto sf = states[static_cast<usize>(r.from_state)].slot;
                const auto st_s = states[static_cast<usize>(r.to_state)].slot;
                auto pair_is = [&](gameplay::AnimSlot a, gameplay::AnimSlot b) {
                    return (sf == a && st_s == b);
                };
                return pair_is(gameplay::AnimSlot::Idle, gameplay::AnimSlot::Walk) ||
                       pair_is(gameplay::AnimSlot::Walk, gameplay::AnimSlot::Idle) ||
                       pair_is(gameplay::AnimSlot::Walk, gameplay::AnimSlot::Run) ||
                       pair_is(gameplay::AnimSlot::Run, gameplay::AnimSlot::Walk) ||
                       pair_is(gameplay::AnimSlot::Run, gameplay::AnimSlot::Sprint) ||
                       pair_is(gameplay::AnimSlot::Sprint, gameplay::AnimSlot::Run) ||
                       pair_is(gameplay::AnimSlot::Idle, gameplay::AnimSlot::Shoot) ||
                       pair_is(gameplay::AnimSlot::Shoot, gameplay::AnimSlot::Idle) ||
                       pair_is(gameplay::AnimSlot::Idle, gameplay::AnimSlot::CrouchIdle) ||
                       pair_is(gameplay::AnimSlot::CrouchIdle, gameplay::AnimSlot::Idle) ||
                       pair_is(gameplay::AnimSlot::CrouchIdle, gameplay::AnimSlot::CrouchWalk) ||
                       pair_is(gameplay::AnimSlot::CrouchWalk, gameplay::AnimSlot::CrouchIdle) ||
                       pair_is(gameplay::AnimSlot::Idle, gameplay::AnimSlot::JumpStart) ||
                       pair_is(gameplay::AnimSlot::JumpStart, gameplay::AnimSlot::Fall) ||
                       pair_is(gameplay::AnimSlot::Fall, gameplay::AnimSlot::Land) ||
                       pair_is(gameplay::AnimSlot::Land, gameplay::AnimSlot::Idle) ||
                       pair_is(gameplay::AnimSlot::Slide, gameplay::AnimSlot::CrouchIdle);
            };

            // Human-readable condition pill text (e.g. "Speed > 0.2", "IsJumping == true", "OnLand")
            auto format_cond_pill = [&](const gameplay::AnimTransitionRule& r) -> std::string {
                switch (r.condition) {
                case gameplay::AnimConditionKind::SpeedGreater:
                    return std::format("Speed {} {:.1f}", r.negate ? "<=" : ">", r.threshold);
                case gameplay::AnimConditionKind::SpeedLess:
                    return std::format("Speed {} {:.1f}", r.negate ? ">" : "<=", r.threshold);
                case gameplay::AnimConditionKind::IsAirborne:
                    return r.negate ? "OnLand" : "IsJumping == true";
                case gameplay::AnimConditionKind::IsGrounded:
                    return r.negate ? "IsAirborne" : "OnLand";
                case gameplay::AnimConditionKind::IsCrouching:
                    return r.negate ? "IsCrouch == false" : "IsCrouch == true";
                case gameplay::AnimConditionKind::IsSprinting:
                    return r.negate ? "IsSprint == false" : "IsSprint == true";
                case gameplay::AnimConditionKind::IsSliding:
                    return r.negate ? "IsSlide == false" : "IsSlide == true";
                case gameplay::AnimConditionKind::StateFinished:
                    return "OnFinish";
                case gameplay::AnimConditionKind::IsFiring:
                    return r.negate ? "Not Firing" : "OnFire";
                default:
                    return std::string(gameplay::to_string(r.condition));
                }
            };

            // Crisp vector humanoid pose silhouette inside each state card
            auto draw_pose_silhouette = [&](f32 pcx_s, f32 pcy_s, f32 sz, gameplay::AnimSlot slot, const Vec4& col) {
                const f32 lw = std::max(1.8f, sz * 0.135f);
                const f32 hr = std::max(2.6f, sz * 0.165f);
                auto seg = [&](f32 x0, f32 y0, f32 x1, f32 y1, f32 w_mul = 1.0f) {
                    ui.line(pcx_s + x0 * sz, pcy_s + y0 * sz, pcx_s + x1 * sz, pcy_s + y1 * sz, lw * w_mul, col);
                };
                auto head = [&](f32 hx, f32 hy) {
                    ui.circle_filled(pcx_s + hx * sz, pcy_s + hy * sz, hr, col, 14);
                };

                switch (slot) {
                case gameplay::AnimSlot::Walk:
                    head(0.06f, -0.78f);
                    seg(0.04f, -0.58f, -0.02f, 0.04f, 1.35f); // torso
                    seg(0.02f, -0.46f, 0.34f, -0.14f, 0.85f); // front arm
                    seg(0.02f, -0.46f, -0.28f, -0.06f, 0.85f); // back arm
                    seg(-0.02f, 0.04f, 0.24f, 0.44f, 1.05f);  seg(0.24f, 0.44f, 0.36f, 0.84f, 0.95f);  // front leg
                    seg(-0.02f, 0.04f, -0.24f, 0.44f, 1.05f); seg(-0.24f, 0.44f, -0.40f, 0.82f, 0.95f); // back leg
                    break;
                case gameplay::AnimSlot::Run:
                case gameplay::AnimSlot::Sprint:
                    head(0.26f, -0.74f);
                    seg(0.18f, -0.54f, -0.06f, 0.00f, 1.38f); // forward lean torso
                    seg(0.12f, -0.44f, 0.46f, -0.32f, 0.85f); seg(0.46f, -0.32f, 0.56f, -0.52f, 0.80f); // front arm
                    seg(0.10f, -0.44f, -0.28f, -0.26f, 0.85f); seg(-0.28f, -0.26f, -0.42f, -0.04f, 0.80f);
                    seg(-0.06f, 0.00f, 0.30f, 0.30f, 1.08f);  seg(0.30f, 0.30f, 0.14f, 0.74f, 0.95f);  // driving leg
                    seg(-0.06f, 0.00f, -0.38f, 0.32f, 1.05f); seg(-0.38f, 0.32f, -0.62f, 0.58f, 0.95f); // trailing leg
                    break;
                case gameplay::AnimSlot::JumpStart:
                case gameplay::AnimSlot::Fall:
                    head(0.12f, -0.80f);
                    seg(0.08f, -0.60f, -0.04f, -0.04f, 1.35f);
                    seg(0.06f, -0.48f, 0.42f, -0.68f, 0.85f); // raised front arm
                    seg(0.04f, -0.48f, -0.38f, -0.32f, 0.85f); // back balance arm
                    seg(-0.04f, -0.04f, 0.36f, 0.16f, 1.08f); seg(0.36f, 0.16f, 0.24f, 0.58f, 0.95f); // tucked knee
                    seg(-0.04f, -0.04f, -0.30f, 0.42f, 1.05f); seg(-0.30f, 0.42f, -0.48f, 0.82f, 0.95f);
                    break;
                case gameplay::AnimSlot::Land:
                    head(0.08f, -0.46f);
                    seg(0.04f, -0.26f, -0.10f, 0.22f, 1.38f);
                    seg(0.02f, -0.18f, 0.42f, -0.02f, 0.85f);
                    seg(0.02f, -0.18f, -0.38f, 0.02f, 0.85f);
                    seg(-0.10f, 0.22f, 0.22f, 0.48f, 1.08f);  seg(0.22f, 0.48f, 0.16f, 0.84f, 0.95f);
                    seg(-0.10f, 0.22f, -0.26f, 0.52f, 1.05f); seg(-0.26f, 0.52f, -0.34f, 0.84f, 0.95f);
                    break;
                case gameplay::AnimSlot::CrouchIdle:
                case gameplay::AnimSlot::CrouchWalk:
                    head(0.14f, -0.44f);
                    seg(0.08f, -0.24f, -0.18f, 0.26f, 1.42f); // crouched torso
                    seg(0.04f, -0.16f, 0.34f, 0.10f, 0.88f);  // arms forward
                    seg(-0.18f, 0.26f, 0.22f, 0.42f, 1.10f);  seg(0.22f, 0.42f, 0.12f, 0.82f, 0.98f);
                    seg(-0.18f, 0.26f, -0.34f, 0.58f, 1.05f); seg(-0.34f, 0.58f, -0.16f, 0.82f, 0.95f);
                    break;
                case gameplay::AnimSlot::Slide:
                    head(-0.44f, -0.16f);
                    seg(-0.34f, -0.02f, 0.06f, 0.44f, 1.42f);  // reclined torso
                    seg(-0.22f, 0.10f, -0.54f, 0.46f, 0.85f);  // support arm
                    seg(0.06f, 0.44f, 0.64f, 0.58f, 1.08f);    // extended lead leg
                    seg(0.06f, 0.44f, 0.32f, 0.78f, 1.00f);    // tucked leg
                    break;
                case gameplay::AnimSlot::AimIdle:
                case gameplay::AnimSlot::Shoot:
                case gameplay::AnimSlot::Reload:
                    head(-0.06f, -0.76f);
                    seg(-0.08f, -0.56f, -0.10f, 0.06f, 1.38f);
                    seg(-0.08f, -0.42f, 0.28f, -0.42f, 0.90f); // aiming arms
                    seg(0.08f, -0.48f, 0.66f, -0.48f, 0.72f);  // rifle barrel
                    seg(-0.10f, 0.06f, 0.16f, 0.46f, 1.05f);  seg(0.16f, 0.46f, 0.22f, 0.84f, 0.95f);
                    seg(-0.10f, 0.06f, -0.26f, 0.46f, 1.05f); seg(-0.26f, 0.46f, -0.34f, 0.84f, 0.95f);
                    break;
                default: // Idle upright silhouette
                    head(0.0f, -0.78f);
                    seg(0.0f, -0.58f, 0.0f, 0.06f, 1.45f);     // torso
                    seg(-0.22f, -0.50f, 0.22f, -0.50f, 1.05f); // shoulders
                    seg(-0.22f, -0.50f, -0.34f, 0.06f, 0.85f); // left arm
                    seg(0.22f, -0.50f, 0.34f, 0.06f, 0.85f);   // right arm
                    seg(-0.10f, 0.06f, -0.18f, 0.84f, 1.02f);  // left leg
                    seg(0.10f, 0.06f, 0.18f, 0.84f, 1.02f);    // right leg
                    break;
                }
            };

            // ---- 2A. Draw Clean Orthogonal & Parallel Transition Arrows + Floating Condition Pills ----
            bool clicked_item = false;
            const i32 last_tr = anim.last_transition_index();
            const f32 last_pulse = anim.last_transition_pulse();

            // Helper: check if a transition index is currently visible (UE5 Clean View stays calm & zero-spaghetti!)
            auto is_trans_visible = [&](usize ri) -> bool {
                const auto& r = trans[ri];
                if (r.to_state < 0 || static_cast<usize>(r.to_state) >= states.size()) return false;
                if (r.from_state < -1 || (r.from_state >= 0 && static_cast<usize>(r.from_state) >= states.size())) return false;
                if (pawn_ui_.ag_show_all_links) return true;
                if (pawn_ui_.ag_selected_trans == static_cast<int>(ri)) return true;
                if (last_tr == static_cast<i32>(ri) && last_pulse > 0.02f) return true;
                if (hovered_state == -1 && r.from_state == -1) return true; // hovering ANY shows global interrupts
                return is_primary_edge(r);
            };

            for (usize ri = 0; ri < trans.size(); ++ri) {
                if (!is_trans_visible(ri)) continue;
                const auto& r = trans[ri];
                const bool primary = is_primary_edge(r);
                const bool sel_tr = (pawn_ui_.ag_selected_trans == static_cast<int>(ri));
                const bool pulsing = (last_tr == static_cast<i32>(ri) && last_pulse > 0.02f);

                // Check if opposite direction transition is also visible -> space cleanly as parallel lanes!
                bool has_reverse = false;
                for (usize oj = 0; oj < trans.size(); ++oj) {
                    if (oj != ri && trans[oj].from_state == r.to_state && trans[oj].to_state == r.from_state && is_trans_visible(oj)) {
                        has_reverse = true;
                        break;
                    }
                }

                const Vec2 p0_box = state_rect_pos(r.from_state);
                const Vec2 d0_box = state_dims(r.from_state);
                const Vec2 p1_box = state_rect_pos(r.to_state);
                const Vec2 d1_box = state_dims(r.to_state);
                const Vec2 c0{p0_box.x + d0_box.x * 0.5f, p0_box.y + d0_box.y * 0.5f};
                const Vec2 c1{p1_box.x + d1_box.x * 0.5f, p1_box.y + d1_box.y * 0.5f};
                const f32 dx = c1.x - c0.x;
                const f32 dy = c1.y - c0.y;

                // Build clean orthogonal polyline (2..5 points) + exact arrowhead direction + pill anchor!
                Vec2 poly[5]{};
                int npts = 2;
                Vec2 pill_anchor{0.0f, 0.0f};
                int pill_align = 0; // 0=center, -1=right-align(left of vert line), +1=left-align(right of vert line)
                const f32 arrow_gap = 4.0f * z;
                const f32 par_off = has_reverse ? (13.0f * z) : 0.0f;

                const bool horiz_aligned = (std::abs(dy) <= node_h * 0.55f);
                const bool vert_aligned  = (std::abs(dx) <= node_w * 0.55f);

                if (horiz_aligned) {
                    const bool go_right = (dx >= 0.0f);
                    const f32 lane_y = (c0.y + c1.y) * 0.5f + (go_right ? -par_off : par_off);
                    const Vec2 a0{go_right ? (p0_box.x + d0_box.x + arrow_gap) : (p0_box.x - arrow_gap), lane_y};
                    const Vec2 a1{go_right ? (p1_box.x - arrow_gap) : (p1_box.x + d1_box.x + arrow_gap), lane_y};
                    if (!seg_hits_other_node(a0, a1, r.from_state, r.to_state)) {
                        poly[0] = a0; poly[1] = a1; npts = 2;
                        pill_anchor = {(a0.x + a1.x) * 0.5f, lane_y + (go_right ? -18.0f * z : 18.0f * z)};
                    } else {
                        // Detour cleanly below the row so arrow never slices through an intermediate card
                        const f32 det_y = std::max(p0_box.y + d0_box.y, p1_box.y + d1_box.y) + 28.0f * z;
                        poly[0] = {c0.x, p0_box.y + d0_box.y + arrow_gap};
                        poly[1] = {c0.x, det_y};
                        poly[2] = {c1.x, det_y};
                        poly[3] = {c1.x, p1_box.y + d1_box.y + arrow_gap};
                        npts = 4;
                        pill_anchor = {(c0.x + c1.x) * 0.5f, det_y + 15.0f * z};
                    }
                } else if (vert_aligned) {
                    const bool go_down = (dy >= 0.0f);
                    const f32 lane_x = (c0.x + c1.x) * 0.5f + (go_down ? -par_off : par_off);
                    const Vec2 a0{lane_x, go_down ? (p0_box.y + d0_box.y + arrow_gap) : (p0_box.y - arrow_gap)};
                    const Vec2 a1{lane_x, go_down ? (p1_box.y - arrow_gap) : (p1_box.y + d1_box.y + arrow_gap)};
                    poly[0] = a0; poly[1] = a1; npts = 2;
                    pill_anchor = {lane_x + (go_down ? -10.0f * z : 10.0f * z), (a0.y + a1.y) * 0.5f};
                    pill_align = go_down ? -1 : +1;
                } else {
                    // Diagonal pair -> clean 90-degree rounded L-elbow (or outer channel if obstructed)
                    const bool go_right = (dx >= 0.0f);
                    const bool go_down  = (dy >= 0.0f);
                    const Vec2 start_v{c0.x, go_down ? (p0_box.y + d0_box.y + arrow_gap) : (p0_box.y - arrow_gap)};
                    const f32 target_y = c1.y + (has_reverse ? (go_down ? 10.0f * z : -10.0f * z) : 0.0f);
                    const Vec2 corner_v{c0.x, target_y};
                    const Vec2 end_v{go_right ? (p1_box.x - arrow_gap) : (p1_box.x + d1_box.x + arrow_gap), target_y};
                    if (!seg_hits_other_node(start_v, corner_v, r.from_state, r.to_state) &&
                        !seg_hits_other_node(corner_v, end_v, r.from_state, r.to_state)) {
                        poly[0] = start_v; poly[1] = corner_v; poly[2] = end_v; npts = 3;
                        pill_anchor = {(corner_v.x + end_v.x) * 0.5f, target_y + (go_down ? 16.0f * z : -16.0f * z)};
                    } else {
                        // Clean outer bottom-and-left return corridor (e.g., Land -> Idle) with zero node crossings
                        f32 max_bot = std::max(p0_box.y + d0_box.y, p1_box.y + d1_box.y);
                        for (usize si = 0; si < states.size(); ++si) {
                            max_bot = std::max(max_bot, to_scr(states[si].graph_pos).y + node_h);
                        }
                        const f32 rail_y = max_bot + 44.0f * z;
                        const f32 rail_x = std::min(p0_box.x, p1_box.x) - 24.0f * z;
                        poly[0] = {c0.x, p0_box.y + d0_box.y + arrow_gap};
                        poly[1] = {c0.x, rail_y};
                        poly[2] = {rail_x, rail_y};
                        poly[3] = {rail_x, c1.y + 20.0f * z};
                        poly[4] = {p1_box.x - arrow_gap, c1.y + 20.0f * z};
                        npts = 5;
                        pill_anchor = {(poly[1].x + poly[2].x) * 0.5f, rail_y - 15.0f * z};
                    }
                }

                // Visual color & emphasis: crisp silver-white for primary, amber for selected, green for pulsing, soft cyan for secondary hover
                const Vec4 base_col = (r.from_state == -1)
                    ? col_violet
                    : (sel_tr ? col_amber : (primary ? Vec4{0.84f, 0.90f, 0.98f, 0.92f} : Vec4{0.34f, 0.72f, 0.98f, 0.58f}));
                const Vec4 wire_col = pulsing ? renderer::ui_tint(base_col, col_green, last_pulse) : base_col;
                const f32 thick = (sel_tr ? 2.6f : (pulsing ? 2.8f : (primary ? 1.9f : 1.4f))) * sc;

                draw_rounded_ortho(poly, npts, 11.0f * z, thick, wire_col,
                                   pulsing, renderer::ui_alpha(col_green, last_pulse * 0.34f));

                const Vec2 tip = poly[npts - 1];
                const Vec2 prev_tip = poly[npts - 2];
                const f32 tlen = std::max(std::hypot(tip.x - prev_tip.x, tip.y - prev_tip.y), 1e-4f);
                const Vec2 tdir{(tip.x - prev_tip.x) / tlen, (tip.y - prev_tip.y) / tlen};
                draw_arrowhead(tip, tdir, (sel_tr || pulsing ? 10.0f : 8.5f) * z, wire_col);

                // UE5-style Circular Transition Rule Badge right on the arrow shaft!
                Vec2 rule_pt{};
                if (npts == 2) {
                    rule_pt = {(poly[0].x + poly[1].x) * 0.5f, (poly[0].y + poly[1].y) * 0.5f};
                } else if (npts == 3) {
                    rule_pt = {(poly[1].x + poly[2].x) * 0.5f, (poly[1].y + poly[2].y) * 0.5f};
                } else {
                    rule_pt = {(poly[1].x + poly[2].x) * 0.5f, (poly[1].y + poly[2].y) * 0.5f};
                }
                const f32 badge_r = (sel_tr || pulsing ? 9.5f : 8.0f) * std::clamp(z, 0.72f, 1.15f);
                const bool hov_badge = over_canvas && (std::hypot(mx - rule_pt.x, my - rule_pt.y) <= badge_r + 5.0f * sc);

                // Draw crisp circular UE5 transition rule icon (dark core + bright ring + mini chevron)
                const Vec4 b_fill = sel_tr ? Vec4{0.26f, 0.18f, 0.05f, 0.98f}
                                           : (pulsing ? Vec4{0.08f, 0.26f, 0.14f, 0.98f} : Vec4{0.075f, 0.100f, 0.150f, 0.98f});
                const Vec4 b_ring = sel_tr ? col_amber : (hov_badge ? col_cyan : wire_col);
                ui.circle_filled(rule_pt.x, rule_pt.y, badge_r, b_fill, 18);
                ui.circle_outline(rule_pt.x, rule_pt.y, badge_r, (sel_tr || hov_badge ? 1.8f : 1.3f) * sc, b_ring, 18);
                // Small crisp arrow glyph inside the rule circle
                const f32 cr = badge_r * 0.42f;
                const Vec2 bperp{-tdir.y, tdir.x};
                ui.line(rule_pt.x - tdir.x * cr + bperp.x * cr * 0.85f, rule_pt.y - tdir.y * cr + bperp.y * cr * 0.85f,
                        rule_pt.x + tdir.x * cr, rule_pt.y + tdir.y * cr, 1.5f * sc, b_ring);
                ui.line(rule_pt.x - tdir.x * cr - bperp.x * cr * 0.85f, rule_pt.y - tdir.y * cr - bperp.y * cr * 0.85f,
                        rule_pt.x + tdir.x * cr, rule_pt.y + tdir.y * cr, 1.5f * sc, b_ring);

                // Floating Condition Pill: pops cleanly on hover / select / live pulse (or always when 'Labels' is ON!)
                const std::string ctxt = format_cond_pill(r);
                const f32 pfs = 9.4f * std::clamp(z, 0.74f, 1.15f);
                const f32 pw_p = ui.measure_text(ctxt, pfs) + 14.0f * sc;
                const f32 ph_p = 18.0f * sc;
                const f32 px_p = (pill_align < 0) ? (pill_anchor.x - pw_p)
                               : ((pill_align > 0) ? pill_anchor.x : (pill_anchor.x - pw_p * 0.5f));
                const f32 py_p = pill_anchor.y - ph_p * 0.5f;
                const bool hov_p = hov_badge || (pawn_ui_.ag_show_labels && over_canvas && hit(px_p, py_p, pw_p, ph_p));

                const bool show_pill = sel_tr || hov_badge || pulsing || (pawn_ui_.ag_show_labels && primary && pawn_ui_.ag_zoom >= 0.62f);
                if (show_pill) {
                    const Vec4 p_bg = sel_tr ? Vec4{0.22f, 0.16f, 0.06f, 0.98f} : Vec4{0.065f, 0.085f, 0.125f, 0.96f};
                    const Vec4 p_bd = sel_tr ? col_amber : (hov_badge ? col_cyan : Vec4{0.34f, 0.44f, 0.60f, 0.82f});
                    ui.rect_rounded(px_p, py_p, pw_p, ph_p, ph_p * 0.5f, p_bg, p_bd, 1.1f * sc);
                    ui.text(px_p + 7.0f * sc, py_p + (ph_p - pfs) * 0.5f - 0.5f * sc, ctxt, pfs,
                            sel_tr ? col_amber : (pulsing ? col_green : Vec4{0.92f, 0.95f, 1.0f, 1.0f}));
                }
                if (hov_p && lmb_p && !clicked_item) {
                    pawn_ui_.ag_selected_trans = static_cast<int>(ri);
                    pawn_ui_.ag_selected_state = -1;
                    clicked_item = true;
                }
            }

            // ---- 2B. Green "Entry" Capsule + Golden Entry Arrow -> Idle, plus Compact "ANY" Hub ----
            if (!states.empty()) {
                const Vec4 entry_green{0.16f, 0.84f, 0.44f, 1.0f};
                const Vec4 entry_gold{1.00f, 0.76f, 0.22f, 1.0f};
                ui.rect_shadow(entry_pos.x, entry_pos.y, entry_w, entry_h, entry_h * 0.5f, 9.0f * z,
                               renderer::ui_alpha(entry_green, 0.30f));
                ui.rect_rounded(entry_pos.x, entry_pos.y, entry_w, entry_h, entry_h * 0.5f,
                                Vec4{0.055f, 0.26f, 0.14f, 0.98f}, entry_green, 1.8f * sc);
                const f32 efs = 11.4f * z;
                const f32 etw = ui.measure_text("Entry", efs);
                ui.text(entry_pos.x + (entry_w - etw) * 0.5f, entry_pos.y + (entry_h - efs) * 0.5f - 0.5f * z,
                        "Entry", efs, Vec4{0.92f, 1.0f, 0.95f, 1.0f});
                // Golden straight arrow into Idle
                const f32 ay = entry_pos.y + entry_h * 0.5f;
                const f32 ax0 = entry_pos.x + entry_w + 3.0f * z;
                const f32 ax1 = idle_scr.x - 4.0f * z;
                ui.line(ax0, ay, ax1, ay, 2.2f * sc, entry_gold);
                draw_arrowhead({ax1, ay}, {1.0f, 0.0f}, 9.0f * z, entry_gold);
            }
            {
                const bool hov_any = over_canvas && hit(any_pos.x, any_pos.y, any_w, any_h);
                ui.rect_rounded(any_pos.x, any_pos.y, any_w, any_h, any_h * 0.5f,
                                Vec4{0.12f, 0.08f, 0.20f, 0.94f}, hov_any ? col_cyan : renderer::ui_alpha(col_violet, 0.78f), 1.3f * sc);
                const f32 afs = 9.8f * z;
                const f32 atw = ui.measure_text("ANY", afs);
                ui.text(any_pos.x + (any_w - atw) * 0.5f, any_pos.y + (any_h - afs) * 0.5f - 0.5f * z, "ANY", afs, col_violet);
                const Vec2 op = state_out_port(-1);
                const bool hov_op = over_canvas && std::hypot(mx - op.x, my - op.y) <= 10.0f * sc;
                if (hov_any || hov_op || pawn_ui_.ag_wiring_from == -1) {
                    ui.circle_filled(op.x, op.y, (hov_op ? 6.0f : 4.5f) * sc, col_violet, 12);
                }
                if (hov_op && lmb_p && !clicked_item) {
                    pawn_ui_.ag_wiring_from = -1;
                    clicked_item = true;
                }
            }

            // ---- 2C. AAA State Cards (Iconic White Pose Silhouette + Gold Active Glow / Blue Rim!) ----
            const i32 act_st = anim.active_state_index();
            const f32 clip_ph = anim.active_clip_phase();
            const auto& slot_binds = anim.slot_bindings();
            const auto& all_clips = anim.clips();

            for (usize si = 0; si < states.size(); ++si) {
                auto& st = states[si];
                const Vec2 np = to_scr(st.graph_pos);
                const bool is_active = (static_cast<i32>(si) == act_st);
                const bool is_sel = (pawn_ui_.ag_selected_state == static_cast<int>(si));
                const bool hov_node = over_canvas && hit(np.x, np.y, node_w, node_h);

                const Vec2 op = state_out_port(static_cast<int>(si));
                const bool hov_op = over_canvas && std::hypot(mx - op.x, my - op.y) <= 11.0f * sc;

                const Vec4 gold_glow{1.00f, 0.74f, 0.18f, 1.0f};
                const Vec4 blue_rim{0.26f, 0.58f, 0.98f, 1.0f};
                const f32 card_r = 10.0f * z;

                // Soft outer neon halo: warm golden glow on active state, cool blue glow on inactive states!
                if (is_active) {
                    ui.rect_shadow(np.x, np.y, node_w, node_h, card_r, 15.0f * z, renderer::ui_alpha(gold_glow, 0.52f));
                } else {
                    ui.rect_shadow(np.x, np.y, node_w, node_h, card_r, 9.0f * z,
                                   renderer::ui_alpha(is_sel ? col_cyan : blue_rim, is_sel ? 0.36f : 0.22f));
                }

                const Vec4 nbg = is_active ? Vec4{0.088f, 0.100f, 0.128f, 0.98f}
                                           : (hov_node ? Vec4{0.092f, 0.120f, 0.182f, 0.98f}
                                                       : Vec4{0.068f, 0.090f, 0.138f, 0.98f});
                const Vec4 nbd = is_active ? gold_glow : (is_sel ? col_cyan : (hov_node ? Vec4{0.46f, 0.76f, 1.0f, 1.0f} : blue_rim));
                ui.rect_rounded(np.x, np.y, node_w, node_h, card_r, nbg, nbd, (is_active ? 2.3f : (is_sel ? 2.0f : 1.55f)) * sc);

                // Subtle top specular inner sheen
                ui.rect_rounded(np.x + 2.0f * z, np.y + 2.0f * z, node_w - 4.0f * z, node_h * 0.42f, card_r - 2.0f * z,
                                Vec4{1.0f, 1.0f, 1.0f, is_active ? 0.045f : 0.032f});

                // Centered crisp white pose silhouette icon
                const Vec4 icon_col = is_active ? Vec4{1.0f, 0.98f, 0.92f, 1.0f} : Vec4{0.93f, 0.96f, 1.0f, 0.96f};
                draw_pose_silhouette(np.x + node_w * 0.5f, np.y + node_h * 0.37f, 20.0f * z, st.slot, icon_col);

                // Centered clean state title (replace '_' with space for clean AAA display!)
                std::string disp_name = st.name;
                for (char& ch_n : disp_name) {
                    if (ch_n == '_') ch_n = ' ';
                }
                const f32 nfs = 12.2f * z;
                const std::string fit_n = renderer::ui_fit_label(ui, disp_name, nfs, node_w - 16.0f * z);
                const f32 ntw = ui.measure_text(fit_n, nfs);
                ui.text(np.x + (node_w - ntw) * 0.5f, np.y + node_h * 0.67f, fit_n, nfs,
                        is_active ? Vec4{1.0f, 0.96f, 0.86f, 1.0f} : Vec4{0.92f, 0.95f, 1.0f, 0.98f});

                // Subtle bottom live phase bar ONLY when active (or tiny bound-clip dot if bound)
                const i32 ci = slot_binds[static_cast<usize>(st.slot)].clip_index;
                if (is_active) {
                    const f32 bpx = np.x + 12.0f * z;
                    const f32 bpy = np.y + node_h - 6.5f * z;
                    const f32 bpw = node_w - 24.0f * z;
                    ui.rect_rounded(bpx, bpy, bpw, 3.0f * z, 1.5f * z, Vec4{1.0f, 1.0f, 1.0f, 0.10f});
                    ui.rect_rounded(bpx, bpy, std::max(4.0f * z, bpw * std::clamp(clip_ph, 0.0f, 1.0f)),
                                    3.0f * z, 1.5f * z, gold_glow);
                } else if (ci >= 0 && static_cast<usize>(ci) < all_clips.size()) {
                    // Subtle small emerald dot in top-right corner when a custom clip is bound
                    ui.circle_filled(np.x + node_w - 9.0f * z, np.y + 9.0f * z, 2.8f * z, col_green, 10);
                }

                // Clean hover-only drag-to-wire handle on right edge (zero visual clutter at rest!)
                if (hov_node || hov_op || pawn_ui_.ag_wiring_from == static_cast<int>(si)) {
                    ui.circle_filled(op.x, op.y, (hov_op ? 6.5f : 5.0f) * sc, hov_op ? gold_glow : col_cyan, 12);
                    ui.circle_outline(op.x, op.y, (hov_op ? 6.5f : 5.0f) * sc, 1.2f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.9f}, 12);
                }

                // Wire drag start OR node drag/select
                if (hov_op && lmb_p && !clicked_item) {
                    pawn_ui_.ag_wiring_from = static_cast<int>(si);
                    clicked_item = true;
                } else if (hov_node && lmb_p && !clicked_item) {
                    pawn_ui_.ag_selected_state = static_cast<int>(si);
                    pawn_ui_.ag_selected_trans = -1;
                    pawn_ui_.ag_dragging_state = static_cast<int>(si);
                    pawn_ui_.ag_drag_offset = {mx - np.x, my - np.y};
                    clicked_item = true;
                }
            }

            // Active node dragging
            if (pawn_ui_.ag_dragging_state >= 0 && static_cast<usize>(pawn_ui_.ag_dragging_state) < states.size()) {
                if (lmb_d) {
                    states[static_cast<usize>(pawn_ui_.ag_dragging_state)].graph_pos = {
                        (mx - pawn_ui_.ag_drag_offset.x - gx0 - pawn_ui_.ag_pan.x) / std::max(z, 0.1f),
                        (my - pawn_ui_.ag_drag_offset.y - gy0 - pawn_ui_.ag_pan.y) / std::max(z, 0.1f)
                    };
                    scene_dirty = true;
                } else {
                    pawn_ui_.ag_dragging_state = -1;
                }
            }

            // Active transition wire preview & drop-to-connect
            if (pawn_ui_.ag_wiring_from >= -1) {
                const Vec2 wp0 = state_out_port(pawn_ui_.ag_wiring_from);
                const Vec2 wp1{mx, my};
                draw_bezier_wire(wp0, wp1, col_amber, 2.4f * sc, 0.65f);
                if (lmb_r) {
                    for (usize si = 0; si < states.size(); ++si) {
                        const Vec2 np = to_scr(states[si].graph_pos);
                        if (hit(np.x - 10.0f * sc, np.y - 4.0f * sc, node_w + 16.0f * sc, node_h + 8.0f * sc) &&
                            static_cast<int>(si) != pawn_ui_.ag_wiring_from) {
                            gameplay::AnimTransitionRule nr{};
                            nr.from_state = pawn_ui_.ag_wiring_from;
                            nr.to_state = static_cast<i32>(si);
                            nr.condition = gameplay::AnimConditionKind::SpeedGreater;
                            nr.threshold = 0.25f;
                            nr.blend_duration = 0.16f;
                            nr.priority = 3;
                            const i32 new_i = anim.add_transition(nr);
                            if (new_i >= 0) {
                                pawn_ui_.ag_selected_trans = new_i;
                                pawn_ui_.ag_selected_state = -1;
                                scene_dirty = true;
                                toast("Added Transition -> " + states[si].name);
                            }
                            break;
                        }
                    }
                    pawn_ui_.ag_wiring_from = -2;
                }
            }

            // ---- 2C-bis. TOP-RIGHT LIVE INTERACTIVE MINIMAP ----
            if (gw > 360.0f * sc && gh > 180.0f * sc && !states.empty()) {
                ui.rect_shadow(mm_x, mm_y, mm_w, mm_h, 7.0f * sc, 8.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.45f});
                ui.rect_rounded(mm_x, mm_y, mm_w, mm_h, 7.0f * sc,
                                Vec4{0.055f, 0.075f, 0.115f, 0.94f}, Vec4{0.25f, 0.36f, 0.56f, 0.80f}, 1.1f * sc);

                f32 min_gx = states[0].graph_pos.x - 115.0f;
                f32 max_gx = states[0].graph_pos.x + 170.0f;
                f32 min_gy = states[0].graph_pos.y - 20.0f;
                f32 max_gy = states[0].graph_pos.y + 110.0f;
                for (const auto& s_m : states) {
                    min_gx = std::min(min_gx, s_m.graph_pos.x - 40.0f);
                    max_gx = std::max(max_gx, s_m.graph_pos.x + 190.0f);
                    min_gy = std::min(min_gy, s_m.graph_pos.y - 30.0f);
                    max_gy = std::max(max_gy, s_m.graph_pos.y + 120.0f);
                }
                const f32 span_x = std::max(260.0f, max_gx - min_gx);
                const f32 span_y = std::max(160.0f, max_gy - min_gy);
                const f32 mpad = 8.0f * sc;
                const f32 mscale = std::min((mm_w - mpad * 2.0f) / span_x, (mm_h - mpad * 2.0f) / span_y);
                const f32 mox = mm_x + (mm_w - span_x * mscale) * 0.5f;
                const f32 moy = mm_y + (mm_h - span_y * mscale) * 0.5f;
                auto to_mm = [&](Vec2 gp) -> Vec2 {
                    return {mox + (gp.x - min_gx) * mscale, moy + (gp.y - min_gy) * mscale};
                };

                // Primary transition lines inside minimap
                for (usize ri = 0; ri < trans.size(); ++ri) {
                    const auto& r = trans[ri];
                    if (r.from_state < 0 || r.to_state < 0) continue;
                    if (!pawn_ui_.ag_show_all_links && !is_primary_edge(r)) continue;
                    const Vec2 a = to_mm({states[static_cast<usize>(r.from_state)].graph_pos.x + 76.0f,
                                          states[static_cast<usize>(r.from_state)].graph_pos.y + 44.0f});
                    const Vec2 b = to_mm({states[static_cast<usize>(r.to_state)].graph_pos.x + 76.0f,
                                          states[static_cast<usize>(r.to_state)].graph_pos.y + 44.0f});
                    ui.line(a.x, a.y, b.x, b.y, 1.0f, Vec4{0.62f, 0.72f, 0.88f, 0.45f});
                }

                // Green Entry mini-pill
                const Vec2 emm = to_mm({states[0].graph_pos.x - 95.0f, states[0].graph_pos.y + 28.0f});
                ui.rect_rounded(emm.x, emm.y, std::max(6.0f * sc, 56.0f * mscale), std::max(3.5f * sc, 26.0f * mscale),
                                2.0f * sc, Vec4{0.16f, 0.84f, 0.44f, 0.92f});

                // State mini-cards (gold for active, blue for inactive)
                const f32 mnw = std::max(9.0f * sc, 152.0f * mscale);
                const f32 mnh = std::max(5.5f * sc, 88.0f * mscale);
                for (usize si = 0; si < states.size(); ++si) {
                    const Vec2 mp = to_mm(states[si].graph_pos);
                    const bool is_act_m = (static_cast<i32>(si) == act_st);
                    ui.rect_rounded(mp.x, mp.y, mnw, mnh, 2.0f * sc,
                                    is_act_m ? Vec4{0.58f, 0.38f, 0.08f, 0.95f} : Vec4{0.16f, 0.34f, 0.64f, 0.92f},
                                    is_act_m ? Vec4{1.0f, 0.78f, 0.22f, 1.0f} : Vec4{0.35f, 0.65f, 1.0f, 0.90f}, 0.9f);
                }

                // Live Viewport Frame Rectangle inside Minimap
                const Vec2 vp0 = to_mm({-pawn_ui_.ag_pan.x / std::max(z, 0.1f), -pawn_ui_.ag_pan.y / std::max(z, 0.1f)});
                const Vec2 vp1 = to_mm({(gw - pawn_ui_.ag_pan.x) / std::max(z, 0.1f), (gh - pawn_ui_.ag_pan.y) / std::max(z, 0.1f)});
                const f32 vx0 = std::clamp(vp0.x, mm_x + 2.0f, mm_x + mm_w - 4.0f);
                const f32 vy0 = std::clamp(vp0.y, mm_y + 2.0f, mm_y + mm_h - 4.0f);
                const f32 vx1 = std::clamp(vp1.x, vx0 + 6.0f, mm_x + mm_w - 2.0f);
                const f32 vy1 = std::clamp(vp1.y, vy0 + 6.0f, mm_y + mm_h - 2.0f);
                ui.rect_outline(vx0, vy0, vx1 - vx0, vy1 - vy0, 1.0f, Vec4{0.90f, 0.95f, 1.0f, 0.42f});

                // Click/Drag inside minimap pans the canvas smoothly!
                if (over_minimap && lmb_p) pawn_ui_.ag_minimap_drag = true;
                if (!lmb_d) pawn_ui_.ag_minimap_drag = false;
                if (pawn_ui_.ag_minimap_drag) {
                    const f32 target_gx = min_gx + (mx - mox) / std::max(mscale, 1e-4f);
                    const f32 target_gy = min_gy + (my - moy) / std::max(mscale, 1e-4f);
                    pawn_ui_.ag_pan = {gw * 0.5f - target_gx * z, gh * 0.5f - target_gy * z};
                }
            }

            // Subtle canvas footer hint
            ui.text(gx0 + 10.0f * sc, gy0 + gh - 16.0f * sc,
                    "Hover state to reveal shortcuts  |  Drag hover handle -> State to connect  |  RMB: Pan  |  Scroll: Zoom",
                    9.2f * sc, renderer::ui_alpha(col_muted, 0.78f));
            ui.pop_clip();

            // ---- 2D. LIVE CLIP SCRUBBER & DRAGGABLE ANIM NOTIFIES TRACK (Sound / VFX / Hitbox / Blueprint) ----
            {
                const f32 ny0 = gy0 + gh + 6.0f * sc;
                const f32 nw = gw;
                const f32 nh = notify_h;
                ui.rect_rounded(gx0, ny0, nw, nh, 6.0f * sc, col_bg, col_border, 1.0f * sc);
                ui.push_clip(gx0 + 2.0f, ny0 + 2.0f, nw - 4.0f, nh - 4.0f);

                const i32 act_ci = anim.active_clip_index();
                const std::string cur_clip_name = (act_ci >= 0 && static_cast<usize>(act_ci) < all_clips.size())
                    ? all_clips[static_cast<usize>(act_ci)].name : std::string("*");
                const f32 cur_clip_dur = (act_ci >= 0 && static_cast<usize>(act_ci) < all_clips.size())
                    ? all_clips[static_cast<usize>(act_ci)].duration : 1.0f;
                const f32 phase_now = anim.active_clip_phase();

                // Header bar: Clip info + Play/Pause + Quick-Drop Notify Pins at playhead
                const f32 hy = ny0 + 5.0f * sc;
                const f32 hbh = 20.0f * sc;
                f32 hx = gx0 + 8.0f * sc;
                if (pill_btn(hx, hy, 54.0f * sc, hbh, anim.preview_paused ? "> Play" : "|| Pause",
                             !anim.preview_paused, col_green, 9.4f)) {
                    anim.preview_paused = !anim.preview_paused;
                }
                hx += 59.0f * sc;
                const std::string cl_txt = std::format("NOTIFIES  |  Clip: {}  ({:.2f}s / {:.2f}s  |  {:.0f}%)",
                                                       cur_clip_name, phase_now * cur_clip_dur, cur_clip_dur, phase_now * 100.0f);
                ui.text(hx, uictx.text_y(hy, hbh, 9.8f * sc),
                        renderer::ui_fit_label(ui, cl_txt, 9.8f * sc, std::max(80.0f * sc, nw - 350.0f * sc)),
                        9.8f * sc, col_text);

                // Quick-drop notify buttons on right of header
                auto drop_notify = [&](gameplay::AnimNotifyKind kd, const char* ev_name, const char* sock) {
                    gameplay::AnimNotify nn{};
                    nn.clip_name = cur_clip_name;
                    nn.phase = std::clamp(phase_now, 0.02f, 0.98f);
                    nn.kind = kd;
                    nn.event_name = ev_name;
                    nn.param_str = sock;
                    nn.param_float = 1.0f;
                    nn.enabled = true;
                    anim.add_notify(std::move(nn));
                    pawn_ui_.selected_notify = static_cast<int>(anim.notifies().size()) - 1;
                    scene_dirty = true;
                    toast(std::format("Dropped {} Notify '{}' @ {:.0f}%", gameplay::to_string(kd), ev_name, phase_now * 100.0f));
                };
                f32 qx = gx0 + nw - 8.0f * sc;
                const f32 qbw = 62.0f * sc;
                qx -= qbw;
                if (pill_btn(qx, hy, qbw, hbh, "+ Event", false, col_violet, 9.2f)) drop_notify(gameplay::AnimNotifyKind::BlueprintEvent, "bp:Action", "");
                qx -= (qbw + 4.0f * sc);
                if (pill_btn(qx, hy, qbw, hbh, "+ Hitbox", false, col_danger, 9.2f)) drop_notify(gameplay::AnimNotifyKind::Hitbox, "HitboxOn", "RightHand");
                qx -= (qbw + 4.0f * sc);
                if (pill_btn(qx, hy, qbw, hbh, "+ VFX", false, col_cyan, 9.2f)) drop_notify(gameplay::AnimNotifyKind::Vfx, "SparkVfx", "RightHand");
                qx -= (qbw + 4.0f * sc);
                if (pill_btn(qx, hy, qbw, hbh, "+ Sound", false, col_amber, 9.2f)) drop_notify(gameplay::AnimNotifyKind::Sound, "Footstep", "RightFoot");

                // Timeline Bar with tick marks, green playhead, and draggable diamond Notify Pins
                const f32 tx0 = gx0 + 12.0f * sc;
                const f32 ty0 = ny0 + 30.0f * sc;
                const f32 tw = std::max(80.0f * sc, nw - 24.0f * sc);
                const f32 th = 34.0f * sc;
                ui.rect_rounded(tx0, ty0, tw, th, 5.0f * sc, Vec4{0.045f, 0.054f, 0.072f, 0.98f}, col_border, 1.0f * sc);

                // Tick marks at 0%, 25%, 50%, 75%, 100%
                for (int tk = 0; tk <= 4; ++tk) {
                    const f32 tf = static_cast<f32>(tk) * 0.25f;
                    const f32 lx = tx0 + tf * tw;
                    ui.line(lx, ty0 + 2.0f * sc, lx, ty0 + th - 2.0f * sc, 1.0f, Vec4{1.0f, 1.0f, 1.0f, tk == 0 || tk == 4 ? 0.16f : 0.08f});
                    if (tk < 4) {
                        ui.text(lx + 3.0f * sc, ty0 + 2.0f * sc, std::format("{}%", tk * 25), 7.8f * sc, renderer::ui_alpha(col_muted, 0.72f));
                    }
                }

                // Draw matching Notify Pins (draggable horizontally!)
                auto& notifs = anim.notifies();
                const i32 fired_ni = anim.last_fired_notify_index();
                const f32 fired_pl = anim.last_fired_notify_pulse();
                auto notify_col = [&](gameplay::AnimNotifyKind kd) -> Vec4 {
                    switch (kd) {
                    case gameplay::AnimNotifyKind::Sound:          return col_amber;
                    case gameplay::AnimNotifyKind::Vfx:            return col_cyan;
                    case gameplay::AnimNotifyKind::Hitbox:         return col_danger;
                    case gameplay::AnimNotifyKind::BlueprintEvent: return col_violet;
                    default:                                       return col_accent;
                    }
                };
                auto clip_matches = [&](const std::string& cn) -> bool {
                    if (cn == "*" || cur_clip_name == "*") return true;
                    if (cn.size() != cur_clip_name.size()) return false;
                    for (usize k = 0; k < cn.size(); ++k) {
                        if (std::tolower(static_cast<unsigned char>(cn[k])) !=
                            std::tolower(static_cast<unsigned char>(cur_clip_name[k]))) return false;
                    }
                    return true;
                };

                bool hit_any_pin = false;
                for (usize ni = 0; ni < notifs.size(); ++ni) {
                    auto& n = notifs[ni];
                    if (!clip_matches(n.clip_name)) continue;
                    const f32 px_n = tx0 + std::clamp(n.phase, 0.0f, 1.0f) * tw;
                    const f32 py_n = ty0 + th * 0.56f;
                    const bool is_sel_n = (pawn_ui_.selected_notify == static_cast<int>(ni));
                    const bool is_fired = (fired_ni == static_cast<i32>(ni) && fired_pl > 0.02f);
                    const Vec4 nc = n.enabled ? notify_col(n.kind) : col_muted;
                    const f32 rad = (is_sel_n || is_fired ? 7.0f : 5.5f) * sc;
                    const bool hov_pin = hit(px_n - rad - 3.0f * sc, py_n - rad - 3.0f * sc, (rad + 3.0f * sc) * 2.0f, (rad + 3.0f * sc) * 2.0f);

                    if (is_fired) {
                        ui.circle_filled(px_n, py_n, rad + 5.0f * sc * fired_pl, renderer::ui_alpha(col_green, 0.35f * fired_pl), 14);
                    }
                    // Pin stem + glowing diamond/circle marker
                    ui.line(px_n, ty0 + 2.0f * sc, px_n, ty0 + th - 2.0f * sc, is_sel_n ? 1.8f * sc : 1.0f * sc, renderer::ui_alpha(nc, 0.55f));
                    ui.circle_filled(px_n, py_n, rad, is_fired ? col_green : nc, 12);
                    if (is_sel_n || hov_pin) {
                        ui.rect_outline(px_n - rad - 1.5f * sc, py_n - rad - 1.5f * sc, (rad + 1.5f * sc) * 2.0f, (rad + 1.5f * sc) * 2.0f,
                                        1.4f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.92f});
                        const std::string tag = std::format("{} ({:.0f}%)", n.event_name, n.phase * 100.0f);
                        const f32 tw_t = ui.measure_text(tag, 8.6f * sc);
                        const f32 lx_t = std::clamp(px_n - tw_t * 0.5f, tx0 + 2.0f * sc, tx0 + tw - tw_t - 2.0f * sc);
                        ui.text(lx_t, ty0 + 2.0f * sc, tag, 8.6f * sc, nc);
                    }
                    if (hov_pin && lmb_p && !hit_any_pin) {
                        pawn_ui_.selected_notify = static_cast<int>(ni);
                        pawn_ui_.ag_dragging_notify = static_cast<int>(ni);
                        hit_any_pin = true;
                    }
                }

                // Dragging a Notify Pin smoothly updates its exact phase [0..1]
                if (pawn_ui_.ag_dragging_notify >= 0 && static_cast<usize>(pawn_ui_.ag_dragging_notify) < notifs.size()) {
                    if (lmb_d) {
                        notifs[static_cast<usize>(pawn_ui_.ag_dragging_notify)].phase =
                            std::clamp((mx - tx0) / std::max(tw, 1.0f), 0.0f, 1.0f);
                        scene_dirty = true;
                    } else {
                        pawn_ui_.ag_dragging_notify = -1;
                    }
                } else if (hit(tx0, ty0, tw, th) && lmb_p && !hit_any_pin) {
                    pawn_ui_.ag_scrubbing_playhead = true;
                    anim.preview_paused = true;
                }
                if (!lmb_d) pawn_ui_.ag_scrubbing_playhead = false;
                if (pawn_ui_.ag_scrubbing_playhead) {
                    const f32 sp = std::clamp((mx - tx0) / std::max(tw, 1.0f), 0.0f, 1.0f);
                    anim.scrub_active_phase(sp);
                }

                // Live Green Playhead Needle
                const f32 ph_x = tx0 + std::clamp(anim.active_clip_phase(), 0.0f, 1.0f) * tw;
                ui.line(ph_x, ty0, ph_x, ty0 + th, 2.2f * sc, col_green);
                ui.circle_filled(ph_x, ty0 + 3.0f * sc, 4.0f * sc, col_green, 10);

                // Bottom Inline Selected Notify Editor Strip (zero tab switching!)
                const f32 ey = ty0 + th + 6.0f * sc;
                const f32 eh = 22.0f * sc;
                if (pawn_ui_.selected_notify >= 0 && static_cast<usize>(pawn_ui_.selected_notify) < notifs.size()) {
                    auto& sn = notifs[static_cast<usize>(pawn_ui_.selected_notify)];
                    f32 ex = gx0 + 12.0f * sc;
                    // Kind cycle
                    if (pill_btn(ex, ey, 78.0f * sc, eh, gameplay::to_string(sn.kind), true, notify_col(sn.kind), 9.4f)) {
                        const int nk = static_cast<int>(gameplay::AnimNotifyKind::Count);
                        sn.kind = static_cast<gameplay::AnimNotifyKind>((static_cast<int>(sn.kind) + 1) % nk);
                        scene_dirty = true;
                    }
                    ex += 83.0f * sc;
                    // Event preset cycle
                    static constexpr const char* kEvPresets[] = {
                        "Footstep", "Whoosh", "HitboxOn", "HitboxOff", "SparkVfx", "DustVfx", "bp:Action", "bp:ComboWindow"
                    };
                    if (pill_btn(ex, ey, 114.0f * sc, eh, sn.event_name, false, col_accent, 9.4f)) {
                        int cur_pi = 0;
                        for (int pi = 0; pi < 8; ++pi) {
                            if (sn.event_name == kEvPresets[pi]) { cur_pi = pi; break; }
                        }
                        sn.event_name = kEvPresets[(cur_pi + 1) % 8];
                        scene_dirty = true;
                    }
                    ex += 119.0f * sc;
                    // Socket cycle
                    static constexpr const char* kSockPresets[] = {"", "RightHand", "LeftHand", "RightFoot", "LeftFoot", "Head", "WeaponR"};
                    const std::string sock_lbl = sn.param_str.empty() ? "Socket: Root" : ("Sock: " + sn.param_str);
                    if (pill_btn(ex, ey, 106.0f * sc, eh, sock_lbl, false, col_cyan, 9.2f)) {
                        int cur_si = 0;
                        for (int si = 0; si < 7; ++si) {
                            if (sn.param_str == kSockPresets[si]) { cur_si = si; break; }
                        }
                        sn.param_str = kSockPresets[(cur_si + 1) % 7];
                        scene_dirty = true;
                    }
                    ex += 111.0f * sc;
                    // Clip scope toggle (This Clip vs All Clips "*")
                    if (pill_btn(ex, ey, 86.0f * sc, eh, sn.clip_name == "*" ? "Scope: ALL" : "Scope: Clip",
                                 sn.clip_name == "*", col_amber, 9.2f)) {
                        sn.clip_name = (sn.clip_name == "*") ? cur_clip_name : "*";
                        scene_dirty = true;
                    }
                    ex += 91.0f * sc;
                    if (pill_btn(ex, ey, 46.0f * sc, eh, sn.enabled ? "ON" : "OFF", sn.enabled, col_green, 9.2f)) {
                        sn.enabled = !sn.enabled;
                        scene_dirty = true;
                    }
                    ex += 51.0f * sc;
                    if (pill_btn(ex, ey, 50.0f * sc, eh, "Del", false, col_danger, 9.2f)) {
                        anim.remove_notify(static_cast<usize>(pawn_ui_.selected_notify));
                        pawn_ui_.selected_notify = -1;
                        scene_dirty = true;
                    }
                } else {
                    ui.text(gx0 + 12.0f * sc, uictx.text_y(ey, eh, 9.4f * sc),
                            "Click [+ Sound / + VFX / + Hitbox / + Event] to drop a Notify Pin at playhead, or drag any pin to retime.",
                            9.4f * sc, col_muted);
                }
                ui.pop_clip();
            }

            // ---- 3. Right Panel: Live 2D BlendSpace Pad + Selected State/Transition Inspector ----
            ui.rect_rounded(insp_x, body_y, insp_w, body_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(insp_x + 2.0f, body_y + 2.0f, insp_w - 4.0f, body_h - 4.0f);
            const f32 ix = insp_x + 10.0f * sc;
            const f32 iw = insp_w - 20.0f * sc;
            f32 iy = body_y + 8.0f * sc;

            // 3A. Live 2D BlendSpace Pad Header + Toggle
            ui.text(ix, iy + 2.0f * sc, "2D BLENDSPACE LIVE PAD", 10.4f * sc, col_cyan);
            if (pill_btn(ix + iw - 92.0f * sc, iy - 1.0f * sc, 92.0f * sc, 20.0f * sc,
                         pawn_ui_.ag_pad_live ? "Live Pad: ON" : "Live Pad: OFF",
                         pawn_ui_.ag_pad_live, col_green, 9.6f)) {
                pawn_ui_.ag_pad_live = !pawn_ui_.ag_pad_live;
            }
            iy += 24.0f * sc;

            // Interactive 2D Cartesian Locomotion Pad (X = Strafe L/R, Y = Back/Fwd)
            const f32 pad_sz = std::min(iw, 152.0f * sc);
            const f32 pad_x = ix + (iw - pad_sz) * 0.5f;
            const f32 pad_y = iy;
            const f32 pcx = pad_x + pad_sz * 0.5f;
            const f32 pcy = pad_y + pad_sz * 0.5f;
            const f32 prad = pad_sz * 0.45f;

            ui.rect_rounded(pad_x, pad_y, pad_sz, pad_sz, 7.0f * sc, Vec4{0.045f, 0.055f, 0.075f, 0.98f},
                            pawn_ui_.ag_pad_live ? renderer::ui_alpha(col_cyan, 0.55f) : col_border, 1.2f * sc);
            // Crosshairs & speed rings (Walk / Run / Sprint)
            ui.line(pad_x + 6.0f * sc, pcy, pad_x + pad_sz - 6.0f * sc, pcy, 1.0f, Vec4{1.0f, 1.0f, 1.0f, 0.12f});
            ui.line(pcx, pad_y + 6.0f * sc, pcx, pad_y + pad_sz - 6.0f * sc, 1.0f, Vec4{1.0f, 1.0f, 1.0f, 0.12f});
            auto draw_ring = [&](f32 r, Vec4 c) {
                constexpr int kN = 28;
                for (int k = 0; k < kN; ++k) {
                    const f32 a0 = (static_cast<f32>(k) / kN) * 6.2831853f;
                    const f32 a1 = (static_cast<f32>(k + 1) / kN) * 6.2831853f;
                    ui.line(pcx + std::cos(a0) * r, pcy + std::sin(a0) * r,
                            pcx + std::cos(a1) * r, pcy + std::sin(a1) * r, 1.0f, c);
                }
            };
            draw_ring(prad * 0.45f, Vec4{0.35f, 0.72f, 1.0f, 0.22f});
            draw_ring(prad * 0.78f, Vec4{0.25f, 0.90f, 0.55f, 0.22f});
            draw_ring(prad * 1.00f, Vec4{0.98f, 0.72f, 0.22f, 0.22f});

            // Reference labels on the pad
            ui.text(pcx - 16.0f * sc, pad_y + 3.0f * sc, "SPRINT", 8.0f * sc, col_amber);
            ui.text(pcx - 12.0f * sc, pad_y + pad_sz - 12.0f * sc, "BACK", 8.0f * sc, col_muted);
            ui.text(pad_x + 4.0f * sc, pcy - 11.0f * sc, "L", 8.5f * sc, col_muted);
            ui.text(pad_x + pad_sz - 11.0f * sc, pcy - 11.0f * sc, "R", 8.5f * sc, col_muted);

            // Pad drag interaction
            if (hit(pad_x, pad_y, pad_sz, pad_sz) && lmb_p) {
                pawn_ui_.ag_pad_dragging = true;
                pawn_ui_.ag_pad_live = true;
            }
            if (!lmb_d) pawn_ui_.ag_pad_dragging = false;
            if (pawn_ui_.ag_pad_dragging) {
                f32 nx = (mx - pcx) / std::max(prad, 1.0f);
                f32 ny = -(my - pcy) / std::max(prad, 1.0f); // up = +forward
                const f32 mag = std::hypot(nx, ny);
                if (mag > 1.0f) { nx /= mag; ny /= mag; }
                pawn_ui_.ag_pad_vec = {nx, ny};
            }

            // Puck visual
            const Vec2 puck{pcx + pawn_ui_.ag_pad_vec.x * prad, pcy - pawn_ui_.ag_pad_vec.y * prad};
            ui.line(pcx, pcy, puck.x, puck.y, 1.8f * sc, renderer::ui_alpha(col_cyan, 0.65f));
            ui.circle_filled(puck.x, puck.y, 7.0f * sc, col_cyan, 16);
            ui.circle_filled(puck.x, puck.y, 3.0f * sc, Vec4{0.05f, 0.08f, 0.12f, 1.0f}, 10);
            iy += pad_sz + 6.0f * sc;

            // Live State Toggle Chips right under the 2D Pad
            const f32 cw5 = (iw - 12.0f * sc) / 5.0f;
            if (pill_btn(ix + (cw5 + 3.0f * sc) * 0.0f, iy, cw5, 20.0f * sc, "Idle",
                         std::hypot(pawn_ui_.ag_pad_vec.x, pawn_ui_.ag_pad_vec.y) < 0.05f && pawn_ui_.ag_pad_grounded && !pawn_ui_.ag_pad_crouch, col_accent, 9.2f)) {
                pawn_ui_.ag_pad_vec = {0.0f, 0.0f};
                pawn_ui_.ag_pad_grounded = true;
                pawn_ui_.ag_pad_crouch = false;
                pawn_ui_.ag_pad_slide = false;
                pawn_ui_.ag_pad_sprint = false;
            }
            if (pill_btn(ix + (cw5 + 3.0f * sc) * 1.0f, iy, cw5, 20.0f * sc, "Air", !pawn_ui_.ag_pad_grounded, col_violet, 9.2f)) {
                pawn_ui_.ag_pad_grounded = !pawn_ui_.ag_pad_grounded;
                pawn_ui_.ag_pad_live = true;
            }
            if (pill_btn(ix + (cw5 + 3.0f * sc) * 2.0f, iy, cw5, 20.0f * sc, "Crouch", pawn_ui_.ag_pad_crouch, col_amber, 9.2f)) {
                pawn_ui_.ag_pad_crouch = !pawn_ui_.ag_pad_crouch;
                pawn_ui_.ag_pad_live = true;
            }
            if (pill_btn(ix + (cw5 + 3.0f * sc) * 3.0f, iy, cw5, 20.0f * sc, "Sprint", pawn_ui_.ag_pad_sprint, col_green, 9.2f)) {
                pawn_ui_.ag_pad_sprint = !pawn_ui_.ag_pad_sprint;
                if (pawn_ui_.ag_pad_sprint && std::hypot(pawn_ui_.ag_pad_vec.x, pawn_ui_.ag_pad_vec.y) < 0.2f) {
                    pawn_ui_.ag_pad_vec = {0.0f, 0.92f};
                }
                pawn_ui_.ag_pad_live = true;
            }
            if (pill_btn(ix + (cw5 + 3.0f * sc) * 4.0f, iy, cw5, 20.0f * sc, "Aim", pawn_ui_.ag_pad_aim, col_cyan, 9.2f)) {
                pawn_ui_.ag_pad_aim = !pawn_ui_.ag_pad_aim;
                pawn_ui_.ag_pad_live = true;
            }
            iy += 24.0f * sc;
            // Live Upper-Body Action Layer Tester (fires layered on top of full-body locomotion!)
            ui.text(ix, iy, "UPPER-BODY LAYER TEST", 9.0f * sc, col_violet);
            iy += 14.0f * sc;
            const f32 cw4 = (iw - 9.0f * sc) / 4.0f;
            struct UbBtn { const char* lbl; gameplay::AnimSlot slot; };
            static constexpr UbBtn kUb[4] = {
                {"Reload",   gameplay::AnimSlot::Reload},
                {"Shoot",    gameplay::AnimSlot::Shoot},
                {"Interact", gameplay::AnimSlot::Interact},
                {"Melee",    gameplay::AnimSlot::Melee},
            };
            for (int ui_b = 0; ui_b < 4; ++ui_b) {
                if (pill_btn(ix + (cw4 + 3.0f * sc) * static_cast<f32>(ui_b), iy, cw4, 19.0f * sc,
                             kUb[ui_b].lbl, false, col_violet, 9.0f)) {
                    anim.trigger_upper_body_action(kUb[ui_b].slot, 0.10f, 1.0f);
                }
            }
            iy += 23.0f * sc;
            ui.text(ix, iy, std::format("Speed: {:.1f} m/s  |  State: {}",
                                        pawn_sys_.state.horizontal_speed, pawn_sys_.state.active_state_name),
                    9.6f * sc, col_muted);
            iy += 18.0f * sc;
            ui.rect(ix, iy, iw, 1.0f * sc, col_border);
            iy += 8.0f * sc;

            // 3B. Context Inspector: Selected Transition OR Selected State
            if (pawn_ui_.ag_selected_trans >= 0 && static_cast<usize>(pawn_ui_.ag_selected_trans) < trans.size()) {
                auto& tr = trans[static_cast<usize>(pawn_ui_.ag_selected_trans)];
                const std::string from_n = (tr.from_state == -1) ? "ANY STATE"
                    : ((tr.from_state >= 0 && static_cast<usize>(tr.from_state) < states.size()) ? states[static_cast<usize>(tr.from_state)].name : "?");
                const std::string to_n = (tr.to_state >= 0 && static_cast<usize>(tr.to_state) < states.size())
                    ? states[static_cast<usize>(tr.to_state)].name : "?";
                ui.text(ix, iy, "TRANSITION INSPECTOR", 10.4f * sc, col_amber);
                iy += 17.0f * sc;
                ui.text(ix, iy, std::format("{}  ->  {}", from_n, to_n), 11.2f * sc, col_text);
                iy += 20.0f * sc;

                // Condition cycle buttons
                ui.text(ix, iy + 3.0f * sc, "Condition:", 10.0f * sc, col_muted);
                const f32 cbx = ix + 68.0f * sc;
                const f32 cbw = iw - 68.0f * sc;
                if (pill_btn(cbx, iy, 22.0f * sc, 22.0f * sc, "<", false, col_accent, 10.5f)) {
                    const int n = static_cast<int>(gameplay::AnimConditionKind::Count);
                    tr.condition = static_cast<gameplay::AnimConditionKind>((static_cast<int>(tr.condition) + n - 1) % n);
                    scene_dirty = true;
                }
                ui.rect_rounded(cbx + 24.0f * sc, iy, cbw - 48.0f * sc, 22.0f * sc, 4.0f * sc, col_card, col_border, 1.0f * sc);
                ui.text(cbx + 30.0f * sc, uictx.text_y(iy, 22.0f * sc, 10.2f * sc),
                        gameplay::to_string(tr.condition), 10.2f * sc, col_text);
                if (pill_btn(cbx + cbw - 22.0f * sc, iy, 22.0f * sc, 22.0f * sc, ">", false, col_accent, 10.5f)) {
                    const int n = static_cast<int>(gameplay::AnimConditionKind::Count);
                    tr.condition = static_cast<gameplay::AnimConditionKind>((static_cast<int>(tr.condition) + 1) % n);
                    scene_dirty = true;
                }
                iy += 27.0f * sc;

                if (tr.condition == gameplay::AnimConditionKind::SpeedGreater || tr.condition == gameplay::AnimConditionKind::SpeedLess) {
                    if (slider_row(9601, ix, iy, iw, 21.0f * sc, "Speed Threshold", tr.threshold, 0.0f, 10.0f, col_amber, "%.2f m/s")) {
                        scene_dirty = true;
                    }
                    iy += 25.0f * sc;
                }
                if (slider_row(9602, ix, iy, iw, 21.0f * sc, "Blend Duration", tr.blend_duration, 0.02f, 1.00f, col_cyan, "%.2f s")) {
                    scene_dirty = true;
                }
                iy += 26.0f * sc;

                // Negate + Priority row
                const f32 half_w = (iw - 6.0f * sc) * 0.5f;
                if (pill_btn(ix, iy, half_w, 22.0f * sc, tr.negate ? "Negate (NOT): ON" : "Negate (NOT): OFF",
                             tr.negate, col_amber, 9.8f)) {
                    tr.negate = !tr.negate;
                    scene_dirty = true;
                }
                const f32 px_pr = ix + half_w + 6.0f * sc;
                if (pill_btn(px_pr, iy, 24.0f * sc, 22.0f * sc, "-", false, col_muted, 10.5f)) {
                    tr.priority = std::max(-10, tr.priority - 1);
                    scene_dirty = true;
                }
                ui.rect_rounded(px_pr + 26.0f * sc, iy, half_w - 52.0f * sc, 22.0f * sc, 4.0f * sc, col_card, col_border, 1.0f * sc);
                ui.text(px_pr + 32.0f * sc, uictx.text_y(iy, 22.0f * sc, 9.8f * sc),
                        std::format("Prio: {}", tr.priority), 9.8f * sc, col_text);
                if (pill_btn(px_pr + half_w - 24.0f * sc, iy, 24.0f * sc, 22.0f * sc, "+", false, col_muted, 10.5f)) {
                    tr.priority = std::min(20, tr.priority + 1);
                    scene_dirty = true;
                }
                iy += 28.0f * sc;

                if (pill_btn(ix, iy, iw, 24.0f * sc, "Delete Transition", false, col_danger, 10.2f)) {
                    if (anim.remove_transition(pawn_ui_.ag_selected_trans)) {
                        pawn_ui_.ag_selected_trans = -1;
                        scene_dirty = true;
                    }
                }
            } else if (pawn_ui_.ag_selected_state >= 0 && static_cast<usize>(pawn_ui_.ag_selected_state) < states.size()) {
                auto& st = states[static_cast<usize>(pawn_ui_.ag_selected_state)];
                ui.text(ix, iy, "STATE NODE INSPECTOR", 10.4f * sc, col_cyan);
                iy += 17.0f * sc;
                ui.text(ix, iy, st.name, 12.2f * sc, col_text);
                iy += 21.0f * sc;

                // AnimSlot selector
                ui.text(ix, iy + 3.0f * sc, "Anim Slot:", 10.0f * sc, col_muted);
                const f32 sbx = ix + 68.0f * sc;
                const f32 sbw = iw - 68.0f * sc;
                if (pill_btn(sbx, iy, 22.0f * sc, 22.0f * sc, "<", false, col_accent, 10.5f)) {
                    const int n = static_cast<int>(gameplay::kAnimSlotCount);
                    st.slot = static_cast<gameplay::AnimSlot>((static_cast<int>(st.slot) + n - 1) % n);
                    scene_dirty = true;
                }
                ui.rect_rounded(sbx + 24.0f * sc, iy, sbw - 48.0f * sc, 22.0f * sc, 4.0f * sc, col_card, col_border, 1.0f * sc);
                ui.text(sbx + 30.0f * sc, uictx.text_y(iy, 22.0f * sc, 10.2f * sc),
                        gameplay::to_string(st.slot), 10.2f * sc, col_cyan);
                if (pill_btn(sbx + sbw - 22.0f * sc, iy, 22.0f * sc, 22.0f * sc, ">", false, col_accent, 10.5f)) {
                    const int n = static_cast<int>(gameplay::kAnimSlotCount);
                    st.slot = static_cast<gameplay::AnimSlot>((static_cast<int>(st.slot) + 1) % n);
                    scene_dirty = true;
                }
                iy += 27.0f * sc;

                if (slider_row(9610, ix, iy, iw, 21.0f * sc, "Speed Scale", st.speed_scale, 0.20f, 2.50f, col_accent, "%.2fx")) {
                    scene_dirty = true;
                }
                iy += 25.0f * sc;
                if (st.scale_by_velocity) {
                    if (slider_row(9611, ix, iy, iw, 21.0f * sc, "Ref Speed", st.reference_speed, 0.5f, 10.0f, col_green, "%.2f m/s")) {
                        scene_dirty = true;
                    }
                    iy += 25.0f * sc;
                }

                const f32 bw3 = (iw - 8.0f * sc) / 3.0f;
                if (pill_btn(ix, iy, bw3, 21.0f * sc, st.loop ? "Loop: ON" : "Loop: OFF", st.loop, col_green, 9.6f)) {
                    st.loop = !st.loop;
                    scene_dirty = true;
                }
                if (pill_btn(ix + bw3 + 4.0f * sc, iy, bw3, 21.0f * sc, st.scale_by_velocity ? "VelSync: ON" : "VelSync: OFF",
                             st.scale_by_velocity, col_cyan, 9.4f)) {
                    st.scale_by_velocity = !st.scale_by_velocity;
                    scene_dirty = true;
                }
                if (pill_btn(ix + (bw3 + 4.0f * sc) * 2.0f, iy, bw3, 21.0f * sc, st.emit_footsteps ? "Steps: ON" : "Steps: OFF",
                             st.emit_footsteps, col_amber, 9.4f)) {
                    st.emit_footsteps = !st.emit_footsteps;
                    scene_dirty = true;
                }
                iy += 27.0f * sc;

                // Force-preview this state live OR Delete state
                const f32 half_w = (iw - 6.0f * sc) * 0.5f;
                if (pill_btn(ix, iy, half_w, 24.0f * sc, "> Test State", true, col_green, 10.2f)) {
                    pawn_ui_.ag_pad_live = false;
                    anim.transition_to_state(st.name, 0.16f);
                }
                if (states.size() > 1 && pill_btn(ix + half_w + 6.0f * sc, iy, half_w, 24.0f * sc, "Delete State", false, col_danger, 10.2f)) {
                    if (anim.remove_state(pawn_ui_.ag_selected_state)) {
                        pawn_ui_.ag_selected_state = 0;
                        scene_dirty = true;
                    }
                }
            } else {
                ui.text(ix, iy, "Select any State Node or Transition Arrow", 10.2f * sc, col_muted);
                ui.text(ix, iy + 16.0f * sc, "to inspect and customize its rules.", 10.2f * sc, col_muted);
            }
            ui.pop_clip();
        }
