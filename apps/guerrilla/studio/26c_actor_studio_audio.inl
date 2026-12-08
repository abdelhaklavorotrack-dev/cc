// =====================================================================================
//  NOVA PRISM Studio :: 26c_actor_studio_audio.inl
//  Actor Studio > Audio / FX tab: Audio slot editor (Phase D.1) and VFX slot editor (Phase D.2).
//
//   - Each slot: name, sound (a .wav from the project, or a built-in synth key), volume, pitch.
//   - PlaySound(slot) in the Graph plays the slot's .wav in Play (25_smart_actors.inl,
//     play_actor_audio_slot); a built-in key or a missing file keeps the built-in sound.
//   - Slots named "loop" / "*_loop" loop until StopSound(slot) or the end of Play.
//   - VFX slot: name, built-in preset (kVfxPresetNames), scale. PlayFX(slot) spawns it at the actor in Play
//     (play_actor_vfx_slot); Preview spawns it at the viewport's orbit target, even in the paused editor.
// =====================================================================================

    // Path stored in an actor file: relative to the project's Assets folder when the file is inside it.
    [[nodiscard]] std::string actor_asset_relative_path(const std::filesystem::path& abs, bool* outside = nullptr) const {
        std::error_code ec;
        const std::filesystem::path rel = std::filesystem::relative(abs, asset_vfs_.root(), ec);
        const bool inside = !ec && !rel.empty() && *rel.begin() != "..";
        if (outside) *outside = !inside;
        return inside ? rel.generic_string() : abs.generic_string();
    }

    // Studio preview of one slot: the real .wav (2D, no reverb) or the built-in sound Play would use.
    void preview_actor_audio_slot(const gameplay::actor::AudioSlot& s, const renderer::Camera& cam) {
        if (gameplay::actor::is_audio_file_path(s.asset_path)) {
            std::filesystem::path p(s.asset_path);
            if (!p.is_absolute()) p = asset_vfs_.root() / p;
            std::shared_ptr<audio::AudioClip> clip = load_wav_clip(p);
            if (!clip || clip->frame_count() == 0) {
                toast("Cannot play " + s.asset_path + " (missing or not a readable .wav/.ogg)");
                return;
            }
            audio::AudioSource src{};
            src.gain = std::clamp(0.9f * s.volume, 0.0f, 2.0f);
            src.pitch = std::clamp(s.pitch, 0.25f, 4.0f);
            src.spatial_blend = 0.0f;
            src.reverb_send = 0.0f;
            src.bus = audio::AudioBus::Ui; // editor preview: audible even while the game buses are paused
            (void)audio_world_.play(clip, src);
        } else if (s.asset_path == "boom_tnt") {
            play_explosion_boom(cam.position, 0.8f);
        } else {
            play_spatial_ping(cam.position, s.pitch);
        }
    }

    // Draws the Audio slot list at uictx.y and advances it. Edits mark the open actor dirty.
    void draw_actor_audio_slots(renderer::UiCtx& uictx, renderer::UiOverlay& ui, const platform::Input& input,
                                const renderer::Camera& cam, f32 sc, f32 x0, f32 w0) {
        using namespace gameplay::actor;
        auto& a = actor_studio_.asset;
        if (!a.audio) return;
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col_audio{0.23f, 0.88f, 0.55f, 1.0f};
        const Vec4 col_muted = theme.muted_text;
        bool changed = false;

        ui.text(x0, uictx.text_y(uictx.y, 23.0f * sc, theme.font_caption * sc), "AUDIO SLOTS", theme.font_caption * sc, col_audio);
        if (uictx.button_at(x0 + w0 - 110.0f * sc, uictx.y, 110.0f * sc, 23.0f * sc, "+ Add Slot", false, col_audio, theme.font_caption)) {
            std::string name = "sound";
            for (int n = 2; find_audio_slot(*a.audio, name) != nullptr; ++n) name = std::format("sound{}", n);
            a.audio->slots.push_back(AudioSlot{name, {}, 1.0f, 1.0f});
            changed = true;
        }
        uictx.y += 27.0f * sc;
        ui.text(x0, uictx.y, "PlaySound(slot) in the Graph plays it. Name a slot \"loop\" or \"*_loop\" to loop until StopSound.",
                theme.font_caption * sc, col_muted);
        uictx.y += 20.0f * sc;

        int remove_idx = -1;
        const f32 card_h = 124.0f * sc; // name/file row + bus row + two slider rows
        for (usize i = 0; i < a.audio->slots.size(); ++i) {
            AudioSlot& s = a.audio->slots[i];
            const f32 cy = uictx.y;
            ui.rect_rounded(x0, cy, w0, card_h, 6.0f * sc, theme.card, theme.border, 1.0f * sc);

            const f32 ry = cy + 6.0f * sc;
            const f32 name_w = 120.0f * sc;
            const f32 btn_h = 23.0f * sc;
            const f32 prev_w = 70.0f * sc, del_w = 24.0f * sc;
            const f32 file_x = x0 + 8.0f * sc + name_w + 6.0f * sc;
            const f32 file_w = std::max(60.0f * sc, w0 - (file_x - x0) - prev_w - del_w - 20.0f * sc);
            changed |= uictx.text_input_box(8700u + static_cast<u32>(i), x0 + 8.0f * sc, ry, name_w, btn_h, s.slot,
                                            "slot name", input, focused_text_id, false, nullptr, ui_time_sec_);

            const bool is_file = is_audio_file_path(s.asset_path);
            std::string file_lbl;
            if (s.asset_path.empty()) file_lbl = "Choose .wav / .ogg...";
            else if (is_file) file_lbl = std::filesystem::path(s.asset_path).filename().string();
            else file_lbl = "Built-in: " + s.asset_path + "  (choose a file...)";
            if (uictx.button_at(file_x, ry, file_w, btn_h, file_lbl, is_file, col_audio, theme.font_caption,
                                is_file ? std::string_view(s.asset_path) : std::string_view("Pick a .wav or .ogg file (keep it inside the project's Assets folder)"))) {
                const std::filesystem::path picked = open_wav_file_dialog();
                if (!picked.empty()) {
                    bool outside = false;
                    s.asset_path = actor_asset_relative_path(picked, &outside);
                    actor_wav_cache_.erase(s.asset_path);
                    if (outside) toast("This sound file is outside the project's Assets folder: copy it there so the project stays portable");
                    changed = true;
                }
            }
            if (uictx.button_at(file_x + file_w + 6.0f * sc, ry, prev_w, btn_h, "Preview", false, col_audio, theme.font_caption)) {
                preview_actor_audio_slot(s, cam);
            }
            if (uictx.button_at(x0 + w0 - del_w - 8.0f * sc, ry, del_w, btn_h, "x", false, theme.danger, theme.font_caption,
                                "Remove this slot")) {
                remove_idx = static_cast<int>(i);
            }

            const f32 saved_x = uictx.x, saved_w = uictx.w;
            uictx.x = x0 + 8.0f * sc;
            uictx.w = w0 - 16.0f * sc;
            // Mixer bus row: which player volume this slot follows (Phase I.1). "" = Effects.
            {
                audio::AudioBus cur_bus = audio::AudioBus::Sfx;
                if (!s.bus.empty()) (void)audio::parse_audio_bus(s.bus, cur_bus);
                const f32 by = ry + btn_h + 5.0f * sc;
                const f32 bh = 20.0f * sc;
                const f32 bwid = (w0 - 16.0f * sc - 4.0f * sc * static_cast<f32>(audio::kAudioBusCount - 1)) /
                                 static_cast<f32>(audio::kAudioBusCount);
                for (usize bi = 0; bi < audio::kAudioBusCount; ++bi) {
                    const auto b = static_cast<audio::AudioBus>(bi);
                    if (uictx.button_at(x0 + 8.0f * sc + static_cast<f32>(bi) * (bwid + 4.0f * sc), by, bwid, bh,
                                        audio::audio_bus_label(b), cur_bus == b, col_audio, theme.font_caption,
                                        "Mixer bus: the player's volume for this kind of sound") && cur_bus != b) {
                        s.bus = b == audio::AudioBus::Sfx ? std::string() : std::string(audio::audio_bus_name(b));
                        changed = true;
                    }
                }
            }
            uictx.y = ry + btn_h + 5.0f * sc + 25.0f * sc;
            changed |= uictx.property_slider(8760u + static_cast<u32>(i) * 2u, "Volume", s.volume, 0.0f, 2.0f, col_audio, "%.2f");
            changed |= uictx.property_slider(8761u + static_cast<u32>(i) * 2u, "Pitch", s.pitch, 0.25f, 4.0f, col_audio, "%.2f");
            uictx.x = saved_x; uictx.w = saved_w;
            uictx.y = cy + card_h + 6.0f * sc;
        }
        if (remove_idx >= 0) {
            a.audio->slots.erase(a.audio->slots.begin() + remove_idx);
            changed = true;
        }
        if (changed) actor_studio_.dirty = true;
    }

    // Studio preview of one VFX slot at the viewport's orbit target (supports both built-in presets & .nova.fx.json files!).
    void preview_actor_vfx_slot(const gameplay::actor::VfxSlot& s, const renderer::Camera& cam) {
        if (!emit_vfx_by_name_or_path(s.preset, cam.target, s.scale)) {
            toast("Unknown VFX preset/file '" + s.preset + "': pick a preset or .nova.fx.json");
        }
    }

    // ---- Character tab (Phase E.3) ----------------------------------------------------------------------------
    // The character an actor spawns as (Enemy Guard: its AI pawn). Stored in the AI component's pawn_asset (what
    // the scene instance uses) and mirrored in the Animator component. Lists the clips bound in that character;
    // clicking one sets it on the Play Clip rule selected in the Graph tab.
    void draw_actor_character_tab(renderer::UiCtx& uictx, renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                  f32 sc, f32 x0, f32 w0) {
        using namespace gameplay::actor;
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        ActorAsset& a = actor_studio_.asset;
        if (!a.animator) return;
        const Vec4 col_accent = theme.accent;
        const Vec4 col_muted = theme.muted_text;
        uictx.y += 4.0f * sc;
        std::string cur = a.ai ? a.ai->pawn_asset : std::string{};
        const auto set_char = [&](const std::string& rel) {
            if (a.ai) a.ai->pawn_asset = rel;
            a.animator->manifest_path = rel.empty() ? std::string("Animations/TPS_Locomotion/tps_locomotion_manifest.json") : rel;
            actor_studio_.dirty = true;
            actor_studio_.char_clips_loaded = false;
        };

        ui.text(x0, uictx.y, "CHARACTER", theme.font_caption * sc, col_accent);
        uictx.y += 18.0f * sc;
        const std::string lbl = cur.empty() ? std::string("Default guard (TPS locomotion pack)") : cur;
        ui.text(x0, uictx.y, renderer::ui_fit_label(ui, lbl, theme.font_body * sc, w0), theme.font_body * sc, theme.text);
        uictx.y += 24.0f * sc;
        if (!a.ai) {
            ui.text(x0, uictx.y, "Add the AI component to spawn this character in Play (Enemy Guard).", theme.font_caption * sc, col_muted);
            uictx.y += 20.0f * sc;
        } else {
            const bool sel_is_pawn = cb_selected_rel_.ends_with(".nova.pawn.json");
            const f32 bw = std::min(180.0f * sc, (w0 - 8.0f * sc) / 3.0f);
            if (uictx.button_at(x0, uictx.y, bw, 23.0f * sc, sel_is_pawn ? "Use Selected Pawn" : "Select a .pawn first",
                                false, sel_is_pawn ? col_accent : col_muted, theme.font_caption,
                                "Pick a .nova.pawn.json in the Content Browser, then press this") && sel_is_pawn) {
                set_char(cb_selected_rel_);
                toast("Character: " + cb_selected_rel_ + " (Save & Sync to apply to the scene)");
            }
            if (uictx.button_at(x0 + bw + 4.0f * sc, uictx.y, bw, 23.0f * sc, "Default", false, col_muted, theme.font_caption) &&
                !cur.empty()) {
                set_char({});
            }
            if (uictx.button_at(x0 + (bw + 4.0f * sc) * 2.0f, uictx.y, bw, 23.0f * sc, "Open Pawn Studio", false, col_accent,
                                theme.font_caption, "Pawn Studio edits the player's character: animations, Blueprint, sounds")) {
                win_pawn_studio_.open = true; win_pawn_studio_.minimized = false; win_pawn_studio_.z_order = ++floating_z_counter_;
            }
            uictx.y += 30.0f * sc;
        }
        if (uictx.button_at(x0, uictx.y, 160.0f * sc, 23.0f * sc, a.animator->armed_by_default ? "Armed: YES" : "Armed: NO",
                            a.animator->armed_by_default, col_accent, theme.font_caption)) {
            a.animator->armed_by_default = !a.animator->armed_by_default;
            actor_studio_.dirty = true;
        }
        uictx.y += 34.0f * sc;

        // ---- Clips bound in the character ----
        ui.text(x0, uictx.y, "CLIPS (for Play Clip)", theme.font_caption * sc, col_accent);
        uictx.y += 18.0f * sc;
        if (!actor_studio_.char_clips_loaded || actor_studio_.char_clips_src != cur) {
            if (uictx.button_at(x0, uictx.y, 160.0f * sc, 23.0f * sc, "Load Clip List", false, col_accent, theme.font_caption,
                                "Loads the character once to read which clips it has")) {
                actor_studio_.char_clips.clear();
                actor_studio_.char_clips_src = cur;
                actor_studio_.char_clips_loaded = true;
                if (const AiTemplate* t = ai_ensure_template(world, cur)) {
                    const auto& anim = t->sys.animator;
                    for (usize s = 0; s < gameplay::kAnimSlotCount; ++s) {
                        if (anim.unarmed_slot_bindings()[s].clip_index >= 0 || anim.armed_slot_bindings()[s].clip_index >= 0 ||
                            anim.slot_bindings()[s].clip_index >= 0) {
                            actor_studio_.char_clips.emplace_back(gameplay::to_string(static_cast<gameplay::AnimSlot>(s)));
                        }
                    }
                }
            }
            uictx.y += 30.0f * sc;
            return;
        }
        if (actor_studio_.char_clips.empty()) {
            ui.text(x0, uictx.y, "This character has no bound clips.", theme.font_caption * sc, col_muted);
            uictx.y += 20.0f * sc;
            return;
        }
        ActorGraphRule* sel = actor_graph_ui_.selected_rule != 0u ? a.graph.find_rule(actor_graph_ui_.selected_rule) : nullptr;
        const bool can_set = sel != nullptr && sel->command == ActorCommand::PlayClip;
        ui.text(x0, uictx.y, can_set ? "Click a clip to put it on the selected Play Clip rule."
                                     : "Select a Play Clip rule in the Graph tab, then click a clip.",
                theme.font_caption * sc, col_muted);
        uictx.y += 20.0f * sc;
        f32 cx = x0;
        const f32 ch = 22.0f * sc;
        for (const std::string& clip : actor_studio_.char_clips) {
            const f32 cw = std::max(64.0f * sc, ui.measure_text(clip, theme.font_caption * sc) + 18.0f * sc);
            if (cx + cw > x0 + w0) { cx = x0; uictx.y += ch + 4.0f * sc; }
            const bool on = can_set && sel->command_arg_str == clip;
            if (uictx.button_at(cx, uictx.y, cw, ch, clip, on, col_accent, theme.font_caption)) {
                if (can_set) {
                    sel->command_arg_str = clip;
                    actor_studio_.dirty = true;
                } else {
                    toast("Select a Play Clip rule in the Graph tab first");
                }
            }
            cx += cw + 4.0f * sc;
        }
        uictx.y += ch + 8.0f * sc;
    }

    // Draws the VFX slot list at uictx.y and advances it. Edits mark the open actor dirty.
    void draw_actor_vfx_slots(renderer::UiCtx& uictx, renderer::UiOverlay& ui, const platform::Input& input,
                              const renderer::Camera& cam, f32 sc, f32 x0, f32 w0) {
        using namespace gameplay::actor;
        auto& a = actor_studio_.asset;
        if (!a.vfx) return;
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col_fx{0.98f, 0.62f, 0.22f, 1.0f};
        bool changed = false;
        static constexpr std::array<std::string_view, static_cast<usize>(VfxPreset::Count)> kLabels{
            "Crack", "TNT Plume", "Debris", "Ground Slam", "Dust"};

        ui.text(x0, uictx.text_y(uictx.y, 23.0f * sc, theme.font_caption * sc), "VFX SLOTS", theme.font_caption * sc, col_fx);
        if (uictx.button_at(x0 + w0 - 110.0f * sc, uictx.y, 110.0f * sc, 23.0f * sc, "+ Add FX Slot", false, col_fx, theme.font_caption)) {
            std::string name = "fx";
            for (int n = 2; find_vfx_slot(*a.vfx, name) != nullptr; ++n) name = std::format("fx{}", n);
            a.vfx->slots.push_back(VfxSlot{name, std::string(vfx_preset_name(VfxPreset::CrackBurst)), 1.0f});
            changed = true;
        }
        uictx.y += 27.0f * sc;
        ui.text(x0, uictx.y, "PlayFX(slot) in the Graph spawns the slot's effect at the actor. Preview plays it at the view target.",
                theme.font_caption * sc, theme.muted_text);
        uictx.y += 20.0f * sc;

        int remove_idx = -1;
        const f32 card_h = 128.0f * sc; // name row + preset row + custom .nova.fx.json row + scale slider
        for (usize i = 0; i < a.vfx->slots.size(); ++i) {
            VfxSlot& s = a.vfx->slots[i];
            const f32 cy = uictx.y;
            ui.rect_rounded(x0, cy, w0, card_h, 6.0f * sc, theme.card, theme.border, 1.0f * sc);

            const f32 ry = cy + 6.0f * sc;
            const f32 btn_h = 23.0f * sc;
            const f32 prev_w = 70.0f * sc, del_w = 24.0f * sc;
            const f32 name_w = std::max(80.0f * sc, w0 - prev_w - del_w - 30.0f * sc);
            changed |= uictx.text_input_box(8800u + static_cast<u32>(i), x0 + 8.0f * sc, ry, name_w, btn_h, s.slot,
                                            "slot name", input, focused_text_id, false, nullptr, ui_time_sec_);
            if (uictx.button_at(x0 + w0 - del_w - prev_w - 14.0f * sc, ry, prev_w, btn_h, "Preview", false, col_fx, theme.font_caption)) {
                preview_actor_vfx_slot(s, cam);
            }
            if (uictx.button_at(x0 + w0 - del_w - 8.0f * sc, ry, del_w, btn_h, "x", false, theme.danger, theme.font_caption,
                                "Remove this slot")) {
                remove_idx = static_cast<int>(i);
            }

            // Preset row: one button per built-in preset.
            const VfxPreset cur = vfx_preset_from_name(s.preset);
            const f32 py = ry + btn_h + 5.0f * sc;
            const f32 pw = (w0 - 16.0f * sc - 4.0f * sc * static_cast<f32>(kLabels.size() - 1)) / static_cast<f32>(kLabels.size());
            for (usize p = 0; p < kLabels.size(); ++p) {
                const f32 px = x0 + 8.0f * sc + static_cast<f32>(p) * (pw + 4.0f * sc);
                const auto preset = static_cast<VfxPreset>(p);
                if (uictx.button_at(px, py, pw, btn_h, kLabels[p], cur == preset, col_fx, theme.font_caption,
                                    vfx_preset_name(preset)) && cur != preset) {
                    s.preset = std::string(vfx_preset_name(preset));
                    changed = true;
                }
            }

            // Custom .nova.fx.json asset binding row + Edit in Particle FX Studio!
            const f32 fy = py + btn_h + 5.0f * sc;
            const bool is_file = s.preset.ends_with(".nova.fx.json");
            const bool cb_is_fx = cb_selected_rel_.ends_with(".nova.fx.json");
            const f32 ed_w = 88.0f * sc;
            const f32 use_w = 112.0f * sc;
            const f32 lbl_w = std::max(60.0f * sc, w0 - ed_w - use_w - 28.0f * sc);
            const std::string fx_lbl = is_file ? ("FX File: " + std::filesystem::path(s.preset).filename().string())
                                               : "Custom FX: (select .nova.fx.json)";
            ui.text(x0 + 8.0f * sc, uictx.text_y(fy, btn_h, 9.6f * sc),
                    renderer::ui_fit_label(ui, fx_lbl, 9.6f * sc, lbl_w), 9.6f * sc, is_file ? col_fx : theme.muted_text);
            if (uictx.button_at(x0 + w0 - ed_w - use_w - 12.0f * sc, fy, use_w, btn_h,
                                cb_is_fx ? "Use Selected .fx" : "Pick .fx in CB",
                                cb_is_fx, theme.accent, 9.4f) && cb_is_fx) {
                s.preset = cb_selected_rel_;
                changed = true;
            }
            if (uictx.button_at(x0 + w0 - ed_w - 8.0f * sc, fy, ed_w, btn_h, "Edit FX", false, col_fx, 9.4f)) {
                if (is_file) open_particle_fx_file(asset_vfs_.root() / std::filesystem::path(s.preset));
                else {
                    fx_studio_.asset = make_vfx_from_preset(cur);
                    fx_studio_.file_path.clear();
                    fx_studio_.rel_path.clear();
                    fx_studio_.dirty = true;
                    open_particle_fx_studio(dock_split_mode_);
                }
            }

            const f32 saved_x = uictx.x, saved_w = uictx.w;
            uictx.x = x0 + 8.0f * sc;
            uictx.w = w0 - 16.0f * sc;
            uictx.y = fy + btn_h + 5.0f * sc;
            changed |= uictx.property_slider(8860u + static_cast<u32>(i), "Scale", s.scale, 0.1f, 4.0f, col_fx, "%.2f");
            uictx.x = saved_x; uictx.w = saved_w;
            uictx.y = cy + card_h + 6.0f * sc;
        }
        if (remove_idx >= 0) {
            a.vfx->slots.erase(a.vfx->slots.begin() + remove_idx);
            changed = true;
        }
        if (changed) actor_studio_.dirty = true;
    }
