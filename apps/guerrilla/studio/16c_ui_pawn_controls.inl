        // =====================================================================
        // TAB 5: CONTROLS — GAMEPAD MAPPING (Phase F.3)
        // Every pad button acts as a key or mouse button in Play, so all keyboard-driven gameplay (pawn,
        // Blueprint key events, Lua nova.is_key_down) also runs from the pad. Sticks: analog move / look.
        // =====================================================================
        else if (pawn_ui_.active_tab == 5) {
            auto& pm = gamepad_map_;
            const f32 hw = (cw - 8.0f * sc) * 0.5f;
            const f32 lx_p = cx;
            const f32 rx_p = cx + hw + 8.0f * sc;

            // ---- Capture the key / mouse button for the row that is listening ----
            if (gamepad_listen_ >= 0 && gamepad_listen_ < static_cast<int>(platform::kPadButtonCount)) {
                platform::PadBind& target = pm.buttons[static_cast<usize>(gamepad_listen_)];
                bool done = false;
                if (input.was_pressed(platform::Key::Escape)) {
                    done = true; // cancel
                } else if (input.was_pressed(platform::Key::Backspace) || input.was_pressed(platform::Key::Delete)) {
                    target = {};
                    done = true;
                } else {
                    for (usize k = 1; k < static_cast<usize>(platform::Key::Count) && !done; ++k) {
                        if (input.was_pressed(static_cast<platform::Key>(k))) {
                            target = platform::PadBind{static_cast<platform::Key>(k), platform::MouseButton::Count};
                            done = true;
                        }
                    }
                    if (!done && ui_time_sec_ - gamepad_listen_t_ > 0.2f) {
                        for (usize m = 0; m < static_cast<usize>(platform::MouseButton::Count) && !done; ++m) {
                            if (input.was_pressed(static_cast<platform::MouseButton>(m))) {
                                target = platform::PadBind{platform::Key::Unknown, static_cast<platform::MouseButton>(m)};
                                done = true;
                            }
                        }
                    }
                }
                if (done) {
                    gamepad_listen_ = -1;
                    if (!save_gamepad_mapping()) toast("Could not save nova_gamepad.cfg");
                }
            }

            // ---- Left card: button -> key / mouse ----
            ui.rect_rounded(lx_p, body_y, hw, body_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(lx_p + 2.0f * sc, body_y + 2.0f * sc, hw - 4.0f * sc, body_h - 4.0f * sc);
            f32 ly = body_y + 8.0f * sc;
            const f32 lx = lx_p + 8.0f * sc;
            const f32 lw = hw - 16.0f * sc;
            ui.text(lx, ly, "GAMEPAD BUTTONS  (click, then press a key or mouse button)", 10.6f * sc,
                    renderer::kNovaStudioTheme.accent_text);
            ly += 18.0f * sc;
            const f32 name_w = std::min(92.0f * sc, lw * 0.36f);
            for (usize i = 0; i < platform::kPadButtonCount; ++i) {
                const auto pb = static_cast<platform::PadButton>(i);
                const bool held = input.is_down(pb);
                const bool listening = gamepad_listen_ == static_cast<int>(i);
                ui.rect_rounded(lx, ly + 7.0f * sc, 8.0f * sc, 8.0f * sc, 4.0f * sc, held ? col_green : col_card, col_border, 1.0f * sc);
                ui.text(lx + 14.0f * sc, ly + 4.0f * sc, platform::pad_button_name(pb), 10.4f * sc, held ? col_text : col_muted);
                const std::string bind = listening ? std::string("Press a key...  (Esc cancel, Backspace clear)")
                                                   : platform::pad_bind_name(pm.buttons[i]);
                if (pill_btn(lx + name_w, ly, lw - name_w, 21.0f * sc, bind, listening, listening ? col_amber : col_violet, 10.0f)) {
                    gamepad_listen_ = listening ? -1 : static_cast<int>(i);
                    gamepad_listen_t_ = ui_time_sec_;
                }
                ly += 24.0f * sc;
            }
            ui.pop_clip();

            // ---- Right card: pad status, live sticks, look settings ----
            ui.rect_rounded(rx_p, body_y, hw, body_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(rx_p + 2.0f * sc, body_y + 2.0f * sc, hw - 4.0f * sc, body_h - 4.0f * sc);
            f32 ry = body_y + 8.0f * sc;
            const f32 rx_i = rx_p + 8.0f * sc;
            const f32 rw_i = hw - 16.0f * sc;
            ui.text(rx_i, ry, "GAMEPAD", 10.6f * sc, renderer::kNovaStudioTheme.positive_text);
            ry += 18.0f * sc;
            if (input.pad_connected()) {
                ui.text(rx_i, ry, renderer::ui_fit_label(ui, "Connected: " + input.pad_name(), 10.2f * sc, rw_i), 10.2f * sc, col_green);
            } else {
                ui.text(rx_i, ry, "No gamepad connected (plug one in: it is picked up live)", 10.2f * sc, col_muted);
            }
            ry += 20.0f * sc;

            // Live sticks and triggers.
            const f32 box = std::min(84.0f * sc, (rw_i - 12.0f * sc) * 0.3f);
            auto draw_stick = [&](f32 x, bool right, const char* label) {
                f32 sx = 0.0f, sy = 0.0f;
                input.pad_stick(right, pm.deadzone, sx, sy);
                ui.rect_rounded(x, ry, box, box, box * 0.5f, col_card, col_border, 1.0f * sc);
                const f32 dz = box * 0.5f * pm.deadzone;
                ui.rect_rounded(x + box * 0.5f - dz, ry + box * 0.5f - dz, dz * 2.0f, dz * 2.0f, dz, col_bg, col_border, 1.0f * sc);
                const f32 dot = 10.0f * sc;
                const f32 px = x + box * 0.5f + sx * (box * 0.5f - dot * 0.5f) - dot * 0.5f;
                const f32 py = ry + box * 0.5f - sy * (box * 0.5f - dot * 0.5f) - dot * 0.5f;
                ui.rect_rounded(px, py, dot, dot, dot * 0.5f, col_accent, col_accent, 1.0f * sc);
                ui.text(x, ry + box + 3.0f * sc, label, 9.6f * sc, col_muted);
            };
            draw_stick(rx_i, false, "Move");
            draw_stick(rx_i + box + 12.0f * sc, true, "Look");
            const f32 tx0 = rx_i + (box + 12.0f * sc) * 2.0f;
            const f32 tw = std::max(20.0f * sc, rw_i - (tx0 - rx_i));
            const f32 trig[2] = {input.pad_axis(platform::PadAxis::LeftTrigger), input.pad_axis(platform::PadAxis::RightTrigger)};
            for (int t = 0; t < 2; ++t) {
                const f32 by = ry + static_cast<f32>(t) * 28.0f * sc;
                ui.text(tx0, by, t == 0 ? "LT" : "RT", 9.6f * sc, col_muted);
                ui.rect_rounded(tx0, by + 13.0f * sc, tw, 9.0f * sc, 4.0f * sc, col_card, col_border, 1.0f * sc);
                if (trig[t] > 0.01f) {
                    ui.rect_rounded(tx0, by + 13.0f * sc, tw * trig[t], 9.0f * sc, 4.0f * sc, col_amber, col_amber, 1.0f * sc);
                }
            }
            ry += box + 22.0f * sc;

            gamepad_map_dirty_ |= slider_row(9700, rx_i, ry, rw_i, 22.0f * sc, "Look Speed", pm.look_speed, 0.2f, 3.0f, col_accent, "%.2fx");
            ry += 26.0f * sc;
            gamepad_map_dirty_ |= slider_row(9701, rx_i, ry, rw_i, 22.0f * sc, "Stick Deadzone", pm.deadzone, 0.0f, 0.5f, col_accent, "%.2f");
            ry += 26.0f * sc;
            if (gamepad_map_dirty_ && !lmb_d) {
                gamepad_map_dirty_ = false;
                if (!save_gamepad_mapping()) toast("Could not save nova_gamepad.cfg");
            }
            const f32 hb = (rw_i - 4.0f * sc) * 0.5f;
            if (pill_btn(rx_i, ry, hb, 22.0f * sc, pm.invert_y ? "Invert Look Y: ON" : "Invert Look Y: OFF", pm.invert_y, col_accent, 9.8f)) {
                pm.invert_y = !pm.invert_y;
                if (!save_gamepad_mapping()) toast("Could not save nova_gamepad.cfg");
            }
            if (pill_btn(rx_i + hb + 4.0f * sc, ry, hb, 22.0f * sc, "Reset to Defaults", false, col_amber, 9.8f)) {
                pm = platform::PadMapping::defaults();
                gamepad_listen_ = -1;
                if (save_gamepad_mapping()) toast("Gamepad mapping reset to defaults");
            }
            ry += 30.0f * sc;
            const char* notes[] = {
                "Left stick moves, right stick looks (on top of keyboard / mouse).",
                "Mapped buttons press their key in Play: Blueprint key events and",
                "Lua nova.is_key_down see them too; Lua can also read \"Pad A\", \"Pad RT\"...",
                "Start opens the game menu (F8) and closes it again.",
                "Saved to nova_gamepad.cfg next to nova_user_settings.json.",
            };
            for (const char* n : notes) {
                ui.text(rx_i, ry, renderer::ui_fit_label(ui, n, 9.6f * sc, rw_i), 9.6f * sc, col_muted);
                ry += 14.0f * sc;
            }
            ui.pop_clip();
        }
