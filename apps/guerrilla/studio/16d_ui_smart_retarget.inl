        // =====================================================================
        // TAB 6: HYPER-SMART RETARGET STUDIO
        // Universal Cross-Rig Engine: Mixamo | UE4 | UE5 Manny/Quinn | 3ds Max Biped & CAT |
        // Maya HumanIK & AdvSkeleton | Blender Rigify | DAZ3D | CC3/4 | VRM/Unity | Custom Spatial
        // Supports BOTH No-IK (Pure World-Space FK) & Baked 2-Bone Limb IK (Feet / Full-Body / Hands)!
        // =====================================================================
        else if (pawn_ui_.active_tab == 6) {
            auto& anim = pawn_sys_.animator;
            auto& cfg = anim.smart_retarget_settings();
            const auto& rep = anim.last_retarget_report();

            const f32 col_l_w = std::clamp(cw * 0.50f, 320.0f * sc, 510.0f * sc);
            const f32 col_r_x = cx + col_l_w + 10.0f * sc;
            const f32 col_r_w = std::max(240.0f * sc, cw - col_l_w - 10.0f * sc);

            // ---- LEFT COLUMN: Workflow + Ecosystem Diagnostics + IK/No-IK Solver + Live Trims ----
            ui.rect_rounded(cx, body_y, col_l_w, body_h, 7.0f * sc, col_bg, col_border, 1.0f * sc);
            if (hit(cx, body_y, col_l_w, body_h) && std::abs(input.wheel_delta()) > 1e-4f) {
                pawn_ui_.retarget_left_scroll = std::max(0.0f, pawn_ui_.retarget_left_scroll - input.wheel_delta() * 42.0f * sc);
            }
            ui.push_clip(cx + 2.0f * sc, body_y + 2.0f * sc, col_l_w - 4.0f * sc, body_h - 4.0f * sc);
            const f32 ly_start = body_y + 10.0f * sc - pawn_ui_.retarget_left_scroll;
            f32 ly = ly_start;
            const f32 lx = cx + 10.0f * sc;
            const f32 lw = col_l_w - 22.0f * sc;

            ui.text(lx, ly, "HYPER-SMART RETARGET  (UE4/5 | MAX | MAYA | RIGIFY | MIXAMO | ALL)", 10.8f * sc, col_cyan);
            ly += 20.0f * sc;

            // Diagnostics Status Card
            const f32 card_h = rep.valid ? 110.0f * sc : 82.0f * sc;
            const u32 bone_cnt = anim.has_character() ? anim.detected_humanoid_bone_count() : 0u;
            const Vec4 status_col = !anim.has_character() ? col_muted : (bone_cnt >= 14u ? col_green : col_amber);
            ui.rect_rounded(lx, ly, lw, card_h, 6.0f * sc, col_card, renderer::ui_alpha(status_col, 0.55f), 1.2f * sc);

            if (anim.has_character()) {
                f32 cur_arm_deg = 0.0f;
                const std::string cur_pose = anim.detect_bind_pose_label(&cur_arm_deg);
                const char* dst_eco_str = gameplay::to_string(anim.detected_rig_ecosystem());

                ui.text(lx + 10.0f * sc, ly + 7.0f * sc,
                        renderer::ui_fit_label(ui, "Target: " + anim.character_name(), 11.8f * sc, lw - 115.0f * sc),
                        11.8f * sc, col_text);
                // Bind-pose pill badge
                const std::string pose_badge = std::format("{} ({:+.0f}d)", cur_pose, cur_arm_deg);
                const f32 pb_w = ui.measure_text(pose_badge, 9.6f * sc) + 14.0f * sc;
                const Vec4 pb_col = (cur_pose == "T-Pose") ? col_amber : col_cyan;
                ui.rect_rounded(lx + lw - pb_w - 8.0f * sc, ly + 6.0f * sc, pb_w, 19.0f * sc, 5.0f * sc,
                                renderer::ui_alpha(pb_col, 0.22f), pb_col, 1.0f * sc);
                ui.text(lx + lw - pb_w - 1.0f * sc, uictx.text_y(ly + 6.0f * sc, 19.0f * sc, 9.6f * sc),
                        pose_badge, 9.6f * sc, pb_col);

                ui.text(lx + 10.0f * sc, ly + 28.0f * sc,
                        renderer::ui_fit_label(
                            ui,
                            std::format("Rig: {}   |   Bones: {}/22   |   Clips: {}",
                                        dst_eco_str, bone_cnt, anim.clips().size()),
                            10.2f * sc, lw - 20.0f * sc),
                        10.2f * sc, status_col);

                if (rep.valid) {
                    ui.text(lx + 10.0f * sc, ly + 47.0f * sc,
                            renderer::ui_fit_label(
                                ui,
                                std::format("Route: {} ({}) -> {} ({}) | Face {:.0f}d",
                                            gameplay::to_string(rep.src_ecosystem), rep.src_pose_label,
                                            gameplay::to_string(rep.dst_ecosystem), rep.dst_pose_label,
                                            rep.facing_delta_deg),
                                9.6f * sc, lw - 20.0f * sc),
                            9.6f * sc, col_cyan);
                    ui.text(lx + 10.0f * sc, ly + 65.0f * sc,
                            renderer::ui_fit_label(
                                ui,
                                std::format("Mapped: {} body + {} fingers | Skipped {} IK/twist helpers",
                                            rep.mapped_body_bones, rep.mapped_fingers, rep.skipped_helper_bones),
                                9.5f * sc, lw - 20.0f * sc),
                            9.5f * sc, col_green);
                    ui.text(lx + 10.0f * sc, ly + 83.0f * sc,
                            renderer::ui_fit_label(
                                ui,
                                std::format("Solver: {} ({} IK keys) | Hip {:.2f}x | {} clips",
                                            gameplay::to_string(rep.used_ik_mode), rep.ik_solved_keys,
                                            rep.hip_scale, rep.clips_retargeted),
                                9.5f * sc, lw - 20.0f * sc),
                            9.5f * sc, col_muted);
                } else {
                    ui.text(lx + 10.0f * sc, ly + 48.0f * sc,
                            anim.clips().empty()
                                ? "0 animations bound -> Click button #2 below to animate in 1 click!"
                                : "Ready to swap character or retarget from UE4/UE5/Max/Maya/Mixamo.",
                            9.8f * sc, anim.clips().empty() ? col_amber : col_muted);
                }
            } else {
                ui.text(lx + 10.0f * sc, ly + 12.0f * sc, "No Character Loaded Yet", 12.0f * sc, col_text);
                ui.text(lx + 10.0f * sc, ly + 36.0f * sc,
                        "Supports Mixamo, UE4/UE5, 3ds Max Biped/CAT, Maya, Rigify, DAZ, CC, VRM.", 9.8f * sc, col_muted);
                ui.text(lx + 10.0f * sc, ly + 54.0f * sc,
                        "Load any .glb / .gltf / .fbx character below to start.", 9.8f * sc, col_muted);
            }
            ly += card_h + 10.0f * sc;

            // ---- 1-CLICK SMART WORKFLOW ACTIONS ----
            ui.text(lx, ly, "1-CLICK UNIVERSAL WORKFLOW", 10.4f * sc, col_muted);
            ly += 17.0f * sc;

            if (pill_btn(lx, ly, lw, 33.0f * sc,
                         anim.has_character() && !anim.clips().empty()
                             ? "1. Smart Swap Character (.glb / .fbx) — Keep All TPS Anims"
                             : "1. Load Any Character (.glb / .fbx) & Auto-Apply TPS Pack",
                         true, col_green, 11.2f)) {
                const auto files = open_model_files_dialog();
                if (!files.empty()) {
                    const bool had_clips = anim.has_character() && !anim.clips().empty();
                    if (load_pawn_character_file(files[0], world, /*keep_existing_anims=*/had_clips)) {
                        if (!had_clips && anim.clips().empty()) {
                            (void)retarget_tps_pack_to_current_character(world);
                        }
                    }
                }
            }
            ly += 37.0f * sc;

            if (pill_btn(lx, ly, lw, 31.0f * sc,
                         "2. Auto-Apply TPS Hero + Pistol Pack -> Current Character",
                         anim.has_character() && anim.clips().empty(), col_cyan, 11.0f)) {
                (void)retarget_tps_pack_to_current_character(world);
            }
            ly += 35.0f * sc;

            if (pill_btn(lx, ly, lw, 27.0f * sc,
                         "3. Import & Retarget External Anim (.glb / .fbx — Any Rig)",
                         false, col_violet, 10.6f)) {
                if (!anim.has_character()) {
                    toast("Load a character first before importing external animations.");
                } else {
                    const auto files = open_model_files_dialog();
                    i32 total_imp = 0;
                    for (const auto& f : files) {
                        std::string err;
                        total_imp += anim.import_animations_from_glb(f, gameplay::AnimSlot::Count, &err);
                    }
                    if (total_imp > 0) {
                        toast(std::format("Hyper-Smart Retargeted {} clip(s) onto '{}'!", total_imp, anim.character_name()));
                    } else if (!files.empty()) {
                        toast("No compatible animations found in selected file.");
                    }
                }
            }
            ly += 35.0f * sc;

            // ---- HYPER-SMART IK / NO-IK SOLVER MODE ----
            ui.text(lx, ly, "RETARGET SOLVER MODE  (IK vs NO-IK — LIVE RE-BAKE)", 10.4f * sc, col_cyan);
            ly += 17.0f * sc;

            struct IkBtn { const char* lbl; gameplay::RetargetIkMode mode; const char* tip; };
            static constexpr IkBtn kIkModes[] = {
                {"No-IK (FK)", gameplay::RetargetIkMode::NoIK,       "Pure World-Space FK rotation transfer (fastest, zero IK pull)"},
                {"Feet IK",    gameplay::RetargetIkMode::FeetIK,     "2-Bone Feet IK locks stride & prevents floor sinking on different leg ratios"},
                {"Full IK",    gameplay::RetargetIkMode::FullBodyIK, "UE5-style Full-Body IK: solves Feet + Hands for different body proportions"},
                {"Hands IK",   gameplay::RetargetIkMode::HandsOnly,  "2-Bone Hands IK only (keeps weapon/chest reach while legs stay pure FK)"},
            };
            const f32 iw4 = (lw - 12.0f * sc) / 4.0f;
            for (int mi = 0; mi < 4; ++mi) {
                const bool act = (cfg.ik_mode == kIkModes[mi].mode);
                const f32 bx = lx + static_cast<f32>(mi) * (iw4 + 4.0f * sc);
                if (pill_btn(bx, ly, iw4, 26.0f * sc, kIkModes[mi].lbl, act, col_cyan, 10.2f)) {
                    cfg.ik_mode = kIkModes[mi].mode;
                    if (anim.can_reapply_smart_retarget()) {
                        const i32 n = anim.reapply_smart_retarget();
                        toast(std::format("Retarget Solver -> {} ({} clips re-baked)", gameplay::to_string(cfg.ik_mode), n));
                    }
                }
                if (hit(bx, ly, iw4, 26.0f * sc)) uictx.set_tooltip(kIkModes[mi].tip);
            }
            ly += 31.0f * sc;

            bool ik_dirty = false;
            if (cfg.ik_mode == gameplay::RetargetIkMode::FeetIK || cfg.ik_mode == gameplay::RetargetIkMode::FullBodyIK) {
                ik_dirty |= slider_row(9820, lx, ly, lw, 23.0f * sc, "Feet IK Blend", cfg.ik_feet_weight, 0.0f, 1.0f, col_cyan, "%.2f");
                ly += 27.0f * sc;
            }
            if (cfg.ik_mode == gameplay::RetargetIkMode::FullBodyIK || cfg.ik_mode == gameplay::RetargetIkMode::HandsOnly) {
                ik_dirty |= slider_row(9821, lx, ly, lw, 23.0f * sc, "Hands IK Blend", cfg.ik_hands_weight, 0.0f, 1.0f, col_violet, "%.2f");
                ly += 27.0f * sc;
            }
            ik_dirty |= slider_row(9822, lx, ly, lw, 23.0f * sc, "Stride Scale", cfg.stride_scale, 0.50f, 1.50f, col_green, "%.2fx");
            ly += 28.0f * sc;

            const f32 bw2 = (lw - 6.0f * sc) * 0.5f;
            if (pill_btn(lx, ly, bw2, 24.0f * sc,
                         cfg.ground_lock_feet ? "Ground Lock Feet: ON" : "Ground Lock Feet: OFF",
                         cfg.ground_lock_feet, col_green, 10.0f)) {
                cfg.ground_lock_feet = !cfg.ground_lock_feet;
                ik_dirty = true;
            }
            if (pill_btn(lx + bw2 + 6.0f * sc, ly, bw2, 24.0f * sc,
                         cfg.retarget_fingers ? "30 Fingers Map: ON" : "30 Fingers Map: OFF",
                         cfg.retarget_fingers, col_accent, 10.0f)) {
                cfg.retarget_fingers = !cfg.retarget_fingers;
                ik_dirty = true;
            }
            ly += 29.0f * sc;

            // ---- AUTO BIND-POSE & AXIS CALIBRATION ----
            ui.text(lx, ly, "AUTO BIND-POSE & AXIS CALIBRATION", 10.4f * sc, col_muted);
            ly += 17.0f * sc;

            if (pill_btn(lx, ly, bw2, 25.0f * sc,
                         cfg.auto_bind_pose_align ? "A <-> T Pose Align: ON" : "A <-> T Pose Align: OFF",
                         cfg.auto_bind_pose_align, col_cyan, 10.2f)) {
                cfg.auto_bind_pose_align = !cfg.auto_bind_pose_align;
                ik_dirty = true;
            }
            if (pill_btn(lx + bw2 + 6.0f * sc, ly, bw2, 25.0f * sc,
                         cfg.auto_facing_align ? "Auto Facing Align: ON" : "Auto Facing Align: OFF",
                         cfg.auto_facing_align, col_accent, 10.2f)) {
                cfg.auto_facing_align = !cfg.auto_facing_align;
                ik_dirty = true;
            }
            ly += 30.0f * sc;

            ik_dirty |= slider_row(9810, lx, ly, lw, 23.0f * sc, "Max Limb Align", cfg.max_limb_align_deg, 15.0f, 95.0f, col_cyan, "%.0f deg");
            ly += 28.0f * sc;

            if (ik_dirty && anim.can_reapply_smart_retarget()) {
                (void)anim.reapply_smart_retarget();
            }

            if (pill_btn(lx, ly, lw, 25.0f * sc,
                         anim.can_reapply_smart_retarget() ? "Re-Bake Smart Retarget Now" : "Re-Bake (Retarget a clip first)",
                         false, col_amber, 10.4f)) {
                const i32 n = anim.reapply_smart_retarget();
                if (n > 0) {
                    toast(std::format("Re-baked {} clips ({})!", n, gameplay::to_string(cfg.ik_mode)));
                } else {
                    toast("Click button #2 above to Smart-Retarget the TPS pack onto this character first.");
                }
            }
            ly += 33.0f * sc;

            // ---- LIVE REAL-TIME FINE-TUNE TRIMS ----
            ui.text(lx, ly, "LIVE POST-RETARGET TRIMS  (INSTANT VIEWPORT)", 10.4f * sc, col_muted);
            ly += 17.0f * sc;

            slider_row(9811, lx, ly, lw, 23.0f * sc, "Arm Drop / Spread", cfg.arm_drop_trim_deg, -45.0f, 45.0f, col_green, "%+.1f deg");
            ly += 27.0f * sc;
            slider_row(9812, lx, ly, lw, 23.0f * sc, "Spine Pitch Trim", cfg.spine_pitch_trim_deg, -25.0f, 25.0f, col_accent, "%+.1f deg");
            ly += 27.0f * sc;
            slider_row(9813, lx, ly, lw, 23.0f * sc, "Hips Ground Offset", cfg.hips_height_trim_m, -0.25f, 0.25f, col_amber, "%+.2f m");
            ly += 28.0f * sc;

            if (pill_btn(lx, ly, lw, 23.0f * sc, "Reset Live Trims to Zero", false, col_muted, 10.0f)) {
                cfg.arm_drop_trim_deg = 0.0f;
                cfg.spine_pitch_trim_deg = 0.0f;
                cfg.hips_height_trim_m = 0.0f;
                toast("Smart Retarget trims reset");
            }
            ly += 31.0f * sc;

            // ---- LIVE QA PREVIEW STRIP ----
            ui.text(lx, ly, "LIVE QA PREVIEW", 10.4f * sc, col_muted);
            ly += 17.0f * sc;

            struct QaItem { const char* lbl; gameplay::AnimSlot slot; };
            static constexpr QaItem kQa[] = {
                {"Idle", gameplay::AnimSlot::Idle},
                {"Walk", gameplay::AnimSlot::Walk},
                {"Run",  gameplay::AnimSlot::Run},
                {"Jump", gameplay::AnimSlot::JumpStart},
            };
            const f32 qw = (lw - 12.0f * sc) / 4.0f;
            for (int qi = 0; qi < 4; ++qi) {
                const bool act = (pawn_ui_.preview_slot == static_cast<int>(kQa[qi].slot));
                if (pill_btn(lx + static_cast<f32>(qi) * (qw + 4.0f * sc), ly, qw, 25.0f * sc,
                             kQa[qi].lbl, act, col_green, 10.4f)) {
                    pawn_ui_.preview_slot = static_cast<int>(kQa[qi].slot);
                    anim.preview_paused = false;
                    anim.trigger_slot_override(kQa[qi].slot, 0.10f, 1.0f);
                }
            }
            ly += 30.0f * sc;
            if (anim.has_armed_set()) {
                const bool armed = anim.is_armed();
                if (pill_btn(lx, ly, lw, 25.0f * sc,
                             armed ? "Preview Stance: ARMED PISTOL  (Click to Holster)"
                                   : "Preview Stance: UNARMED  (Click to Draw Pistol)",
                             armed, col_amber, 10.4f)) {
                    pawn_sys_.set_armed(!armed);
                }
                ly += 30.0f * sc;
            }

            // ---- HYPER-SMART WEAPON SOCKET & 3D WEAPON PCA AUTO-FIT ----
            ui.text(lx, ly, "HYPER-SMART WEAPON AUTO-FIT  (ANY RIG & ANY WEAPON)", 10.4f * sc, col_amber);
            ly += 17.0f * sc;
            {
                const auto& wrep = anim.last_weapon_socket_report();
                const f32 wcard_h = pawn_weapon_analysis_.valid ? 52.0f * sc : 36.0f * sc;
                ui.rect_rounded(lx, ly, lw, wcard_h, 5.0f * sc, col_card,
                                renderer::ui_alpha(wrep.valid ? col_amber : col_border, 0.55f), 1.0f * sc);
                if (wrep.valid) {
                    ui.text(lx + 8.0f * sc, ly + 6.0f * sc,
                            renderer::ui_fit_label(
                                ui,
                                std::format("Hand: {} ({:.1f} cm) | Fwd {:.0f}% Up {:.0f}%",
                                            wrep.hand_method, wrep.hand_length_m * 100.0f,
                                            std::max(0.0f, wrep.barrel_forward_dot) * 100.0f,
                                            std::max(0.0f, wrep.slide_up_dot) * 100.0f),
                                9.4f * sc, lw - 16.0f * sc),
                            9.4f * sc, wrep.armed_pose_corrected ? col_cyan : col_green);
                } else {
                    ui.text(lx + 8.0f * sc, ly + 8.0f * sc,
                            "Load a character to auto-calibrate WeaponR & HolsterR.", 9.4f * sc, col_muted);
                }
                if (pawn_weapon_analysis_.valid) {
                    ui.text(lx + 8.0f * sc, ly + 26.0f * sc,
                            renderer::ui_fit_label(
                                ui,
                                std::format("Mesh: {} ({:.2f} m, scale {:.2f}x) — {}",
                                            pawn_weapon_analysis_.weapon_class, pawn_weapon_analysis_.length_m,
                                            pawn_weapon_analysis_.scale_applied, pawn_weapon_analysis_.method),
                                9.3f * sc, lw - 16.0f * sc),
                            9.3f * sc, col_amber);
                }
                ly += wcard_h + 6.0f * sc;

                if (pill_btn(lx, ly, bw2, 26.0f * sc, "Auto-Fit Weapon Socket", true, col_amber, 10.2f)) {
                    anim.refresh_weapon_sockets();
                    anim.resolve_sockets();
                    const auto& nr = anim.last_weapon_socket_report();
                    toast(std::format("WeaponR calibrated via {} (Fwd {:.0f}%, Up {:.0f}%)",
                                      nr.hand_method, std::max(0.0f, nr.barrel_forward_dot) * 100.0f,
                                      std::max(0.0f, nr.slide_up_dot) * 100.0f));
                }
                if (pill_btn(lx + bw2 + 6.0f * sc, ly, bw2, 26.0f * sc, "Load Custom Weapon (.glb/.fbx)", false, col_cyan, 9.8f)) {
                    const auto files = open_model_files_dialog();
                    if (!files.empty()) {
                        pawn_sys_.weapon_model_path = files[0].generic_string();
                        pawn_weapon_uploaded_.clear();
                        sync_pawn_weapon_to_gpu(world);
                        anim.refresh_weapon_sockets();
                        anim.resolve_sockets();
                        toast(std::format("Auto-Aligned '{}' ({}, {:.2f} m) -> WeaponR!",
                                          files[0].filename().string(),
                                          pawn_weapon_analysis_.weapon_class,
                                          pawn_weapon_analysis_.length_m));
                    }
                }
                ly += 31.0f * sc;
            }

            const f32 left_content_h = (ly - ly_start) + 16.0f * sc;
            const f32 left_max_scroll = std::max(0.0f, left_content_h - body_h);
            pawn_ui_.retarget_left_scroll = std::clamp(pawn_ui_.retarget_left_scroll, 0.0f, left_max_scroll);
            ui.pop_clip();

            // ---- RIGHT COLUMN: 22-BONE HUMANOID MAPPING INSPECTOR ----
            ui.rect_rounded(col_r_x, body_y, col_r_w, body_h, 7.0f * sc, col_bg, col_border, 1.0f * sc);
            if (hit(col_r_x, body_y, col_r_w, body_h) && std::abs(input.wheel_delta()) > 1e-4f) {
                pawn_ui_.retarget_bone_scroll = std::max(0.0f, pawn_ui_.retarget_bone_scroll - input.wheel_delta() * 42.0f * sc);
            }
            ui.push_clip(col_r_x + 2.0f * sc, body_y + 2.0f * sc, col_r_w - 4.0f * sc, body_h - 4.0f * sc);
            const f32 rx_i = col_r_x + 10.0f * sc;
            const f32 rw_i = col_r_w - 22.0f * sc;
            const f32 ry_hdr = body_y + 10.0f * sc;

            ui.text(rx_i, ry_hdr, "UNIVERSAL BONE MAPPER (22 JOINTS)", 10.8f * sc, renderer::kNovaStudioTheme.accent_text);
            if (anim.has_character()) {
                if (pill_btn(rx_i + rw_i - 92.0f * sc, ry_hdr - 3.0f * sc, 92.0f * sc, 21.0f * sc,
                             "Auto-Detect", false, col_cyan, 9.6f)) {
                    anim.redetect_humanoid_bones();
                    if (anim.can_reapply_smart_retarget()) (void)anim.reapply_smart_retarget();
                    toast(std::format("Auto-Detected {} ({}/22 bones)!",
                                      gameplay::to_string(anim.detected_rig_ecosystem()),
                                      anim.detected_humanoid_bone_count()));
                }
            }
            ui.text(rx_i, ry_hdr + 18.0f * sc,
                    "Auto-filters IK/Twist helpers. Use < / > to override any custom joint.",
                    9.3f * sc, col_muted);

            const f32 list_y0 = ry_hdr + 38.0f * sc;
            const f32 list_h = std::max(60.0f * sc, body_y + body_h - list_y0 - 6.0f * sc);
            ui.push_clip(col_r_x + 4.0f * sc, list_y0, col_r_w - 8.0f * sc, list_h);

            const auto& nodes = anim.model().nodes;
            const i32 node_cnt = static_cast<i32>(nodes.size());
            const f32 row_h = 25.0f * sc;
            f32 ry = list_y0 - pawn_ui_.retarget_bone_scroll;

            for (usize bi = 1; bi < gameplay::kHumanoidBoneCount; ++bi) {
                const auto hb = static_cast<gameplay::HumanoidBone>(bi);
                const i32 mapped = anim.has_character() ? anim.humanoid_node(hb) : -1;
                if (ry + row_h >= list_y0 - 4.0f * sc && ry <= list_y0 + list_h + 4.0f * sc) {
                    const bool ok_b = (mapped >= 0 && mapped < node_cnt);
                    ui.rect_rounded(rx_i, ry, rw_i, row_h - 2.0f * sc, 4.0f * sc, col_card,
                                    ok_b ? renderer::ui_alpha(col_green, 0.35f) : renderer::ui_alpha(col_danger, 0.40f), 1.0f * sc);
                    ui.rect_rounded(rx_i + 6.0f * sc, ry + 7.5f * sc, 7.0f * sc, 7.0f * sc, 3.5f * sc,
                                    ok_b ? col_green : col_danger);
                    const f32 canon_w = std::min(96.0f * sc, rw_i * 0.32f);
                    ui.text(rx_i + 18.0f * sc, uictx.text_y(ry, row_h - 2.0f * sc, 10.0f * sc),
                            gameplay::to_string(hb), 10.0f * sc, col_text);
                    const std::string node_lbl = ok_b ? nodes[static_cast<usize>(mapped)].name : "(Unmapped)";
                    const f32 ctrl_w = 54.0f * sc;
                    ui.text(rx_i + 18.0f * sc + canon_w, uictx.text_y(ry, row_h - 2.0f * sc, 9.6f * sc),
                            renderer::ui_fit_label(ui, node_lbl, 9.6f * sc, std::max(30.0f * sc, rw_i - canon_w - ctrl_w - 24.0f * sc)),
                            9.6f * sc, ok_b ? col_green : col_danger);
                    if (anim.has_character() && node_cnt > 0) {
                        const f32 bx0 = rx_i + rw_i - ctrl_w;
                        if (pill_btn(bx0, ry + 2.0f * sc, 24.0f * sc, row_h - 6.0f * sc, "<", false, col_accent, 9.6f)) {
                            const i32 next_n = (mapped <= -1) ? (node_cnt - 1) : (mapped - 1);
                            anim.set_humanoid_bone_node(hb, next_n);
                            if (anim.can_reapply_smart_retarget()) (void)anim.reapply_smart_retarget();
                        }
                        if (pill_btn(bx0 + 27.0f * sc, ry + 2.0f * sc, 24.0f * sc, row_h - 6.0f * sc, ">", false, col_accent, 9.6f)) {
                            const i32 next_n = (mapped + 1 >= node_cnt) ? -1 : (mapped + 1);
                            anim.set_humanoid_bone_node(hb, next_n);
                            if (anim.can_reapply_smart_retarget()) (void)anim.reapply_smart_retarget();
                        }
                    }
                }
                ry += row_h;
            }
            const f32 total_bones_h = static_cast<f32>(gameplay::kHumanoidBoneCount - 1) * row_h + 12.0f * sc;
            pawn_ui_.retarget_bone_scroll = std::clamp(pawn_ui_.retarget_bone_scroll, 0.0f, std::max(0.0f, total_bones_h - list_h));
            ui.pop_clip();
            ui.pop_clip();
        }
