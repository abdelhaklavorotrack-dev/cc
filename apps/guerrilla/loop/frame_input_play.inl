        // Wait for the next GPU frame-in-flight slot BEFORE polling mouse/keyboard so camera input
        // is latched just-in-time (cuts input-to-photon latency when GPU-bound).
        if (!headless) {
            NOVA_CPU_SCOPE("wait_gpu");
            device->wait_frame_ready();
        }
        // The GPU stopped responding (driver reset / GPU fault). Vulkan cannot recover: save the edited scene,
        // tell the user, and exit, instead of freezing on the last image forever.
        if (device->is_device_lost()) {
            NOVA_ERROR("Guerrilla", "GPU device lost: saving a recovery copy of the scene and exiting");
            const std::filesystem::path recovery = studio.save_recovery_after_gpu_loss();
            if (!recovery.empty()) {
                NOVA_INFO("Guerrilla", "recovery scene saved: {}", recovery.string());
            } else if (!standalone_game_mode) {
                NOVA_ERROR("Guerrilla", "could not save a recovery scene");
            }
#ifdef _WIN32
            if (!headless) {
                std::wstring msg = L"The graphics card stopped responding (Vulkan device lost), so NOVA Studio has to close.\n\n";
                if (!recovery.empty()) {
                    msg += L"Your scene was saved to:\n" + recovery.wstring() +
                           L"\n\nOpen it from Content Browser > Scenes > Autosave.";
                } else if (!standalone_game_mode) {
                    msg += L"The scene could not be saved automatically.";
                }
                msg += L"\n\nDetails: nova_last_run.log";
                MessageBoxW(nullptr, msg.c_str(), L"NOVA Studio - GPU stopped responding",
                            MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
            }
#endif
            std::fflush(nullptr);
            std::_Exit(kExitGpuLost);
        }
        if (studio.standalone_quit_requested) {
            studio.standalone_quit_requested = false;
            window->request_close();
        }
        const f64 frame_ms = frame_timer.lap_ms();
        if (frame > 0) {
            cpu_stats.record(frame_ms);
        }
        prof::push("input_gameplay"); // popped in frame_render_dual.inl before animation
        const f32 frame_dt = headless ? 1.0f / 60.0f : static_cast<f32>(std::min(frame_ms, 50.0) / 1000.0);
        // Phase H.1: Pause / Victory / Game Over freeze the gameplay clock; menus and the HTML UI use frame_dt.
        // An HTML menu over Play (the exported game's main menu, F8) holds the game still too.
        const f32 dt = (!studio.editor_mode && web_ui.wants_capture()) ? 0.0f : studio.game_sim_dt(frame_dt);
        time += dt;

        input.begin_frame();
        const bool events_open = window->poll_events(input);
        if (!events_open) {
            if (!headless && !standalone_game_mode && studio.has_unsaved_changes()) {
                window->cancel_close_request();
                studio.request_close_confirmation();
            } else {
                break;
            }
        }
        // Gamepad: mapped buttons act as their keys / mouse buttons while the game has the controls
        // (Pawn Studio > Controls). Sticks are read below for analog move / look.
        studio.ensure_gamepad_mapping_loaded();
        studio.drop_hidden_gamepad_listen();
        const bool pad_play = !studio.editor_mode && !studio.gamepad_listening() &&
                              (headless || studio.play_fullscreen || studio.play_mouse_captured);
        input.apply_pad_mapping(studio.gamepad_map_, pad_play);
        if (!headless && web_ui.loaded() && !studio.wants_keyboard() && !web_ui.is_rebinding_key() &&
            (input.was_pressed(platform::Key::F8) ||
             (web_ui.visible() && !studio.editor_mode && input.was_pressed(platform::PadButton::Start)))) {
            web_ui.toggle_visible();
            if (web_ui.visible()) {
                studio.project_hub = false;
                studio.play_mouse_captured = false;
            }
        }
        const bool web_ui_active = web_ui.wants_capture();
        if (!web_ui_active && input.was_pressed(platform::Key::Escape) && !studio.wants_keyboard()) { // a focused text field owns ESC
            if (standalone_game_mode && !headless) {
                (void)studio.game_toggle_pause(); // no-op on the Victory / Game Over screen
            } else if (!studio.editor_mode && !headless) {
                if (studio.game_ended()) {
                    studio.stop_play_mode(world);
                } else if (studio.play_fullscreen || studio.game_paused()) {
                    (void)studio.game_toggle_pause(); // fullscreen Play: ESC opens / closes the pause menu (F5 stops)
                } else if (!studio.play_fullscreen && studio.play_mouse_captured) {
                    studio.play_mouse_captured = false;
                    studio.toast("Mouse released — Click Stop, Viewport tab, or press ESC/F5 to exit Play");
                } else {
                    studio.stop_play_mode(world);
                }
            } else if (studio.editor_mode && studio.mesh_edit.active) {
                if (studio.mesh_edit.op_mode != craft::Studio::MeshOpMode::None) {
                    studio.cancel_mesh_modal(world);
                } else {
                    studio.exit_mesh_edit_mode();
                }
            } else if (studio.editor_mode && studio.piloted_camera_entity >= 0) {
                studio.exit_cine_camera_pilot();
            } else if (studio.editor_mode && studio.camera_rig.pilot_camera) {
                studio.camera_rig.exit_pilot(editor_cam_pos, editor_yaw, editor_pitch);
                studio.toast("Exited Cinema Camera -> Free Editor Viewport");
            }
            // ESC never quits the editor: it is the universal "cancel" key, and menus, text fields and
            // dialogs consume it in the same frame. Quitting goes through the window close button /
            // Project > Exit, which ask about unsaved changes.
        }
        const bool alt_held = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);
        const bool ctrl_held_g = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
        const bool shift_held_g = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
        if (studio.editor_mode && !studio.project_hub && !studio.wants_keyboard() &&
            !alt_held && !ctrl_held_g && !shift_held_g && input.was_pressed(platform::Key::Tab)) {
            const Vec3 ed_fwd{std::cos(editor_pitch) * std::cos(editor_yaw),
                              std::sin(editor_pitch),
                              std::cos(editor_pitch) * std::sin(editor_yaw)};
            studio.toggle_mesh_edit_mode(world, editor_cam_pos + ed_fwd * 6.0f);
        }
        if (!studio.wants_keyboard() && input.was_pressed(platform::Key::F3)) {
            studio.show_gpu_profiler = !studio.show_gpu_profiler;
            show_gpu_profiler = studio.show_gpu_profiler;
        }
        show_gpu_profiler = studio.show_gpu_profiler;
        // F11: the whole application window fullscreen (OS level).
        // Alt+F: the VIEWPORT ONLY fills the screen -- studio panels, rail, content browser and status bar
        // hidden (viewport_maximized) and the window taken fullscreen; Alt+F again restores both.
        static bool altf_owns_window_fullscreen = false;
        if (!studio.wants_keyboard() && input.was_pressed(platform::Key::F11)) {
            window->toggle_fullscreen();
            altf_owns_window_fullscreen = false;
        } else if (!studio.wants_keyboard() && alt_held && input.was_pressed(platform::Key::F)) {
            studio.viewport_maximized = !studio.viewport_maximized;
            if (studio.viewport_maximized) {
                if (!window->is_fullscreen()) {
                    window->toggle_fullscreen();
                    altf_owns_window_fullscreen = true;
                }
                studio.toast("Viewport fullscreen (Alt+F to restore the studio)");
            } else if (altf_owns_window_fullscreen) {
                if (window->is_fullscreen()) window->toggle_fullscreen();
                altf_owns_window_fullscreen = false;
            }
        }
        if (!standalone_game_mode && !studio.wants_keyboard() && input.was_pressed(platform::Key::F5)) {
            if (studio.editor_mode) {
                studio.exit_mesh_edit_mode();
                studio.enter_play_mode();
            } else {
                studio.stop_play_mode(world);
            }
        }
        if (!studio.editor_mode != play_pt_prev) {
            if (!studio.editor_mode) {
                editor_pt_denoise = studio.render_controls.pt_denoise;
                studio.render_controls.pt_denoise = true;
            } else {
                studio.render_controls.pt_denoise = editor_pt_denoise;
                studio.ai_clear();
                studio.reset_player_death();
                studio.stop_pawn_ragdoll();
                studio.reset_smart_actors_for_editor();
            }
            play_pt_prev = !studio.editor_mode;
        }
        standalone_paused = standalone_game_mode && studio.game_frozen();
        // The built-in pause / end menu owns mouse and keys like an open HTML menu.
        const bool game_input_blocked = web_ui_active || studio.game_frozen();
        const bool want_play_capture = !game_input_blocked && !standalone_paused && !studio.editor_mode &&
                                       (studio.play_fullscreen || studio.play_mouse_captured);
        if (!headless && want_play_capture != prev_editor_mode) {
            window->set_mouse_captured(want_play_capture);
            prev_editor_mode = want_play_capture;
        }

        if (studio.camera_reset_requested) {
            studio.ai_clear();
            studio.reset_player_death();
            editor_cam_pos = studio.requested_cam_pos;
            editor_yaw = studio.requested_cam_yaw;
            editor_pitch = studio.requested_cam_pitch;
            feet = {editor_cam_pos.x, studio.ground_height_at(editor_cam_pos.x, editor_cam_pos.z), editor_cam_pos.z};
            yaw = editor_yaw;
            pitch = 0.0f;
            studio.camera_reset_requested = false;
            studio.camera_glide_active = false;
            studio.camera_glide_start_req = false;
        }
        if (studio.camera_glide_start_req) {
            studio.camera_glide_start_req = false;
            studio.glide_start_pos = editor_cam_pos;
            studio.glide_start_yaw = editor_yaw;
            studio.glide_start_pitch = editor_pitch;
            // Unwrap shortest yaw arc so camera NEVER spins 350 deg the long way around!
            f32 dyaw = studio.glide_target_yaw - studio.glide_start_yaw;
            while (dyaw >  math::kPi) dyaw -= 2.0f * math::kPi;
            while (dyaw < -math::kPi) dyaw += 2.0f * math::kPi;
            studio.glide_target_yaw = studio.glide_start_yaw + dyaw;
            studio.glide_t = 0.0f;
            studio.camera_glide_active = true;
            studio.camera_rig.transitioning = false;
        }

        // Handle Windows Explorer Drag & Drop (.glb/.gltf 3D models or .png/.jpg/2x2 PBR atlases)
        if (!input.dropped_files().empty()) {
            studio.handle_os_file_drops(input, world, camera);
        }

        // ---- scripted input for headless captures
        const bool play_controls_mouse = !studio.editor_mode && !studio.game_frozen() &&
                                         (headless || studio.play_fullscreen || studio.play_mouse_captured);
        bool fire_held = play_controls_mouse && input.is_down(platform::MouseButton::Left);
        bool aim_held = play_controls_mouse && input.is_down(platform::MouseButton::Right);
        if (headless) {
            aim_held = script_ads;
            fire_held = script_fire && frame + 14 >= max_frames;
            if (fire_held && frame + 1 == max_frames) {
                fire_cooldown = 0.0f;
            }
        }

        Vec3 forward{0, 0, -1}, right{1, 0, 0}, up{0, 1, 0};
        f32 move_speed = 0.0f;
        bool sprint = false;
        if (studio.editor_mode) {
            // ---- Blender + Unreal Hybrid Editor Navigation:
            //   MMB / Alt+RMB    : Smooth Dynamic Focus Orbit around selection / cursor hit / bone
            //   Alt + MMB Flick  : Blender View-Axis Snap (Left/Right/Up/Down snaps 90 deg to Front/Right/Back/Left/Top/Bottom!)
            //   Shift + MMB      : Smooth Pan
            //   Ctrl + MMB       : Smooth Dolly Zoom
            //   RMB + WASD/QE    : Fly + Wheel Speed
            //   1..9 / Numpad    : Blender Views (1 Front, 3 Right, 7 Top, 2/4/6/8 Orbit 15 deg, 5 Ortho/Persp, 9 Flip 180, 0 Cam)
            const bool alt_down = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);
            const bool shift_down = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
            const bool ctrl_down = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);

            auto acquire_orbit_pivot = [&](bool allow_cursor_ray) {
                const Vec3 cur_fwd{std::cos(editor_pitch) * std::cos(editor_yaw), std::sin(editor_pitch),
                                   std::cos(editor_pitch) * std::sin(editor_yaw)};
                const Vec3 cur_right = math::normalize(math::cross(cur_fwd, {0.0f, 1.0f, 0.0f}));
                const Vec3 cur_up = math::cross(cur_right, cur_fwd);

                bool found_pivot = studio.pose_orbit_pivot(orbit_pivot);
                if (!found_pivot && allow_cursor_ray) {
                    const f32 vpw = std::max(studio.dynamic_orbit_vp_w, 1.0f);
                    const f32 vph = std::max(studio.dynamic_orbit_vp_h, 1.0f);
                    const f32 ndc_x = ((input.mouse_x() - studio.dynamic_orbit_vp_x) / vpw) * 2.0f - 1.0f;
                    const f32 ndc_y = ((input.mouse_y() - studio.dynamic_orbit_vp_y) / vph) * 2.0f - 1.0f;
                    const f32 tan_y = std::tan(camera.fov_y * 0.5f);
                    const f32 tan_x = tan_y * (vpw / vph);
                    const Vec3 ray_d = math::normalize(cur_fwd + cur_right * (ndc_x * tan_x) - cur_up * (ndc_y * tan_y));
                    f32 best_t = 120.0f;
                    if (const auto hit = studio.rigid_world_.raycast(editor_cam_pos, ray_d, best_t,
                                                                     physics::kLayerStatic | physics::kLayerDefault, true);
                        hit && hit->distance > 0.05f && hit->distance < best_t) {
                        best_t = hit->distance;
                        found_pivot = true;
                    }
                    for (const craft::CraftEntity& e : studio.entities) {
                        if (!e.visible) continue;
                        const village::Collider ec{
                            e.world_center(),
                            {std::max(0.05f, e.half_extents.x * e.scale.x),
                             std::max(0.05f, e.half_extents.y * e.scale.y),
                             std::max(0.05f, e.half_extents.z * e.scale.z)},
                            math::radians(e.rotation_deg.y)};
                        f32 t = 0.0f; Vec3 n{};
                        if (ray_obb(editor_cam_pos, ray_d, ec, t, n) && t > 0.05f && t < best_t) {
                            best_t = t;
                            found_pivot = true;
                        }
                    }
                    if (!studio.clay_scene && !studio.blank_scene) {
                        for (const village::Collider& c : scene.colliders) {
                            f32 t = 0.0f; Vec3 n{};
                            if (ray_obb(editor_cam_pos, ray_d, c, t, n) && t > 0.05f && t < best_t) {
                                best_t = t;
                                found_pivot = true;
                            }
                        }
                        if (f32 t = 0.0f; ray_terrain(editor_cam_pos, ray_d, best_t, t) && t > 0.05f && t < best_t) {
                            best_t = t;
                            found_pivot = true;
                        }
                    }
                    if (found_pivot) orbit_pivot = editor_cam_pos + ray_d * best_t;
                }
                if (!found_pivot) {
                    if (studio.selected >= 0 && studio.selected < static_cast<int>(studio.entities.size())) {
                        orbit_pivot = studio.entities[static_cast<usize>(studio.selected)].world_center();
                    } else {
                        orbit_pivot = editor_cam_pos + cur_fwd * std::clamp(orbit_dist, 2.5f, 16.0f);
                    }
                }
                const Vec3 rel = orbit_pivot - editor_cam_pos;
                orbit_dist = std::clamp(math::dot(rel, cur_fwd), 0.15f, 260.0f);
                orbit_pan_r = math::dot(rel, cur_right);
                orbit_pan_u = math::dot(rel, cur_up);
            };

            auto glide_orbit_to = [&](f32 target_yaw, f32 target_pitch, const char* lbl, f32 dur = 0.22f) {
                acquire_orbit_pivot(false);
                if (studio.piloted_camera_entity >= 0) {
                    studio.piloted_camera_entity = -1;
                    last_piloted_cam_ent = -1;
                }
                const f32 dist = std::clamp(math::length(orbit_pivot - editor_cam_pos), 0.6f, 240.0f);
                const Vec3 nf{std::cos(target_pitch) * std::cos(target_yaw), std::sin(target_pitch),
                              std::cos(target_pitch) * std::sin(target_yaw)};
                studio.glide_start_pos = editor_cam_pos;
                studio.glide_start_yaw = editor_yaw;
                studio.glide_start_pitch = editor_pitch;
                studio.glide_target_pos = orbit_pivot - nf * dist;
                f32 dy = target_yaw - editor_yaw;
                while (dy >  math::kPi) dy -= 2.0f * math::kPi;
                while (dy < -math::kPi) dy += 2.0f * math::kPi;
                studio.glide_target_yaw = editor_yaw + dy;
                studio.glide_target_pitch = std::clamp(target_pitch, -1.50f, 1.50f);
                studio.glide_duration = dur;
                studio.glide_t = 0.0f;
                studio.camera_glide_active = true;
                studio.camera_rig.transitioning = false;
                if (lbl && *lbl) {
                    studio.view_axis_label = lbl;
                    studio.toast(std::format("View -> {} ({})", lbl, studio.ortho_view_active ? "Ortho" : "Persp"));
                }
            };

            auto find_or_spawn_cine_cam = [&](bool allow_spawn) -> int {
                if (studio.preview_camera_entity >= 0 &&
                    studio.preview_camera_entity < static_cast<int>(studio.entities.size()) &&
                    studio.entities[static_cast<usize>(studio.preview_camera_entity)].kind == craft::EntityKind::CineCamera) {
                    return studio.preview_camera_entity;
                }
                for (usize ei = 0; ei < studio.entities.size(); ++ei) {
                    if (studio.entities[ei].kind == craft::EntityKind::CineCamera) {
                        studio.preview_camera_entity = static_cast<int>(ei);
                        return static_cast<int>(ei);
                    }
                }
                if (!allow_spawn) return -1;
                const Vec3 cf{std::cos(editor_pitch) * std::cos(editor_yaw), std::sin(editor_pitch),
                              std::cos(editor_pitch) * std::sin(editor_yaw)};
                const f32 yaw_d = math::degrees(std::atan2(-cf.x, -cf.z));
                const f32 pit_d = math::degrees(std::asin(std::clamp(cf.y, -0.98f, 0.98f)));
                const int ci = studio.spawn_cine_camera(world, editor_cam_pos, {pit_d, yaw_d, 0.0f});
                studio.preview_camera_entity = ci;
                return ci;
            };

            // Blender Numpad & Top-Row View Shortcuts (only when NOT typing, NOT RMB-flying, NOT in Mesh Edit!)
            if (!rmb_flying && studio.focused_text_id == 0 && !studio.mesh_edit.active) {
                auto view_key = [&](platform::Key num, platform::Key kp, bool allow_ctrl = false) noexcept -> bool {
                    if (input.was_pressed(kp)) return true;
                    if (!allow_ctrl && ctrl_down) return false; // Preserve Ctrl+1..5 Chrome Tabs on top row!
                    return input.was_pressed(num);
                };
                if (ctrl_down && alt_down && (input.was_pressed(platform::Key::Num0) || input.was_pressed(platform::Key::Numpad0))) {
                    studio.align_cam_to_view_req = true;
                } else if (!alt_down && (input.was_pressed(platform::Key::Numpad0) || (!ctrl_down && input.was_pressed(platform::Key::Num0)))) {
                    studio.toggle_cam_view_req = true;
                } else if (input.was_pressed(platform::Key::NumpadDecimal)) {
                    if (studio.selected >= 0) studio.focus_entity(studio.selected, &editor_cam_pos);
                } else if (!alt_down) {
                    if (view_key(platform::Key::Num1, platform::Key::Numpad1))      studio.blender_view_snap_req = (ctrl_down || shift_down) ? -1 : 1;
                    else if (view_key(platform::Key::Num3, platform::Key::Numpad3)) studio.blender_view_snap_req = (ctrl_down || shift_down) ? -3 : 3;
                    else if (view_key(platform::Key::Num7, platform::Key::Numpad7)) studio.blender_view_snap_req = (ctrl_down || shift_down) ? -7 : 7;
                    else if (view_key(platform::Key::Num2, platform::Key::Numpad2)) studio.blender_view_snap_req = 2;
                    else if (view_key(platform::Key::Num8, platform::Key::Numpad8)) studio.blender_view_snap_req = 8;
                    else if (view_key(platform::Key::Num4, platform::Key::Numpad4)) studio.blender_view_snap_req = 4;
                    else if (view_key(platform::Key::Num6, platform::Key::Numpad6)) studio.blender_view_snap_req = 6;
                    else if (view_key(platform::Key::Num5, platform::Key::Numpad5)) studio.blender_view_snap_req = 5;
                    else if (view_key(platform::Key::Num9, platform::Key::Numpad9)) studio.blender_view_snap_req = 9;
                }
            }

            // Execute queued Blender View Snaps / Ortho Toggle / Camera Align / Toggle Camera / Swap Dual Viewport
            if (studio.blender_view_snap_req != 0) {
                const int req = studio.blender_view_snap_req;
                studio.blender_view_snap_req = 0;
                const f32 step15 = math::radians(15.0f);
                switch (req) {
                    case  1: glide_orbit_to(math::radians(-90.0f),  0.0f, "Front"); break;
                    case -1: glide_orbit_to(math::radians( 90.0f),  0.0f, "Back"); break;
                    case  3: glide_orbit_to(math::radians(180.0f),  0.0f, "Right"); break;
                    case -3: glide_orbit_to(math::radians(  0.0f),  0.0f, "Left"); break;
                    case  7: glide_orbit_to(math::radians(-90.0f), math::radians(-86.0f), "Top"); break;
                    case -7: glide_orbit_to(math::radians(-90.0f), math::radians( 86.0f), "Bottom"); break;
                    case  2: glide_orbit_to(editor_yaw, std::clamp(editor_pitch + step15, -1.48f, 1.48f), "User", 0.14f); break;
                    case  8: glide_orbit_to(editor_yaw, std::clamp(editor_pitch - step15, -1.48f, 1.48f), "User", 0.14f); break;
                    case  4: glide_orbit_to(editor_yaw + step15, editor_pitch, "User", 0.14f); break;
                    case  6: glide_orbit_to(editor_yaw - step15, editor_pitch, "User", 0.14f); break;
                    case  9: glide_orbit_to(editor_yaw + math::kPi, -editor_pitch, "Opposite", 0.22f); break;
                    case  5:
                        studio.ortho_view_active = !studio.ortho_view_active;
                        studio.toast(studio.ortho_view_active ? "Projection -> Orthographic (Numpad 5)" : "Projection -> Perspective (Numpad 5)");
                        break;
                    default: break;
                }
            }
            if (studio.align_cam_to_view_req) {
                studio.align_cam_to_view_req = false;
                const int ci = find_or_spawn_cine_cam(true);
                if (ci >= 0 && ci < static_cast<int>(studio.entities.size())) {
                    auto& ce = studio.entities[static_cast<usize>(ci)];
                    const Vec3 cf{std::cos(editor_pitch) * std::cos(editor_yaw), std::sin(editor_pitch),
                                  std::cos(editor_pitch) * std::sin(editor_yaw)};
                    ce.position = editor_cam_pos;
                    ce.rotation_deg.x = math::degrees(editor_pitch);
                    ce.rotation_deg.y = math::degrees(std::atan2(-cf.x, -cf.z));
                    ce.use_quat_rotation = false;
                    studio.preview_camera_entity = ci;
                    studio.toast(std::format("Aligned '{}' to Current View (Ctrl+Alt+0)", ce.name));
                }
            }
            if (studio.toggle_cam_view_req) {
                studio.toggle_cam_view_req = false;
                if (studio.piloted_camera_entity >= 0 || studio.camera_rig.pilot_camera) {
                    studio.piloted_camera_entity = -1;
                    last_piloted_cam_ent = -1;
                    if (studio.camera_rig.pilot_camera) {
                        studio.camera_rig.exit_pilot(editor_cam_pos, editor_yaw, editor_pitch);
                    } else if (has_saved_free_cam) {
                        editor_cam_pos = saved_free_cam_pos;
                        editor_yaw = saved_free_cam_yaw;
                        editor_pitch = saved_free_cam_pitch;
                    }
                    studio.view_axis_label = "User";
                    studio.toast("Exited Camera View -> Free Work Viewport [0]");
                } else {
                    saved_free_cam_pos = editor_cam_pos;
                    saved_free_cam_yaw = editor_yaw;
                    saved_free_cam_pitch = editor_pitch;
                    has_saved_free_cam = true;
                    const int ci = find_or_spawn_cine_cam(true);
                    if (ci >= 0) {
                        studio.piloted_camera_entity = ci;
                        studio.ortho_view_active = false;
                        studio.view_axis_label = studio.entities[static_cast<usize>(ci)].name;
                        studio.toast(std::format("Camera View -> '{}' (Press 0 to exit)", studio.entities[static_cast<usize>(ci)].name));
                    }
                }
            }
            if (studio.second_vp_swap_req) {
                studio.second_vp_swap_req = false;
                if (studio.second_vp_mode == 0u) {
                    const int ci = find_or_spawn_cine_cam(true);
                    if (ci >= 0) {
                        auto& ce = studio.entities[static_cast<usize>(ci)];
                        const Vec3 old_pos = editor_cam_pos;
                        const f32 old_yaw = editor_yaw;
                        const f32 old_pitch = editor_pitch;
                        const Vec3 cf = ce.forward_dir();
                        editor_cam_pos = ce.position;
                        editor_yaw = std::atan2(cf.z, cf.x);
                        editor_pitch = std::asin(std::clamp(cf.y, -0.98f, 0.98f));
                        const Vec3 of{std::cos(old_pitch) * std::cos(old_yaw), std::sin(old_pitch),
                                      std::cos(old_pitch) * std::sin(old_yaw)};
                        ce.position = old_pos;
                        ce.rotation_deg.x = math::degrees(old_pitch);
                        ce.rotation_deg.y = math::degrees(std::atan2(-of.x, -of.z));
                        ce.use_quat_rotation = false;
                        studio.toast("Swapped Work Viewport <-> Preview Camera!");
                    }
                } else {
                    std::swap(editor_cam_pos, studio.second_cam_pos);
                    std::swap(editor_yaw, studio.second_cam_yaw);
                    std::swap(editor_pitch, studio.second_cam_pitch);
                    studio.toast("Swapped Work Viewport <-> Secondary 3D View!");
                }
            }

            // Distance-compensated Orthographic <-> Perspective FOV switch (keeps framing 1:1!)
            if (studio.ortho_view_active != last_ortho_active) {
                acquire_orbit_pivot(false);
                const f32 base_fov = studio.clay_scene ? math::radians(52.0f) : math::radians(68.0f);
                const f32 ortho_fov = math::radians(8.5f);
                const f32 old_fov = last_ortho_active ? ortho_fov : base_fov;
                const f32 new_fov = studio.ortho_view_active ? ortho_fov : base_fov;
                const Vec3 cur_fwd{std::cos(editor_pitch) * std::cos(editor_yaw), std::sin(editor_pitch),
                                   std::cos(editor_pitch) * std::sin(editor_yaw)};
                const f32 old_d = std::clamp(math::length(orbit_pivot - editor_cam_pos), 0.5f, 400.0f);
                const f32 new_d = std::clamp(old_d * (std::tan(old_fov * 0.5f) / std::tan(new_fov * 0.5f)), 0.5f, 420.0f);
                editor_cam_pos = orbit_pivot - cur_fwd * new_d;
                orbit_dist = new_d;
                last_ortho_active = studio.ortho_view_active;
            }

            if (input.was_pressed(platform::MouseButton::Right) && !studio.pointer_over_ui() &&
                studio.mesh_edit.op_mode == craft::Studio::MeshOpMode::None) {
                if (alt_down) {
                    alt_orbiting = true;
                    rmb_flying = false;
                    orbit_yaw_vel = 0.0f;
                    orbit_pitch_vel = 0.0f;
                    acquire_orbit_pivot(true);
                    studio.dynamic_orbit_active = true;
                    studio.dynamic_orbit_pivot = orbit_pivot;
                    studio.view_axis_label = "User";
                } else {
                    rmb_flying = true;
                    alt_orbiting = false;
                    studio.dynamic_orbit_active = false;
                    studio.view_axis_label = "User";
                }
            }
            if (!input.is_down(platform::MouseButton::Right)) {
                rmb_flying = false;
                alt_orbiting = false;
                if (!mmb_orbiting) studio.dynamic_orbit_active = false;
            }
            if (input.was_pressed(platform::MouseButton::Middle) && !studio.pointer_over_ui()) {
                if (shift_down) {
                    mmb_panning = true;
                    mmb_orbiting = false;
                    mmb_zooming = false;
                    alt_mmb_flick = false;
                } else if (ctrl_down) {
                    mmb_zooming = true;
                    mmb_panning = false;
                    mmb_orbiting = false;
                    alt_mmb_flick = false;
                } else if (alt_down) {
                    // Blender Alt + Middle Mouse Drag: snap 90 deg to Front/Right/Back/Left/Top/Bottom on flick!
                    alt_mmb_flick = true;
                    alt_mmb_accum_x = 0.0f;
                    alt_mmb_accum_y = 0.0f;
                    mmb_orbiting = false;
                    mmb_panning = false;
                    mmb_zooming = false;
                    acquire_orbit_pivot(true);
                } else {
                    // Classic Blender Middle Mouse Drag = Smooth Orbit around dynamic pivot!
                    mmb_orbiting = true;
                    mmb_panning = false;
                    mmb_zooming = false;
                    alt_mmb_flick = false;
                    orbit_yaw_vel = 0.0f;
                    orbit_pitch_vel = 0.0f;
                    acquire_orbit_pivot(true);
                    studio.dynamic_orbit_active = true;
                    studio.dynamic_orbit_pivot = orbit_pivot;
                    studio.view_axis_label = "User";
                }
            }
            if (!input.is_down(platform::MouseButton::Middle)) {
                mmb_panning = false;
                mmb_orbiting = false;
                mmb_zooming = false;
                alt_mmb_flick = false;
                if (!alt_orbiting) studio.dynamic_orbit_active = false;
            }

            if (alt_mmb_flick) {
                alt_mmb_accum_x += input.mouse_dx();
                alt_mmb_accum_y += input.mouse_dy();
                constexpr f32 kFlickThresh = 28.0f;
                if (std::abs(alt_mmb_accum_x) >= kFlickThresh || std::abs(alt_mmb_accum_y) >= kFlickThresh) {
                    if (std::abs(alt_mmb_accum_x) >= std::abs(alt_mmb_accum_y)) {
                        // Snap horizontally in 90-deg cardinal steps (Front / Right / Back / Left)
                        const f32 step = math::kPi * 0.5f;
                        const f32 base_q = std::round(editor_yaw / step) * step;
                        const f32 target_y = base_q + (alt_mmb_accum_x > 0.0f ? step : -step);
                        f32 deg = std::fmod(math::degrees(target_y) + 720.0f, 360.0f);
                        const char* nm = (deg > 225.0f && deg < 315.0f) ? "Front"
                                       : (deg >= 45.0f && deg <= 135.0f) ? "Back"
                                       : (deg > 135.0f && deg <= 225.0f) ? "Right" : "Left";
                        glide_orbit_to(target_y, (std::abs(editor_pitch) < 0.7f) ? 0.0f : editor_pitch, nm, 0.18f);
                    } else {
                        // Snap vertically between Top (-86 deg) <-> Horizon (0 deg) <-> Bottom (+86 deg)
                        if (alt_mmb_accum_y > 0.0f) {
                            if (editor_pitch > 0.45f) glide_orbit_to(editor_yaw, 0.0f, "Horizon", 0.18f);
                            else glide_orbit_to(editor_yaw, math::radians(-86.0f), "Top", 0.18f);
                        } else {
                            if (editor_pitch < -0.45f) glide_orbit_to(editor_yaw, 0.0f, "Horizon", 0.18f);
                            else glide_orbit_to(editor_yaw, math::radians(86.0f), "Bottom", 0.18f);
                        }
                    }
                    alt_mmb_accum_x = 0.0f;
                    alt_mmb_accum_y = 0.0f;
                }
            }

            if (alt_orbiting || mmb_orbiting || rmb_flying || mmb_panning || mmb_zooming || (!studio.pointer_over_ui() && std::abs(input.wheel_delta()) > 0.01f)) {
                studio.camera_glide_active = false; // Manual camera navigation immediately takes over cleanly!
            }
            if (studio.camera_glide_active) {
                studio.glide_t = std::min(1.0f, studio.glide_t + dt / std::max(studio.glide_duration, 0.08f));
                const f32 inv = 1.0f - studio.glide_t;
                const f32 ease = 1.0f - inv * inv * inv; // silky smooth cubic ease-out!
                editor_cam_pos = math::lerp(studio.glide_start_pos, studio.glide_target_pos, ease);
                editor_yaw = math::lerp(studio.glide_start_yaw, studio.glide_target_yaw, ease);
                editor_pitch = math::lerp(studio.glide_start_pitch, studio.glide_target_pitch, ease);
                if (studio.glide_t >= 1.0f) {
                    studio.camera_glide_active = false;
                }
            }
            if (alt_orbiting || mmb_orbiting) {
                const f32 orbit_sens = 0.0055f;
                const f32 tgt_yaw_d = input.mouse_dx() * orbit_sens;
                const f32 tgt_pitch_d = -input.mouse_dy() * orbit_sens;
                const f32 smooth = 1.0f - std::exp(-34.0f * std::max(dt, 1e-4f));
                orbit_yaw_vel += (tgt_yaw_d - orbit_yaw_vel) * smooth;
                orbit_pitch_vel += (tgt_pitch_d - orbit_pitch_vel) * smooth;
                editor_yaw += orbit_yaw_vel;
                editor_pitch = std::clamp(editor_pitch + orbit_pitch_vel, -1.48f, 1.48f);
                if (std::abs(input.wheel_delta()) > 0.01f) {
                    const f32 z_mul = input.wheel_delta() > 0.0f ? 0.86f : 1.16f;
                    const f32 new_dist = std::clamp(orbit_dist * z_mul, 0.12f, 380.0f);
                    const f32 ratio = new_dist / std::max(orbit_dist, 1e-4f);
                    orbit_dist = new_dist;
                    orbit_pan_r *= ratio;
                    orbit_pan_u *= ratio;
                }
                const Vec3 orb_fwd{std::cos(editor_pitch) * std::cos(editor_yaw), std::sin(editor_pitch),
                                   std::cos(editor_pitch) * std::sin(editor_yaw)};
                const Vec3 orb_right = math::normalize(math::cross(orb_fwd, {0.0f, 1.0f, 0.0f}));
                const Vec3 orb_up = math::cross(orb_right, orb_fwd);
                editor_cam_pos = orbit_pivot - orb_fwd * orbit_dist - orb_right * orbit_pan_r - orb_up * orbit_pan_u;
                studio.dynamic_orbit_active = true;
                studio.dynamic_orbit_pivot = orbit_pivot;
                studio.camera_rig.transitioning = false;
            } else if (rmb_flying) {
                // Telephoto-scaled mouse look sensitivity: keeps 85mm-200mm lenses smooth and controllable!
                const f32 fov_scale = std::clamp(std::tan(studio.camera_rig.active_fov_y_rad() * 0.5f) /
                                                 std::tan(math::radians(68.0f) * 0.5f), 0.15f, 1.35f);
                const f32 look_sens = 0.0028f * fov_scale;
                editor_yaw += input.mouse_dx() * look_sens;
                editor_pitch = std::clamp(editor_pitch - input.mouse_dy() * look_sens, -1.48f, 1.48f);
                if (std::abs(input.wheel_delta()) > 0.01f) {
                    const f32 mult = input.wheel_delta() > 0.0f ? 1.25f : 0.80f;
                    studio.editor_fly_speed = std::clamp(studio.editor_fly_speed * mult, 1.5f, 180.0f);
                }
                studio.camera_rig.transitioning = false; // manual fly takes over cleanly
            }
            if (script_pan && frame > 0) {
                editor_yaw += 0.008f; // smooth ~0.46 deg/frame camera pan for real-time motion testing
                editor_cam_pos.z -= 0.03f;
            }
            forward = {std::cos(editor_pitch) * std::cos(editor_yaw), std::sin(editor_pitch),
                       std::cos(editor_pitch) * std::sin(editor_yaw)};
            right = math::normalize(math::cross(forward, {0, 1, 0}));
            up = math::cross(right, forward);

            if (rmb_flying) {
                Vec3 fly{0, 0, 0};
                if (input.is_down(platform::Key::W)) fly += forward;
                if (input.is_down(platform::Key::S)) fly -= forward;
                if (input.is_down(platform::Key::D)) fly += right;
                if (input.is_down(platform::Key::A)) fly -= right;
                if (input.is_down(platform::Key::E)) fly += Vec3{0, 1, 0};
                if (input.is_down(platform::Key::Q)) fly -= Vec3{0, 1, 0};
                const f32 fly_speed = studio.editor_fly_speed * (input.is_down(platform::Key::LeftShift) ? 2.6f : 1.0f);
                if (math::length(fly) > 0.0f) {
                    editor_cam_pos += math::normalize(fly) * (fly_speed * dt);
                }
            } else if (mmb_panning) {
                const f32 pan_scale = std::max(0.004f, std::max(orbit_dist * 0.0018f, studio.editor_fly_speed * 0.0014f));
                editor_cam_pos += (-right * input.mouse_dx() + up * input.mouse_dy()) * pan_scale;
                studio.camera_rig.transitioning = false;
            } else if (mmb_zooming) {
                const f32 zoom_step = -input.mouse_dy() * std::max(0.012f, orbit_dist * 0.006f);
                editor_cam_pos += forward * zoom_step;
                orbit_dist = std::clamp(orbit_dist - zoom_step, 0.25f, 400.0f);
                studio.camera_rig.transitioning = false;
            } else if (!studio.pointer_over_ui() && std::abs(input.wheel_delta()) > 0.01f) {
                const f32 wstep = input.wheel_delta() * std::max(studio.ortho_view_active ? orbit_dist * 0.12f : 1.15f,
                                                                 studio.editor_fly_speed * 0.18f);
                editor_cam_pos += forward * wstep;
                orbit_dist = std::clamp(orbit_dist - wstep, 0.25f, 420.0f);
                studio.camera_rig.transitioning = false;
            }

            // ---- Professional Multi-Lens Camera System: bookmark save/recall & smooth Free <-> Pilot transitions
            if (studio.cam_slot_save_req >= 0) {
                const int si = studio.cam_slot_save_req;
                studio.cam_slot_save_req = -1;
                studio.camera_rig.save_slot(static_cast<usize>(si), editor_cam_pos, editor_yaw, editor_pitch);
                studio.toast(std::format("Saved Camera Slot C{} ({:.0f}mm)", si + 1, studio.camera_rig.focal_length_mm));
            }
            if (studio.cam_slot_recall_req >= 0) {
                const int si = studio.cam_slot_recall_req;
                studio.cam_slot_recall_req = -1;
                if (!studio.camera_rig.pilot_camera) {
                    studio.camera_rig.enter_pilot(editor_cam_pos, editor_yaw, editor_pitch, false);
                }
                if (studio.camera_rig.recall_slot(static_cast<usize>(si), studio.cam_slot_instant_req,
                                                  editor_cam_pos, editor_yaw, editor_pitch)) {
                    studio.toast(std::format("Camera -> Slot C{} ({:.0f}mm)", si + 1, studio.camera_rig.focal_length_mm));
                }
            }
            // ---- Unreal-Style Pilot Placed CineCamera Actor (syncs viewport <-> CineCamera 3D transform & lens live!)
            if (studio.piloted_camera_entity >= static_cast<int>(studio.entities.size()) ||
                (studio.piloted_camera_entity >= 0 &&
                 studio.entities[static_cast<usize>(studio.piloted_camera_entity)].kind != craft::EntityKind::CineCamera)) {
                studio.piloted_camera_entity = -1;
            }
            if (studio.piloted_camera_entity != last_piloted_cam_ent) {
                if (studio.piloted_camera_entity >= 0) {
                    const auto& ce = studio.entities[static_cast<usize>(studio.piloted_camera_entity)];
                    editor_cam_pos = ce.position;
                    const Vec3 cf = ce.forward_dir();
                    editor_yaw = std::atan2(cf.z, cf.x);
                    editor_pitch = std::asin(std::clamp(cf.y, -0.98f, 0.98f));
                }
                last_piloted_cam_ent = studio.piloted_camera_entity;
            }

            const f32 free_fov = studio.ortho_view_active
                ? math::radians(8.5f)
                : (studio.clay_scene ? math::radians(52.0f) : math::radians(68.0f));
            studio.camera_rig.update(dt, editor_cam_pos, editor_yaw, editor_pitch, free_fov);
            forward = {std::cos(editor_pitch) * std::cos(editor_yaw), std::sin(editor_pitch),
                       std::cos(editor_pitch) * std::sin(editor_yaw)};
            right = math::normalize(math::cross(forward, {0, 1, 0}));
            up = math::cross(right, forward);

            camera.position = editor_cam_pos;
            camera.target = editor_cam_pos + forward;
            camera.up = studio.camera_rig.rolled_up(forward);
            camera.fov_y = studio.camera_rig.active_fov_y_rad();
            camera.z_near = studio.camera_rig.pilot_camera ? studio.camera_rig.z_near : 0.08f;
            camera.z_far = (studio.camera_rig.pilot_camera && studio.camera_rig.custom_clip)
                               ? studio.camera_rig.z_far
                               : studio.recommended_z_far();
            if (studio.piloted_camera_entity >= 0) {
                auto& ce = studio.entities[static_cast<usize>(studio.piloted_camera_entity)];
                ce.position = editor_cam_pos;
                ce.rotation_deg.x = math::degrees(editor_pitch);
                ce.rotation_deg.y = math::degrees(std::atan2(-forward.x, -forward.z));
                camera.fov_y = renderer::vertical_fov_from_focal(ce.camera->focal_mm, ce.camera->sensor);
            }
        } else {
            // ---- Gameplay Spawn from Active Player Pawn (Drag & Drop PlayerStart!)
            const int active_pawn_idx = studio.find_active_player_pawn();
            auto& psys = studio.pawn_system();
            if (studio.play_spawn_from_pawn_req) {
                studio.play_spawn_from_pawn_req = false;
                Vec3 spawn_feet = feet;
                f32 spawn_yaw = yaw;
                if (active_pawn_idx >= 0) {
                    const auto& pawn = studio.entities[static_cast<usize>(active_pawn_idx)];
                    spawn_feet = {pawn.position.x, studio.ground_height_at(pawn.position.x, pawn.position.z), pawn.position.z};
                    const Vec3 pf = pawn.forward_dir();
                    spawn_yaw = std::atan2(pf.z, pf.x);
                    psys.movement.walk_speed = pawn.pawn->walk_speed;
                    psys.movement.sprint_speed = pawn.pawn->sprint_speed;
                    psys.camera.fps_eye_height = pawn.pawn->eye_height;
                    psys.camera.tps_distance = pawn.pawn->tps_distance;
                    if (pawn.pawn->third_person && !gameplay::is_third_person(psys.camera.perspective)) {
                        psys.camera.perspective = gameplay::CameraPerspective::ThirdPersonRight;
                    } else if (!pawn.pawn->third_person && gameplay::is_third_person(psys.camera.perspective)) {
                        psys.camera.perspective = gameplay::CameraPerspective::FirstPerson;
                    }
                }
                studio.game_apply_spawn_override(spawn_feet, spawn_yaw); // checkpoint respawn / loaded save
                psys.begin_play(spawn_feet, spawn_yaw);
                feet = psys.state.feet_pos;
                velocity = psys.state.velocity;
                grounded = psys.state.grounded;
                yaw = psys.state.look_yaw;
                pitch = psys.state.look_pitch;
            }

            // ---- Unified NOVA TPS/FPS Game Pawn Input + World Query + Visual Blueprint VM ----
            gameplay::PawnInputState pin{};
            if (play_controls_mouse && !game_input_blocked) {
                pin.look_delta = {input.mouse_dx() * user_ctrl.mouse_sens,
                                  input.mouse_dy() * user_ctrl.mouse_sens * (user_ctrl.invert_y ? -1.0f : 1.0f)};
                pin.zoom_delta = input.wheel_delta();
            }
            if (script_pan && frame > 0) {
                pin.look_delta.x += 0.007f / std::max(psys.camera.mouse_sensitivity, 1e-4f);
                pin.move_axis.y = 0.6f;
            }
            if (!studio.wants_keyboard() && !game_input_blocked) {
                if (input.is_down(user_ctrl.forward))  pin.move_axis.y += 1.0f;
                if (input.is_down(user_ctrl.backward)) pin.move_axis.y -= 1.0f;
                if (input.is_down(user_ctrl.right))    pin.move_axis.x += 1.0f;
                if (input.is_down(user_ctrl.left))     pin.move_axis.x -= 1.0f;
                pin.jump_pressed = input.was_pressed(user_ctrl.jump);
                pin.jump_held = input.is_down(user_ctrl.jump);
                static bool walk_toggle = false;
                if (input.was_pressed(platform::Key::LeftAlt) || input.was_pressed(platform::Key::RightAlt)) {
                    walk_toggle = !walk_toggle;
                    studio.toast(walk_toggle ? "Walk Mode: ON (Alt)" : "Walk Mode: OFF (Run)");
                }
                if (input.is_down(user_ctrl.sprint) && reload_timer < 0.0f) {
                    walk_toggle = false;
                }
                pin.walk_held = walk_toggle;
                pin.sprint_held = input.is_down(user_ctrl.sprint) && !pin.walk_held && reload_timer < 0.0f;
                pin.crouch_pressed = input.was_pressed(platform::Key::C) || input.was_pressed(platform::Key::LeftCtrl);
                pin.crouch_held = input.is_down(platform::Key::C) || input.is_down(platform::Key::LeftCtrl);
                pin.camera_toggle_pressed = input.was_pressed(platform::Key::V);
                pin.shoulder_swap_pressed = input.was_pressed(platform::Key::Q);
                pin.lean_left_held = input.is_down(platform::Key::Q);
                pin.lean_right_held = input.is_down(platform::Key::E);
                pin.interact_pressed = input.was_pressed(platform::Key::E);
                pin.reload_pressed = input.was_pressed(platform::Key::R);
                pin.holster_pressed = input.was_pressed(platform::Key::Num1); // [1] draw / holster the pistol
            }
            // Gamepad sticks: analog move (left) and look (right), added to the keyboard / mouse.
            if (pad_play && !game_input_blocked && input.pad_connected()) {
                const platform::PadMapping& pm = studio.gamepad_map_;
                f32 sx = 0.0f, sy = 0.0f;
                input.pad_stick(false, pm.deadzone, sx, sy);
                pin.move_axis.x = std::clamp(pin.move_axis.x + sx, -1.0f, 1.0f);
                pin.move_axis.y = std::clamp(pin.move_axis.y + sy, -1.0f, 1.0f);
                input.pad_stick(true, pm.deadzone, sx, sy);
                const f32 look_px = 900.0f * pm.look_speed * dt * user_ctrl.mouse_sens; // full tilt = 900 px/s of mouse
                pin.look_delta.x += sx * look_px;
                pin.look_delta.y += -sy * look_px * (pm.invert_y ? -1.0f : 1.0f);
            }
            pin.aim_held = aim_held && reload_timer < 0.0f;
            pin.fire_pressed = !studio.editor_mode && play_controls_mouse && input.was_pressed(platform::MouseButton::Left);
            pin.fire_held = fire_held;
            const bool melee_mode_now = !studio.editor_mode && psys.has_melee_combat();
            if (!studio.editor_mode && gameplay::is_third_person(psys.camera.perspective) &&
                aim_held && !melee_mode_now && !psys.animator.is_armed()) {
                psys.set_armed(true);
            }
            if (melee_mode_now && !gameplay::is_third_person(psys.camera.perspective)) {
                psys.camera.perspective = gameplay::CameraPerspective::ThirdPersonRight;
                psys.camera.preferred_tps = gameplay::CameraPerspective::ThirdPersonRight;
            }

            // Smooth weapon recoil recovery integrated with Pawn look pitch
            const f32 recover = std::min(recoil_pitch, recoil_pitch * 6.0f * dt);
            recoil_pitch -= recover;
            psys.state.look_pitch = std::clamp(psys.state.look_pitch - recover * 0.75f, -1.45f, 1.45f);

            const bool ragdoll_active_now = studio.is_pawn_ragdoll_active();
            if (ragdoll_active_now) {
                // In Ragdoll mode, keep ONLY mouse orbit look; freeze pawn capsule movement/bob/fire/zoom!
                pin.move_axis = {0.0f, 0.0f};
                pin.jump_pressed = false;
                pin.jump_held = false;
                pin.sprint_held = false;
                pin.crouch_pressed = false;
                pin.crouch_held = false;
                pin.lean_left_held = false;
                pin.lean_right_held = false;
                pin.aim_held = false;
                pin.fire_pressed = false;
                pin.fire_held = false;
                pin.reload_pressed = false;
                pin.zoom_delta = 0.0f;
                psys.state.velocity = {0.0f, 0.0f, 0.0f};
                psys.state.grounded = true;
                psys.state.head_bob_weight = 0.0f;
                psys.state.shake_trauma = 0.0f;
            }

            gameplay::PawnWorldQuery pwq{};
            if (ragdoll_active_now) {
                const Vec3 locked_rag_feet = psys.state.feet_pos;
                pwq.ground_height = [locked_rag_feet](f32, f32) { return locked_rag_feet.y; };
                if (dt > 0.0f) psys.tick(dt, pin, pwq);
                psys.state.feet_pos = locked_rag_feet;
                psys.state.velocity = {0.0f, 0.0f, 0.0f};
                psys.state.grounded = true;
            } else {
                pwq.ground_height = [&](f32 x, f32 z) { return studio.complex_ground_height_at(x, z, feet.y); };
                pwq.gather_colliders = [&](std::vector<gameplay::WorldBoxCollider>& out) {
                    if (!studio.render_controls.player_collision) return;
                    if (!studio.clay_scene && !studio.blank_scene) {
                        for (const village::Collider& c : scene.colliders) {
                            out.push_back({c.center, c.half_extents, c.yaw, gameplay::SurfaceMaterialType::Concrete});
                        }
                    }
                    for (const craft::CraftEntity& e : studio.entities) {
                        // Bodies already in the physics world are resolved with their EXACT shape by resolve_capsule.
                        if (e.phys.body_type == physics::BodyType::Static && e.phys.body_id != physics::kInvalidBody &&
                            studio.rigid_world_.get_body(e.phys.body_id) != nullptr) continue;
                        const bool active_col = e.has_collider && !studio.uses_mesh_collision(e) &&
                                                (e.visible || studio.render_controls.collide_when_hidden);
                        if (active_col && (studio.clay_scene || !e.is_static_village)) {
                            out.push_back({e.world_center(),
                                           {e.half_extents.x * e.scale.x, e.half_extents.y * e.scale.y, e.half_extents.z * e.scale.z},
                                           math::radians(e.rotation_deg.y), gameplay::SurfaceMaterialType::Concrete});
                        }
                    }
                };

                if (studio.render_controls.player_collision && !studio.rigid_world_.bodies().empty() &&
                    !craft::Studio::pawn_legacy_collision()) {
                    pwq.move_capsule = [&](const Vec3& f, const Vec3& v, f32 step_dt, f32 h) {
                        return studio.move_pawn_capsule(f, v, step_dt, h, psys.movement);
                    };
                }
                pwq.resolve_capsule = [&](Vec3& f, f32 r, f32 h, f32 step, f32& stepped) {
                    if (!studio.render_controls.player_collision || studio.rigid_world_.bodies().empty()) return;
                    (void)studio.rigid_world_.resolve_capsule(f, r, h, step, stepped, physics::kLayerStatic | physics::kLayerDefault);
                };
                pwq.raycast = [&](const Vec3& o, const Vec3& d, f32 max_d) -> gameplay::RaycastHit {
                    gameplay::RaycastHit out{};
                    if (studio.rigid_world_.bodies().empty()) return out;
                    if (const auto hit = studio.rigid_world_.raycast(o, d, max_d, physics::kLayerStatic | physics::kLayerDefault, true)) {
                        out.hit = true;
                        out.distance = hit->distance;
                        out.point = hit->point;
                        out.normal = hit->normal;
                    }
                    return out;
                };
                if (dt > 0.0f) psys.tick(dt, pin, pwq); // paused / game over: the pawn holds still
            }

            // Instant Mixamo TPS Locomotion Pack on pressing [V] into TPS if no character is loaded yet
            if (pin.camera_toggle_pressed) {
                studio.toast(gameplay::is_third_person(psys.camera.perspective)
                    ? "Camera: Third-Person [V]"
                    : "Camera: First-Person [V]");
            }
            if (gameplay::is_third_person(psys.camera.perspective) &&
                (!studio.has_pawn_character_gpu() || !psys.animator.has_character())) {
                const Vec3 keep_feet = psys.state.feet_pos;
                const f32 keep_yaw = psys.state.look_yaw;
                const f32 keep_pitch = psys.state.look_pitch;
                const gameplay::CameraPerspective keep_persp = psys.camera.perspective;
                if (studio.load_tps_locomotion_pack(world)) {
                    psys.camera.perspective = gameplay::is_third_person(keep_persp)
                        ? keep_persp : gameplay::CameraPerspective::ThirdPersonRight;
                    psys.camera.preferred_tps = psys.camera.perspective;
                    psys.begin_play(keep_feet, keep_yaw);
                    psys.state.look_pitch = keep_pitch;
                    gameplay::PawnInputState sync_in{};
                    sync_in.move_axis = pin.move_axis;
                    sync_in.sprint_held = pin.sprint_held;
                    sync_in.crouch_held = pin.crouch_held;
                    sync_in.aim_held = pin.aim_held;
                    psys.tick(std::max(dt, 1.0f / 60.0f), sync_in, pwq);
                }
            }

            // ---- NOVA Smart AI pawns (opt-in Play Mode Debug Hotkeys): [N] spawn one ahead, [Shift+N] remove all
            if (studio.play_debug_hotkeys && !studio.wants_keyboard() && !game_input_blocked && input.was_pressed(platform::Key::N)) {
                if (input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift)) {
                    studio.ai_clear();
                    studio.toast("Smart AI: all removed");
                } else {
                    (void)studio.ai_spawn(world, psys.state.feet_pos, psys.state.look_yaw);
                }
            }
            if (studio.ai_count() > 0 && dt > 0.0f) {
                // World ray for AI eyes, whiskers and bullets: level colliders, editor entities, mesh-collision
                // buildings and terrain (the same blockers the player's bullets use).
                auto ai_world_ray = [&](const Vec3& o, const Vec3& d, f32 max_t) -> f32 {
                    f32 best = max_t;
                    if (!studio.clay_scene && !studio.blank_scene) {
                        for (const village::Collider& c : scene.colliders) {
                            f32 t;
                            Vec3 n;
                            if (ray_obb(o, d, c, t, n) && t < best) best = t;
                        }
                    }
                    for (const craft::CraftEntity& e : studio.entities) {
                        const bool active_col = e.has_collider && !studio.uses_mesh_collision(e) &&
                                                (e.visible || studio.render_controls.collide_when_hidden);
                        if (!active_col || !(studio.clay_scene || !e.is_static_village)) continue;
                        if (e.kind == craft::EntityKind::PlayerPawn) continue;
                        const village::Collider ec{
                            e.world_center(),
                            {e.half_extents.x * e.scale.x, e.half_extents.y * e.scale.y, e.half_extents.z * e.scale.z},
                            math::radians(e.rotation_deg.y)};
                        f32 t;
                        Vec3 n;
                        if (ray_obb(o, d, ec, t, n) && t < best) best = t;
                    }
                    if (const auto chit = studio.rigid_world_.raycast(o, d, best, physics::kLayerStatic, true);
                        chit && chit->distance < best) {
                        best = chit->distance;
                    }
                    if (!studio.blank_scene && !studio.clay_scene && (max_t > 3.0f || std::abs(d.y) >= 0.05f)) {
                        if (f32 t; ray_terrain(o, d, std::min(best, 400.0f), t) && t < best) best = t;
                    }
                    return best;
                };
                gameplay::AiWorldQuery awq;
                awq.line_of_sight = [&](const Vec3& a, const Vec3& b) {
                    const Vec3 ab = b - a;
                    const f32 len = math::length(ab);
                    if (len < 1e-3f) return true;
                    return ai_world_ray(a, ab * (1.0f / len), len) >= len - 0.05f;
                };
                awq.find_path = [&](const Vec3& a, const Vec3& b) {
                    return studio.navmesh_find_path(world, a, b);
                };
                ai_shots.clear();
                studio.ai_tick(dt, world, psys, ai_noise_shot, pwq, awq, camera.position, ai_shots);
                const bool player_blocking = !studio.editor_mode && psys.has_melee_combat() && aim_held;
                for (const gameplay::AiShot& sh : ai_shots) {
                    const bool is_melee_strike = sh.range <= 4.0f;
                    f32 t_world = ai_world_ray(sh.origin, sh.direction, sh.range);
                    f32 t_player = 0.0f;
                    const bool player_alive = psys.state.health > 0.0f;
                    if (player_alive && craft::Studio::ray_hits_pawn(sh.origin, sh.direction, psys.state.feet_pos, t_world, t_player)) {
                        const f32 eff_dmg = player_blocking ? (sh.damage * 0.25f) : sh.damage;
                        psys.state.health = std::max(0.0f, psys.state.health - eff_dmg);
                        psys.state.shake_trauma = std::min(1.0f, psys.state.shake_trauma + (player_blocking ? 0.12f : 0.28f));
                        (void)psys.apply_hit(sh.origin + sh.direction * t_player, sh.direction, player_blocking ? 0.45f : 1.35f);
                        if (!headless) studio.play_bullet_impact(sh.origin + sh.direction * t_player, player_blocking, rng.range(0.80f, 0.95f), false);
                        if (psys.state.health <= 0.0f) {
                            studio.player_killed(world, sh.direction); // death ragdoll, get-up after 4 s
                        }
                    } else if (!is_melee_strike && t_world < sh.range) {
                        const Vec3 p = sh.origin + sh.direction * t_world;
                        spawn_impact(p, -sh.direction, false);
                        if (!headless) studio.play_bullet_impact(p, false, rng.range(0.90f, 1.12f), false);
                    }
                    if (!headless && !is_melee_strike) {
                        studio.play_weapon_fire(sh.origin, rng.range(0.94f, 1.04f), rng.range(0.55f, 0.75f));
                    }
                }
            }
            ai_noise_shot = false;
            studio.tick_game_flow(dt, world); // Phase H.1: level switch / restart / loaded save, play clock
            studio.tick_player_death(dt, world);
            if (dt > 0.0f) {
                studio.broadcast_player_signals(psys); // player.jump / hurt / death ... -> actor rules "On Signal"
                studio.step_smart_actors(dt, psys.state.feet_pos, psys.state.camera.forward,
                                         !game_input_blocked && input.was_pressed(platform::Key::E),
                                         !game_input_blocked && input.was_pressed(platform::Key::Space),
                                         psys.state.velocity, psys.state.health, psys.state.max_health, world);
            }

            // Sync Play Mode camera, physics, audio, skinning & Blueprint action events!
            feet = psys.state.feet_pos;
            velocity = psys.state.velocity;
            grounded = psys.state.grounded;
            yaw = psys.state.look_yaw;
            pitch = psys.state.look_pitch;
            sprint = psys.state.is_sprinting;
            move_speed = psys.state.horizontal_speed;
            bob_amount = psys.state.head_bob_weight;
            bob_phase = psys.state.head_bob_phase;

            camera.position = psys.state.camera.position;
            camera.target = psys.state.camera.target;
            camera.up = psys.state.camera.up;
            forward = psys.state.camera.forward;
            right = psys.state.camera.right;
            up = psys.state.camera.up;

            // Stage 3: Live Procedural Head & Chest Look-At follows free TPS look direction naturally
            if (gameplay::is_third_person(psys.camera.perspective) && !studio.is_pawn_ragdoll_active()) {
                psys.animator.set_look_at_target(camera.position + forward * 12.0f, 0.85f);
            } else {
                psys.animator.clear_look_at();
            }

            if (!headless) {
                studio.dispatch_pawn_audio_events(psys.audio_events());
            }
            studio.dispatch_pawn_anim_notifies(psys.anim_notifies());
            for (const auto& ae : psys.action_events()) {
                if (ae.kind == gameplay::PawnActionEvent::Kind::DebugLog && !ae.message.empty()) {
                    studio.toast("[BP] " + ae.message);
                } else if (ae.kind == gameplay::PawnActionEvent::Kind::SpawnMuzzleFlash) {
                    flash_timer = std::max(flash_timer, 0.055f);
                } else if (ae.kind == gameplay::PawnActionEvent::Kind::UiShowPanel) {
                    hud_ui.open_panel(ae.message);
                } else if (ae.kind == gameplay::PawnActionEvent::Kind::UiHidePanel) {
                    hud_ui.close_panel(ae.message);
                } else if (ae.kind == gameplay::PawnActionEvent::Kind::UiNotify) {
                    // Format: "Title | Subtitle | channel" (subtitle & channel optional)
                    auto trim_sv = [](std::string_view sv) -> std::string {
                        while (!sv.empty() && sv.front() == ' ') sv.remove_prefix(1);
                        while (!sv.empty() && sv.back() == ' ') sv.remove_suffix(1);
                        return std::string(sv);
                    };
                    std::string title = ae.message, sub, ch = "toast";
                    if (const usize p1 = ae.message.find('|'); p1 != std::string::npos) {
                        title = trim_sv(std::string_view(ae.message).substr(0, p1));
                        const std::string_view rest = std::string_view(ae.message).substr(p1 + 1);
                        if (const usize p2 = rest.find('|'); p2 != std::string::npos) {
                            sub = trim_sv(rest.substr(0, p2));
                            ch = trim_sv(rest.substr(p2 + 1));
                        } else {
                            sub = trim_sv(rest);
                        }
                    }
                    hud_ui.push_notification(std::move(title), std::move(sub), ch.empty() ? "toast" : ch,
                                             ae.scalar > 0.2f ? ae.scalar : 3.8f,
                                             studio.game_ui_studio_.dynamic_icon_path);
                } else if (ae.kind == gameplay::PawnActionEvent::Kind::UiSetImage) {
                    if (const usize eq = ae.message.find('='); eq != std::string::npos) {
                        std::string slot_k = ae.message.substr(0, eq);
                        std::string img_p = ae.message.substr(eq + 1);
                        studio.set_game_ui_dynamic_image(slot_k, img_p);
                    } else if (!ae.message.empty()) {
                        studio.set_game_ui_dynamic_image("bp.WeaponIcon", ae.message);
                    }
                } else if (ae.kind == gameplay::PawnActionEvent::Kind::UiWorldMarker) {
                    if (ae.message.empty()) {
                        hud_ui.clear_world_markers();
                    } else {
                        std::string tpl = "interact", title = ae.message;
                        if (const usize p1 = ae.message.find('|'); p1 != std::string::npos) {
                            tpl = ae.message.substr(0, p1);
                            while (!tpl.empty() && tpl.back() == ' ') tpl.pop_back();
                            title = ae.message.substr(p1 + 1);
                            while (!title.empty() && title.front() == ' ') title.erase(title.begin());
                        }
                        renderer::WebUiRuntime::WorldMarkerInstance wm{};
                        wm.id = "bp_marker_" + tpl;
                        wm.template_name = tpl;
                        wm.world_pos = ae.origin;
                        wm.title = std::move(title);
                        wm.progress01 = ae.scalar;
                        wm.clamp_to_edge = (ae.direction.x > 0.5f);
                        wm.show_distance = true;
                        hud_ui.submit_world_marker(std::move(wm));
                    }
                } else if (ae.kind == gameplay::PawnActionEvent::Kind::SendSignal) {
                    studio.broadcast_player_blueprint_signal(ae.message, ae.scalar, ae.origin);
                } else if (ae.kind == gameplay::PawnActionEvent::Kind::TriggerExplosion) {
                    const int pid = (ae.direction.y >= -0.5f) ? static_cast<int>(std::round(ae.direction.y)) : -1;
                    studio.trigger_realistic_explosion(world, ae.origin, ae.scalar, ae.direction.x, pid);
                }
            }
            if (active_pawn_idx >= 0) {
                studio.entities[static_cast<usize>(active_pawn_idx)].pawn->third_person =
                    gameplay::is_third_person(psys.camera.perspective);
            }

            // Opt-in Play Mode Debug Hotkeys: [J] Active Ragdoll | [H] Euphoria Hit Reaction
            if (studio.play_debug_hotkeys && !studio.wants_keyboard() && !game_input_blocked) {
                if (input.was_pressed(platform::Key::J)) {
                    studio.cycle_pawn_ragdoll(world, feet, psys.state.body_yaw, velocity);
                } else if (input.was_pressed(platform::Key::H)) {
                    static u32 s_hit_cycle = 0u;
                    static constexpr physics::RagdollPart kHitParts[4] = {
                        physics::RagdollPart::Chest, physics::RagdollPart::RightUpperArm,
                        physics::RagdollPart::LeftUpperLeg, physics::RagdollPart::Head
                    };
                    const physics::RagdollPart hp = kHitParts[s_hit_cycle++ & 3u];
                    const f32 imp_mag = (hp == physics::RagdollPart::Head) ? 26.0f : 52.0f;
                    const Vec3 hit_dir = math::normalize(Vec3{-forward.x, 0.12f, -forward.z});
                    studio.trigger_pawn_hit_reaction(world, feet, psys.state.body_yaw, velocity, hp, hit_dir * imp_mag);
                }
            }
            static Vec3 s_smoothed_rag_feet{0.0f, 0.0f, 0.0f};
            static bool s_smoothed_rag_init = false;
            if (studio.is_pawn_ragdoll_active()) {
                Vec3 rag_com = feet + Vec3{0.0f, 0.9f, 0.0f};
                const bool lmb_dn = play_controls_mouse && !game_input_blocked && input.is_down(platform::MouseButton::Left);
                const bool lmb_pr = play_controls_mouse && !game_input_blocked && input.was_pressed(platform::MouseButton::Left);
                static Vec3 s_frozen_rag_com{0.0f, 0.0f, 0.0f};
                if (dt > 0.0f || studio.game_ended()) { // Game Over: the body keeps falling behind the end screen
                    studio.step_pawn_ragdoll(world, camera.position, forward, lmb_dn, lmb_pr, input.wheel_delta(), rag_com,
                                             dt > 0.0f ? dt : frame_dt, false);
                    s_frozen_rag_com = rag_com;
                } else {
                    rag_com = s_frozen_rag_com; // paused: the body holds still
                }
                // Keep Play Mode TPS camera orbiting smoothly around the live ragdoll COM without micro-jitter!
                const Vec3 target_feet = {rag_com.x, std::max(0.0f, rag_com.y - 0.85f), rag_com.z};
                if (!s_smoothed_rag_init) {
                    s_smoothed_rag_feet = target_feet;
                    s_smoothed_rag_init = true;
                } else {
                    const f32 alpha = 1.0f - std::exp(-10.0f * dt);
                    s_smoothed_rag_feet = math::lerp(s_smoothed_rag_feet, target_feet, alpha);
                }
                psys.state.feet_pos = s_smoothed_rag_feet;
                psys.state.velocity = {0.0f, 0.0f, 0.0f};
                feet = psys.state.feet_pos;
                psys.state.camera.render_character_body = true;
                psys.state.camera.render_fps_viewmodel = false;
            } else {
                s_smoothed_rag_init = false;
                studio.update_pawn_character_skinning(world);
            }
        }

        // ---- weapon (active only in Play mode)
        ads = approach(ads, (!studio.editor_mode && aim_held && reload_timer < 0.0f && !sprint) ? 1.0f : 0.0f, 14.0f, dt);
        if (!studio.editor_mode) {
            camera.z_near = 0.025f; // 2.5cm near plane prevents ADS weapon receiver/dust-cover clipping!
            studio.push_rigid_bodies_by_player(feet, velocity);
            // Play Mode Throw Wrecking Ball: [G] Steel 140kg | [Shift+G] Heavy Wrecking Ball 350kg | [B] Rubber 2kg!
            if (play_controls_mouse && !studio.wants_keyboard()) {
                if (input.was_pressed(platform::Key::G)) {
                    const bool super_heavy = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
                    studio.launch_physics_ball(world, camera.position, forward, true, super_heavy);
                    pro_cam.on_throw(super_heavy);
                } else if (input.was_pressed(platform::Key::B)) {
                    studio.launch_physics_ball(world, camera.position, forward, false, false);
                    pro_cam.on_throw(false);
                } else if (input.was_pressed(platform::Key::X)) {
                    studio.detonate_at_aim(world, camera.position, forward);
                    pro_cam.on_throw(true);
                } else if (input.was_pressed(platform::Key::K) && studio.is_fracture_arena_active()) {
                    studio.reset_fracture_arena_play(world);
                }
            }
            if (studio.camera_rig.apply_in_play_mode) {
                camera.up = studio.camera_rig.rolled_up(forward);
            } else {
                camera.up = studio.pawn_system().state.camera.up;
            }
        } else {
            pro_cam.reset();
            static bool editor_man_autoload_tried = false;
            if (!editor_man_autoload_tried && !studio.has_pawn_character_gpu()) {
                for (const auto& e : studio.entities) {
                    if (e.kind == craft::EntityKind::PlayerPawn && e.visible) {
                        editor_man_autoload_tried = true;
                        (void)studio.load_tps_locomotion_pack(world);
                        break;
                    }
                }
            }
            if (studio.is_pawn_ragdoll_active()) {
                Vec3 sim_com{};
                studio.step_pawn_ragdoll(world, camera.position, forward, false, false, 0.0f, sim_com, dt, true);
            } else if (studio.has_pawn_character_gpu()) {
                if (!studio.tick_anim_graph_preview_if_active(dt)) {
                    studio.pawn_system().tick_editor_preview(dt, studio.pawn_preview_slot());
                }
                studio.update_pawn_character_skinning(world);
            }
        }
        fire_cooldown -= dt;
        flash_timer -= dt;
        const bool ragdoll_suppress_weapon = studio.is_pawn_ragdoll_active();
        if (ragdoll_suppress_weapon) {
            pro_cam.reset();
        }
        const bool reload_pressed = (!studio.editor_mode && !ragdoll_suppress_weapon && input.was_pressed(platform::Key::R)) ||
                                    (script_reload && frame + 50 == max_frames);
        if (script_reload && frame + 51 == max_frames) {
            ammo = 0; // scripted: show the full (empty-magazine) reload
        }
        if ((reload_pressed && ammo < kMagSize && reload_timer < 0.0f) ||
            (!ragdoll_suppress_weapon && fire_held && ammo == 0 && reload_timer < 0.0f && fire_cooldown <= 0.0f)) {
            reload_timer = 0.0f;
            pro_cam.on_reload_start(ammo == 0);
            if (rig) {
                reload_duration = rig->start_reload(ammo == 0);
            }
            if (!headless) {
                studio.play_weapon_reload(camera.position);
            }
        }
        if (reload_timer >= 0.0f) {
            reload_timer += dt;
            pro_cam.tick_reload(reload_timer, reload_duration);
            if (reload_timer >= reload_duration) {
                reload_timer = -1.0f;
                ammo = kMagSize;
            }
        }
        const Vec3 eye = camera.position;
        const bool is_tps_active = !studio.editor_mode && gameplay::is_third_person(studio.pawn_system().camera.perspective);
        const bool is_melee_pawn = !studio.editor_mode && studio.pawn_system().has_melee_combat();
        if (is_melee_pawn && !ragdoll_suppress_weapon && play_controls_mouse && !studio.wants_keyboard()) {
            auto& ps_m = studio.pawn_system();
            const bool shift_down = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
            const bool heavy_req = input.was_pressed(platform::Key::Q) ||
                                   (shift_down && input.was_pressed(platform::MouseButton::Left));
            const bool light_req = !heavy_req && input.was_pressed(platform::MouseButton::Left);
            const bool taunt_req = input.was_pressed(platform::Key::T);
            if (aim_held && fire_cooldown <= 0.0f &&
                ps_m.animator.slot_bindings()[static_cast<usize>(gameplay::AnimSlot::Custom1)].clip_index >= 0) {
                ps_m.animator.trigger_upper_body_action(gameplay::AnimSlot::Custom1, 0.08f, 1.0f);
            }
            if (taunt_req && fire_cooldown <= 0.0f &&
                ps_m.animator.slot_bindings()[static_cast<usize>(gameplay::AnimSlot::Custom3)].clip_index >= 0) {
                ps_m.animator.trigger_slot_override(gameplay::AnimSlot::Custom3, 0.12f, 1.0f);
                fire_cooldown = 1.0f;
            } else if ((light_req || heavy_req) && fire_cooldown <= 0.0f) {
                const bool use_heavy = heavy_req &&
                    ps_m.animator.slot_bindings()[static_cast<usize>(gameplay::AnimSlot::Custom0)].clip_index >= 0;
                ps_m.animator.trigger_slot_override(
                    use_heavy ? gameplay::AnimSlot::Custom0 : gameplay::AnimSlot::Melee, 0.07f,
                    use_heavy ? 1.05f : 1.15f);
                fire_cooldown = use_heavy ? 0.68f : 0.40f;
                ai_noise_shot = true;
                std::vector<Vec3> hit_pts;
                const int n_hit = studio.ai_apply_melee_arc(
                    ps_m.state.feet_pos, forward, use_heavy ? 3.85f : 3.25f, use_heavy ? 75.0f : 58.0f,
                    use_heavy ? 68.0f : 34.0f, use_heavy, hit_pts);
                if (n_hit > 0) {
                    hits += static_cast<u32>(n_hit);
                    ps_m.state.shake_trauma = std::min(1.0f, ps_m.state.shake_trauma + (use_heavy ? 0.34f : 0.18f));
                    for (const Vec3& hp : hit_pts) {
                        spawn_impact(hp, -forward, true);
                        if (!headless) studio.play_bullet_impact(hp, true, rng.range(0.75f, 0.95f), false);
                    }
                } else {
                    ps_m.state.shake_trauma = std::min(1.0f, ps_m.state.shake_trauma + (use_heavy ? 0.12f : 0.05f));
                }
            }
        }
        const f32 fire_interval = is_tps_active ? 0.20f : kFireInterval; // Semi-auto pistol cadence (~300 RPM) vs full-auto rifle (600 RPM)
        if (!is_melee_pawn && !ragdoll_suppress_weapon && fire_held && ammo > 0 && reload_timer < 0.0f && fire_cooldown <= 0.0f && !sprint) {
            fire_cooldown += fire_interval;
            fire_cooldown = std::max(fire_cooldown, 0.0f);
            --ammo;
            ++shots_fired;
            ai_noise_shot = true;
            flash_timer = 0.045f;
            flash_roll = rng.range(0.0f, math::kPi * 2.0f);
            if (rig && !is_tps_active) {
                rig->fire();
            }
            if (is_tps_active && !studio.pawn_system().animator.is_armed()) {
                studio.pawn_system().set_armed(true);
            }
            // Drive live TPS character pistol stance + baked Pistol_Fire state machine + backward recoil springs!
            studio.pawn_system().state.is_firing = true;
            studio.pawn_system().animator.trigger_recoil_kick(ads > 0.5f ? 0.78f : 1.00f);
            if (!headless) {
                studio.play_weapon_fire(eye + forward * 0.55f, rng.range(0.965f, 1.035f), rng.range(0.94f, 1.05f));
            }
            kick = std::min(kick + 1.0f, 2.5f);
            pro_cam.on_shoot(ads, rng);
            const f32 climb = math::radians(rng.range(0.55f, 0.85f)) * (1.0f - 0.35f * ads);
            pitch = std::min(pitch + climb, 1.45f);
            recoil_pitch += climb;
            yaw += math::radians(rng.range(-0.25f, 0.3f));

            // Bullet: hitscan with cone spread (tighter when aiming, wider when moving).
            const f32 spread = math::radians(math::lerp(1.6f, 0.12f, ads) + std::min(move_speed, 6.0f) * 0.25f);
            const f32 a = rng.range(0.0f, math::kPi * 2.0f), r = std::sqrt(rng.uniform()) * spread;
            const Vec3 dir = math::normalize(forward + right * (std::cos(a) * r) + up * (std::sin(a) * r));
            Hit hit;
            {
                Vec3 fhit{};
                if (studio.shoot_fracture_walls(eye, dir, 95.0f, fhit)) {
                    const f32 ft = math::length(fhit - eye);
                    if (ft < hit.t) hit = {ft, -dir, Hit::Kind::Wall, -1};
                }
            }
            for (usize i = 0; i < targets.size(); ++i) {
                f32 t;
                Vec3 n;
                if (ray_target(eye, dir, targets[i], t, n) && t < hit.t) {
                    hit = {t, n, Hit::Kind::Target, static_cast<int>(i)};
                }
            }
            if (studio.render_controls.player_collision) {
                if (!studio.clay_scene && !studio.blank_scene) {
                    for (const village::Collider& c : scene.colliders) {
                        f32 t;
                        Vec3 n;
                        if (ray_obb(eye, dir, c, t, n) && t < hit.t) {
                            hit = {t, n, Hit::Kind::Wall, -1};
                        }
                    }
                }
                int hit_wall_ent = -1;
                int hit_phys_ent = -1;
                int hit_smart_ent = -1;
                for (usize ei = 0; ei < studio.entities.size(); ++ei) {
                    const craft::CraftEntity& e = studio.entities[ei];
                    const bool active_col = e.has_collider && !studio.uses_mesh_collision(e) &&
                                            (e.visible || studio.render_controls.collide_when_hidden);
                    if (active_col && (studio.clay_scene || !e.is_static_village)) {
                        const village::Collider ec{
                            e.world_center(),
                            {e.half_extents.x * e.scale.x, e.half_extents.y * e.scale.y, e.half_extents.z * e.scale.z},
                            math::radians(e.rotation_deg.y)};
                        f32 t;
                        Vec3 n;
                        if (ray_obb(eye, dir, ec, t, n) && t < hit.t) {
                            if (e.kind == craft::EntityKind::DestructibleWall &&
                                !studio.wall_bullet_is_solid(e, eye + dir * t)) {
                                // Already breached hole: bullet passes cleanly straight through the wall!
                                continue;
                            }
                            hit = {t, n, Hit::Kind::Wall, -1};
                            hit_wall_ent = (e.kind == craft::EntityKind::DestructibleWall) ? static_cast<int>(ei) : -1;
                            hit_phys_ent = (e.phys.body_type == physics::BodyType::Dynamic) ? static_cast<int>(ei) : -1;
                            hit_smart_ent = (e.smart->enabled && e.smart->destructible && !e.smart->destroyed) ? static_cast<int>(ei) : -1;
                        }
                    }
                }
                if (hit_wall_ent >= 0 && hit_wall_ent < static_cast<int>(studio.entities.size())) {
                    studio.hit_destructible_wall_bullet(world, studio.entities[static_cast<usize>(hit_wall_ent)],
                                                        eye + dir * hit.t, dir);
                }
                if (hit_smart_ent >= 0) {
                    (void)studio.damage_smart_actor(hit_smart_ent, 25.0f, eye + dir * hit.t, dir, world);
                } else if (hit_phys_ent >= 0) {
                    studio.apply_bullet_impulse_to_rigid_body(hit_phys_ent, eye + dir * hit.t, dir, 135.0f);
                }
                // Exact per-triangle Jolt BVH raycast for Complex Collision buildings (bullets pass through open doors/windows!)
                if (const auto chit = studio.rigid_world_.raycast(eye, dir, hit.t, physics::kLayerStatic, true);
                    chit && chit->distance < hit.t) {
                    if (chit->user_tag < studio.entities.size() &&
                        studio.uses_mesh_collision(studio.entities[static_cast<usize>(chit->user_tag)])) {
                        hit = {chit->distance, chit->normal, Hit::Kind::Wall, -1};
                    }
                }
            }
            if (f32 t; ray_terrain(eye, dir, std::min(hit.t, 400.0f), t) && t < hit.t) {
                const Vec3 p = eye + dir * t;
                hit = {t, terrain_normal(p.x, p.z), Hit::Kind::Terrain, -1};
            }
            bool hit_water = false;
            for (const craft::CraftEntity& e : studio.entities) {
                if (!e.visible || e.kind != craft::EntityKind::Water) continue;
                const Vec3 c = e.world_center();
                if (std::abs(dir.y) > 1e-4f) {
                    const f32 tw = (c.y - eye.y) / dir.y;
                    if (tw > 0.1f && tw < hit.t) {
                        const Vec3 wp = eye + dir * tw;
                        const f32 hx = std::max(e.half_extents.x * e.scale.x, 0.25f);
                        const f32 hz = std::max(e.half_extents.z * e.scale.z, 0.25f);
                        if (std::abs(wp.x - c.x) <= hx && std::abs(wp.z - c.z) <= hz) {
                            hit = {tw, {0.0f, 1.0f, 0.0f}, Hit::Kind::Wall, -1};
                            hit_water = true;
                        }
                    }
                }
            }
            // Smart AI pawns (body capsule / head sphere) in front of everything else the bullet would hit
            {
                f32 ai_t = 0.0f;
                int ai_idx = -1;
                bool ai_head = false;
                if (studio.ai_raycast(eye, dir, hit.t, ai_t, ai_idx, ai_head)) {
                    (void)studio.ai_apply_hit(ai_idx, ai_head, studio.pawn_system().state.feet_pos, eye + dir * ai_t, dir);
                    hit = {ai_t, -dir, Hit::Kind::Wall, -1};
                    ++hits;
                }
            }
            if (hit.kind != Hit::Kind::None) {
                const Vec3 p = eye + dir * hit.t;
                spawn_impact(p, hit.normal, hit.kind == Hit::Kind::Target);
                if (!headless) {
                    studio.play_bullet_impact(p, hit.kind == Hit::Kind::Target, rng.range(0.90f, 1.12f), hit_water);
                }
                if (hit.kind == Hit::Kind::Target) {
                    Target& t = targets[static_cast<usize>(hit.target)];
                    t.velocity += 7.0f;
                    ++hits;
                }
            }
        }
        kick = approach(kick, 0.0f, 9.0f, dt);
        if (!studio.editor_mode) {
            const f32 base_fov_deg = studio.camera_rig.apply_in_play_mode
                ? studio.camera_rig.target_fov_y_deg()
                : studio.pawn_system().state.camera.fov_y_deg;
            if (ragdoll_suppress_weapon) {
                camera.fov_y = math::radians(std::clamp(base_fov_deg, 22.0f, 108.0f));
            } else {
                pro_cam.update_and_apply(dt, camera, forward, right, camera.up, base_fov_deg, ads, move_speed, sprint);
            }
        }

        // ---- targets: hinged plates that fall when hit; round resets once all are down
        int down = 0;
        for (Target& t : targets) {
            if (t.velocity > 0.0f || t.angle > 0.0f) {
                t.velocity -= 9.0f * std::cos(t.angle) * dt * (t.angle < 0.3f ? 0.3f : 1.0f);
                t.angle += t.velocity * dt;
                if (t.angle >= 1.45f) {
                    t.angle = 1.45f;
                    t.velocity = 0.0f;
                    t.down = true;
                } else if (t.angle <= 0.0f) {
                    t.angle = 0.0f;
                    t.velocity = 0.0f;
                }
            }
            down += t.down ? 1 : 0;
        }
        if (down == static_cast<int>(targets.size())) {
            if (reset_timer < 0.0f) {
                reset_timer = 3.0f;
                NOVA_INFO("Guerrilla", "all {} targets down in {:.1f} s ({} hits / {} shots)", targets.size(),
                          round_time, hits, shots_fired);
            }
            reset_timer -= dt;
            if (reset_timer <= 0.0f) {
                for (Target& t : targets) {
                    t.angle = 0.0f;
                    t.velocity = 0.0f;
                    t.down = false;
                }
                reset_timer = -1.0f;
                round_time = 0.0f;
            }
        } else {
            round_time += dt;
        }

        // ---- particles
        for (Particle& q : particles) {
            q.life += dt;
            q.velocity.y -= kGravity * dt;
            q.position += q.velocity * dt;
            q.spin += dt * 12.0f;
            const f32 g = village::terrain_height(q.position.x, q.position.z);
            if (q.position.y < g + q.size) {
                q.position.y = g + q.size;
                q.velocity = Vec3{q.velocity.x * 0.4f, -q.velocity.y * 0.25f, q.velocity.z * 0.4f};
            }
        }
        std::erase_if(particles, [](const Particle& q) { return q.life >= q.max_life; });
        if (studio.cutscene_camera_override_active()) {
            studio.apply_cutscene_camera_override(camera);
        }

