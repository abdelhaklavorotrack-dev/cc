    static void draw_neon_bezier_wire(renderer::UiOverlay& ui, Vec2 p0, Vec2 p3, f32 sc,
                                      const Vec4& glow_col, const Vec4& core_col) {
        const f32 dx = std::max(34.0f * sc, std::abs(p3.x - p0.x) * 0.52f);
        const Vec2 p1{p0.x + dx, p0.y};
        const Vec2 p2{p3.x - dx, p3.y};
        constexpr int kSteps = 18;
        Vec2 prev = p0;
        for (int i = 1; i <= kSteps; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(kSteps);
            const f32 u = 1.0f - t;
            const f32 w0 = u * u * u, w1 = 3.0f * u * u * t, w2 = 3.0f * u * t * t, w3 = t * t * t;
            const Vec2 cur{p0.x * w0 + p1.x * w1 + p2.x * w2 + p3.x * w3,
                           p0.y * w0 + p1.y * w1 + p2.y * w2 + p3.y * w3};
            ui.line(prev.x, prev.y, cur.x, cur.y, 4.8f * sc, glow_col);
            ui.line(prev.x, prev.y, cur.x, cur.y, 2.0f * sc, core_col);
            prev = cur;
        }
    }

    // Fullscreen Asset / Material Studio: the window fills the application (kept in sync with resizes).
    void set_mat_graph_fullscreen(const renderer::UiCtx& uictx, f32 sc, bool on) {
        auto& w = win_mat_graph_;
        if (on && !mat_graph_.fullscreen) {
            mat_graph_.fs_restore = {w.x, w.y, w.w, w.h};
            mat_graph_.fs_was_docked = w.docked;
            w.docked = false;
            w.minimized = false;
            mat_graph_.fullscreen = true;
        } else if (!on && mat_graph_.fullscreen) {
            w.x = mat_graph_.fs_restore.x;
            w.y = mat_graph_.fs_restore.y;
            w.w = mat_graph_.fs_restore.z;
            w.h = mat_graph_.fs_restore.w;
            w.docked = mat_graph_.fs_was_docked;
            mat_graph_.fullscreen = false;
        }
        if (mat_graph_.fullscreen) {
            w.x = 6.0f * sc;
            w.y = 44.0f * sc;
            w.w = std::max(w.min_w, (uictx.screen_w - 12.0f * sc) / sc);
            w.h = std::max(w.min_h, (uictx.screen_h - 50.0f * sc) / sc);
        }
    }

    void draw_material_graph_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                    const platform::Input& input, f32 sc, bool is_focused, bool lmb_dbl) {
        ensure_mat_graph_initialized();
        // Auto-sync Material Editor live whenever the user clicks/selects a different entity or drops a new material in Viewport!
        if (!win_mat_graph_.minimized && selected >= 0 && selected < static_cast<int>(entities.size())) {
            auto& cur_e = entities[static_cast<usize>(selected)];
            (void)ensure_entity_guid(cur_e);
            const f32 cur_pmid = cur_e.poly_slot_colors.empty() ? -1.0f : cur_e.poly_slot_colors[0].w;
            const bool vp_changed = (cur_e.guid != mat_graph_.synced_vp_guid) ||
                                    (cur_e.material.id != mat_graph_.synced_vp_mat_id) ||
                                    (cur_e.material_path != mat_graph_.synced_vp_mat_path) ||
                                    (cur_e.material.id == 0u && std::abs(cur_pmid - mat_graph_.synced_vp_poly_mat_id) > 0.1f);
            if (vp_changed) {
                sync_material_graph_from_selected(&world);
            }
        }
        if (mat_graph_.fullscreen) {
            if (input.was_pressed(platform::Key::Escape)) set_mat_graph_fullscreen(uictx, sc, false);
            else set_mat_graph_fullscreen(uictx, sc, true); // track window resizes
        }
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        // Silky smooth 180ms cubic ease-out entrance animation (floating windows only!)
        mat_graph_.open_anim = std::min(1.0f, mat_graph_.open_anim + 0.09f);
        const f32 ease = 1.0f - (1.0f - mat_graph_.open_anim) * (1.0f - mat_graph_.open_anim) * (1.0f - mat_graph_.open_anim);
        const bool was_docked = win_mat_graph_.docked;
        const f32 saved_y = win_mat_graph_.y;
        if (!was_docked) win_mat_graph_.y = saved_y + (1.0f - ease) * 14.0f;

        const std::string win_title = !mat_graph_.model_name.empty()
            ? ("NOVA Material Studio  —  " + mat_graph_.model_name)
            : ("NOVA Material Studio  —  " + mat_graph_.name);
        if (!uictx.begin_floating_window(win_mat_graph_, win_title, renderer::UiIcon::Material,
                                         Vec4{0.72f, 0.42f, 1.00f, 1.0f}, floating_z_counter_, is_focused, lmb_dbl, 0.0f)) {
            if (!was_docked) win_mat_graph_.y = saved_y;
            return;
        }
        if (!was_docked) win_mat_graph_.y = saved_y;

        // Poll non-blocking async 3D preview + full GLB (materials, textures, skeleton, animations) arrival
        bool is_loading_preview = false;
        if (mat_graph_.async_preview) {
            std::lock_guard lk(mat_graph_.async_preview->mtx);
            is_loading_preview = mat_graph_.async_preview->loading;
            if (mat_graph_.async_preview->has_ready) {
                mat_graph_.model_preview_mesh = std::move(mat_graph_.async_preview->ready_mesh);
                if (mat_graph_.async_preview->has_ready_model) {
                    mat_graph_.loaded_model = std::move(mat_graph_.async_preview->ready_model);
                    mat_graph_.has_loaded_model = true;
                    mat_graph_.async_preview->has_ready_model = false;
                    // Auto-activate animation 0 if the GLB carries skeletal/node animations!
                    if (!mat_graph_.loaded_model.animations.empty()) {
                        mat_graph_.model_anim_idx = 0;
                        mat_graph_.model_anim_playing = true;
                        mat_graph_.model_anim_time = 0.0f;
                        mat_graph_.model_last_tick = std::chrono::steady_clock::now();
                    } else {
                        mat_graph_.model_anim_idx = -1;
                        mat_graph_.model_anim_playing = false;
                    }
                    // Load real embedded Material 0 (with real BaseColor/Normal/MR textures!) into Material Graph if no external link
                    if (mat_graph_.linked_mat_path.empty() && !mat_graph_.loaded_model.materials.empty()) {
                        load_embedded_material_into_graph(0);
                    }
                } else if (mat_graph_.linked_mat_path.empty() && !mat_graph_.model_preview_mesh.mats.empty()) {
                    const auto& m0 = mat_graph_.model_preview_mesh.mats[0];
                    mat_graph_.albedo = m0.albedo;
                    mat_graph_.roughness = m0.roughness;
                    mat_graph_.metallic = m0.metallic;
                    mat_graph_.transmission = m0.transmission;
                    if (!mat_graph_.nodes.empty()) mat_graph_.nodes[0].color = m0.albedo;
                    if (mat_graph_.nodes.size() > 1) mat_graph_.nodes[1].val_a = m0.roughness;
                    if (mat_graph_.nodes.size() > 2) mat_graph_.nodes[2].val_a = m0.metallic;
                    mat_graph_.preview_dirty = true;
                }
                mat_graph_.async_preview->has_ready = false;
                mat_graph_.model_preview_dirty = true;
            }
        }
        if (mat_graph_.preview_dirty || !mat_graph_.preview_tex.valid()) {
            rebuild_mat_preview_sphere(ui.device());
        }
        if (mat_graph_.model_was_dragging && !mat_graph_.dragging_sphere) {
            mat_graph_.model_was_dragging = false;
            mat_graph_.model_preview_dirty = true;
        } else if (mat_graph_.dragging_sphere) {
            mat_graph_.model_was_dragging = true;
        }

        // Upload full loaded GLB (2K textures + dynamic skinned meshes) to Vulkan GPU ONCE for razor-sharp native LookDev!
        if ((mat_graph_.studio_tab == 0 || mat_graph_.graph_preview_model) && mat_graph_.has_loaded_model) {
            ensure_gpu_model_preview_uploaded(world);
        }

        const bool model_view_active = mat_graph_.studio_tab == 0 || mat_graph_.graph_preview_model;
        // Advance embedded animation timer at FULL 60-240 FPS on Hardware GPU (silky smooth, zero stutter!)
        if (model_view_active && mat_graph_.has_loaded_model &&
            mat_graph_.model_anim_playing && mat_graph_.model_anim_idx >= 0 &&
            static_cast<usize>(mat_graph_.model_anim_idx) < mat_graph_.loaded_model.animations.size()) {
            const auto now = std::chrono::steady_clock::now();
            if (mat_graph_.model_last_tick.time_since_epoch().count() == 0) {
                mat_graph_.model_last_tick = now;
            }
            const f32 dt = std::chrono::duration<f32>(now - mat_graph_.model_last_tick).count();
            mat_graph_.model_last_tick = now;
            if (dt > 0.0f) {
                const f32 dur = std::max(0.05f, mat_graph_.loaded_model.animations[static_cast<usize>(mat_graph_.model_anim_idx)].duration);
                mat_graph_.model_anim_time = std::fmod(mat_graph_.model_anim_time + std::min(dt, 0.10f) * mat_graph_.model_anim_speed, dur);
                if (mat_graph_.model_anim_time < 0.0f) mat_graph_.model_anim_time += dur;
                mat_graph_.gpu_anim_dirty = true;
            }
        }
        if (model_view_active && mat_graph_.has_loaded_model && mat_graph_.gpu_model_uploaded) {
            update_gpu_model_preview_skinning(world);
        }

        // Lightweight fallback preview ONLY while full 2K GLB is still loading on background thread
        if (model_view_active && !mat_graph_.has_loaded_model && mat_graph_.model_preview_mesh.valid() &&
            (mat_graph_.model_preview_dirty || !mat_graph_.model_preview_tex.valid())) {
            constexpr u32 out_w = 320u;
            const std::vector<u8> rgba = nova::editor::render_preview_mesh_rgba(
                mat_graph_.model_preview_mesh, out_w, mat_graph_.model_yaw, mat_graph_.model_pitch, mat_graph_.model_wireframe, 2u);
            const u32 slot = mat_graph_.model_preview_ring_idx++ & 3u;
            if (mat_graph_.model_preview_ring[slot].valid()) {
                ui.device().destroy(mat_graph_.model_preview_ring[slot]);
            }
            mat_graph_.model_preview_ring[slot] = ui.device().create_texture(
                {out_w, out_w, rhi::Format::RGBA8_sRGB, false, true, rgba.data(), false});
            mat_graph_.model_preview_tex = mat_graph_.model_preview_ring[slot];
            mat_graph_.model_preview_w = out_w;
            mat_graph_.model_preview_h = out_w;
            mat_graph_.model_preview_dirty = false;
        }

        const f32 cx = uictx.x;
        f32 cy = uictx.y;
        f32 cw = uictx.w;
        const f32 total_ch = std::max(300.0f * sc, win_mat_graph_.h * sc - 42.0f * sc);
        const Vec4 neon_purple = theme.accent;
        const Vec4 neon_glow{0.68f, 0.30f, 1.00f, 0.24f};
        const Vec4 neon_core{0.92f, 0.68f, 1.00f, 0.96f};
        const Vec4 pin_green{0.20f, 0.92f, 0.68f, 1.0f};
        const Vec4 pin_violet{0.72f, 0.56f, 1.00f, 1.0f};
        const bool rmb_press = input.was_pressed(platform::MouseButton::Right);

        // ---- UNIFIED DYNAMIC TAB SWITCHER: [3D Model Inspector]  |  [PBR Material Graph PRO]
        const f32 tab_h = 24.0f * sc;
        {
            const f32 tw0 = 152.0f * sc, tw1 = 186.0f * sc;
            // One unified studio: node graph + live model preview + model inspector drawer (no more separate tabs).
            const f32 t1x = cx + tw0 + 6.0f * sc;
            ui.rect_rounded(cx, cy, tw0 + 6.0f * sc + tw1, tab_h, 6.0f * sc, theme.panel_header, theme.border, 1.0f * sc);
            ui.icon(renderer::UiIcon::Material, cx + 13.0f * sc, cy + tab_h * 0.5f, 12.0f * sc, neon_purple);
            ui.text(cx + 26.0f * sc, uictx.text_y(cy, tab_h, 11.0f * sc), "Material Studio  |  Preview + Edit", 11.0f * sc, theme.text);

            // [Full Screen] toggle at the far right (Esc also exits)
            const char* fs_lbl = mat_graph_.fullscreen ? "Exit Full Screen" : "Full Screen";
            const f32 fsw = ui.measure_text(fs_lbl, 10.0f * sc) + 18.0f * sc;
            const f32 fsx = cx + cw - fsw;
            const bool hov_fs = !uictx.blocked && (uictx.mx >= fsx && uictx.mx <= fsx + fsw && uictx.my >= cy && uictx.my <= cy + tab_h);
            ui.rect_rounded(fsx, cy, fsw, tab_h, 6.0f * sc,
                            mat_graph_.fullscreen ? theme.selected : (hov_fs ? theme.card_hover : theme.card),
                            mat_graph_.fullscreen ? theme.accent : theme.border, 1.0f * sc);
            ui.text(fsx + 9.0f * sc, uictx.text_y(cy, tab_h, 10.0f * sc), fs_lbl, 10.0f * sc,
                    mat_graph_.fullscreen ? theme.accent : theme.text);
            if (hov_fs) uictx.set_tooltip(mat_graph_.fullscreen ? "Restore window (Esc)" : "Fill the whole application (Esc to exit)");
            if (hov_fs && uictx.lmb_press) set_mat_graph_fullscreen(uictx, sc, !mat_graph_.fullscreen);

            // Live target hint between the tabs and the Full Screen button
            const bool has_world_sel = (selected >= 0 && selected < static_cast<int>(entities.size()));
            const std::string live_hint = !mat_graph_.model_name.empty()
                ? ("Asset: " + mat_graph_.model_name)
                : (has_world_sel ? ("World Target: " + entities[static_cast<usize>(selected)].name)
                                 : "Select a Mesh in World or Asset Browser");
            const Vec4 hint_col = (!mat_graph_.model_name.empty() || has_world_sel) ? theme.accent : theme.muted_text;
            const f32 hlw = ui.measure_text(live_hint, 10.2f * sc);
            if (fsx - hlw - 10.0f * sc > t1x + tw1 + 12.0f * sc) {
                ui.text(fsx - hlw - 10.0f * sc, uictx.text_y(cy, tab_h, 10.2f * sc), live_hint, 10.2f * sc, hint_col);
            }
        }
        cy += tab_h + 6.0f * sc;
        const f32 ch = std::max(250.0f * sc, total_ch - tab_h - 6.0f * sc);

        // ---- TAB 0: PRO 3D ASSET STUDIO (Hero Textured/Animated 3D Stage + Real Materials & Animations Inspector!)
        const bool model_ctx = mat_graph_.has_loaded_model || is_loading_preview || !mat_graph_.model_name.empty();
        if (mat_graph_.studio_tab == 0 || model_ctx) {
            const bool stage_mode = (mat_graph_.studio_tab == 0); // legacy full-stage layout; the unified view only draws the drawer
            const f32 side_w = stage_mode
                ? std::clamp(cw * (mat_graph_.fullscreen ? 0.24f : 0.36f), 246.0f * sc, (mat_graph_.fullscreen ? 420.0f : 334.0f) * sc)
                : std::clamp(cw * 0.25f, 240.0f * sc, 320.0f * sc);
            const f32 gap = 10.0f * sc;
            const f32 stage_w = stage_mode ? std::max(220.0f * sc, cw - side_w - gap) : 0.0f;
            const f32 right_x = stage_mode ? (cx + stage_w + gap) : (cx + cw - side_w);
            const f32 card_h = std::max(230.0f * sc, ch - 6.0f * sc);

            const bool has_full = mat_graph_.has_loaded_model;
            const auto& mdl = mat_graph_.loaded_model;
            const auto& pm = mat_graph_.model_preview_mesh;
            const usize mat_count = has_full ? mdl.materials.size() : static_cast<usize>(pm.orig_mats);
            const usize anim_count = has_full ? mdl.animations.size() : 0u;
            usize bone_count = 0u;
            if (has_full) {
                for (const auto& sk : mdl.skins) bone_count += sk.joints.size();
            }
            usize tri_count = pm.orig_tris;
            usize vert_count = pm.orig_verts;
            if (has_full && tri_count == 0u) {
                for (const auto& pr : mdl.primitives) {
                    tri_count += pr.mesh.indices.size() / 3u;
                    vert_count += pr.mesh.vertices.size();
                }
            }
            const bool has_anims = has_full && !mdl.animations.empty();

            // =================================================================
            // LEFT HERO 3D STAGE (~64% width, full height — 1.25x Native SSAA Vulkan GPU LookDev, ZERO blur!)
            // =================================================================
            if (stage_mode) {
            ui.rect_rounded(cx, cy, stage_w, card_h, 8.0f * sc, renderer::kNovaStudioTheme.well, theme.border_strong, 1.1f * sc);
            ui.push_clip(cx + 1.0f * sc, cy + 1.0f * sc, stage_w - 2.0f * sc, card_h - 2.0f * sc);
            rhi::TextureHandle gpu_stage_tex{};
            const bool is_streaming_gpu = has_full && !mat_graph_.gpu_model_uploaded;
            if (has_full && !mat_graph_.gpu_model_meshes.empty()) {
                renderer::WorldRenderer::StudioPreviewDesc desc;
                desc.slot = 0u;
                // Render at 1.25x native screen pixels (hardware SSAA!) matching exact stage aspect ratio -> 100% razor sharp!
                desc.width  = std::clamp(static_cast<u32>(std::round(stage_w * 1.25f)), 256u, 1600u);
                desc.height = std::clamp(static_cast<u32>(std::round(card_h  * 1.25f)), 256u, 1280u);
                desc.fov_y = 0.66f;
                desc.wireframe = mat_graph_.model_wireframe;
                desc.transparent_bg = false;
                const f32 cam_d = 2.75f / std::clamp(mat_graph_.model_zoom, 0.45f, 3.2f);
                const f32 cy_a = std::cos(mat_graph_.model_yaw), sy_a = std::sin(mat_graph_.model_yaw);
                const f32 cp_a = std::cos(mat_graph_.model_pitch), sp_a = std::sin(mat_graph_.model_pitch);
                desc.camera_pos = {cam_d * cp_a * sy_a, cam_d * sp_a, cam_d * cp_a * cy_a};
                desc.camera_target = {0.0f, 0.0f, 0.0f};
                desc.items.reserve(mat_graph_.gpu_model_meshes.size());
                for (usize pi = 0; pi < mat_graph_.gpu_model_meshes.size(); ++pi) {
                    if (mat_graph_.gpu_model_meshes[pi].id == 0) continue;
                    renderer::WorldRenderer::StudioPreviewItem it;
                    it.mesh = mat_graph_.gpu_model_meshes[pi];
                    it.material = (pi < mat_graph_.gpu_model_mats.size()) ? mat_graph_.gpu_model_mats[pi] : renderer::MaterialId{};
                    it.transform = mat_graph_.gpu_model_norm_xf;
                    if (!mat_graph_.gpu_stream_is_animated && pi < mdl.primitives.size()) {
                        const i32 ni = mdl.primitives[pi].node;
                        if (ni >= 0 && static_cast<usize>(ni) < mat_graph_.gpu_stream_rest_worlds.size()) {
                            it.transform = mat_graph_.gpu_model_norm_xf * mat_graph_.gpu_stream_rest_worlds[static_cast<usize>(ni)];
                        }
                    }
                    it.two_sided = true;
                    desc.items.push_back(it);
                }
                if (!desc.items.empty()) {
                    gpu_stage_tex = world.queue_studio_preview(std::move(desc));
                }
            }
            if (gpu_stage_tex.valid()) {
                ui.textured_rect(cx, cy, stage_w, card_h, gpu_stage_tex);
            } else if (mat_graph_.model_preview_tex.valid()) {
                const f32 tex_w = static_cast<f32>(std::max(1u, mat_graph_.model_preview_w));
                const f32 tex_h = static_cast<f32>(std::max(1u, mat_graph_.model_preview_h));
                const f32 tex_asp = tex_w / tex_h;
                const f32 st_asp = stage_w / std::max(1.0f, card_h);
                f32 dw = stage_w, dh = card_h;
                if (st_asp > tex_asp) { dw = stage_w; dh = stage_w / tex_asp; }
                else { dh = card_h; dw = card_h * tex_asp; }
                ui.textured_rect(cx + (stage_w - dw) * 0.5f, cy + (card_h - dh) * 0.5f, dw, dh, mat_graph_.model_preview_tex);
            } else {
                ui.icon(renderer::UiIcon::Cube, cx + stage_w * 0.5f, cy + card_h * 0.45f, 34.0f * sc, theme.accent);
                const std::string load_s = is_loading_preview ? "Loading PBR Model & Animations (Background)..."
                                         : (is_streaming_gpu ? std::format("Streaming to GPU... ({}/{})", mat_graph_.gpu_stream_mat_idx + mat_graph_.gpu_stream_prim_idx, mdl.materials.size() + mdl.primitives.size())
                                                             : "Select a 3D Model in Content Browser");
                const f32 lw = ui.measure_text(load_s, 10.5f * sc);
                ui.text(cx + (stage_w - lw) * 0.5f, cy + card_h * 0.45f + 26.0f * sc, load_s, 10.5f * sc, theme.muted_text);
            }

            // Compact top-left translucent HUD pill (Asset Name + Live Counts / Streaming Progress)
            {
                const std::string badge = is_loading_preview
                    ? "Loading PBR & Anims (Background)..."
                    : (is_streaming_gpu
                        ? std::format("Streaming GPU: {}/{}...", mat_graph_.gpu_stream_mat_idx + mat_graph_.gpu_stream_prim_idx, mdl.materials.size() + mdl.primitives.size())
                        : (mat_graph_.model_name.empty() ? "No Asset" : std::format("{}  |  {} mats  |  {} anims",
                            mat_graph_.model_name, mat_count, anim_count)));
                const f32 max_bw = std::max(80.0f * sc, stage_w - 178.0f * sc);
                const std::string fit_badge = renderer::ui_fit_label(ui, badge, 9.6f * sc, max_bw - 14.0f * sc);
                const f32 bw = std::min(max_bw, ui.measure_text(fit_badge, 9.6f * sc) + 14.0f * sc);
                const f32 bh = 20.0f * sc;
                ui.rect_rounded(cx + 8.0f * sc, cy + 8.0f * sc, bw, bh, 5.0f * sc,
                                theme.well, theme.border, 1.0f * sc);
                ui.text(cx + 15.0f * sc, uictx.text_y(cy + 8.0f * sc, bh, 9.6f * sc), fit_badge, 9.6f * sc,
                        is_loading_preview ? theme.warning : theme.text);
            }

            // Compact top-right floating viewport controls: [Wire] [-] [+] [Reset]
            bool over_stage_ctrl = false;
            {
                const f32 ph = 20.0f * sc;
                const f32 py = cy + 8.0f * sc;
                f32 px = cx + stage_w - 8.0f * sc;
                auto pill_btn = [&](std::string_view lbl, bool active, f32 fixed_w = 0.0f) -> bool {
                    const f32 pw = fixed_w > 0.0f ? fixed_w : (ui.measure_text(lbl, 9.5f * sc) + 12.0f * sc);
                    px -= pw;
                    const bool hov = !uictx.blocked && (uictx.mx >= px && uictx.mx <= px + pw && uictx.my >= py && uictx.my <= py + ph);
                    if (hov) over_stage_ctrl = true;
                    ui.rect_rounded(px, py, pw, ph, 5.0f * sc,
                                    active ? theme.selected : (hov ? theme.card_hover : theme.card),
                                    active ? theme.accent : theme.border, 1.0f * sc);
                    const f32 lw = ui.measure_text(lbl, 9.5f * sc);
                    ui.text(px + (pw - lw) * 0.5f, uictx.text_y(py, ph, 9.5f * sc), lbl, 9.5f * sc,
                            active ? theme.accent : theme.text);
                    px -= 4.0f * sc;
                    return hov && uictx.lmb_press;
                };
                if (pill_btn("Reset", false)) {
                    mat_graph_.model_yaw = 0.62f; mat_graph_.model_pitch = 0.22f; mat_graph_.model_zoom = 1.0f;
                    mat_graph_.model_preview_dirty = true;
                }
                if (pill_btn("+", false, 20.0f * sc)) {
                    mat_graph_.model_zoom = std::clamp(mat_graph_.model_zoom * 1.18f, 0.45f, 3.0f);
                    mat_graph_.model_preview_dirty = true;
                }
                if (pill_btn("-", false, 20.0f * sc)) {
                    mat_graph_.model_zoom = std::clamp(mat_graph_.model_zoom / 1.18f, 0.45f, 3.0f);
                    mat_graph_.model_preview_dirty = true;
                }
                if (pill_btn("Wire", mat_graph_.model_wireframe)) {
                    mat_graph_.model_wireframe = !mat_graph_.model_wireframe;
                    mat_graph_.model_preview_dirty = true;
                }
            }

            // Bottom Floating Animation Transport Bar (when animations exist) or Subtle Controls Hint
            const f32 bar_h = has_anims ? 36.0f * sc : 20.0f * sc;
            const f32 bar_y = cy + card_h - bar_h - 8.0f * sc;
            if (has_anims) {
                const f32 bx = cx + 8.0f * sc;
                const f32 bw = stage_w - 16.0f * sc;
                const bool over_bar = !uictx.blocked && (uictx.mx >= bx && uictx.mx <= bx + bw && uictx.my >= bar_y && uictx.my <= bar_y + bar_h);
                if (over_bar) over_stage_ctrl = true;
                ui.rect_rounded(bx, bar_y, bw, bar_h, 6.0f * sc,
                                theme.panel, theme.border, 1.0f * sc);

                if (mat_graph_.model_anim_idx < 0 || static_cast<usize>(mat_graph_.model_anim_idx) >= mdl.animations.size()) {
                    mat_graph_.model_anim_idx = 0;
                }
                const auto& clip = mdl.animations[static_cast<usize>(mat_graph_.model_anim_idx)];
                const f32 dur = std::max(0.05f, clip.duration);

                // [Play / Pause] compact button
                const f32 play_w = 26.0f * sc, play_h = 22.0f * sc;
                const f32 play_x = bx + 7.0f * sc, play_y = bar_y + (bar_h - play_h) * 0.5f;
                const bool hov_play = !uictx.blocked && (uictx.mx >= play_x && uictx.mx <= play_x + play_w && uictx.my >= play_y && uictx.my <= play_y + play_h);
                ui.rect_rounded(play_x, play_y, play_w, play_h, 5.0f * sc,
                                mat_graph_.model_anim_playing ? theme.positive : (hov_play ? theme.card_hover : theme.selected),
                                mat_graph_.model_anim_playing ? theme.positive : theme.accent, 1.0f * sc);
                const char* play_lbl = mat_graph_.model_anim_playing ? "||" : ">";
                const f32 plw = ui.measure_text(play_lbl, 10.5f * sc);
                ui.text(play_x + (play_w - plw) * 0.5f, uictx.text_y(play_y, play_h, 10.5f * sc), play_lbl, 10.5f * sc, theme.text);
                if (hov_play && uictx.lmb_press) {
                    mat_graph_.model_anim_playing = !mat_graph_.model_anim_playing;
                    mat_graph_.model_last_tick = std::chrono::steady_clock::now();
                    mat_graph_.model_preview_dirty = true;
                }

                // Speed toggle pill on far right: 0.5x -> 1.0x -> 2.0x
                const f32 spd_w = 34.0f * sc;
                const f32 spd_x = bx + bw - spd_w - 7.0f * sc;
                const bool hov_spd = !uictx.blocked && (uictx.mx >= spd_x && uictx.mx <= spd_x + spd_w && uictx.my >= play_y && uictx.my <= play_y + play_h);
                ui.rect_rounded(spd_x, play_y, spd_w, play_h, 5.0f * sc,
                                hov_spd ? theme.card_hover : theme.card, theme.border, 1.0f * sc);
                const std::string spd_s = (mat_graph_.model_anim_speed < 0.75f) ? "0.5x" : (mat_graph_.model_anim_speed > 1.5f ? "2.0x" : "1.0x");
                const f32 slw = ui.measure_text(spd_s, 9.2f * sc);
                ui.text(spd_x + (spd_w - slw) * 0.5f, uictx.text_y(play_y, play_h, 9.2f * sc), spd_s, 9.2f * sc, theme.muted_text);
                if (hov_spd && uictx.lmb_press) {
                    mat_graph_.model_anim_speed = (mat_graph_.model_anim_speed < 0.75f) ? 1.0f : (mat_graph_.model_anim_speed < 1.5f ? 2.0f : 0.5f);
                }

                // Middle: Clip Title + Time Readout + Interactive Scrubber Bar
                const f32 mid_x = play_x + play_w + 8.0f * sc;
                const f32 mid_w = std::max(50.0f * sc, spd_x - mid_x - 8.0f * sc);
                const std::string t_str = std::format("{:.2f}s / {:.2f}s", mat_graph_.model_anim_time, dur);
                const f32 t_w = ui.measure_text(t_str, 9.0f * sc);
                const std::string clip_lbl = clip.name.empty() ? std::format("Clip #{}", mat_graph_.model_anim_idx + 1) : clip.name;
                ui.text(mid_x, bar_y + 4.0f * sc,
                        renderer::ui_fit_label(ui, clip_lbl, 9.6f * sc, std::max(30.0f * sc, mid_w - t_w - 8.0f * sc)),
                        9.6f * sc, theme.text);
                ui.text(mid_x + mid_w - t_w, bar_y + 4.5f * sc, t_str, 9.0f * sc, theme.accent);

                const f32 trk_y = bar_y + 21.0f * sc;
                const f32 trk_h = 6.0f * sc;
                const f32 prog = std::clamp(mat_graph_.model_anim_time / dur, 0.0f, 1.0f);
                ui.rect_rounded(mid_x, trk_y, mid_w, trk_h, 3.0f * sc, theme.well, theme.border, 0.8f * sc);
                ui.rect_rounded(mid_x, trk_y, std::max(4.0f * sc, mid_w * prog), trk_h, 3.0f * sc, theme.accent, Vec4{0, 0, 0, 0}, 0.0f);
                ui.rect_rounded(mid_x + mid_w * prog - 3.5f * sc, trk_y - 2.0f * sc, 7.0f * sc, trk_h + 4.0f * sc, 3.5f * sc,
                                Vec4{0.92f, 0.96f, 1.0f, 1.0f}, theme.accent, 1.0f * sc);
                const bool hov_trk = !uictx.blocked && (uictx.mx >= mid_x - 4.0f * sc && uictx.mx <= mid_x + mid_w + 4.0f * sc &&
                                                        uictx.my >= trk_y - 6.0f * sc && uictx.my <= trk_y + trk_h + 6.0f * sc);
                if (hov_trk && uictx.lmb_down) {
                    const f32 nt = std::clamp((uictx.mx - mid_x) / std::max(1.0f, mid_w), 0.0f, 1.0f);
                    mat_graph_.model_anim_time = nt * dur;
                    mat_graph_.model_anim_playing = false;
                    mat_graph_.gpu_anim_dirty = true;
                    mat_graph_.model_preview_dirty = true;
                }
            } else {
                const std::string hint = "LMB Drag: Orbit  |  Wheel: Zoom  |  DblClick: Reset";
                const f32 hw = ui.measure_text(hint, 9.2f * sc);
                ui.text(cx + (stage_w - hw) * 0.5f, cy + card_h - 19.0f * sc, hint, 9.2f * sc,
                        theme.muted_text);
            }
            ui.pop_clip();

            // Stage mouse interactions: LMB Orbit + Wheel Zoom + Double-Click Reset
            const bool hov_pv = !uictx.blocked && !over_stage_ctrl &&
                                (uictx.mx >= cx && uictx.mx <= cx + stage_w && uictx.my >= cy && uictx.my <= cy + card_h);
            if (hov_pv) {
                const f32 wh = input.wheel_delta();
                if (std::abs(wh) > 0.01f) {
                    mat_graph_.model_zoom = std::clamp(mat_graph_.model_zoom * (wh > 0.0f ? 1.12f : 0.89f), 0.45f, 3.0f);
                    mat_graph_.model_preview_dirty = true;
                }
                if (lmb_dbl) {
                    mat_graph_.model_yaw = 0.62f; mat_graph_.model_pitch = 0.22f; mat_graph_.model_zoom = 1.0f;
                    mat_graph_.model_preview_dirty = true;
                } else if (uictx.lmb_press) {
                    mat_graph_.dragging_sphere = true;
                    mat_graph_.sphere_drag_prev = {uictx.mx, uictx.my};
                }
            }
            if (!uictx.lmb_down) mat_graph_.dragging_sphere = false;
            if (mat_graph_.dragging_sphere && uictx.lmb_down) {
                const f32 dx = uictx.mx - mat_graph_.sphere_drag_prev.x, dy = uictx.my - mat_graph_.sphere_drag_prev.y;
                if (std::abs(dx) + std::abs(dy) > 0.25f) {
                    mat_graph_.model_yaw += dx * 0.016f;
                    mat_graph_.model_pitch = std::clamp(mat_graph_.model_pitch + dy * 0.016f, -1.35f, 1.35f);
                    mat_graph_.sphere_drag_prev = {uictx.mx, uictx.my};
                    mat_graph_.model_preview_dirty = true;
                }
            }

            } // stage_mode
            // =================================================================
            // RIGHT COMPACT PRO INSPECTOR SIDEBAR (Stats + Real Materials + Real Animations + 2x2 Actions)
            // =================================================================
            f32 ry = cy;
            const f32 footer_h = 56.0f * sc; // Compact 2x2 action grid anchored cleanly at bottom!
            const f32 footer_y = cy + card_h - footer_h;

            // 1. Compact Asset Stats Header Card (44px)
            {
                const f32 sh = 44.0f * sc;
                ui.rect_rounded(right_x, ry, side_w, sh, 7.0f * sc, theme.well, theme.border, 1.0f * sc);
                const f32 mb = static_cast<f32>(mat_graph_.model_size_bytes) / (1024.0f * 1024.0f);
                const std::string r1 = tri_count > 0u
                    ? std::format("{} tris  |  {} verts  |  {:.2f} MB", tri_count, vert_count, mb)
                    : (is_loading_preview ? "Inspecting geometry..." : "No mesh data");
                ui.text(right_x + 8.0f * sc, ry + 6.0f * sc,
                        renderer::ui_fit_label(ui, r1, 9.8f * sc, side_w - 16.0f * sc), 9.8f * sc, theme.text);

                const std::string r2 = std::format("{} Mats  |  {} Anims  |  {} Bones", mat_count, anim_count, bone_count);
                ui.text(right_x + 8.0f * sc, ry + 23.0f * sc,
                        renderer::ui_fit_label(ui, r2, 9.4f * sc, side_w - 64.0f * sc), 9.4f * sc, theme.accent);
                const char* vg_s = mat_graph_.model_has_vgeo ? "VGeo" : "Auto";
                const f32 vgw = ui.measure_text(vg_s, 8.8f * sc) + 10.0f * sc;
                ui.rect_rounded(right_x + side_w - vgw - 7.0f * sc, ry + 21.0f * sc, vgw, 16.0f * sc, 4.0f * sc,
                                mat_graph_.model_has_vgeo ? Vec4{0.10f, 0.28f, 0.20f, 1.0f} : Vec4{0.26f, 0.20f, 0.08f, 1.0f},
                                mat_graph_.model_has_vgeo ? theme.positive : theme.warning, 0.9f * sc);
                ui.text(right_x + side_w - vgw - 2.0f * sc, uictx.text_y(ry + 21.0f * sc, 16.0f * sc, 8.8f * sc),
                        vg_s, 8.8f * sc, mat_graph_.model_has_vgeo ? theme.positive : theme.warning);
                ry += sh + 8.0f * sc;
            }

            // Compute proportional split between MATERIALS and ANIMATIONS panels so nothing ever overflows footer!
            const f32 mid_avail = std::max(80.0f * sc, footer_y - ry - 8.0f * sc);
            const f32 anim_panel_h = has_anims
                ? std::clamp(mid_avail * 0.48f, 76.0f * sc, std::max(76.0f * sc, mid_avail - 78.0f * sc))
                : 38.0f * sc;
            const f32 mat_panel_h = std::max(54.0f * sc, mid_avail - anim_panel_h - 8.0f * sc);

            // Helper: sample quick 4x4 average color of a GLB material's BaseColor image for crisp UI swatch
            auto material_swatch_rgba = [&](const renderer::MaterialData& m) -> Vec4 {
                Vec3 c{m.base_color_factor.x, m.base_color_factor.y, m.base_color_factor.z};
                if (m.base_color_image >= 0 && static_cast<usize>(m.base_color_image) < mdl.images.size()) {
                    const auto& im = mdl.images[static_cast<usize>(m.base_color_image)];
                    if (im.width > 0u && im.height > 0u && im.rgba.size() >= static_cast<usize>(im.width) * im.height * 4u) {
                        Vec3 sum{0.0f, 0.0f, 0.0f};
                        for (u32 gy = 0; gy < 4u; ++gy) {
                            const u32 sy = (gy * im.height + im.height / 2u) / 4u;
                            for (u32 gx = 0; gx < 4u; ++gx) {
                                const u32 sx = (gx * im.width + im.width / 2u) / 4u;
                                const usize off = (static_cast<usize>(std::min(sy, im.height - 1u)) * im.width + std::min(sx, im.width - 1u)) * 4u;
                                sum.x += static_cast<f32>(im.rgba[off + 0u]) * (1.0f / 255.0f);
                                sum.y += static_cast<f32>(im.rgba[off + 1u]) * (1.0f / 255.0f);
                                sum.z += static_cast<f32>(im.rgba[off + 2u]) * (1.0f / 255.0f);
                            }
                        }
                        c = {c.x * (sum.x / 16.0f), c.y * (sum.y / 16.0f), c.z * (sum.z / 16.0f)};
                    }
                }
                return {std::clamp(c.x, 0.04f, 1.0f), std::clamp(c.y, 0.04f, 1.0f), std::clamp(c.z, 0.04f, 1.0f), 1.0f};
            };

            // 2. REAL EMBEDDED MATERIALS PANEL
            {
                ui.rect_rounded(right_x, ry, side_w, mat_panel_h, 7.0f * sc, theme.panel, theme.border, 1.0f * sc);
                ui.text(right_x + 8.0f * sc, ry + 5.0f * sc,
                        std::format("MATERIALS ({})", has_full ? mdl.materials.size() : mat_count),
                        9.4f * sc, neon_purple);
                const f32 list_y = ry + 21.0f * sc;
                const f32 list_h = std::max(24.0f * sc, mat_panel_h - 25.0f * sc);
                const f32 row_h = 30.0f * sc;
                const f32 row_gap = 3.0f * sc;

                if (has_full && !mdl.materials.empty()) {
                    const f32 total_h = static_cast<f32>(mdl.materials.size()) * (row_h + row_gap);
                    const f32 max_scroll = std::max(0.0f, total_h - list_h);
                    const bool hov_ml = !uictx.blocked && (uictx.mx >= right_x && uictx.mx <= right_x + side_w && uictx.my >= list_y && uictx.my <= list_y + list_h);
                    if (hov_ml && std::abs(input.wheel_delta()) > 0.01f) {
                        mat_graph_.model_mat_scroll = std::clamp(mat_graph_.model_mat_scroll - input.wheel_delta() * 24.0f * sc, 0.0f, max_scroll);
                    }
                    mat_graph_.model_mat_scroll = std::clamp(mat_graph_.model_mat_scroll, 0.0f, max_scroll);

                    ui.push_clip(right_x + 4.0f * sc, list_y, side_w - 8.0f * sc, list_h);
                    f32 my = list_y - mat_graph_.model_mat_scroll;
                    for (usize mi = 0; mi < mdl.materials.size(); ++mi) {
                        if (my + row_h >= list_y && my <= list_y + list_h) {
                            const auto& m = mdl.materials[mi];
                            const bool sel = (mat_graph_.model_selected_mat == static_cast<int>(mi));
                            const f32 rx = right_x + 6.0f * sc;
                            const f32 rw = side_w - 12.0f * sc;
                            const bool hov = hov_ml && (uictx.mx >= rx && uictx.mx <= rx + rw && uictx.my >= my && uictx.my <= my + row_h);
                            ui.rect_rounded(rx, my, rw, row_h, 5.0f * sc,
                                            sel ? theme.selected : (hov ? theme.card_hover : theme.card),
                                            sel ? neon_purple : theme.border, 1.0f * sc);

                            // Real sampled material swatch
                            const f32 sw = 18.0f * sc;
                            const Vec4 sw_col = material_swatch_rgba(m);
                            ui.rect_rounded(rx + 6.0f * sc, my + (row_h - sw) * 0.5f, sw, sw, 4.0f * sc,
                                            sw_col, Vec4{0.85f, 0.90f, 1.0f, 0.35f}, 0.9f * sc);

                            // Compact [Edit] pill on right of row
                            const f32 ebw = 36.0f * sc, ebh = 18.0f * sc;
                            const f32 ebx = rx + rw - ebw - 5.0f * sc, eby = my + (row_h - ebh) * 0.5f;
                            const bool hov_e = hov && (uictx.mx >= ebx && uictx.mx <= ebx + ebw && uictx.my >= eby && uictx.my <= eby + ebh);
                            ui.rect_rounded(ebx, eby, ebw, ebh, 4.0f * sc,
                                            hov_e ? theme.accent_hover : theme.accent,
                                            neon_purple, 0.9f * sc);
                            const f32 elw = ui.measure_text("Edit", 9.0f * sc);
                            ui.text(ebx + (ebw - elw) * 0.5f, uictx.text_y(eby, ebh, 9.0f * sc), "Edit", 9.0f * sc, theme.text);

                            // Material name + PBR flags
                            const f32 tx = rx + 30.0f * sc;
                            const f32 tw = std::max(36.0f * sc, ebx - tx - 6.0f * sc);
                            const std::string mname = m.name.empty() ? std::format("Material_{}", mi) : m.name;
                            ui.text(tx, my + 3.0f * sc, renderer::ui_fit_label(ui, mname, 9.8f * sc, tw), 9.8f * sc, theme.text);
                            const bool has_tex = (m.base_color_image >= 0 || m.normal_image >= 0 || m.metallic_roughness_image >= 0);
                            // Show what is actually rendered: a uniformly 100%-metal map on a non-metal material is
                            // a conversion error and is rendered as dielectric (see effective_metallic_factor).
                            const f32 eff_m = renderer::effective_metallic_factor(m, mdl.images);
                            const bool metal_fixed = eff_m != m.metallic_factor;
                            const std::string msub = metal_fixed
                                ? std::format("R:{:.2f} M:0 (map was 100% metal)", m.roughness_factor)
                                : std::format("R:{:.2f} M:{:.2f}{}", m.roughness_factor, m.metallic_factor, has_tex ? " | TEX" : "");
                            ui.text(tx, my + 16.0f * sc, renderer::ui_fit_label(ui, msub, 8.6f * sc, tw), 8.6f * sc,
                                    metal_fixed ? theme.warning : (has_tex ? theme.positive : theme.muted_text));
                            if (metal_fixed && hov && !hov_e) {
                                uictx.set_tooltip("Metallic map is 100% metal over the whole texture (exporter conversion error). "
                                                  "Rendered as non-metal; edit the material to override.");
                            }

                            if (hov_e && uictx.lmb_press) {
                                load_embedded_material_into_graph(static_cast<int>(mi));
                                mat_graph_.studio_tab = 1;
                            } else if (hov && uictx.lmb_press) {
                                load_embedded_material_into_graph(static_cast<int>(mi));
                            }
                        }
                        my += row_h + row_gap;
                    }
                    ui.pop_clip();
                } else {
                    ui.text(right_x + 10.0f * sc, list_y + 4.0f * sc,
                            is_loading_preview ? "Decoding embedded PBR textures..." : "Default clay material (no GLB mats)",
                            9.4f * sc, theme.muted_text);
                }
                ry += mat_panel_h + 8.0f * sc;
            }

            // 3. REAL EMBEDDED ANIMATIONS PANEL
            {
                ui.rect_rounded(right_x, ry, side_w, anim_panel_h, 7.0f * sc, theme.panel, theme.border, 1.0f * sc);
                ui.text(right_x + 8.0f * sc, ry + 5.0f * sc,
                        std::format("ANIMATIONS ({})", anim_count), 9.4f * sc, theme.positive);

                if (has_anims) {
                    const f32 list_y = ry + 21.0f * sc;
                    const f32 list_h = std::max(24.0f * sc, anim_panel_h - 25.0f * sc);
                    const f32 row_h = 24.0f * sc;
                    const f32 row_gap = 3.0f * sc;
                    const f32 total_h = static_cast<f32>(mdl.animations.size()) * (row_h + row_gap);
                    const f32 max_scroll = std::max(0.0f, total_h - list_h);
                    const bool hov_al = !uictx.blocked && (uictx.mx >= right_x && uictx.mx <= right_x + side_w && uictx.my >= list_y && uictx.my <= list_y + list_h);
                    if (hov_al && std::abs(input.wheel_delta()) > 0.01f) {
                        mat_graph_.model_anim_scroll = std::clamp(mat_graph_.model_anim_scroll - input.wheel_delta() * 24.0f * sc, 0.0f, max_scroll);
                    }
                    mat_graph_.model_anim_scroll = std::clamp(mat_graph_.model_anim_scroll, 0.0f, max_scroll);

                    ui.push_clip(right_x + 4.0f * sc, list_y, side_w - 8.0f * sc, list_h);
                    f32 ay = list_y - mat_graph_.model_anim_scroll;
                    for (usize ai = 0; ai < mdl.animations.size(); ++ai) {
                        if (ay + row_h >= list_y && ay <= list_y + list_h) {
                            const auto& c = mdl.animations[ai];
                            const bool active = (mat_graph_.model_anim_idx == static_cast<int>(ai));
                            const bool playing = active && mat_graph_.model_anim_playing;
                            const f32 rx = right_x + 6.0f * sc;
                            const f32 rw = side_w - 12.0f * sc;
                            const bool hov = hov_al && (uictx.mx >= rx && uictx.mx <= rx + rw && uictx.my >= ay && uictx.my <= ay + row_h);
                            ui.rect_rounded(rx, ay, rw, row_h, 5.0f * sc,
                                            active ? theme.selected : (hov ? theme.card_hover : theme.card),
                                            active ? theme.positive : theme.border, 1.0f * sc);

                            // Play/active indicator + Clip Name + Duration
                            const char* sym = playing ? "||" : ">";
                            ui.text(rx + 8.0f * sc, uictx.text_y(ay, row_h, 9.6f * sc), sym, 9.6f * sc,
                                    active ? theme.positive : theme.muted_text);
                            const std::string dur_s = std::format("{:.2f}s", c.duration);
                            const f32 dw = ui.measure_text(dur_s, 9.0f * sc);
                            const std::string cname = c.name.empty() ? std::format("Animation_{}", ai + 1) : c.name;
                            ui.text(rx + 22.0f * sc, uictx.text_y(ay, row_h, 9.6f * sc),
                                    renderer::ui_fit_label(ui, cname, 9.6f * sc, std::max(30.0f * sc, rw - dw - 34.0f * sc)),
                                    9.6f * sc, active ? theme.text : theme.muted_text);
                            ui.text(rx + rw - dw - 7.0f * sc, uictx.text_y(ay, row_h, 9.0f * sc), dur_s, 9.0f * sc,
                                    active ? theme.positive : theme.muted_text);

                            if (hov && uictx.lmb_press) {
                                if (active) {
                                    mat_graph_.model_anim_playing = !mat_graph_.model_anim_playing;
                                } else {
                                    mat_graph_.model_anim_idx = static_cast<int>(ai);
                                    mat_graph_.model_anim_time = 0.0f;
                                    mat_graph_.model_anim_playing = true;
                                }
                                mat_graph_.model_last_tick = std::chrono::steady_clock::now();
                                mat_graph_.gpu_anim_dirty = true;
                                mat_graph_.model_preview_dirty = true;
                            }
                        }
                        ay += row_h + row_gap;
                    }
                    ui.pop_clip();
                } else {
                    ui.text(right_x + 10.0f * sc, ry + 20.0f * sc,
                            is_loading_preview ? "Scanning animation tracks..." : "No embedded animations (static mesh)",
                            9.2f * sc, theme.muted_text);
                }
            }

            // 4. COMPACT 2x2 ACTION FOOTER (sleek 24px buttons — zero oversized bars!)
            {
                const f32 btn_h = 24.0f * sc;
                const f32 bgap = 6.0f * sc;
                const f32 half_w = (side_w - bgap) * 0.5f;
                auto grid_btn = [&](f32 bx, f32 by, f32 bw, std::string_view lbl, const Vec4& bg, const Vec4& bd, bool enabled = true) -> bool {
                    const bool hov = enabled && !uictx.blocked && (uictx.mx >= bx && uictx.mx <= bx + bw && uictx.my >= by && uictx.my <= by + btn_h);
                    ui.rect_rounded(bx, by, bw, btn_h, 5.0f * sc,
                                    !enabled ? renderer::ui_alpha(renderer::kNovaStudioTheme.card, 0.6f) : (hov ? renderer::ui_shade(bg, 0.14f) : bg),
                                    enabled ? bd : theme.border, 1.0f * sc);
                    const std::string fit = renderer::ui_fit_label(ui, lbl, 9.8f * sc, bw - 10.0f * sc);
                    const f32 lw = ui.measure_text(fit, 9.8f * sc);
                    ui.text(bx + (bw - lw) * 0.5f, uictx.text_y(by, btn_h, 9.8f * sc), fit, 9.8f * sc,
                            enabled ? theme.text : theme.muted_text);
                    return hov && uictx.lmb_press;
                };
                const bool has_file = !mat_graph_.model_path.empty();
                // Row 1: [Spawn in Scene] | [Use as Pawn]
                if (grid_btn(right_x, footer_y, half_w, "Spawn in Scene", theme.accent, theme.accent_hover, has_file)) {
                    mat_graph_.pending_spawn_model = mat_graph_.model_path;
                }
                if (grid_btn(right_x + half_w + bgap, footer_y, half_w, "Use as Pawn", Vec4{0.11f, 0.38f, 0.32f, 1.0f}, theme.positive, has_file)) {
                    if (load_pawn_character_file(mat_graph_.model_path, world)) {
                        open_pawn_studio(true);
                    }
                }
                // Row 2: [Material Graph] | [Reveal File]
                const f32 r2y = footer_y + btn_h + bgap;
                if (grid_btn(right_x, r2y, half_w, "Material Graph", theme.accent, theme.accent_hover, true)) {
                    mat_graph_.studio_tab = 1;
                }
                if (grid_btn(right_x + half_w + bgap, r2y, half_w, "Reveal File", theme.card, theme.border_strong, !mat_graph_.model_rel.empty())) {
                    content_browser_open = true; show_output_log = false;
                    cb_type_filter_mask_ = 0u;
                    const std::string parent_rel = nova::editor::AssetVfs::normalize_rel(std::filesystem::path(mat_graph_.model_rel).parent_path().parent_path());
                    cb_navigate_to(parent_rel, true);
                }
            }

            if (stage_mode) {
                uictx.y = cy + card_h + 4.0f * sc;
                uictx.end_floating_window(win_mat_graph_);
                return;
            }
            cw = std::max(260.0f * sc, cw - side_w - gap); // node graph takes the remaining width, drawer stays visible
        }

        bool any_changed = false;

        // ---- TOP BAR: [+Tex, +Color, +Scalar, +Noise, +Fresnel, +Mul, +Lerp, +1-X] | [Auto-Layout] [Save] [Apply]
        const f32 tb_h = 22.0f * sc;
        {
            f32 tx = cx;
            auto add_node_btn = [&](std::string_view lbl, MatNodeKind k, std::string title, Vec3 col, f32 va, f32 vb, int tslot = -1) {
                const f32 bw = ui.measure_text(lbl, 10.0f * sc) + 11.0f * sc;
                if (tx + bw > cx + cw - 210.0f * sc) return;
                const bool hov = !uictx.blocked && (uictx.mx >= tx && uictx.mx <= tx + bw && uictx.my >= cy && uictx.my <= cy + tb_h);
                ui.rect_rounded(tx, cy, bw, tb_h, 5.0f * sc, hov ? theme.card_hover : theme.card, theme.border, 1.0f * sc);
                ui.text(tx + 5.5f * sc, uictx.text_y(cy, tb_h, 10.0f * sc), lbl, 10.0f * sc, theme.text);
                if (hov && uictx.lmb_press && mat_graph_.nodes.size() < 14u) {
                    MatNode nn{};
                    nn.id = mat_graph_.next_node_id++;
                    nn.kind = k; nn.title = std::move(title);
                    nn.x = 175.0f + static_cast<f32>((mat_graph_.nodes.size() % 3u) * 18u);
                    nn.y = 22.0f + static_cast<f32>((mat_graph_.nodes.size() % 4u) * 44u);
                    nn.color = col; nn.val_a = va; nn.val_b = vb; nn.tex_slot = tslot;
                    mat_graph_.nodes.push_back(std::move(nn));
                    mat_graph_.active_node = static_cast<int>(mat_graph_.nodes.size()) - 1;
                    any_changed = true;
                }
                tx += bw + 4.0f * sc;
            };
            // +Tex: load external texture files. Several at once (Albedo + Normal + Roughness ...): each is recognised
            // from its file name, gets its node and is wired to the PBR master. Files can also be dropped on the canvas.
            {
                const std::string_view lbl = "+Tex";
                const f32 bw = ui.measure_text(lbl, 10.0f * sc) + 11.0f * sc;
                const bool hov = !uictx.blocked && (uictx.mx >= tx && uictx.mx <= tx + bw && uictx.my >= cy && uictx.my <= cy + tb_h);
                ui.rect_rounded(tx, cy, bw, tb_h, 5.0f * sc, hov ? theme.card_hover : theme.card, theme.accent, 1.0f * sc);
                ui.text(tx + 5.5f * sc, uictx.text_y(cy, tb_h, 10.0f * sc), lbl, 10.0f * sc, theme.text);
                if (hov) uictx.set_tooltip("Load texture maps from disk (select several: Albedo, Normal, Roughness, Metallic, AO / ORM)."
                                           " Or drag image files onto the graph / onto a texture node.");
                if (hov && uictx.lmb_press) {
                    const auto files = open_texture_files_dialog();
                    if (!files.empty() && import_textures_into_graph(files, -1, world) > 0) any_changed = true;
                }
                tx += bw + 4.0f * sc;
            }
            add_node_btn("+Color",   MatNodeKind::ColorParam,  "Color",            {0.82f, 0.36f, 0.24f}, 1.0f, 1.0f);
            add_node_btn("+Scalar",  MatNodeKind::ScalarParam, "Scalar",           {0.94f, 0.76f, 0.22f}, 0.35f, 1.0f);
            add_node_btn("+Noise",   MatNodeKind::Noise,       "Noise",            {0.62f, 0.68f, 0.78f}, 2.0f, 1.2f);
            add_node_btn("+Fresnel", MatNodeKind::Fresnel,     "Fresnel",          {0.34f, 0.88f, 1.00f}, 3.0f, 1.0f);
            add_node_btn("+Mul",     MatNodeKind::Multiply,    "Multiply",         {0.74f, 0.40f, 1.00f}, 1.0f, 1.0f);
            add_node_btn("+Lerp",    MatNodeKind::Lerp,        "Lerp",             {0.74f, 0.40f, 1.00f}, 0.5f, 1.0f);
            add_node_btn("+1-X",     MatNodeKind::OneMinus,    "OneMinus",         {0.96f, 0.55f, 0.24f}, 0.5f, 1.0f);

            // Right-aligned [Layout] [Save] [Apply]
            const f32 abw = 58.0f * sc, sbw = 50.0f * sc, lbw = 58.0f * sc;
            const f32 ax_b = cx + cw - abw;
            const f32 sx_b = ax_b - sbw - 4.0f * sc;
            const f32 lx_b = sx_b - lbw - 4.0f * sc;
            const bool hov_l = !uictx.blocked && (uictx.mx >= lx_b && uictx.mx <= lx_b + lbw && uictx.my >= cy && uictx.my <= cy + tb_h);
            ui.rect_rounded(lx_b, cy, lbw, tb_h, 5.0f * sc, hov_l ? theme.card_hover : theme.card, theme.accent, 1.0f * sc);
            ui.text(lx_b + 10.0f * sc, uictx.text_y(cy, tb_h, 10.0f * sc), "Layout", 10.0f * sc, theme.accent);
            if (hov_l && uictx.lmb_press) auto_layout_mat_graph();

            const bool hov_s = !uictx.blocked && (uictx.mx >= sx_b && uictx.mx <= sx_b + sbw && uictx.my >= cy && uictx.my <= cy + tb_h);
            ui.rect_rounded(sx_b, cy, sbw, tb_h, 5.0f * sc, hov_s ? theme.card_hover : theme.card, theme.positive, 1.0f * sc);
            ui.text(sx_b + 11.0f * sc, uictx.text_y(cy, tb_h, 10.0f * sc), "Save", 10.0f * sc, theme.positive);
            if (hov_s && uictx.lmb_press) save_material_graph_json(&world);

            const bool hov_a = !uictx.blocked && (uictx.mx >= ax_b && uictx.mx <= ax_b + abw && uictx.my >= cy && uictx.my <= cy + tb_h);
            ui.rect_rounded(ax_b, cy, abw, tb_h, 5.0f * sc, hov_a ? theme.accent_hover : theme.accent, theme.accent, 1.0f * sc);
            ui.text(ax_b + 12.0f * sc, uictx.text_y(cy, tb_h, 10.0f * sc), "Apply", 10.0f * sc, theme.text);
            if (hov_a && uictx.lmb_press) { apply_material_graph_to_selected(world, true); toast("Applied PBR Graph to matching & selected objects!"); }
        }

        // ---- INTERACTIVE NODE GRAPH CANVAS + REAL-TIME HD PREVIEW BALL
        const f32 can_y = cy + tb_h + 6.0f * sc;
        const f32 can_h = std::max(210.0f * sc, ch - tb_h - 86.0f * sc);
            ui.rect_rounded(cx, can_y, cw, can_h, 8.0f * sc, theme.well, theme.border, 1.0f * sc);
        ui.push_clip(cx + 1.0f * sc, can_y + 1.0f * sc, cw - 2.0f * sc, can_h - 2.0f * sc);

        const f32 grid_step = 22.0f * sc;
        for (f32 gx = cx + grid_step; gx < cx + cw - 8.0f * sc; gx += grid_step) {
            for (f32 gy = can_y + grid_step; gy < can_y + can_h - 8.0f * sc; gy += grid_step) {
                ui.rect(gx, gy, 1.5f * sc, 1.5f * sc, renderer::ui_alpha(theme.border, 0.45f));
            }
        }

        // Preview on the real model (edited material in its slot) when a model is loaded, else the ball.
        const bool graph_model_pv = mat_graph_.graph_preview_model && mat_graph_.has_loaded_model &&
                                    mat_graph_.gpu_model_uploaded && !mat_graph_.gpu_model_meshes.empty() &&
                                    mat_graph_.model_selected_mat >= 0;
        const f32 sph_d = graph_model_pv
            ? std::clamp(std::min(cw * 0.34f, can_h - 72.0f * sc), 132.0f * sc, 360.0f * sc)
            : std::clamp(std::min(cw * 0.24f, can_h - 72.0f * sc), 116.0f * sc, 164.0f * sc);
        const f32 pv_w = sph_d + 22.0f * sc;
        const f32 pv_h = sph_d + 52.0f * sc;
        const f32 pv_max_x = std::max(cx + 120.0f * sc, cx + cw - pv_w - 14.0f * sc);

        auto node_size = [&](const MatNode& n) noexcept -> Vec2 {
            const bool is_tex = (n.tex_slot >= 0);
            const bool has_2in = (n.kind == MatNodeKind::Multiply || n.kind == MatNodeKind::Lerp);
            return {(is_tex ? 164.0f : 148.0f) * sc, (has_2in ? 62.0f : 50.0f) * sc};
        };
        auto node_rect = [&](const MatNode& n) noexcept -> Vec4 {
            const Vec2 sz = node_size(n);
            return {cx + n.x * sc, can_y + n.y * sc, sz.x, sz.y};
        };
        auto node_out_pin = [&](int idx) noexcept -> Vec2 {
            const Vec4 r = node_rect(mat_graph_.nodes[static_cast<usize>(idx)]);
            return {r.x + r.z, r.y + r.w * 0.5f};
        };
        auto node_in_pin = [&](int idx, int slot) noexcept -> Vec2 {
            const Vec4 r = node_rect(mat_graph_.nodes[static_cast<usize>(idx)]);
            const bool two = (mat_graph_.nodes[static_cast<usize>(idx)].kind == MatNodeKind::Multiply ||
                              mat_graph_.nodes[static_cast<usize>(idx)].kind == MatNodeKind::Lerp);
            return {r.x, two ? (r.y + r.w * (slot == 0 ? 0.36f : 0.72f)) : (r.y + r.w * 0.55f)};
        };

        const f32 mid_w = 152.0f * sc;
        const f32 mid_h = std::min(can_h - 16.0f * sc, 232.0f * sc);
        const f32 mid_max_x = std::max(cx + 100.0f * sc, pv_max_x - mid_w - 28.0f * sc);
        const f32 mid_x = std::clamp(cx + mat_graph_.master_x * sc, cx + 100.0f * sc, mid_max_x);
        const f32 mid_y = std::clamp(can_y + mat_graph_.master_y * sc, can_y + 8.0f * sc, std::max(can_y + 8.0f * sc, can_y + can_h - mid_h - 8.0f * sc));
        // Dock LookDev Preview card cleanly beside PBR Material (aligned vertically, crisp 46px connector gap).
        const f32 pv_x = std::clamp(mid_x + mid_w + 46.0f * sc, mid_x + mid_w + 24.0f * sc, pv_max_x);
        const f32 pv_y = std::clamp(mid_y + (mid_h - pv_h) * 0.5f, can_y + 8.0f * sc, std::max(can_y + 8.0f * sc, can_y + can_h - pv_h - 8.0f * sc));
        const f32 sph_x = pv_x + (pv_w - sph_d) * 0.5f;
        const f32 sph_y = pv_y + 24.0f * sc;
        const f32 sock_top = mid_y + 34.0f * sc;
        const f32 sock_step = (mid_h - 42.0f * sc) / 8.0f;

        // 1. Draw Color-Coded Glowing Bezier Wires
        for (usize i = 0; i < mat_graph_.nodes.size(); ++i) {
            const auto& n = mat_graph_.nodes[i];
            if (n.in_a >= 0 && n.in_a < static_cast<int>(mat_graph_.nodes.size())) {
                draw_neon_bezier_wire(ui, node_out_pin(n.in_a), node_in_pin(static_cast<int>(i), 0), sc, neon_glow, neon_core);
            }
            if (n.in_b >= 0 && n.in_b < static_cast<int>(mat_graph_.nodes.size())) {
                draw_neon_bezier_wire(ui, node_out_pin(n.in_b), node_in_pin(static_cast<int>(i), 1), sc, neon_glow, neon_core);
            }
        }
        for (int s = 0; s < 8; ++s) {
            const int src = mat_graph_.master_in[static_cast<usize>(s)];
            if (src >= 0 && src < static_cast<int>(mat_graph_.nodes.size())) {
                const Vec2 dst{mid_x, sock_top + (static_cast<f32>(s) + 0.5f) * sock_step};
                const Vec4 wc = (s < 2) ? Vec4{0.34f, 0.96f, 0.78f, 0.95f}
                              : (s == 5 || s == 6) ? Vec4{0.34f, 0.90f, 1.00f, 0.96f}
                              : (s == 7) ? Vec4{1.00f, 0.68f, 0.30f, 0.96f}
                              : neon_core;
                const Vec4 wg = (s < 2) ? Vec4{0.18f, 0.85f, 0.65f, 0.22f}
                              : (s == 5 || s == 6) ? Vec4{0.18f, 0.74f, 0.98f, 0.25f}
                              : (s == 7) ? Vec4{0.96f, 0.52f, 0.16f, 0.25f}
                              : neon_glow;
                draw_neon_bezier_wire(ui, node_out_pin(src), dst, sc, wg, wc);
            }
        }
        if (mat_graph_.wiring_from_node >= 0 && mat_graph_.wiring_from_node < static_cast<int>(mat_graph_.nodes.size())) {
            draw_neon_bezier_wire(ui, node_out_pin(mat_graph_.wiring_from_node), {uictx.mx, uictx.my}, sc,
                                  Vec4{0.25f, 0.85f, 1.0f, 0.30f}, Vec4{0.48f, 0.96f, 1.0f, 0.98f});
        }
        {
            const Vec2 a0{mid_x + mid_w, mid_y + mid_h * 0.5f};
            const Vec2 a1{pv_x - 3.0f * sc, pv_y + pv_h * 0.5f};
            if (a1.x > a0.x + 8.0f * sc) {
                draw_neon_bezier_wire(ui, a0, {a1.x - 5.0f * sc, a1.y}, sc,
                                      Vec4{0.25f, 0.78f, 1.0f, 0.28f}, Vec4{0.48f, 0.88f, 1.0f, 0.95f});
                ui.circle_filled(a0.x, a0.y, 4.0f * sc, Vec4{0.48f, 0.88f, 1.0f, 0.98f}, 12);
                ui.triangle(a1.x, a1.y, a1.x - 7.0f * sc, a1.y - 4.0f * sc, a1.x - 7.0f * sc, a1.y + 4.0f * sc,
                            Vec4{0.48f, 0.88f, 1.0f, 0.98f});
            }
        }

        // Upload real GPU thumbnails for extracted/loaded PBR textures (0-stall, dirty-only!)
        if (mat_graph_.tex_thumb_dirty) {
            mat_graph_.tex_thumb_dirty = false;
            auto& dev = ui.device();
            for (usize ti = 0; ti < 5; ++ti) {
                const auto& im = mat_graph_.tex_img[ti];
                if (im.width > 0 && im.height > 0 && !im.rgba.empty()) {
                    // Downsample to crisp 64x64 UI swatch thumbnail
                    constexpr u32 kT = 64u;
                    std::vector<u8> th(static_cast<usize>(kT) * kT * 4u, 255u);
                    for (u32 y = 0; y < kT; ++y) {
                        const u32 sy = std::min(im.height - 1u, (y * im.height) / kT);
                        for (u32 x = 0; x < kT; ++x) {
                            const u32 sx = std::min(im.width - 1u, (x * im.width) / kT);
                            const usize si = (static_cast<usize>(sy) * im.width + sx) * 4u;
                            const usize di = (static_cast<usize>(y) * kT + x) * 4u;
                            th[di + 0u] = im.rgba[si + 0u];
                            th[di + 1u] = im.rgba[si + 1u];
                            th[di + 2u] = im.rgba[si + 2u];
                            th[di + 3u] = 255u;
                        }
                    }
                    mat_graph_.tex_thumb[ti] = dev.create_texture({kT, kT, rhi::Format::RGBA8_Unorm, false, true, th.data(), false});
                } else {
                    mat_graph_.tex_thumb[ti] = {};
                }
            }
        }

        // 2. Draw Draggable Shader & Logic Nodes
        const bool block_canvas = mat_graph_.show_color_wheel;
        int delete_node_idx = -1;
        int pick_tex_slot = -1;
        // Drag & drop target for image files (read by handle_os_file_drops next frame).
        mat_graph_.drop_canvas = {cx, can_y, cw, can_h};
        mat_graph_.drop_hover_slot = -1;
        mat_graph_.drop_seen = std::chrono::steady_clock::now();
        for (int i = 0; i < static_cast<int>(mat_graph_.nodes.size()); ++i) {
            auto& n = mat_graph_.nodes[static_cast<usize>(i)];
            const Vec4 r = node_rect(n);
            const bool is_sel = (mat_graph_.active_node == i) ||
                                std::find(mat_graph_.sel_nodes.begin(), mat_graph_.sel_nodes.end(), i) != mat_graph_.sel_nodes.end();
            const bool hov = !uictx.blocked && !block_canvas &&
                             (uictx.mx >= r.x && uictx.mx <= r.x + r.z && uictx.my >= r.y && uictx.my <= r.y + r.w);
            if (n.tex_slot >= 0 && uictx.mx >= r.x && uictx.mx <= r.x + r.z && uictx.my >= r.y && uictx.my <= r.y + r.w) {
                mat_graph_.drop_hover_slot = n.tex_slot; // an image dropped here goes into this node's slot
            }
            const Vec4 n_bg = is_sel ? theme.selected : theme.card;
            const Vec4 n_bd = is_sel ? theme.accent : theme.border;
            ui.rect_rounded(r.x, r.y, r.z, r.w, 7.0f * sc, n_bg, n_bd, (is_sel ? 1.5f : 1.0f) * sc);

            f32 tx = r.x + 8.0f * sc;
            if (n.tex_slot >= 0 || n.kind == MatNodeKind::ColorParam || n.kind == MatNodeKind::Fresnel) {
                const f32 sw_sz = r.w - 14.0f * sc;
                const f32 sw_x = r.x + 6.0f * sc, sw_y = r.y + 7.0f * sc;
                const bool hov_sw = hov && (uictx.mx >= sw_x && uictx.mx <= sw_x + sw_sz && uictx.my >= sw_y && uictx.my <= sw_y + sw_sz);
                ui.rect_rounded(sw_x, sw_y, sw_sz, sw_sz, 5.0f * sc, Vec4{n.color.x, n.color.y, n.color.z, 1.0f},
                                hov_sw ? theme.text : Vec4{0.65f, 0.78f, 1.0f, 0.45f}, 1.0f * sc);
                if (n.tex_slot >= 0 && n.tex_slot < 5 && mat_graph_.tex_thumb[static_cast<usize>(n.tex_slot)].valid()) {
                    ui.textured_rect(sw_x + 1.5f * sc, sw_y + 1.5f * sc, sw_sz - 3.0f * sc, sw_sz - 3.0f * sc,
                                     mat_graph_.tex_thumb[static_cast<usize>(n.tex_slot)]);
                }
                if (hov_sw) {
                    uictx.set_tooltip(n.tex_slot >= 0 ? "Click: Pick Texture | Right-Click: Color Wheel" : "Click to open Pro HSV Color Wheel");
                    if (n.tex_slot >= 0 && uictx.lmb_press) {
                        pick_tex_slot = n.tex_slot; // opened after the node loop (loading may add nodes)
                    } else if ((n.tex_slot < 0 && uictx.lmb_press) || (n.tex_slot >= 0 && rmb_press)) {
                        mat_graph_.active_node = i;
                        mat_graph_.show_color_wheel = true;
                        f32 hh, ss, vv;
                        rgb_to_hsv(n.color, hh, ss, vv);
                        mat_graph_.wheel_val = std::max(vv, 0.05f);
                    }
                }
                tx = sw_x + sw_sz + 7.0f * sc;
            }

            const f32 max_tw = (r.x + r.z - 16.0f * sc) - tx;
            ui.text(tx, r.y + 6.0f * sc, renderer::ui_fit_label(ui, n.title, 10.6f * sc, max_tw), 10.6f * sc, theme.text);
            const std::string sub = (n.kind == MatNodeKind::Multiply)   ? "A * B"
                                  : (n.kind == MatNodeKind::Lerp)       ? std::format("Blend {:.2f}", n.val_a)
                                  : (n.kind == MatNodeKind::OneMinus)   ? "1.0 - A"
                                  : (n.kind == MatNodeKind::Fresnel)    ? std::format("Exp {:.1f}", n.val_a)
                                  : (n.kind == MatNodeKind::Noise)      ? std::format("Contrast {:.1f}", n.val_b)
                                  : (n.kind == MatNodeKind::ColorParam) ? std::format("#{:02X}{:02X}{:02X}",
                                                                                      static_cast<int>(n.color.x * 255.0f + 0.5f),
                                                                                      static_cast<int>(n.color.y * 255.0f + 0.5f),
                                                                                      static_cast<int>(n.color.z * 255.0f + 0.5f))
                                  : (n.tex_slot >= 0 && n.tex_slot < 5 &&
                                     mat_graph_.tex_img[static_cast<usize>(n.tex_slot)].rgba.empty())
                                                                        ? std::string("Click image to load")
                                                                        : std::format("Val {:.2f}", n.val_a);
            ui.text(tx, r.y + 23.0f * sc, renderer::ui_fit_label(ui, sub, 9.6f * sc, max_tw), 9.6f * sc, theme.muted_text);

            if (hov && n.tex_slot < 0) {
                const f32 dx_b = r.x + r.z - 14.0f * sc, dy_b = r.y + 4.0f * sc;
                const bool hov_del = (uictx.mx >= dx_b - 2.0f * sc && uictx.mx <= dx_b + 11.0f * sc &&
                                      uictx.my >= dy_b - 2.0f * sc && uictx.my <= dy_b + 11.0f * sc);
                ui.text(dx_b, dy_b, "x", 10.0f * sc, hov_del ? theme.danger : theme.muted_text);
                if (hov_del && uictx.lmb_press) delete_node_idx = i;
            }

            const int in_cnt = (n.kind == MatNodeKind::Multiply || n.kind == MatNodeKind::Lerp) ? 2
                             : (n.kind == MatNodeKind::OneMinus) ? 1 : 0;
            bool hit_any_pin = false;
            for (int slot = 0; slot < in_cnt; ++slot) {
                const Vec2 ip = node_in_pin(i, slot);
                int& target_ref = (slot == 0) ? n.in_a : n.in_b;
                const bool wired = (target_ref >= 0);
                const bool hov_ip = !uictx.blocked && !block_canvas && (std::hypot(uictx.mx - ip.x, uictx.my - ip.y) <= 9.5f * sc);
                if (wired) ui.circle_filled(ip.x, ip.y, 4.3f * sc, pin_green, 12);
                else {
                    ui.circle_filled(ip.x, ip.y, 4.3f * sc, renderer::kNovaStudioTheme.well, 12);
                    ui.circle_outline(ip.x, ip.y, 4.3f * sc, 1.4f * sc, hov_ip ? theme.text : theme.muted_text, 12);
                }
                if (hov_ip) {
                    hit_any_pin = true;
                    if (mat_graph_.wiring_from_node >= 0 && mat_graph_.wiring_from_node != i && !uictx.lmb_down) {
                        target_ref = mat_graph_.wiring_from_node;
                        mat_graph_.wiring_from_node = -1;
                        any_changed = true;
                    } else if (wired && uictx.lmb_press) {
                        target_ref = -1;
                        any_changed = true;
                    }
                }
            }

            const Vec2 op = node_out_pin(i);
            const bool hov_op = !uictx.blocked && !block_canvas && (std::hypot(uictx.mx - op.x, uictx.my - op.y) <= 9.5f * sc);
            ui.circle_filled(op.x, op.y, 4.5f * sc, hov_op ? Vec4{0.48f, 0.96f, 1.0f, 1.0f} : neon_core, 12);
            if (hov_op) {
                hit_any_pin = true;
                uictx.set_tooltip("Drag to connect wire to PBR Material or Logic node");
                if (uictx.lmb_press) { mat_graph_.wiring_from_node = i; mat_graph_.active_node = i; }
            }

            if (hov && !hit_any_pin && delete_node_idx < 0 && uictx.lmb_press && mat_graph_.wiring_from_node < 0) {
                auto& sn = mat_graph_.sel_nodes;
                const bool in_sel = std::find(sn.begin(), sn.end(), i) != sn.end();
                const bool mod = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift) ||
                                 input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
                if (mod) { // Shift/Ctrl+click: add / remove
                    if (in_sel) sn.erase(std::remove(sn.begin(), sn.end(), i), sn.end());
                    else sn.push_back(i);
                } else if (!in_sel) {
                    sn.assign(1, i);
                }
                mat_graph_.active_node = i;
                mat_graph_.dragging_node = i;
                mat_graph_.drag_node_off = {uictx.mx - r.x, uictx.my - r.y};
                mat_graph_.drag_prev = {n.x, n.y};
            }
        }

        // Marquee on empty canvas (nothing under the press): drag to select several nodes. Shift = add.
        {
            const bool on_preview = uictx.mx >= pv_x && uictx.mx <= pv_x + pv_w && uictx.my >= pv_y && uictx.my <= pv_y + pv_h;
            const bool on_canvas = uictx.mx >= cx && uictx.mx <= cx + cw && uictx.my >= can_y && uictx.my <= can_y + can_h;
            const bool on_master = uictx.mx >= mid_x && uictx.mx <= mid_x + mid_w && uictx.my >= mid_y && uictx.my <= mid_y + mid_h;
            if (!uictx.blocked && !block_canvas && uictx.lmb_press && on_canvas && !on_master && !on_preview && mat_graph_.dragging_node == -1 &&
                mat_graph_.wiring_from_node < 0 && delete_node_idx < 0) {
                mat_graph_.box_active = true;
                mat_graph_.box_start = {uictx.mx, uictx.my};
                if (!(input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift))) mat_graph_.sel_nodes.clear();
            }
            if (mat_graph_.box_active) {
                const f32 bx0 = std::min(mat_graph_.box_start.x, uictx.mx), bx1 = std::max(mat_graph_.box_start.x, uictx.mx);
                const f32 by0 = std::min(mat_graph_.box_start.y, uictx.my), by1 = std::max(mat_graph_.box_start.y, uictx.my);
                ui.rect_rounded(bx0, by0, bx1 - bx0, by1 - by0, 3.0f * sc, renderer::ui_alpha(theme.accent, 0.10f), renderer::ui_alpha(theme.accent, 0.9f), 1.0f * sc);
                if (!uictx.lmb_down) {
                    for (int k = 0; k < static_cast<int>(mat_graph_.nodes.size()); ++k) {
                        const Vec4 nr = node_rect(mat_graph_.nodes[static_cast<usize>(k)]);
                        const bool hit = nr.x < bx1 && nr.x + nr.z > bx0 && nr.y < by1 && nr.y + nr.w > by0;
                        auto& sn = mat_graph_.sel_nodes;
                        if (hit && std::find(sn.begin(), sn.end(), k) == sn.end()) sn.push_back(k);
                    }
                    if (!mat_graph_.sel_nodes.empty()) mat_graph_.active_node = mat_graph_.sel_nodes.back();
                    mat_graph_.box_active = false;
                }
            }
            // Delete / X removes every selected node (not while typing in a field)
            if (is_focused && focused_text_id == 0 && !mat_graph_.sel_nodes.empty() &&
                (input.was_pressed(platform::Key::Delete) || input.was_pressed(platform::Key::X)) && delete_node_idx < 0) {
                auto sn = mat_graph_.sel_nodes;
                std::sort(sn.begin(), sn.end(), std::greater<int>());
                for (int di : sn) {
                    if (di < 0 || di >= static_cast<int>(mat_graph_.nodes.size())) continue;
                    if (mat_graph_.nodes[static_cast<usize>(di)].tex_slot >= 0) continue; // texture slots are fixed
                    mat_graph_.nodes.erase(mat_graph_.nodes.begin() + di);
                    auto fix_idx = [&](int& ref) { if (ref == di) ref = -1; else if (ref > di) --ref; };
                    for (auto& nd : mat_graph_.nodes) { fix_idx(nd.in_a); fix_idx(nd.in_b); }
                    for (int& mi : mat_graph_.master_in) fix_idx(mi);
                }
                mat_graph_.sel_nodes.clear();
                mat_graph_.active_node = mat_graph_.nodes.empty() ? -1 : 0;
                any_changed = true;
            }
        }

        if (pick_tex_slot >= 0) {
            const auto files = open_texture_files_dialog();
            if (!files.empty() && import_textures_into_graph(files, files.size() == 1u ? pick_tex_slot : -1, world) > 0) {
                any_changed = true;
            }
        }
        if (delete_node_idx >= 0) {
            mat_graph_.sel_nodes.clear();
            mat_graph_.nodes.erase(mat_graph_.nodes.begin() + delete_node_idx);
            auto fix_idx = [&](int& ref) { if (ref == delete_node_idx) ref = -1; else if (ref > delete_node_idx) --ref; };
            for (auto& nd : mat_graph_.nodes) { fix_idx(nd.in_a); fix_idx(nd.in_b); }
            for (int& mi : mat_graph_.master_in) fix_idx(mi);
            mat_graph_.active_node = mat_graph_.nodes.empty() ? -1 : 0;
            any_changed = true;
        }

        // 3. Draw Center Neon-Framed Draggable `PBR Material` Master Node
        ui.rect_rounded(mid_x - 2.0f * sc, mid_y - 2.0f * sc, mid_w + 4.0f * sc, mid_h + 4.0f * sc, 12.0f * sc,
                        Vec4{0.58f, 0.22f, 0.96f, 0.18f});
        ui.rect_rounded(mid_x, mid_y, mid_w, mid_h, 10.0f * sc, theme.panel, theme.accent, 1.8f * sc);
        ui.rect_rounded(mid_x + 1.0f * sc, mid_y + 1.0f * sc, mid_w - 2.0f * sc, 28.0f * sc, 9.0f * sc,
                        Vec4{0.20f, 0.12f, 0.34f, 0.85f});
        const f32 mtw = ui.measure_text("PBR Material", 12.0f * sc);
        ui.text(mid_x + (mid_w - mtw) * 0.5f, mid_y + 7.0f * sc, "PBR Material", 12.0f * sc, theme.text);
        if (!uictx.blocked && !block_canvas && uictx.lmb_press && mat_graph_.wiring_from_node < 0 &&
            uictx.mx >= mid_x && uictx.mx <= mid_x + mid_w && uictx.my >= mid_y && uictx.my <= mid_y + 28.0f * sc) {
            mat_graph_.dragging_node = -2;
            mat_graph_.drag_node_off = {uictx.mx - mid_x, uictx.my - mid_y};
        }

        static constexpr std::array<std::string_view, 8> kSocketLabels = {
            "Base Color", "Normal", "Roughness", "Metallic", "AO", "Transmission", "IOR", "Emissive"
        };
        for (int s = 0; s < 8; ++s) {
            const Vec2 ip{mid_x + 13.0f * sc, sock_top + (static_cast<f32>(s) + 0.5f) * sock_step};
            const bool wired = (mat_graph_.master_in[static_cast<usize>(s)] >= 0);
            const bool hov_s = !uictx.blocked && !block_canvas &&
                               (uictx.mx >= mid_x - 8.0f * sc && uictx.mx <= mid_x + mid_w - 4.0f * sc &&
                                std::abs(uictx.my - ip.y) <= sock_step * 0.45f);
            if (hov_s) {
                ui.rect_rounded(mid_x + 4.0f * sc, ip.y - sock_step * 0.42f, mid_w - 8.0f * sc, sock_step * 0.84f,
                                5.0f * sc, Vec4{0.20f, 0.14f, 0.34f, 0.55f});
                uictx.set_tooltip(wired ? "Click to disconnect wire (or drop new wire here)" : "Drop a node wire here to connect");
            }
            const Vec4 pcol = (s < 2) ? pin_green
                            : (s == 5 || s == 6) ? Vec4{0.34f, 0.90f, 1.00f, 1.0f}
                            : (s == 7) ? Vec4{1.00f, 0.68f, 0.30f, 1.0f}
                            : pin_violet;
            if (wired) ui.circle_filled(ip.x, ip.y, 4.2f * sc, pcol, 12);
            else       ui.circle_outline(ip.x, ip.y, 4.2f * sc, 1.4f * sc, hov_s ? theme.text : theme.muted_text, 12);
            ui.text(ip.x + 10.0f * sc, ip.y - 5.5f * sc, kSocketLabels[static_cast<usize>(s)], 10.4f * sc,
                    wired ? theme.text : theme.muted_text);

            if (hov_s && mat_graph_.wiring_from_node >= 0 && !uictx.lmb_down) {
                mat_graph_.master_in[static_cast<usize>(s)] = mat_graph_.wiring_from_node;
                mat_graph_.wiring_from_node = -1;
                mat_graph_.gpu_ball_tex_dirty = true;
                any_changed = true;
            } else if (hov_s && wired && uictx.lmb_press && mat_graph_.wiring_from_node < 0) {
                mat_graph_.master_in[static_cast<usize>(s)] = -1;
                mat_graph_.gpu_ball_tex_dirty = true;
                any_changed = true;
            }
        }

        if (!uictx.lmb_down) {
            mat_graph_.dragging_node = -1;
            mat_graph_.wiring_from_node = -1;
        } else if (mat_graph_.dragging_node == -2) {
            mat_graph_.master_x = std::clamp((uictx.mx - mat_graph_.drag_node_off.x - cx) / sc, 100.0f, (mid_max_x - cx) / sc);
            mat_graph_.master_y = std::clamp((uictx.my - mat_graph_.drag_node_off.y - can_y) / sc, 8.0f, std::max(8.0f, (can_h - mid_h) / sc - 8.0f));
        } else if (mat_graph_.dragging_node >= 0 && mat_graph_.dragging_node < static_cast<int>(mat_graph_.nodes.size())) {
            auto& dn = mat_graph_.nodes[static_cast<usize>(mat_graph_.dragging_node)];
            const Vec2 sz = node_size(dn);
            dn.x = std::clamp((uictx.mx - mat_graph_.drag_node_off.x - cx) / sc, 4.0f, std::max(4.0f, (pv_x - cx - sz.x - 8.0f * sc) / sc));
            dn.y = std::clamp((uictx.my - mat_graph_.drag_node_off.y - can_y) / sc, 4.0f, std::max(4.0f, (can_h - sz.y) / sc - 4.0f));
            // move the rest of the selection by the same delta
            const f32 ddx = dn.x - mat_graph_.drag_prev.x, ddy = dn.y - mat_graph_.drag_prev.y;
            if (ddx != 0.0f || ddy != 0.0f) {
                for (int k : mat_graph_.sel_nodes) {
                    if (k == mat_graph_.dragging_node || k < 0 || k >= static_cast<int>(mat_graph_.nodes.size())) continue;
                    auto& on = mat_graph_.nodes[static_cast<usize>(k)];
                    const Vec2 osz = node_size(on);
                    on.x = std::clamp(on.x + ddx, 4.0f, std::max(4.0f, (pv_x - cx - osz.x - 8.0f * sc) / sc));
                    on.y = std::clamp(on.y + ddy, 4.0f, std::max(4.0f, (can_h - osz.y) / sc - 4.0f));
                }
            }
            mat_graph_.drag_prev = {dn.x, dn.y};
        }

        // 4. Draw Framed LookDev Preview Card (real-time 512x512 SSAA Hardware GPU Ball / Model)
        ui.rect_rounded(pv_x, pv_y, pv_w, pv_h, 10.0f * sc, Vec4{0.065f, 0.088f, 0.155f, 0.96f},
                        Vec4{0.28f, 0.44f, 0.68f, 0.72f}, 1.2f * sc);
        ui.rect_rounded(pv_x + 1.0f * sc, pv_y + 1.0f * sc, pv_w - 2.0f * sc, 21.0f * sc, 9.0f * sc,
                        Vec4{0.10f, 0.15f, 0.26f, 0.85f});
        const char* pv_title = graph_model_pv ? "MODEL PREVIEW" : "LOOKDEV PREVIEW";
        const f32 pv_tw = ui.measure_text(pv_title, 9.4f * sc);
        ui.text(pv_x + (pv_w - pv_tw) * 0.5f, uictx.text_y(pv_y + 1.0f * sc, 21.0f * sc, 9.4f * sc),
                pv_title, 9.4f * sc, Vec4{0.62f, 0.84f, 1.0f, 0.95f});
        const rhi::TextureHandle gpu_ball_tex = queue_gpu_material_ball_preview(world);
        rhi::TextureHandle gpu_model_tex{};
        if (graph_model_pv) {
            // Same LookDev stage as the 3D Model View, with the material being edited swapped into its slot.
            const auto& mdl = mat_graph_.loaded_model;
            renderer::WorldRenderer::StudioPreviewDesc desc;
            desc.slot = 3u;
            desc.width = std::clamp(static_cast<u32>(std::round(sph_d * 1.25f)), 256u, 1024u);
            desc.height = desc.width;
            desc.fov_y = 0.66f;
            desc.transparent_bg = false;
            const f32 cam_d = 2.75f / std::clamp(mat_graph_.model_zoom, 0.45f, 3.2f);
            const f32 cy_a = std::cos(mat_graph_.model_yaw), sy_a = std::sin(mat_graph_.model_yaw);
            const f32 cp_a = std::cos(mat_graph_.model_pitch), sp_a = std::sin(mat_graph_.model_pitch);
            desc.camera_pos = {cam_d * cp_a * sy_a, cam_d * sp_a, cam_d * cp_a * cy_a};
            desc.camera_target = {0.0f, 0.0f, 0.0f};
            for (usize pi = 0; pi < mat_graph_.gpu_model_meshes.size(); ++pi) {
                if (mat_graph_.gpu_model_meshes[pi].id == 0) continue;
                renderer::WorldRenderer::StudioPreviewItem it;
                it.mesh = mat_graph_.gpu_model_meshes[pi];
                const bool edited = pi < mdl.primitives.size() && mdl.primitives[pi].material == mat_graph_.model_selected_mat;
                it.material = edited ? mat_graph_.gpu_ball_mat
                                     : ((pi < mat_graph_.gpu_model_mats.size()) ? mat_graph_.gpu_model_mats[pi] : renderer::MaterialId{});
                it.transform = mat_graph_.gpu_model_norm_xf;
                if (!mat_graph_.gpu_stream_is_animated && pi < mdl.primitives.size()) {
                    const i32 ni = mdl.primitives[pi].node;
                    if (ni >= 0 && static_cast<usize>(ni) < mat_graph_.gpu_stream_rest_worlds.size()) {
                        it.transform = mat_graph_.gpu_model_norm_xf * mat_graph_.gpu_stream_rest_worlds[static_cast<usize>(ni)];
                    }
                }
                if (edited) it.uv_tile = mat_graph_.uv_tile;
                it.two_sided = true;
                desc.items.push_back(it);
            }
            if (!desc.items.empty()) gpu_model_tex = world.queue_studio_preview(std::move(desc));
        }
        if (gpu_model_tex.valid()) {
            ui.rect_rounded(sph_x - 1.0f * sc, sph_y - 1.0f * sc, sph_d + 2.0f * sc, sph_d + 2.0f * sc, 8.0f * sc,
                            theme.panel, theme.border_strong, 1.0f * sc);
            ui.textured_rect(sph_x, sph_y, sph_d, sph_d, gpu_model_tex);
        } else if (gpu_ball_tex.valid()) {
            ui.textured_rect(sph_x, sph_y, sph_d, sph_d, gpu_ball_tex);
        } else if (mat_graph_.preview_tex.valid()) {
            ui.textured_rect(sph_x, sph_y, sph_d, sph_d, mat_graph_.preview_tex);
        }
        const bool hov_sph = !uictx.blocked && !block_canvas &&
                             (uictx.mx >= sph_x && uictx.mx <= sph_x + sph_d && uictx.my >= sph_y && uictx.my <= sph_y + sph_d);
        if (hov_sph && uictx.lmb_press) {
            mat_graph_.dragging_sphere = true;
            mat_graph_.sphere_drag_prev = {uictx.mx, uictx.my};
        }
        if (!uictx.lmb_down) mat_graph_.dragging_sphere = false;
        if (mat_graph_.dragging_sphere && uictx.lmb_down) {
            const f32 dx = uictx.mx - mat_graph_.sphere_drag_prev.x;
            const f32 dy = uictx.my - mat_graph_.sphere_drag_prev.y;
            if (std::abs(dx) + std::abs(dy) > 0.25f) {
                if (graph_model_pv) {
                    mat_graph_.model_yaw += dx * 0.016f;
                    mat_graph_.model_pitch = std::clamp(mat_graph_.model_pitch + dy * 0.016f, -1.35f, 1.35f);
                } else {
                    mat_graph_.sphere_yaw += dx * 0.018f;
                    mat_graph_.sphere_pitch = std::clamp(mat_graph_.sphere_pitch + dy * 0.018f, -1.2f, 1.2f);
                }
                mat_graph_.sphere_drag_prev = {uictx.mx, uictx.my};
                mat_graph_.preview_dirty = true;
            }
        }
        if (hov_sph && graph_model_pv && std::abs(input.wheel_delta()) > 0.01f) {
            mat_graph_.model_zoom = std::clamp(mat_graph_.model_zoom * (input.wheel_delta() > 0.0f ? 1.12f : 0.89f), 0.45f, 3.0f);
        }
        // [Ball] [Model] preview toggle under the preview (Model needs a loaded 3D asset).
        {
            const f32 ph = 17.0f * sc, py = sph_y + sph_d + 4.0f * sc;
            const f32 pw = 52.0f * sc;
            const f32 px0 = sph_x + sph_d * 0.5f - pw - 2.0f * sc;
            const bool can_model = mat_graph_.has_loaded_model && mat_graph_.model_selected_mat >= 0;
            const bool model_on = mat_graph_.graph_preview_model && can_model;
            for (int k = 0; k < 2; ++k) {
                const f32 px = px0 + static_cast<f32>(k) * (pw + 4.0f * sc);
                const bool active = (k == 1) == model_on;
                const bool enabled = (k == 0) || can_model;
                const bool hov_p = !uictx.blocked && enabled && uictx.mx >= px && uictx.mx <= px + pw && uictx.my >= py && uictx.my <= py + ph;
                ui.rect_rounded(px, py, pw, ph, 5.0f * sc,
                                active ? theme.selected : (hov_p ? theme.card_hover : theme.card),
                                active ? neon_purple : theme.border, 1.0f * sc);
                const char* lbl = k == 0 ? "Ball" : "Model";
                const f32 lw = ui.measure_text(lbl, 9.4f * sc);
                ui.text(px + (pw - lw) * 0.5f, uictx.text_y(py, ph, 9.4f * sc), lbl, 9.4f * sc,
                        enabled ? (active ? theme.text : theme.muted_text) : Vec4{0.4f, 0.45f, 0.55f, 0.5f});
                if (hov_p && !enabled) uictx.set_tooltip("Open a 3D model and pick a material (Edit) to preview on it");
                if (hov_p && uictx.lmb_press) mat_graph_.graph_preview_model = (k == 1);
            }
        }

        // 5. PRO HSV COLOR WHEEL POPOVER (drawn crisp on top of canvas when open!)
        if (mat_graph_.show_color_wheel && mat_graph_.active_node >= 0 &&
            mat_graph_.active_node < static_cast<int>(mat_graph_.nodes.size())) {
            ensure_color_wheel_tex(ui.device());
            auto& an = mat_graph_.nodes[static_cast<usize>(mat_graph_.active_node)];
            const f32 pw = 196.0f * sc, ph = 182.0f * sc;
            const f32 px = cx + 14.0f * sc, py = can_y + can_h - ph - 10.0f * sc;
            ui.rect_rounded(px, py, pw, ph, 10.0f * sc, theme.panel, theme.accent, 1.4f * sc);
            ui.text(px + 10.0f * sc, py + 6.0f * sc, "HSV Color Wheel", 11.0f * sc, theme.text);
            const f32 cl_x = px + pw - 20.0f * sc, cl_y = py + 5.0f * sc;
            const bool hov_cl = !uictx.blocked && (uictx.mx >= cl_x - 3.0f * sc && uictx.mx <= cl_x + 14.0f * sc &&
                                                   uictx.my >= cl_y - 2.0f * sc && uictx.my <= cl_y + 16.0f * sc);
            ui.text(cl_x, cl_y, "x", 12.0f * sc, hov_cl ? theme.danger : theme.muted_text);
            if (hov_cl && uictx.lmb_press) mat_graph_.show_color_wheel = false;

            const f32 wd = 124.0f * sc;
            const f32 wx = px + 12.0f * sc, wy = py + 26.0f * sc;
            const f32 wcx = wx + wd * 0.5f, wcy = wy + wd * 0.5f, wr = wd * 0.5f;
            if (mat_graph_.color_wheel_tex.valid()) {
                ui.textured_rect(wx, wy, wd, wd, mat_graph_.color_wheel_tex);
            }
            ui.circle_outline(wcx, wcy, wr, 1.2f * sc, theme.border_strong, 32);

            f32 ch_h, ch_s, ch_v;
            rgb_to_hsv(an.color, ch_h, ch_s, ch_v);
            if (!mat_graph_.dragging_wheel && !mat_graph_.dragging_wheel_v && ch_v > 0.01f) {
                mat_graph_.wheel_val = ch_v;
            }
            const bool over_wheel = !uictx.blocked && (std::hypot(uictx.mx - wcx, uictx.my - wcy) <= wr + 4.0f * sc);
            if (over_wheel && uictx.lmb_press) mat_graph_.dragging_wheel = true;
            if (!uictx.lmb_down) { mat_graph_.dragging_wheel = false; mat_graph_.dragging_wheel_v = false; }
            if (mat_graph_.dragging_wheel && uictx.lmb_down) {
                const f32 dx = (uictx.mx - wcx) / wr;
                const f32 dy = (uictx.my - wcy) / wr;
                ch_h = std::atan2(dy, dx) * (0.5f / 3.14159265f) + 0.5f;
                ch_s = std::clamp(std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
                an.color = hsv_to_rgb(ch_h, ch_s, mat_graph_.wheel_val);
                any_changed = true;
            }
            // Live cursor dot on wheel
            const f32 ang = (ch_h - 0.5f) * 6.2831853f;
            const f32 dot_x = wcx + std::cos(ang) * ch_s * wr;
            const f32 dot_y = wcy + std::sin(ang) * ch_s * wr;
            ui.circle_filled(dot_x, dot_y, 5.0f * sc, Vec4{an.color.x, an.color.y, an.color.z, 1.0f}, 14);
            ui.circle_outline(dot_x, dot_y, 5.2f * sc, 1.6f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.98f}, 14);

            // Vertical Value / Brightness Bar on right of wheel
            const f32 vx = wx + wd + 12.0f * sc, vw = 18.0f * sc;
            const int kVSegs = 12;
            const Vec3 full_hue = hsv_to_rgb(ch_h, ch_s, 1.0f);
            for (int k = 0; k < kVSegs; ++k) {
                const f32 t = 1.0f - (static_cast<f32>(k) + 0.5f) / static_cast<f32>(kVSegs);
                const f32 sy0 = wy + (static_cast<f32>(k) / static_cast<f32>(kVSegs)) * wd;
                ui.rect(vx, sy0, vw, wd / static_cast<f32>(kVSegs) + 0.5f,
                        Vec4{full_hue.x * t, full_hue.y * t, full_hue.z * t, 1.0f});
            }
            ui.rect_rounded(vx, wy, vw, wd, 4.0f * sc, Vec4{0,0,0,0}, theme.border_strong, 1.0f * sc);
            const bool over_v = !uictx.blocked && (uictx.mx >= vx - 3.0f * sc && uictx.mx <= vx + vw + 3.0f * sc &&
                                                   uictx.my >= wy && uictx.my <= wy + wd);
            if (over_v && uictx.lmb_press) mat_graph_.dragging_wheel_v = true;
            if (mat_graph_.dragging_wheel_v && uictx.lmb_down) {
                mat_graph_.wheel_val = std::clamp(1.0f - (uictx.my - wy) / wd, 0.02f, 1.0f);
                an.color = hsv_to_rgb(ch_h, ch_s, mat_graph_.wheel_val);
                any_changed = true;
            }
            const f32 vky = wy + (1.0f - mat_graph_.wheel_val) * wd;
            ui.rect_rounded(vx - 2.0f * sc, vky - 2.5f * sc, vw + 4.0f * sc, 5.0f * sc, 2.0f * sc, Vec4{1,1,1,0.95f});

            // Hex & Swatch Footer inside Color Wheel
            const f32 fy = wy + wd + 8.0f * sc;
            ui.rect_rounded(wx, fy, 36.0f * sc, 18.0f * sc, 4.0f * sc, Vec4{an.color.x, an.color.y, an.color.z, 1.0f}, theme.border_strong, 1.0f * sc);
            const std::string hex = std::format("#{:02X}{:02X}{:02X}   V:{:.0f}%",
                                                static_cast<int>(an.color.x * 255.0f + 0.5f),
                                                static_cast<int>(an.color.y * 255.0f + 0.5f),
                                                static_cast<int>(an.color.z * 255.0f + 0.5f),
                                                mat_graph_.wheel_val * 100.0f);
            ui.text(wx + 44.0f * sc, fy + 2.0f * sc, hex, 10.5f * sc, theme.text);
        }

        ui.pop_clip();

        // ---- BOTTOM STRIP: Pro Dual-Mode Sliders (LMB Drag OR Double-Click / Right-Click to Type Exact Numbers!)
        f32 by = can_y + can_h + 6.0f * sc;
        const f32 sh = 20.0f * sc;
        auto mg_slider = [&](u32 sid, f32 sx, f32 sy, f32 sw, std::string_view lbl, f32& val, f32 lo, f32 hi, const Vec4& acc) {
            const bool hov = !uictx.blocked && (uictx.mx >= sx && uictx.mx <= sx + sw && uictx.my >= sy && uictx.my <= sy + sh);
            const bool is_typing = (mat_graph_.editing_slider_id == sid && focused_text_id == sid);
            if (is_typing) {
                bool committed = false;
                (void)uictx.text_input_box(sid, sx, sy, sw, sh, mat_graph_.editing_slider_buf, "", input,
                                           focused_text_id, false, &committed, ui_time_sec_);
                if (committed || focused_text_id != sid) {
                    char* ep = nullptr;
                    const f32 parsed = std::strtof(mat_graph_.editing_slider_buf.c_str(), &ep);
                    if (ep != mat_graph_.editing_slider_buf.c_str() && std::isfinite(parsed)) {
                        val = std::clamp(parsed, lo, hi);
                        any_changed = true;
                    }
                    mat_graph_.editing_slider_id = 0u;
                }
                return;
            }
            if (hov) {
                uictx.set_tooltip("Drag to scrub  |  Double-Click or Right-Click to type exact number");
                if (lmb_dbl || rmb_press) {
                    mat_graph_.editing_slider_id = sid;
                    mat_graph_.editing_slider_buf = std::format("{:.2f}", val);
                    focused_text_id = sid;
                    active_slider_id_ = 0u;
                    return;
                }
                if (uictx.lmb_press) active_slider_id_ = sid;
            }
            if (!uictx.blocked && active_slider_id_ == sid && uictx.lmb_down) {
                const f32 t = std::clamp((uictx.mx - sx) / std::max(sw, 1.0f), 0.0f, 1.0f);
                const f32 nv = lo + t * (hi - lo);
                if (std::abs(nv - val) > 1e-4f) { val = nv; any_changed = true; }
            }
            const f32 frac = std::clamp((val - lo) / std::max(hi - lo, 1e-4f), 0.0f, 1.0f);
            ui.rect_rounded(sx, sy, sw, sh, 4.0f * sc, theme.well, hov ? acc : theme.border, 1.0f * sc);
            ui.rect_rounded(sx + 1.0f * sc, sy + 1.0f * sc, std::max(3.0f * sc, (sw - 2.0f * sc) * frac), sh - 2.0f * sc,
                            3.0f * sc, Vec4{acc.x * 0.35f, acc.y * 0.35f, acc.z * 0.35f, 0.90f});
            ui.text(sx + 7.0f * sc, uictx.text_y(sy, sh, 10.5f * sc), lbl, 10.5f * sc, theme.text);
            const std::string vs = std::format("{:.2f}", val);
            const f32 vw = ui.measure_text(vs, 10.5f * sc);
            ui.text(sx + sw - vw - 7.0f * sc, uictx.text_y(sy, sh, 10.5f * sc), vs, 10.5f * sc, acc);
        };

        // Row 1: Graph Presets + UV Scale (supports numeric typing!)
        {
            f32 px = cx;
            auto gp_btn = [&](std::string_view lbl, int pid) {
                const f32 pw = ui.measure_text(lbl, 10.5f * sc) + 14.0f * sc;
                const bool hov = !uictx.blocked && (uictx.mx >= px && uictx.mx <= px + pw && uictx.my >= by && uictx.my <= by + sh);
                ui.rect_rounded(px, by, pw, sh, 5.0f * sc, hov ? theme.card_hover : theme.card, theme.border, 1.0f * sc);
                ui.text(px + 7.0f * sc, uictx.text_y(by, sh, 10.5f * sc), lbl, 10.5f * sc, theme.text);
                if (hov && uictx.lmb_press) { init_mat_graph_preset(pid); any_changed = true; }
                px += pw + 5.0f * sc;
            };
            gp_btn("Rock",  0);
            gp_btn("Car",   1);
            gp_btn("Gold",  2);
            gp_btn("Glass", 3);
            gp_btn("Neon",  4);
            const f32 rem_w = std::max(100.0f * sc, (cx + cw) - px - 6.0f * sc);
            mg_slider(19410u, cx + cw - rem_w, by, rem_w, "UV Scale", mat_graph_.uv_tile, 0.25f, 8.0f, theme.accent);
        }
        by += sh + 6.0f * sc;

        // Row 2: Active Node Controls + [Color Wheel] toggle button!
        if (mat_graph_.active_node >= 0 && mat_graph_.active_node < static_cast<int>(mat_graph_.nodes.size())) {
            auto& an = mat_graph_.nodes[static_cast<usize>(mat_graph_.active_node)];
            const f32 col_w = (cw - 12.0f * sc) * 0.5f;
            if (an.kind == MatNodeKind::TexAlbedo || an.kind == MatNodeKind::ColorParam || an.kind == MatNodeKind::Fresnel) {
                const f32 wb_w = 78.0f * sc;
                const bool hov_wb = !uictx.blocked && (uictx.mx >= cx && uictx.mx <= cx + wb_w && uictx.my >= by && uictx.my <= by + sh);
                ui.rect_rounded(cx, by, wb_w, sh, 5.0f * sc,
                                mat_graph_.show_color_wheel ? theme.selected : (hov_wb ? theme.card_hover : theme.card),
                                neon_purple, 1.0f * sc);
                ui.circle_filled(cx + 11.0f * sc, by + sh * 0.5f, 5.0f * sc, Vec4{an.color.x, an.color.y, an.color.z, 1.0f}, 12);
                ui.text(cx + 21.0f * sc, uictx.text_y(by, sh, 10.2f * sc), "Wheel", 10.2f * sc, theme.text);
                if (hov_wb && uictx.lmb_press) mat_graph_.show_color_wheel = !mat_graph_.show_color_wheel;

                const f32 rgb_x = cx + wb_w + 6.0f * sc;
                const f32 rgb_tot = std::max(120.0f * sc, col_w - wb_w - 6.0f * sc);
                const f32 rgb_w = (rgb_tot - 8.0f * sc) / 3.0f;
                mg_slider(19401u, rgb_x,                       by, rgb_w, "R", an.color.x, 0.00f, 1.0f, Vec4{0.98f, 0.36f, 0.36f, 1.0f});
                mg_slider(19402u, rgb_x + rgb_w + 4.0f * sc,   by, rgb_w, "G", an.color.y, 0.00f, 1.0f, Vec4{0.34f, 0.92f, 0.56f, 1.0f});
                mg_slider(19403u, rgb_x + (rgb_w + 4.0f*sc)*2, by, rgb_w, "B", an.color.z, 0.00f, 1.0f, Vec4{0.36f, 0.68f, 1.00f, 1.0f});
                if (an.kind == MatNodeKind::Fresnel) {
                    mg_slider(19404u, cx + col_w + 12.0f * sc, by, col_w, "Fresnel Exp", an.val_a, 0.5f, 8.0f, Vec4{0.34f, 0.88f, 1.00f, 1.0f});
                } else {
                    ui.text(cx + col_w + 14.0f * sc, uictx.text_y(by, sh, 10.0f * sc),
                            "Double-Click/RMB any bar to type exact value!", 10.0f * sc, theme.muted_text);
                }
            } else if (an.kind == MatNodeKind::Noise) {
                const f32 prev_va = an.val_a, prev_vb = an.val_b;
                mg_slider(19401u, cx,                      by, col_w, "Noise Scale",    an.val_a, 0.5f, 8.0f, theme.accent);
                mg_slider(19402u, cx + col_w + 12.0f * sc, by, col_w, "Noise Contrast", an.val_b, 0.2f, 3.0f, neon_purple);
                if (std::abs(an.val_a - prev_va) > 1e-4f || std::abs(an.val_b - prev_vb) > 1e-4f) {
                    mat_graph_.gpu_ball_tex_dirty = true;
                }
            } else {
                const f32 hi = (an.kind == MatNodeKind::TexNormal) ? 2.0f : 1.0f;
                const char* plbl = (an.kind == MatNodeKind::Lerp) ? "Blend Factor" : (an.kind == MatNodeKind::TexNormal ? "Normal Strength" : "Node Value");
                const f32 prev_va = an.val_a;
                mg_slider(19401u, cx, by, col_w, plbl, an.val_a, 0.00f, hi, Vec4{0.96f, 0.78f, 0.24f, 1.0f});
                // Auto-connect an unwired active texture/map node to its matching PBR Material socket when its bottom slider is adjusted!
                const int auto_slot = (an.kind == MatNodeKind::TexNormal)    ? 1
                                    : (an.kind == MatNodeKind::TexRoughness) ? 2
                                    : (an.kind == MatNodeKind::TexMetallic)  ? 3
                                    : (an.kind == MatNodeKind::TexAO)        ? 4 : -1;
                if (auto_slot >= 0) {
                    if (std::abs(an.val_a - prev_va) > 1e-4f && mat_graph_.master_in[static_cast<usize>(auto_slot)] < 0) {
                        mat_graph_.master_in[static_cast<usize>(auto_slot)] = mat_graph_.active_node;
                        mat_graph_.gpu_ball_tex_dirty = true;
                        any_changed = true;
                    }
                }
                if (an.kind == MatNodeKind::TexNormal && std::abs(an.val_a - prev_va) > 1e-4f && !mat_graph_.gpu_ball_normal.valid()) {
                    mat_graph_.gpu_ball_tex_dirty = true;
                }
                ui.text(cx + col_w + 14.0f * sc, uictx.text_y(by, sh, 10.0f * sc),
                        "Double-Click/RMB any bar to type exact value!", 10.0f * sc, theme.muted_text);
            }
        }

        if (any_changed) {
            mat_graph_.preview_dirty = true;
            if (mat_graph_.live_sync) {
                apply_material_graph_to_selected(world, true);
            }
        }

        uictx.y = by + sh + 4.0f * sc;
        uictx.end_floating_window(win_mat_graph_);
    }
