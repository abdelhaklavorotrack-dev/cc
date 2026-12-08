    // =========================================================================
    // NOVA STUDIO 1.0 — LIVE CPU/GPU PASS PROFILER & ACTOR LOGIC DEBUGGER
    // Window ID 15 (Dockable Chrome Tab / Split View / Isolate / Floating)
    //   - Tab 0: CPU & GPU Frame Timeline (180 frames) + Per-Pass GPU Breakdown
    //            (avg / peak / % bar) + Renderer / VGEO / RT / NextGen Budget
    //   - Tab 1: Live Logic Debugger (Pause / Resume / Step Frame, Level Vars
    //            live watch & injection, Active Timers, Real-Time Rule/Event Trace)
    //   - Tab 2: Breakpoints Manager (View, Toggle, Clear Actor Graph Breakpoints)
    // =========================================================================

    struct StudioProfilerPass {
        std::string name{};
        f64 avg_ms = 0.0;
        f64 peak_ms = 0.0;
        f64 last_ms = 0.0;
        u64 last_frame = 0;
    };

    struct LogicTraceRow {
        f32 time_sec = 0.0f;
        u64 actor_guid = 0u;
        std::string actor_name{};
        u32 rule_id = 0u;
        gameplay::actor::ActorEvent trigger = gameplay::actor::ActorEvent::None;
        gameplay::actor::ActorCommand command = gameplay::actor::ActorCommand::None;
        std::string tag{};
        f32 value = 0.0f;
        bool hit_bp = false;
    };

    struct ProfilerDebuggerState {
        static constexpr usize kHistLen = 180;
        static constexpr usize kMaxTrace = 160;
        int active_tab = 0; // 0 = Profiler, 1 = Logic Watch & Trace, 2 = Breakpoints
        bool capture_paused = false;
        u64 frame_counter = 0;
        std::array<f32, kHistLen> cpu_hist{};
        std::array<f32, kHistLen> gpu_hist{};
        usize hist_head = 0;
        usize hist_count = 0;
        f64 cpu_last = 0.0;
        f64 gpu_last = 0.0;
        f64 cpu_peak = 0.0;
        f64 gpu_peak = 0.0;
        std::vector<StudioProfilerPass> passes{};
        renderer::WorldRenderStats world_stats{};
        renderer::NextGenStats nextgen_stats{};
        bool nextgen_active = false;

        // Logic Debugger
        std::vector<LogicTraceRow> trace{};
        std::string trace_filter{};
        bool trace_bp_only = false;
        u64 last_bp_actor = 0u;
        u32 last_bp_rule = 0u;
        std::string new_var_name{};
        f32 new_var_val = 1.0f;
        std::string new_var_edit_buf{};
        u32 new_var_edit_id = 0u;
    };

    ProfilerDebuggerState prof_dbg_{};

    void open_profiler_debugger(bool dock_split = true) {
        win_profiler_debugger_.open = true;
        win_profiler_debugger_.minimized = false;
        win_profiler_debugger_.z_order = ++floating_z_counter_;
        if (dock_split) {
            dock_window_as_tab(15, true);
        }
    }

    void record_profiler_frame(f64 cpu_ms, f64 gpu_ms_val,
                               std::span<const rhi::GpuPassTiming> passes,
                               const renderer::WorldRenderStats& ws,
                               const renderer::NextGenStats& ngs,
                               bool nextgen_active) {
        prof_dbg_.world_stats = ws;
        prof_dbg_.nextgen_stats = ngs;
        prof_dbg_.nextgen_active = nextgen_active;
        if (prof_dbg_.capture_paused) return;

        ++prof_dbg_.frame_counter;
        const f64 safe_cpu = std::clamp(cpu_ms, 0.0, 250.0);
        const f64 safe_gpu = std::clamp(gpu_ms_val >= 0.0 ? gpu_ms_val : 0.0, 0.0, 250.0);
        prof_dbg_.cpu_last = safe_cpu;
        prof_dbg_.gpu_last = safe_gpu;
        prof_dbg_.cpu_peak = std::max(prof_dbg_.cpu_peak, safe_cpu);
        prof_dbg_.gpu_peak = std::max(prof_dbg_.gpu_peak, safe_gpu);

        prof_dbg_.cpu_hist[prof_dbg_.hist_head] = static_cast<f32>(safe_cpu);
        prof_dbg_.gpu_hist[prof_dbg_.hist_head] = static_cast<f32>(safe_gpu);
        prof_dbg_.hist_head = (prof_dbg_.hist_head + 1u) % ProfilerDebuggerState::kHistLen;
        if (prof_dbg_.hist_count < ProfilerDebuggerState::kHistLen) ++prof_dbg_.hist_count;

        for (const rhi::GpuPassTiming& pt : passes) {
            if (!pt.name || pt.name[0] == '\0') continue;
            auto it = std::find_if(prof_dbg_.passes.begin(), prof_dbg_.passes.end(),
                                   [&](const StudioProfilerPass& s) { return s.name == pt.name; });
            if (it == prof_dbg_.passes.end()) {
                prof_dbg_.passes.push_back(StudioProfilerPass{pt.name, pt.ms, pt.ms, pt.ms, prof_dbg_.frame_counter});
            } else {
                it->last_ms = pt.ms;
                it->avg_ms = it->avg_ms * 0.88 + pt.ms * 0.12;
                it->peak_ms = std::max(it->peak_ms, pt.ms);
                it->last_frame = prof_dbg_.frame_counter;
            }
        }
        for (auto& sp : prof_dbg_.passes) {
            if (sp.last_frame != prof_dbg_.frame_counter) {
                sp.avg_ms *= 0.90;
                sp.last_ms = 0.0;
            }
        }
    }

    void record_actor_rule_trace(const nova::world::ActorRuntime::RuleTrace& tr) {
        LogicTraceRow row{};
        row.time_sec = ui_time_sec_;
        row.actor_guid = tr.actor_id;
        const int idx = find_entity_by_guid(tr.actor_id);
        row.actor_name = (idx >= 0 && idx < static_cast<int>(entities.size()))
                             ? entities[static_cast<usize>(idx)].name
                             : std::format("Actor#{}", tr.actor_id);
        row.rule_id = tr.rule_id;
        row.trigger = tr.trigger;
        row.command = tr.command;
        row.tag = tr.tag;
        row.value = tr.value;
        row.hit_bp = tr.hit_breakpoint;

        prof_dbg_.trace.push_back(std::move(row));
        if (prof_dbg_.trace.size() > ProfilerDebuggerState::kMaxTrace) {
            prof_dbg_.trace.erase(prof_dbg_.trace.begin());
        }
        if (tr.hit_breakpoint && !editor_mode) {
            debug_paused_ = true;
            debug_step_one_frame_ = false;
            play_mouse_captured = false;
            prof_dbg_.last_bp_actor = tr.actor_id;
            prof_dbg_.last_bp_rule = tr.rule_id;
            prof_dbg_.active_tab = 1;
            if (!win_profiler_debugger_.open) {
                open_profiler_debugger(true);
            } else {
                win_profiler_debugger_.minimized = false;
                win_profiler_debugger_.z_order = ++floating_z_counter_;
            }
            toast(std::format("BREAKPOINT HIT: {}  Rule #{}  (Paused — Resume or Step Frame)",
                              prof_dbg_.trace.back().actor_name, tr.rule_id));
        }
    }

    void draw_profiler_debugger_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui,
                                       const platform::Input& input, f32 sc, bool focused, bool lmb_dbl) {
        const auto& theme = renderer::kNovaStudioTheme;
        const Vec4 col_bg = theme.well;
        const Vec4 col_card = theme.card;
        const Vec4 col_hover = theme.card_hover;
        const Vec4 col_border = theme.border;
        const Vec4 col_text = theme.text;
        const Vec4 col_muted = theme.muted_text;
        const Vec4 col_accent = theme.accent;
        const Vec4 col_green = theme.positive;
        const Vec4 col_amber = theme.warning;
        const Vec4 col_danger = theme.danger;
        const Vec4 col_cyan = Vec4{0.20f, 0.88f, 0.96f, 1.0f};

        const std::string title = debug_paused_
            ? "NOVA Profiler & Logic Debugger  [PAUSED AT BREAKPOINT]"
            : "NOVA Profiler & Logic Debugger";
        if (!uictx.begin_floating_window(win_profiler_debugger_, title, renderer::UiIcon::Render,
                                         debug_paused_ ? col_danger : col_amber,
                                         floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }

        const f32 cx = uictx.x;
        const f32 cw = uictx.w;
        f32 cy = uictx.y;

        // ---- Top Sub-Tab Bar: [CPU / GPU Profiler] [Logic Watch & Trace] [Breakpoints (N)] ----
        {
            const f32 th = 26.0f * sc;
            const std::string bp_lbl = std::format("Breakpoints ({})", actor_runtime_.breakpoints().size());
            const char* lbls[3] = {"CPU / GPU Profiler", "Logic Watch & Trace", bp_lbl.c_str()};
            const Vec4 cols[3] = {col_cyan, col_amber, col_danger};
            const f32 bw = (cw - 8.0f * sc) / 3.0f;
            for (int ti = 0; ti < 3; ++ti) {
                const bool act = (prof_dbg_.active_tab == ti);
                if (uictx.button_at(cx + static_cast<f32>(ti) * (bw + 4.0f * sc), cy, bw, th,
                                    lbls[ti], act, cols[ti], 10.6f)) {
                    prof_dbg_.active_tab = ti;
                }
            }
            cy += th + 8.0f * sc;
            uictx.y = cy;
        }

        // =====================================================================
        // TAB 0: LIVE CPU & GPU PASS PROFILER
        // =====================================================================
        if (prof_dbg_.active_tab == 0) {
            const f64 fps = prof_dbg_.cpu_last > 0.05 ? (1000.0 / prof_dbg_.cpu_last) : 0.0;
            // KPI Strip (4 cards) + Controls
            const f32 kpi_h = 44.0f * sc;
            const f32 kw = (cw - 12.0f * sc) * 0.25f;
            auto draw_kpi = [&](int idx, const char* lbl, const std::string& val, const Vec4& acc) {
                const f32 kx = cx + static_cast<f32>(idx) * (kw + 4.0f * sc);
                ui.rect_rounded(kx, cy, kw, kpi_h, 6.0f * sc, col_card, col_border, 1.0f * sc);
                ui.rect(kx + 6.0f * sc, cy + 1.0f * sc, kw - 12.0f * sc, 2.0f * sc, acc);
                ui.text(kx + 8.0f * sc, cy + 6.0f * sc, lbl, 9.6f * sc, col_muted);
                ui.text(kx + 8.0f * sc, cy + 21.0f * sc, renderer::ui_fit_label(ui, val, 13.0f * sc, kw - 14.0f * sc),
                        13.0f * sc, col_text);
            };
            draw_kpi(0, "FPS (CPU)", std::format("{:.0f} fps", fps), fps >= 58.0 ? col_green : (fps >= 30.0 ? col_amber : col_danger));
            draw_kpi(1, "CPU FRAME", std::format("{:.2f} ms (pk {:.1f})", prof_dbg_.cpu_last, prof_dbg_.cpu_peak), col_accent);
            draw_kpi(2, "GPU FRAME", std::format("{:.2f} ms (pk {:.1f})", prof_dbg_.gpu_last, prof_dbg_.gpu_peak), col_cyan);
            const f64 budget_pct = (std::max(prof_dbg_.cpu_last, prof_dbg_.gpu_last) / 16.667) * 100.0;
            draw_kpi(3, "60Hz BUDGET", std::format("{:.0f}%", budget_pct), budget_pct <= 85.0 ? col_green : (budget_pct <= 105.0 ? col_amber : col_danger));
            cy += kpi_h + 6.0f * sc;

            // Toolbar: Pause/Resume Capture | Reset Peaks | Toggle F3 HUD Overlay
            const f32 cbw = (cw - 8.0f * sc) / 3.0f;
            if (uictx.button_at(cx, cy, cbw, 22.0f * sc,
                                prof_dbg_.capture_paused ? "Resume Capture" : "Pause Capture",
                                prof_dbg_.capture_paused, col_amber, 10.2f)) {
                prof_dbg_.capture_paused = !prof_dbg_.capture_paused;
            }
            if (uictx.button_at(cx + cbw + 4.0f * sc, cy, cbw, 22.0f * sc, "Reset Peaks", false, col_muted, 10.2f)) {
                prof_dbg_.cpu_peak = prof_dbg_.cpu_last;
                prof_dbg_.gpu_peak = prof_dbg_.gpu_last;
                for (auto& p : prof_dbg_.passes) p.peak_ms = p.avg_ms;
            }
            if (uictx.button_at(cx + (cbw + 4.0f * sc) * 2.0f, cy, cbw, 22.0f * sc,
                                show_gpu_profiler ? "F3 HUD: ON" : "F3 HUD: OFF",
                                show_gpu_profiler, col_accent, 10.2f)) {
                show_gpu_profiler = !show_gpu_profiler;
            }
            cy += 28.0f * sc;

            // ---- Live 180-Frame CPU (Blue) + GPU (Cyan) Timeline Graph ----
            const f32 gh = 112.0f * sc;
            ui.rect_rounded(cx, cy, cw, gh, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            f32 max_ms = 20.0f;
            for (usize i = 0; i < prof_dbg_.hist_count; ++i) {
                max_ms = std::max(max_ms, std::max(prof_dbg_.cpu_hist[i], prof_dbg_.gpu_hist[i]));
            }
            max_ms = std::clamp(max_ms * 1.15f, 18.0f, 100.0f);

            auto y_for_ms = [&](f32 ms_v) -> f32 {
                const f32 t = std::clamp(ms_v / max_ms, 0.0f, 1.0f);
                return cy + gh - 6.0f * sc - t * (gh - 22.0f * sc);
            };
            // Reference lines: 16.67ms (60fps) & 8.33ms (120fps)
            const f32 y60 = y_for_ms(16.67f);
            const f32 y120 = y_for_ms(8.33f);
            ui.line(cx + 4.0f * sc, y60, cx + cw - 4.0f * sc, y60, 1.0f * sc, renderer::ui_alpha(col_amber, 0.45f));
            ui.text(cx + cw - 66.0f * sc, y60 - 11.0f * sc, "16.7ms 60Hz", 8.8f * sc, renderer::ui_alpha(col_amber, 0.85f));
            ui.line(cx + 4.0f * sc, y120, cx + cw - 4.0f * sc, y120, 1.0f * sc, renderer::ui_alpha(col_green, 0.35f));
            ui.text(cx + cw - 68.0f * sc, y120 - 11.0f * sc, "8.3ms 120Hz", 8.8f * sc, renderer::ui_alpha(col_green, 0.75f));

            // Legend
            ui.text(cx + 8.0f * sc, cy + 4.0f * sc, "CPU ms", 9.4f * sc, col_accent);
            ui.text(cx + 56.0f * sc, cy + 4.0f * sc, "GPU ms", 9.4f * sc, col_cyan);

            if (prof_dbg_.hist_count >= 2u) {
                const f32 gx0 = cx + 6.0f * sc;
                const f32 gw = cw - 12.0f * sc;
                const usize n = prof_dbg_.hist_count;
                const usize start = (prof_dbg_.hist_head + ProfilerDebuggerState::kHistLen - n) % ProfilerDebuggerState::kHistLen;
                const f32 step_x = gw / static_cast<f32>(ProfilerDebuggerState::kHistLen - 1u);
                for (usize i = 1; i < n; ++i) {
                    const usize i0 = (start + i - 1u) % ProfilerDebuggerState::kHistLen;
                    const usize i1 = (start + i) % ProfilerDebuggerState::kHistLen;
                    const f32 x0 = gx0 + static_cast<f32>(i - 1u) * step_x;
                    const f32 x1 = gx0 + static_cast<f32>(i) * step_x;
                    ui.line(x0, y_for_ms(prof_dbg_.cpu_hist[i0]), x1, y_for_ms(prof_dbg_.cpu_hist[i1]), 1.4f * sc, col_accent);
                    ui.line(x0, y_for_ms(prof_dbg_.gpu_hist[i0]), x1, y_for_ms(prof_dbg_.gpu_hist[i1]), 1.6f * sc, col_cyan);
                }
                // Hover inspection crosshair
                if (!uictx.blocked && uictx.mx >= gx0 && uictx.mx <= gx0 + gw && uictx.my >= cy && uictx.my <= cy + gh) {
                    const usize hi = std::min(n - 1u, static_cast<usize>(std::max(0.0f, (uictx.mx - gx0) / std::max(step_x, 0.1f))));
                    const usize idx = (start + hi) % ProfilerDebuggerState::kHistLen;
                    const f32 hx = gx0 + static_cast<f32>(hi) * step_x;
                    ui.line(hx, cy + 4.0f * sc, hx, cy + gh - 4.0f * sc, 1.0f * sc, renderer::ui_alpha(col_text, 0.45f));
                    uictx.set_tooltip(std::format("Frame -{} | CPU {:.2f} ms | GPU {:.2f} ms",
                                                  n - 1u - hi, prof_dbg_.cpu_hist[idx], prof_dbg_.gpu_hist[idx]));
                }
            }
            cy += gh + 8.0f * sc;

            // ---- Renderer / VGEO / RT / NextGen Budget Summary ----
            {
                const auto& ws = prof_dbg_.world_stats;
                const std::string line1 = prof_dbg_.nextgen_active
                    ? std::format("NextGen PT | Inst {} | Lights {} | SPP {} | DLSS-RR {}",
                                  prof_dbg_.nextgen_stats.instance_count, prof_dbg_.nextgen_stats.light_count,
                                  prof_dbg_.nextgen_stats.accumulated_samples,
                                  prof_dbg_.nextgen_stats.dlss_rr_active ? "ON" : "OFF")
                    : std::format("Draws {} | Tris {}k | Culled {} | LODs {} | Lights {}",
                                  ws.draw_calls, ws.triangles / 1000u, ws.culled_draws, ws.lod_draws, ws.active_lights);
                const std::string line2 = std::format("Res {}x{} ({:.0f}%) | RT {} ({} inst) | VGEO {}/{} cls ({:.1f} MB)",
                                                      ws.render_width, ws.render_height, ws.render_scale * 100.0f,
                                                      ws.ray_traced ? "ON" : "OFF", ws.rt_instances,
                                                      ws.vgeo_clusters_drawn, ws.vgeo_clusters_total,
                                                      static_cast<f64>(ws.vgeo_vram_kb) / 1024.0);
                ui.rect_rounded(cx, cy, cw, 38.0f * sc, 5.0f * sc, col_card, col_border, 1.0f * sc);
                ui.text(cx + 8.0f * sc, cy + 5.0f * sc, renderer::ui_fit_label(ui, line1, 10.0f * sc, cw - 16.0f * sc), 10.0f * sc, col_text);
                ui.text(cx + 8.0f * sc, cy + 21.0f * sc, renderer::ui_fit_label(ui, line2, 9.6f * sc, cw - 16.0f * sc), 9.6f * sc, col_muted);
                cy += 44.0f * sc;
            }

            // ---- Per-Pass GPU Breakdown Table (Sorted Descending by Cost!) ----
            ui.text(cx, cy, "GPU PASS BREAKDOWN (SORTED BY COST)", 10.2f * sc, col_cyan);
            cy += 16.0f * sc;

            std::vector<const StudioProfilerPass*> sorted;
            sorted.reserve(prof_dbg_.passes.size());
            f64 pass_sum = 0.0;
            for (const auto& p : prof_dbg_.passes) {
                if (p.avg_ms >= 0.005 || p.peak_ms >= 0.02) {
                    sorted.push_back(&p);
                    pass_sum += p.avg_ms;
                }
            }
            std::sort(sorted.begin(), sorted.end(), [](const StudioProfilerPass* a, const StudioProfilerPass* b) {
                return a->avg_ms > b->avg_ms;
            });
            const f64 denom = std::max(0.05, std::max(prof_dbg_.gpu_last, pass_sum));
            if (sorted.empty()) {
                ui.text(cx + 4.0f * sc, cy + 4.0f * sc, "Waiting for GPU timestamp queries...", 10.5f * sc, col_muted);
                cy += 24.0f * sc;
            } else {
                const f32 rh = 20.0f * sc;
                for (const StudioProfilerPass* p : sorted) {
                    const f32 frac = static_cast<f32>(std::clamp(p->avg_ms / denom, 0.0, 1.0));
                    const Vec4 bar_c = p->avg_ms >= 4.0 ? col_danger : (p->avg_ms >= 1.5 ? col_amber : col_cyan);
                    ui.rect_rounded(cx, cy, cw, rh - 2.0f * sc, 4.0f * sc, col_bg, col_border, 1.0f * sc);
                    if (frac > 0.005f) {
                        ui.rect_rounded(cx + 1.0f * sc, cy + 1.0f * sc, std::max(4.0f * sc, (cw - 2.0f * sc) * frac),
                                        rh - 4.0f * sc, 3.0f * sc, renderer::ui_alpha(bar_c, 0.28f));
                    }
                    ui.text(cx + 7.0f * sc, uictx.text_y(cy, rh - 2.0f * sc, 10.0f * sc),
                            renderer::ui_fit_label(ui, p->name, 10.0f * sc, cw - 150.0f * sc), 10.0f * sc, col_text);
                    const std::string stats_s = std::format("{:.2f}ms  pk {:.1f}  {:2.0f}%", p->avg_ms, p->peak_ms, frac * 100.0f);
                    const f32 sw_t = ui.measure_text(stats_s, 9.6f * sc);
                    ui.text(cx + cw - sw_t - 7.0f * sc, uictx.text_y(cy, rh - 2.0f * sc, 9.6f * sc), stats_s, 9.6f * sc, bar_c);
                    cy += rh;
                }
            }

            // ---- CPU frame breakdown (nova::prof scopes, main thread, tree order) ----
            cy += 8.0f * sc;
            ui.text(cx, cy,
                    std::format("CPU FRAME BREAKDOWN | {:.2f} ms avg, worst {:.1f} ms", prof::frame_avg_ms(),
                                prof::frame_max_ms()),
                    10.2f * sc, col_amber);
            cy += 16.0f * sc;
            {
                const f64 frame_ms = std::max(0.05, prof::frame_avg_ms());
                const f32 rh = 18.0f * sc;
                for (const prof::Section& s : prof::sections()) {
                    if (s.avg_ms < 0.01 && s.max_ms < 0.05) continue;
                    const f32 indent = static_cast<f32>(s.depth) * 12.0f * sc;
                    const f32 frac = static_cast<f32>(std::clamp(s.avg_ms / frame_ms, 0.0, 1.0));
                    const Vec4 bar_c = s.avg_ms >= 4.0 ? col_danger : (s.avg_ms >= 1.5 ? col_amber : col_green);
                    ui.rect_rounded(cx + indent, cy, cw - indent, rh - 2.0f * sc, 4.0f * sc, col_bg, col_border, 1.0f * sc);
                    if (frac > 0.005f) {
                        ui.rect_rounded(cx + indent + 1.0f * sc, cy + 1.0f * sc,
                                        std::max(4.0f * sc, (cw - indent - 2.0f * sc) * frac), rh - 4.0f * sc, 3.0f * sc,
                                        renderer::ui_alpha(bar_c, 0.28f));
                    }
                    ui.text(cx + indent + 7.0f * sc, uictx.text_y(cy, rh - 2.0f * sc, 9.6f * sc),
                            renderer::ui_fit_label(ui, s.name, 9.6f * sc, cw - indent - 150.0f * sc), 9.6f * sc, col_text);
                    const std::string stats_s = std::format("{:.2f}ms  pk {:.1f}  {:2.0f}%", s.avg_ms, s.max_ms, frac * 100.0f);
                    const f32 sw_t = ui.measure_text(stats_s, 9.2f * sc);
                    ui.text(cx + cw - sw_t - 7.0f * sc, uictx.text_y(cy, rh - 2.0f * sc, 9.2f * sc), stats_s, 9.2f * sc, bar_c);
                    cy += rh;
                }
            }
            uictx.y = cy + 6.0f * sc;
        }
        // =====================================================================
        // TAB 1: LIVE LOGIC DEBUGGER (PAUSE / STEP / VARS / TIMERS / EVENT TRACE)
        // =====================================================================
        else if (prof_dbg_.active_tab == 1) {
            // Execution Control Strip
            const f32 btn_h = 24.0f * sc;
            const f32 b4 = (cw - 12.0f * sc) * 0.25f;
            if (uictx.button_at(cx, cy, b4, btn_h,
                                debug_paused_ ? "Resume Play" : "Pause Logic",
                                debug_paused_, debug_paused_ ? col_green : col_amber, 10.2f)) {
                if (!editor_mode) {
                    debug_paused_ = !debug_paused_;
                    debug_step_one_frame_ = false;
                    if (!debug_paused_) toast("Logic Debugger: Resumed");
                    else toast("Logic Debugger: Paused (Step Frame or inspect variables)");
                } else {
                    toast("Start Play [F5] to pause/step live Actor logic");
                }
            }
            if (uictx.button_at(cx + b4 + 4.0f * sc, cy, b4, btn_h, "Step 1 Frame", false, col_accent, 10.2f)) {
                if (!editor_mode) {
                    debug_paused_ = true;
                    debug_step_one_frame_ = true;
                } else {
                    toast("Start Play [F5] to step frames");
                }
            }
            if (uictx.button_at(cx + (b4 + 4.0f * sc) * 2.0f, cy, b4, btn_h, "Clear Trace", false, col_muted, 10.2f)) {
                prof_dbg_.trace.clear();
            }
            if (uictx.button_at(cx + (b4 + 4.0f * sc) * 3.0f, cy, b4, btn_h,
                                prof_dbg_.trace_bp_only ? "Filter: BP Only" : "Filter: All",
                                prof_dbg_.trace_bp_only, col_danger, 10.2f)) {
                prof_dbg_.trace_bp_only = !prof_dbg_.trace_bp_only;
            }
            cy += btn_h + 6.0f * sc;

            // Runtime Status Banner
            {
                const std::string st_txt = editor_mode
                    ? std::format("EDITOR IDLE  |  {} breakpoints armed  |  Press F5 to debug live", actor_runtime_.breakpoints().size())
                    : (debug_paused_
                           ? std::format("PAUSED  |  Last BP: Rule #{}  |  {} actors, {} vars, {} timers",
                                         prof_dbg_.last_bp_rule, actor_runtime_.instance_count(),
                                         actor_runtime_.vars().size(), actor_runtime_.timer_count())
                           : std::format("PLAY LIVE  |  {} actors  |  {} vars  |  {} timers  |  {} breakpoints",
                                         actor_runtime_.instance_count(), actor_runtime_.vars().size(),
                                         actor_runtime_.timer_count(), actor_runtime_.breakpoints().size()));
                const Vec4 sc_col = debug_paused_ ? col_danger : (editor_mode ? col_muted : col_green);
                ui.rect_rounded(cx, cy, cw, 22.0f * sc, 4.0f * sc, renderer::ui_tint(col_card, sc_col, 0.16f), sc_col, 1.0f * sc);
                ui.text(cx + 8.0f * sc, uictx.text_y(cy, 22.0f * sc, 9.8f * sc),
                        renderer::ui_fit_label(ui, st_txt, 9.8f * sc, cw - 16.0f * sc), 9.8f * sc, col_text);
                cy += 28.0f * sc;
            }

            // ---- Live Level Variables Watch & Quick Injector ----
            ui.text(cx, cy, "LIVE LEVEL VARIABLES (actor_runtime_.vars)", 10.0f * sc, col_amber);
            cy += 15.0f * sc;
            {
                const f32 nw = std::max(100.0f * sc, cw - 140.0f * sc);
                (void)uictx.text_input_box(9671u, cx, cy, nw, 22.0f * sc, prof_dbg_.new_var_name,
                                           "var name (e.g. keys)...", input, focused_text_id, false, nullptr, ui_time_sec_);
                (void)uictx.numeric_field(9672u, cx + nw + 4.0f * sc, cy, 62.0f * sc, 22.0f * sc,
                                          "", col_amber, prof_dbg_.new_var_val, 0.1f, -9999.0f, 9999.0f, "%.1f",
                                          input, focused_text_id, prof_dbg_.new_var_edit_buf, prof_dbg_.new_var_edit_id, ui_time_sec_);
                if (uictx.button_at(cx + nw + 70.0f * sc, cy, 66.0f * sc, 22.0f * sc, "Set Var", true, col_green, 9.8f) &&
                    !prof_dbg_.new_var_name.empty()) {
                    actor_runtime_.set_var(prof_dbg_.new_var_name, prof_dbg_.new_var_val);
                    toast(std::format("Set var '{}' = {:.2f}", prof_dbg_.new_var_name, prof_dbg_.new_var_val));
                }
                cy += 27.0f * sc;
            }
            if (actor_runtime_.vars().empty()) {
                ui.text(cx + 4.0f * sc, cy, "No level variables set yet.", 9.8f * sc, col_muted);
                cy += 18.0f * sc;
            } else {
                // Snapshot keys so inline SetVar cannot invalidate iteration
                std::vector<std::pair<std::string, f32>> vars_copy(actor_runtime_.vars().begin(), actor_runtime_.vars().end());
                for (const auto& [k, v] : vars_copy) {
                    const f32 rh = 22.0f * sc;
                    ui.rect_rounded(cx, cy, cw, rh - 2.0f * sc, 4.0f * sc, col_card, col_border, 1.0f * sc);
                    ui.text(cx + 8.0f * sc, uictx.text_y(cy, rh - 2.0f * sc, 10.0f * sc),
                            renderer::ui_fit_label(ui, k, 10.0f * sc, cw - 155.0f * sc), 10.0f * sc, col_text);
                    const std::string vs = std::format("{:.2f}", v);
                    ui.text(cx + cw - 144.0f * sc, uictx.text_y(cy, rh - 2.0f * sc, 10.0f * sc), vs, 10.0f * sc, col_amber);
                    if (uictx.button_at(cx + cw - 86.0f * sc, cy + 1.0f * sc, 26.0f * sc, rh - 4.0f * sc, "-1", false, col_muted, 9.4f)) {
                        actor_runtime_.set_var(k, v - 1.0f);
                    }
                    if (uictx.button_at(cx + cw - 57.0f * sc, cy + 1.0f * sc, 26.0f * sc, rh - 4.0f * sc, "+1", false, col_green, 9.4f)) {
                        actor_runtime_.set_var(k, v + 1.0f);
                    }
                    if (uictx.button_at(cx + cw - 28.0f * sc, cy + 1.0f * sc, 26.0f * sc, rh - 4.0f * sc, "0", false, col_danger, 9.4f)) {
                        actor_runtime_.set_var(k, 0.0f);
                    }
                    cy += rh;
                }
                cy += 4.0f * sc;
            }

            // ---- Active Timers ----
            const auto timers = actor_runtime_.timer_snapshots();
            if (!timers.empty()) {
                ui.text(cx, cy, "ACTIVE TIMERS", 10.0f * sc, col_cyan);
                cy += 15.0f * sc;
                for (const auto& t : timers) {
                    const int oi = find_entity_by_guid(t.owner);
                    const std::string oname = (oi >= 0 && oi < static_cast<int>(entities.size()))
                                                  ? entities[static_cast<usize>(oi)].name : std::format("#{}", t.owner);
                    const std::string tl = std::format("{} :: {}  ({:.2f}s / {:.2f}s){}",
                                                       oname, t.name, t.left, t.period, t.repeat ? " [LOOP]" : "");
                    ui.rect_rounded(cx, cy, cw, 19.0f * sc, 4.0f * sc, col_bg, col_border, 1.0f * sc);
                    ui.text(cx + 7.0f * sc, cy + 3.0f * sc, renderer::ui_fit_label(ui, tl, 9.6f * sc, cw - 14.0f * sc), 9.6f * sc, col_cyan);
                    cy += 21.0f * sc;
                }
                cy += 4.0f * sc;
            }

            // ---- Live Event & Rule Firing Trace ----
            ui.text(cx, cy, std::format("EVENT & RULE EXECUTION TRACE ({})", prof_dbg_.trace.size()), 10.0f * sc, col_accent);
            cy += 15.0f * sc;
            (void)uictx.text_input_box(9673u, cx, cy, cw, 22.0f * sc, prof_dbg_.trace_filter,
                                       "Filter by actor, event, command, or tag...", input, focused_text_id, true, nullptr, ui_time_sec_);
            cy += 26.0f * sc;

            std::string q = prof_dbg_.trace_filter;
            for (char& c : q) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

            int shown = 0;
            for (auto it = prof_dbg_.trace.rbegin(); it != prof_dbg_.trace.rend() && shown < 48; ++it) {
                const auto& r = *it;
                if (prof_dbg_.trace_bp_only && !r.hit_bp) continue;
                const std::string line = std::format("[{:5.1f}s] {} #{}  {} -> {}{}{}",
                                                     r.time_sec, r.actor_name, r.rule_id,
                                                     gameplay::actor::actor_event_name(r.trigger),
                                                     gameplay::actor::actor_command_name(r.command),
                                                     r.tag.empty() ? "" : (" \"" + r.tag + "\""),
                                                     std::abs(r.value) > 1e-4f ? std::format(" ({:.1f})", r.value) : "");
                if (!q.empty()) {
                    std::string low = line;
                    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (low.find(q) == std::string::npos) continue;
                }
                const f32 rh = 20.0f * sc;
                const Vec4 rbg = r.hit_bp ? renderer::ui_tint(col_card, col_danger, 0.25f) : col_bg;
                ui.rect_rounded(cx, cy, cw, rh - 2.0f * sc, 4.0f * sc, rbg, r.hit_bp ? col_danger : col_border, 1.0f * sc);
                if (r.hit_bp) {
                    ui.circle_filled(cx + 9.0f * sc, cy + (rh - 2.0f * sc) * 0.5f, 3.8f * sc, col_danger, 10);
                }
                ui.text(cx + (r.hit_bp ? 18.0f : 7.0f) * sc, uictx.text_y(cy, rh - 2.0f * sc, 9.6f * sc),
                        renderer::ui_fit_label(ui, line, 9.6f * sc, cw - 24.0f * sc), 9.6f * sc,
                        r.hit_bp ? col_text : col_muted);
                cy += rh;
                ++shown;
            }
            if (shown == 0) {
                ui.text(cx + 4.0f * sc, cy + 2.0f * sc, "No rule events captured yet (run Play [F5] or trigger an actor).", 9.8f * sc, col_muted);
                cy += 20.0f * sc;
            }
            uictx.y = cy + 6.0f * sc;
        }
        // =====================================================================
        // TAB 2: ACTOR GRAPH BREAKPOINTS MANAGER
        // =====================================================================
        else {
            const auto bps = actor_runtime_.breakpoints();
            if (uictx.button_at(cx, cy, cw, 24.0f * sc,
                                bps.empty() ? "No Breakpoints Armed (Click red dot on any Actor Graph Rule node)" : "Clear All Breakpoints",
                                !bps.empty(), col_danger, 10.2f) && !bps.empty()) {
                actor_runtime_.clear_breakpoints();
                toast("Cleared all Actor Graph breakpoints");
            }
            cy += 30.0f * sc;

            for (const auto& bp : bps) {
                const f32 rh = 24.0f * sc;
                const int idx = bp.first != 0u ? find_entity_by_guid(bp.first) : -1;
                const std::string scope = bp.first == 0u
                    ? "Any Actor Instance"
                    : ((idx >= 0 && idx < static_cast<int>(entities.size()))
                           ? entities[static_cast<usize>(idx)].name : std::format("Actor#{}", bp.first));
                ui.rect_rounded(cx, cy, cw, rh - 2.0f * sc, 4.0f * sc, col_card, col_danger, 1.0f * sc);
                ui.circle_filled(cx + 11.0f * sc, cy + (rh - 2.0f * sc) * 0.5f, 4.5f * sc, col_danger, 12);
                ui.text(cx + 22.0f * sc, uictx.text_y(cy, rh - 2.0f * sc, 10.2f * sc),
                        std::format("{}  —  Rule #{}", scope, bp.second), 10.2f * sc, col_text);
                if (uictx.button_at(cx + cw - 66.0f * sc, cy + 2.0f * sc, 62.0f * sc, rh - 6.0f * sc, "Remove", false, col_muted, 9.5f)) {
                    actor_runtime_.set_breakpoint(bp.first, bp.second, false);
                }
                cy += rh + 2.0f * sc;
            }
            uictx.y = cy + 6.0f * sc;
        }

        uictx.end_floating_window(win_profiler_debugger_);
    }
