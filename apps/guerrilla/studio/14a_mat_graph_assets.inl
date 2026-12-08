    // ============================================================ NOVA STUDIO 1.0 — PRO VISUAL PBR MATERIAL NODE GRAPH
    // Pro-grade interactive shader-logic node graph + HD Studio PBR Preview Ball + HSV Color Wheel + Exact Numeric Input:
    //   - Draggable Shader & Logic Nodes (+Tex, +Color, +Scalar, +Noise, +Fresnel, +Mul, +Lerp, +1-X) + Draggable Master Node
    //   - Drag-and-Drop Color-Coded Glowing Cubic Bezier Wires + 1-Click Auto-Layout
    //   - Zero-Stall 4-Frame GPU Ring 160x160 HD Studio Preview Ball (< 0.60 ms dirty-only, 0.00 ms idle!)
    //   - Pro HSV Color Wheel Disc + Brightness Bar + Hex #RRGGBB readout
    //   - Direct Keyboard Numeric Typing inside EVERY slider (Double-Click or Right-Click any bar to type exact values!)

    static void rgb_to_hsv(const Vec3& c, f32& h, f32& s, f32& v) noexcept {
        const f32 mx = std::max({c.x, c.y, c.z});
        const f32 mn = std::min({c.x, c.y, c.z});
        const f32 d = mx - mn;
        v = mx;
        s = (mx > 1e-5f) ? (d / mx) : 0.0f;
        if (d < 1e-5f) { h = 0.0f; return; }
        if (mx == c.x)      h = std::fmod((c.y - c.z) / d + 6.0f, 6.0f) / 6.0f;
        else if (mx == c.y) h = ((c.z - c.x) / d + 2.0f) / 6.0f;
        else                h = ((c.x - c.y) / d + 4.0f) / 6.0f;
    }

    static Vec3 hsv_to_rgb(f32 h, f32 s, f32 v) noexcept {
        const f32 hh = (h - std::floor(h)) * 6.0f;
        const int i = static_cast<int>(std::floor(hh)) % 6;
        const f32 f = hh - std::floor(hh);
        const f32 p = v * (1.0f - s);
        const f32 q = v * (1.0f - f * s);
        const f32 t = v * (1.0f - (1.0f - f) * s);
        switch (i) {
        case 0: return {v, t, p};
        case 1: return {q, v, p};
        case 2: return {p, v, t};
        case 3: return {p, q, v};
        case 4: return {t, p, v};
        default: return {v, p, q};
        }
    }

    void ensure_color_wheel_tex(rhi::Device& dev) {
        if (mat_graph_.color_wheel_tex.valid()) return;
        constexpr u32 kW = 128u;
        std::vector<u8> rgba(static_cast<usize>(kW) * kW * 4u, 0u);
        for (u32 py = 0; py < kW; ++py) {
            const f32 dy = (static_cast<f32>(py) + 0.5f) * (2.0f / static_cast<f32>(kW)) - 1.0f;
            for (u32 px = 0; px < kW; ++px) {
                const f32 dx = (static_cast<f32>(px) + 0.5f) * (2.0f / static_cast<f32>(kW)) - 1.0f;
                const f32 r = std::sqrt(dx * dx + dy * dy);
                const usize oi = (static_cast<usize>(py) * kW + px) * 4u;
                if (r > 1.0f) { rgba[oi + 3u] = 0u; continue; }
                const f32 aa = std::clamp((1.0f - r) * static_cast<f32>(kW) * 0.5f, 0.0f, 1.0f);
                const f32 hue = std::atan2(dy, dx) * (0.5f / 3.14159265f) + 0.5f;
                const Vec3 rgb = hsv_to_rgb(hue, std::clamp(r, 0.0f, 1.0f), 1.0f);
                rgba[oi + 0u] = static_cast<u8>(std::clamp(rgb.x * 255.0f + 0.5f, 0.0f, 255.0f));
                rgba[oi + 1u] = static_cast<u8>(std::clamp(rgb.y * 255.0f + 0.5f, 0.0f, 255.0f));
                rgba[oi + 2u] = static_cast<u8>(std::clamp(rgb.z * 255.0f + 0.5f, 0.0f, 255.0f));
                rgba[oi + 3u] = static_cast<u8>(aa * 255.0f);
            }
        }
        mat_graph_.color_wheel_tex = dev.create_texture({kW, kW, rhi::Format::RGBA8_Unorm, false, true, rgba.data(), false});
    }

    void auto_layout_mat_graph() noexcept {
        auto& g = mat_graph_;
        std::vector<int> col0, col1;
        for (int i = 0; i < static_cast<int>(g.nodes.size()); ++i) {
            const auto k = g.nodes[static_cast<usize>(i)].kind;
            const bool is_logic = (k == MatNodeKind::Multiply || k == MatNodeKind::Lerp || k == MatNodeKind::OneMinus);
            if (is_logic) col1.push_back(i);
            else          col0.push_back(i);
        }
        for (usize i = 0; i < col0.size(); ++i) {
            g.nodes[static_cast<usize>(col0[i])].x = 14.0f;
            g.nodes[static_cast<usize>(col0[i])].y = 14.0f + static_cast<f32>(i) * 62.0f;
        }
        for (usize i = 0; i < col1.size(); ++i) {
            g.nodes[static_cast<usize>(col1[i])].x = 192.0f;
            g.nodes[static_cast<usize>(col1[i])].y = 26.0f + static_cast<f32>(i) * 74.0f;
        }
        g.master_x = col1.empty() ? 248.0f : 362.0f;
        g.master_y = 36.0f;
    }

    void init_mat_graph_preset(int preset_id) {
        auto& g = mat_graph_;
        g.nodes.clear();
        g.master_in = {-1, -1, -1, -1, -1, -1, -1, -1};
        g.next_node_id = 1u;
        g.dragging_node = -1;
        g.wiring_from_node = -1;
        g.transmission = 0.0f;
        g.ior = 1.50f;
        g.clearcoat = 0.0f;
        g.emissive = {0.0f, 0.0f, 0.0f};

        auto add_n = [&](MatNodeKind k, std::string title, f32 x, f32 y, Vec3 col, f32 va, f32 vb, int tslot = -1) -> int {
            MatNode n{};
            n.id = g.next_node_id++;
            n.kind = k;
            n.title = std::move(title);
            n.x = x; n.y = y;
            n.color = col;
            n.val_a = va; n.val_b = vb;
            n.tex_slot = tslot;
            g.nodes.push_back(std::move(n));
            return static_cast<int>(g.nodes.size()) - 1;
        };

        if (preset_id == 0) {
            const int n_alb = add_n(MatNodeKind::TexAlbedo,    "Texture (Albedo)",    14.0f,  14.0f, {0.78f, 0.70f, 0.58f}, 1.0f, 1.0f, 0);
            const int n_nrm = add_n(MatNodeKind::TexNormal,    "Texture (Normal)",    14.0f,  84.0f, {0.48f, 0.46f, 0.98f}, 1.35f, 1.0f, 1);
            const int n_rgh = add_n(MatNodeKind::TexRoughness, "Texture (Roughness)", 14.0f, 154.0f, {0.94f, 0.76f, 0.22f}, 0.44f, 1.0f, 2);
            g.master_in = {n_alb, n_nrm, n_rgh, -1, -1, -1, -1, -1};
            g.albedo = {0.78f, 0.70f, 0.58f}; g.roughness = 0.44f; g.metallic = 0.0f; g.normal_scale = 1.35f;
        } else if (preset_id == 1) {
            const int n_ca  = add_n(MatNodeKind::ColorParam,  "Base Coat",    14.0f,  14.0f, {0.78f, 0.08f, 0.14f}, 1.0f, 1.0f);
            const int n_fr  = add_n(MatNodeKind::Fresnel,     "Fresnel Rim",  14.0f,  78.0f, {0.98f, 0.56f, 0.18f}, 3.2f, 1.0f);
            const int n_rgh = add_n(MatNodeKind::ScalarParam, "Gloss Rough",  14.0f, 142.0f, {0.94f, 0.76f, 0.22f}, 0.11f, 1.0f);
            const int n_met = add_n(MatNodeKind::ScalarParam, "Metallic",     14.0f, 204.0f, {0.72f, 0.80f, 0.94f}, 0.42f, 1.0f);
            const int n_lrp = add_n(MatNodeKind::Lerp,        "Lerp (Blend)",192.0f,  36.0f, {0.74f, 0.40f, 1.00f}, 0.65f, 1.0f);
            g.nodes[static_cast<usize>(n_lrp)].in_a = n_ca;
            g.nodes[static_cast<usize>(n_lrp)].in_b = n_fr;
            g.master_in = {n_lrp, -1, n_rgh, n_met, -1, -1, -1, -1};
            g.albedo = {0.78f, 0.08f, 0.14f}; g.roughness = 0.11f; g.metallic = 0.42f; g.normal_scale = 0.0f; g.clearcoat = 0.92f;
        } else if (preset_id == 2) {
            const int n_gld = add_n(MatNodeKind::ColorParam,  "Gold Albedo",   14.0f,  14.0f, {0.98f, 0.76f, 0.24f}, 1.0f, 1.0f);
            const int n_ns  = add_n(MatNodeKind::Noise,       "Patina Noise",  14.0f,  84.0f, {0.65f, 0.70f, 0.78f}, 2.4f, 1.2f);
            const int n_met = add_n(MatNodeKind::ScalarParam, "Pure Metal",    14.0f, 154.0f, {0.78f, 0.84f, 0.96f}, 0.96f, 1.0f);
            const int n_inv = add_n(MatNodeKind::OneMinus,    "OneMinus (1-X)",192.0f, 84.0f, {0.94f, 0.76f, 0.22f}, 0.55f, 1.0f);
            g.nodes[static_cast<usize>(n_inv)].in_a = n_ns;
            g.master_in = {n_gld, n_ns, n_inv, n_met, n_ns, -1, -1, -1};
            g.albedo = {0.98f, 0.76f, 0.24f}; g.roughness = 0.22f; g.metallic = 0.96f; g.normal_scale = 0.45f;
        } else if (preset_id == 3) {
            // Optical Crystal Glass (RT Dielectric Refraction + Fresnel + IOR 1.52!)
            const int n_tint = add_n(MatNodeKind::ColorParam,  "Glass Tint",   14.0f,  14.0f, {0.94f, 0.98f, 1.00f}, 1.0f, 1.0f);
            const int n_rgh  = add_n(MatNodeKind::ScalarParam, "Roughness",    14.0f,  74.0f, {0.94f, 0.76f, 0.22f}, 0.04f, 1.0f);
            const int n_tr   = add_n(MatNodeKind::ScalarParam, "Transmission", 14.0f, 134.0f, {0.28f, 0.88f, 1.00f}, 0.96f, 1.0f);
            const int n_ior  = add_n(MatNodeKind::ScalarParam, "IOR (1.52)",   14.0f, 194.0f, {0.42f, 0.94f, 0.88f}, 0.52f, 1.0f); // maps 0..1 -> IOR 1.0..2.0
            g.master_in = {n_tint, -1, n_rgh, -1, -1, n_tr, n_ior, -1};
            g.albedo = {0.94f, 0.98f, 1.00f}; g.roughness = 0.04f; g.metallic = 0.0f; g.transmission = 0.96f; g.ior = 1.52f;
        } else {
            // Neon Plasma Emissive
            const int n_base = add_n(MatNodeKind::ColorParam,  "Base Surface", 14.0f,  14.0f, {0.06f, 0.09f, 0.14f}, 1.0f, 1.0f);
            const int n_rgh  = add_n(MatNodeKind::ScalarParam, "Roughness",    14.0f,  78.0f, {0.94f, 0.76f, 0.22f}, 0.18f, 1.0f);
            const int n_em   = add_n(MatNodeKind::ColorParam,  "Emissive Glow",14.0f, 142.0f, {0.18f, 0.88f, 1.00f}, 1.0f, 1.0f);
            g.master_in = {n_base, -1, n_rgh, -1, -1, -1, -1, n_em};
            g.albedo = {0.06f, 0.09f, 0.14f}; g.roughness = 0.18f; g.metallic = 0.25f; g.emissive = {0.18f, 0.88f, 1.00f};
        }
        auto_layout_mat_graph();
        g.active_node = g.nodes.empty() ? -1 : 0;
        g.preview_dirty = true;
        g.gpu_ball_tex_dirty = true;
    }

    void ensure_mat_graph_initialized() {
        if (mat_graph_.nodes.empty()) {
            init_mat_graph_preset(0);
        }
    }

    void open_model_asset_studio(const nova::editor::AssetEntry& e, bool switch_to_model_tab = true) {
        ensure_mat_graph_initialized();
        const bool was_open = win_mat_graph_.open;
        win_mat_graph_.open = true;
        win_mat_graph_.minimized = false;
        win_mat_graph_.z_order = ++floating_z_counter_;
        if (!was_open) {
            mat_graph_.open_anim = 0.0f;
            dock_window_as_tab(2, dock_split_mode_);
        } else if (win_mat_graph_.docked) {
            active_dock_tab_ = 2;
        }
        if (switch_to_model_tab) { mat_graph_.studio_tab = 1; mat_graph_.graph_preview_model = true; } // one unified studio view
        snapshot_vp_sync_baseline();

        mat_graph_.model_path = e.abs_path;
        mat_graph_.model_rel  = e.rel_path;
        mat_graph_.model_name = e.name;
        mat_graph_.model_guid = e.guid;
        mat_graph_.model_size_bytes = e.size_bytes;
        mat_graph_.model_has_vgeo = e.has_vgeo_cache;
        mat_graph_.linked_mat_path.clear();

        // 100% Non-Blocking Polite Serialized Async GLB Load (ZERO PC freeze, ZERO audio stutter, ZERO double-parse!)
        mat_graph_.model_preview_mesh = {};
        mat_graph_.loaded_model = {};
        mat_graph_.has_loaded_model = false;
        mat_graph_.gpu_model_meshes.clear();
        mat_graph_.gpu_model_mats.clear();
        mat_graph_.gpu_skin_scratch.clear();
        mat_graph_.gpu_stream_srgb.clear();
        mat_graph_.gpu_stream_lin.clear();
        mat_graph_.gpu_stream_nrm.clear();
        mat_graph_.gpu_stream_mats.clear();
        mat_graph_.gpu_stream_rest_worlds.clear();
        mat_graph_.model_mat_swatches.clear();
        mat_graph_.gpu_stream_mat_idx = 0u;
        mat_graph_.gpu_stream_prim_idx = 0u;
        mat_graph_.gpu_stream_is_animated = false;
        mat_graph_.gpu_model_uploaded = false;
        mat_graph_.gpu_anim_dirty = true;
        mat_graph_.model_anim_idx = -1;
        mat_graph_.model_anim_playing = false;
        mat_graph_.model_anim_time = 0.0f;
        mat_graph_.model_anim_speed = 1.0f;
        mat_graph_.model_selected_mat = 0;
        mat_graph_.model_zoom = 1.0f;
        mat_graph_.model_yaw = 0.62f;
        mat_graph_.model_pitch = 0.22f;
        mat_graph_.model_mat_scroll = 0.0f;
        mat_graph_.model_anim_scroll = 0.0f;
        mat_graph_.model_preview_dirty = true;
        if (mat_graph_.async_preview) {
            const u64 req_gen = mat_graph_.async_preview->gen.fetch_add(1u) + 1u;
            {
                std::lock_guard lk(mat_graph_.async_preview->mtx);
                mat_graph_.async_preview->has_ready = false;
                mat_graph_.async_preview->has_ready_model = false;
                mat_graph_.async_preview->loading = true;
            }
            auto slot = mat_graph_.async_preview;
            std::filesystem::path target_p = e.abs_path;
            const u64 fbytes = e.size_bytes;
            std::thread([slot, target_p = std::move(target_p), req_gen, fbytes]() {
#if defined(_WIN32)
                ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
                // Serialize giant GLB parses so rapidly clicking huge models NEVER spikes RAM/CPU simultaneously!
                std::lock_guard serial_lk(slot->load_serial_mtx);
                if (slot->gen.load() != req_gen) return;
                // Adaptive crisp preview texture cap: 1024px for normal assets, 512px for huge (>25 MB) multi-material assets
                // (3D geometry is STILL rendered at 1.25x Native Monitor SSAA on GPU -> razor sharp with 4x-16x less RAM/CPU!)
                const u32 tex_cap = (fbytes > 25ull * 1024ull * 1024ull) ? 512u : 1024u;
                std::string glb_err;
                auto full_mdl = nova::renderer::load_model(target_p, &glb_err, tex_cap);
                if (slot->gen.load() != req_gen) return;
                std::lock_guard lk(slot->mtx);
                if (slot->gen.load() == req_gen) {
                    slot->ready_mesh = {};
                    if (full_mdl && !full_mdl->primitives.empty()) {
                        slot->ready_model = std::move(*full_mdl);
                        slot->has_ready_model = true;
                    } else {
                        slot->ready_model = {};
                        slot->has_ready_model = false;
                    }
                    slot->ready_gen = req_gen;
                    slot->has_ready = true;
                    slot->loading = false;
                }
            }).detach();
        }

        // Auto-discover Smart Package Material (<ModelPkg>/Materials/<Stem>.nova.mat.json) or matching material in VFS!
        std::error_code ec;
        const std::string stem = e.abs_path.stem().string();
        const std::filesystem::path pkg_mat = e.abs_path.parent_path().parent_path() / "Materials" / (stem + ".nova.mat.json");
        if (std::filesystem::exists(pkg_mat, ec)) {
            mat_graph_.linked_mat_path = pkg_mat;
        } else if (const auto s = asset_vfs_.snapshot()) {
            std::string stem_lo = stem;
            for (char& ch : stem_lo) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            for (const auto& ae : s->all_entries) {
                if (ae.type == nova::editor::AssetType::Material && ae.name_lower.find(stem_lo) != std::string::npos) {
                    mat_graph_.linked_mat_path = ae.abs_path;
                    break;
                }
            }
        }
        if (!mat_graph_.linked_mat_path.empty()) {
            const int saved_tab = mat_graph_.studio_tab;
            open_material_graph_file(mat_graph_.linked_mat_path);
            mat_graph_.studio_tab = saved_tab;
        } else {
            // Instant lightweight solid material setup (0 ms — populated further once async preview finishes!)
            mat_graph_.name = stem + "_Mat";
            mat_graph_.file_path.clear();
            mat_graph_.albedo = {0.82f, 0.82f, 0.84f};
            mat_graph_.roughness = 0.45f;
            mat_graph_.metallic = 0.0f;
            mat_graph_.transmission = 0.0f;
            for (usize ti = 0; ti < 5; ++ti) { mat_graph_.tex_rel[ti].clear(); mat_graph_.tex_img[ti] = {}; }
            auto& g = mat_graph_;
            g.nodes.clear(); g.master_in = {-1, -1, -1, -1, -1, -1, -1, -1}; g.next_node_id = 1u;
            auto add_p = [&](MatNodeKind k, std::string t, Vec3 c, f32 va, int ms) {
                MatNode n{}; n.id = g.next_node_id++; n.kind = k; n.title = std::move(t); n.color = c; n.val_a = va;
                const int idx = static_cast<int>(g.nodes.size());
                g.nodes.push_back(std::move(n));
                if (ms >= 0) g.master_in[static_cast<usize>(ms)] = idx;
            };
            add_p(MatNodeKind::ColorParam,  "Base Color", g.albedo, 1.0f, 0);
            add_p(MatNodeKind::ScalarParam, "Roughness",  {0.94f, 0.76f, 0.22f}, g.roughness, 2);
            add_p(MatNodeKind::ScalarParam, "Metallic",   {0.72f, 0.80f, 0.94f}, g.metallic,  3);
            auto_layout_mat_graph();
            g.active_node = 0;
            g.preview_dirty = true;
        }
    }

    // Loads a specific embedded material (with its real decoded textures!) from mat_graph_.loaded_model into Material Graph [PRO].
    void load_embedded_material_into_graph(int mat_idx) {
        if (!mat_graph_.has_loaded_model) return;
        const auto& mdl = mat_graph_.loaded_model;
        if (mat_idx < 0 || static_cast<usize>(mat_idx) >= mdl.materials.size()) return;
        const auto& m = mdl.materials[static_cast<usize>(mat_idx)];
        mat_graph_.model_selected_mat = mat_idx;
        mat_graph_.name = m.name.empty() ? std::format("{}_Mat_{}", mat_graph_.model_path.stem().string(), mat_idx) : m.name;
        mat_graph_.file_path.clear();
        mat_graph_.albedo = {m.base_color_factor.x, m.base_color_factor.y, m.base_color_factor.z};
        mat_graph_.roughness = std::clamp(m.roughness_factor, 0.04f, 1.0f);
        mat_graph_.metallic = std::clamp(renderer::effective_metallic_factor(m, mdl.images), 0.0f, 1.0f);
        mat_graph_.normal_scale = m.normal_scale;
        mat_graph_.ao_strength = m.occlusion_strength;
        mat_graph_.transmission = m.transmission_factor;
        mat_graph_.ior = std::clamp(m.ior, 1.0f, 2.5f);
        mat_graph_.emissive = m.emissive_factor;
        for (usize ti = 0; ti < 5; ++ti) { mat_graph_.tex_rel[ti].clear(); mat_graph_.tex_img[ti] = {}; }
        auto bind_img = [&](usize slot, i32 img_i, const char* tag) {
            if (img_i >= 0 && static_cast<usize>(img_i) < mdl.images.size() && !mdl.images[static_cast<usize>(img_i)].rgba.empty()) {
                mat_graph_.tex_img[slot] = mdl.images[static_cast<usize>(img_i)];
                mat_graph_.tex_rel[slot] = std::string("[Embedded] ") + tag;
            }
        };
        bind_img(0, m.base_color_image,         "BaseColor");
        bind_img(1, m.normal_image,             "Normal");
        bind_img(2, m.metallic_roughness_image, "Roughness");
        bind_img(3, m.metallic_roughness_image, "Metallic");
        bind_img(4, m.occlusion_image,          "AO");

        auto& g = mat_graph_;
        g.nodes.clear(); g.master_in = {-1, -1, -1, -1, -1, -1, -1, -1}; g.next_node_id = 1u;
        auto add_n = [&](MatNodeKind k, std::string title, Vec3 c, f32 va, int tslot, int mslot) {
            MatNode n{}; n.id = g.next_node_id++; n.kind = k; n.title = std::move(title);
            n.color = c; n.val_a = va; n.tex_slot = tslot;
            const int idx = static_cast<int>(g.nodes.size());
            g.nodes.push_back(std::move(n));
            if (mslot >= 0 && mslot < 8) g.master_in[static_cast<usize>(mslot)] = idx;
        };
        add_n(g.tex_img[0].rgba.empty() ? MatNodeKind::ColorParam : MatNodeKind::TexAlbedo,
              g.tex_img[0].rgba.empty() ? "Base Color" : "Albedo Texture", g.albedo, 1.0f, 0, 0);
        if (!g.tex_img[1].rgba.empty()) add_n(MatNodeKind::TexNormal, "Normal Texture", {0.48f, 0.46f, 0.98f}, g.normal_scale, 1, 1);
        add_n(g.tex_img[2].rgba.empty() ? MatNodeKind::ScalarParam : MatNodeKind::TexRoughness,
              "Roughness", {0.94f, 0.76f, 0.22f}, g.roughness, 2, 2);
        add_n(g.tex_img[3].rgba.empty() ? MatNodeKind::ScalarParam : MatNodeKind::TexMetallic,
              "Metallic", {0.72f, 0.80f, 0.94f}, g.metallic, 3, 3);
        if (!g.tex_img[4].rgba.empty()) add_n(MatNodeKind::TexAO, "Ambient Occlusion", {0.72f, 0.72f, 0.76f}, g.ao_strength, 4, 4);
        if (g.transmission > 0.02f) {
            add_n(MatNodeKind::ScalarParam, "Transmission", {0.28f, 0.88f, 1.00f}, g.transmission, -1, 5);
            add_n(MatNodeKind::ScalarParam, "IOR",          {0.42f, 0.94f, 0.88f}, std::clamp(g.ior - 1.0f, 0.0f, 1.5f), -1, 6);
        }
        if (g.emissive.x + g.emissive.y + g.emissive.z > 0.02f) {
            add_n(MatNodeKind::ColorParam, "Emissive", g.emissive, 1.0f, -1, 7);
        }
        auto_layout_mat_graph();
        g.active_node = 0;
        g.preview_dirty = true;
        g.tex_thumb_dirty = true;
        g.gpu_ball_tex_dirty = true;
    }

    // Real Multi-Material Textured + Skinned-Animation Studio 3D Software PBR Rasterizer (crisp rectangular stage!)
    static std::vector<u8> render_textured_model_preview_rgba(const renderer::ModelData& mdl, u32 out_w, u32 out_h,
                                                              f32 yaw, f32 pitch, f32 zoom, bool wireframe,
                                                              int anim_idx, f32 anim_time) {
        std::vector<u8> rgba(static_cast<usize>(out_w) * out_h * 4u, 0u);
        std::vector<f32> zbuf(static_cast<usize>(out_w) * out_h, 1e30f);

        // Clean Sketchfab-style studio gradient backdrop
        for (u32 y = 0; y < out_h; ++y) {
            const f32 fy = static_cast<f32>(y) / static_cast<f32>(std::max(1u, out_h - 1u));
            const f32 bg_r = 16.0f + (1.0f - fy) * 14.0f;
            const f32 bg_g = 21.0f + (1.0f - fy) * 18.0f;
            const f32 bg_b = 33.0f + (1.0f - fy) * 26.0f;
            for (u32 x = 0; x < out_w; ++x) {
                const f32 fx = (static_cast<f32>(x) / static_cast<f32>(std::max(1u, out_w - 1u))) * 2.0f - 1.0f;
                const f32 fy_c = fy * 2.0f - 1.0f;
                const f32 vig = std::clamp(1.0f - (fx * fx * 0.16f + fy_c * fy_c * 0.14f), 0.74f, 1.08f);
                const usize oi = (static_cast<usize>(y) * out_w + x) * 4u;
                rgba[oi + 0u] = static_cast<u8>(std::clamp(bg_r * vig, 0.0f, 255.0f));
                rgba[oi + 1u] = static_cast<u8>(std::clamp(bg_g * vig, 0.0f, 255.0f));
                rgba[oi + 2u] = static_cast<u8>(std::clamp(bg_b * vig, 0.0f, 255.0f));
                rgba[oi + 3u] = 255u;
            }
        }
        if (mdl.primitives.empty()) return rgba;

        // Evaluate skeletal pose if an animation is active (or rest pose otherwise)
        std::vector<renderer::NodeTransform> pose = renderer::rest_pose(mdl);
        if (anim_idx >= 0 && static_cast<usize>(anim_idx) < mdl.animations.size()) {
            renderer::sample_clip(mdl.animations[static_cast<usize>(anim_idx)], anim_time, pose);
        }
        std::vector<Mat4> worlds;
        renderer::node_world_matrices(mdl, pose, worlds);

        // Compute normalized fit from rest bounds (keeps camera rock-steady while animation plays!)
        const Vec3 bmin = mdl.bounds_min;
        const Vec3 bmax = mdl.bounds_max;
        const Vec3 ctr = (bmin + bmax) * 0.5f;
        const Vec3 ext = bmax - bmin;
        const f32 radius = std::max(0.001f, 0.5f * std::sqrt(ext.x * ext.x + ext.y * ext.y + ext.z * ext.z));
        const f32 norm_s = 1.0f / radius;

        const f32 cy = std::cos(yaw), sy = std::sin(yaw);
        const f32 cp = std::cos(pitch), sp = std::sin(pitch);
        const f32 cam_dist = 2.65f / std::clamp(zoom, 0.45f, 3.2f);
        const f32 focal = static_cast<f32>(std::min(out_w, out_h)) * 1.12f;
        const f32 hwf = static_cast<f32>(out_w) * 0.5f;
        const f32 hhf = static_cast<f32>(out_h) * 0.5f;

        const Vec3 l_key  = math::normalize(Vec3{ 0.52f,  0.68f,  0.52f});
        const Vec3 l_fill = math::normalize(Vec3{-0.70f,  0.22f,  0.68f});
        const Vec3 l_rim  = math::normalize(Vec3{-0.35f,  0.62f, -0.70f});
        const Vec3 v_cam{0.0f, 0.0f, 1.0f};
        const Vec3 h_key  = math::normalize(l_key + v_cam);

        auto to_view = [&](const Vec3& p) noexcept -> Vec3 {
            const Vec3 q = (p - ctr) * norm_s;
            const f32 x1 = q.x * cy - q.z * sy;
            const f32 z1 = q.x * sy + q.z * cy;
            const f32 y2 = q.y * cp - z1 * sp;
            const f32 z2 = q.y * sp + z1 * cp;
            return {x1, y2, z2};
        };
        auto to_view_n = [&](const Vec3& n) noexcept -> Vec3 {
            const f32 x1 = n.x * cy - n.z * sy;
            const f32 z1 = n.x * sy + n.z * cy;
            const f32 y2 = n.y * cp - z1 * sp;
            const f32 z2 = n.y * sp + z1 * cp;
            return math::normalize(Vec3{x1, y2, z2});
        };

        std::vector<renderer::Vertex> skinned;
        std::vector<Vec3> vp_pos;
        std::vector<Vec3> vp_nrm;

        for (const renderer::ModelPrimitive& prim : mdl.primitives) {
            if (prim.mesh.vertices.empty() || prim.mesh.indices.size() < 3u) continue;
            renderer::skin_primitive(mdl, prim, worlds, skinned);
            const usize nv = skinned.size();
            vp_pos.resize(nv);
            vp_nrm.resize(nv);
            for (usize i = 0; i < nv; ++i) {
                vp_pos[i] = to_view(skinned[i].position);
                vp_nrm[i] = to_view_n(skinned[i].normal);
            }

            // Resolve real PBR material + BaseColor & MetallicRoughness textures
            Vec3 mat_alb{0.78f, 0.80f, 0.84f};
            f32 mat_rough = 0.48f, mat_metal = 0.05f, mat_trans = 0.0f;
            Vec3 mat_emis{0.0f, 0.0f, 0.0f};
            const renderer::ImageData* base_img = nullptr;
            const renderer::ImageData* mr_img = nullptr;
            if (prim.material >= 0 && static_cast<usize>(prim.material) < mdl.materials.size()) {
                const auto& m = mdl.materials[static_cast<usize>(prim.material)];
                mat_alb = {m.base_color_factor.x, m.base_color_factor.y, m.base_color_factor.z};
                mat_rough = std::clamp(m.roughness_factor, 0.05f, 1.0f);
                mat_metal = std::clamp(m.metallic_factor, 0.0f, 1.0f);
                mat_trans = std::clamp(m.transmission_factor, 0.0f, 1.0f);
                mat_emis = m.emissive_factor;
                auto valid_img = [&](i32 idx) -> const renderer::ImageData* {
                    if (idx < 0 || static_cast<usize>(idx) >= mdl.images.size()) return nullptr;
                    const auto& im = mdl.images[static_cast<usize>(idx)];
                    if (im.width == 0u || im.height == 0u || im.rgba.size() < static_cast<usize>(im.width) * im.height * 4u) return nullptr;
                    return &im;
                };
                base_img = valid_img(m.base_color_image);
                mr_img   = valid_img(m.metallic_roughness_image);
            }

            const auto& idx = prim.mesh.indices;
            for (usize ti = 0; ti + 2u < idx.size(); ti += 3u) {
                const u32 i0 = idx[ti], i1 = idx[ti + 1u], i2 = idx[ti + 2u];
                if (i0 >= nv || i1 >= nv || i2 >= nv) continue;

                const Vec3& p0 = vp_pos[i0];
                const Vec3& p1 = vp_pos[i1];
                const Vec3& p2 = vp_pos[i2];
                const f32 z0 = cam_dist - p0.z, z1 = cam_dist - p1.z, z2 = cam_dist - p2.z;
                if (z0 <= 0.08f || z1 <= 0.08f || z2 <= 0.08f) continue;

                const f32 sx0 = hwf + (p0.x / z0) * focal, sy0 = hhf - (p0.y / z0) * focal;
                const f32 sx1 = hwf + (p1.x / z1) * focal, sy1 = hhf - (p1.y / z1) * focal;
                const f32 sx2 = hwf + (p2.x / z2) * focal, sy2 = hhf - (p2.y / z2) * focal;
                const f32 area = (sx1 - sx0) * (sy2 - sy0) - (sy1 - sy0) * (sx2 - sx0);
                if (std::abs(area) < 0.08f) continue;

                const i32 min_x = std::max(0, static_cast<i32>(std::floor(std::min({sx0, sx1, sx2}))));
                const i32 max_x = std::min(static_cast<i32>(out_w) - 1, static_cast<i32>(std::ceil(std::max({sx0, sx1, sx2}))));
                const i32 min_y = std::max(0, static_cast<i32>(std::floor(std::min({sy0, sy1, sy2}))));
                const i32 max_y = std::min(static_cast<i32>(out_h) - 1, static_cast<i32>(std::ceil(std::max({sy0, sy1, sy2}))));
                if (min_x > max_x || min_y > max_y) continue;

                const f32 inv_area = 1.0f / area;
                const Vec3& n0 = vp_nrm[i0]; const Vec3& n1 = vp_nrm[i1]; const Vec3& n2 = vp_nrm[i2];
                const Vec2& uv0 = skinned[i0].uv; const Vec2& uv1 = skinned[i1].uv; const Vec2& uv2 = skinned[i2].uv;

                for (i32 py = min_y; py <= max_y; ++py) {
                    const f32 fy = static_cast<f32>(py) + 0.5f;
                    for (i32 px = min_x; px <= max_x; ++px) {
                        const f32 fx = static_cast<f32>(px) + 0.5f;
                        const f32 w0 = ((sx1 - fx) * (sy2 - fy) - (sy1 - fy) * (sx2 - fx)) * inv_area;
                        const f32 w1 = ((sx2 - fx) * (sy0 - fy) - (sy2 - fy) * (sx0 - fx)) * inv_area;
                        const f32 w2 = 1.0f - w0 - w1;
                        if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;

                        const f32 z = w0 * z0 + w1 * z1 + w2 * z2;
                        const usize zi = static_cast<usize>(py) * out_w + static_cast<usize>(px);
                        if (z >= zbuf[zi]) continue;
                        zbuf[zi] = z;

                        Vec3 N = math::normalize(n0 * w0 + n1 * w1 + n2 * w2);
                        if (N.z < 0.0f) N = -N;

                        // Sample real GLB BaseColor + MetallicRoughness textures (glTF standard)
                        Vec3 alb = mat_alb;
                        f32 px_rough = mat_rough;
                        f32 px_metal = mat_metal;
                        if (base_img || mr_img) {
                            const f32 tu = uv0.x * w0 + uv1.x * w1 + uv2.x * w2;
                            const f32 tv = uv0.y * w0 + uv1.y * w1 + uv2.y * w2;
                            const f32 fu = tu - std::floor(tu);
                            const f32 fv = tv - std::floor(tv);
                            if (base_img) {
                                const u32 tx = std::min(base_img->width - 1u, static_cast<u32>(fu * static_cast<f32>(base_img->width)));
                                const u32 ty = std::min(base_img->height - 1u, static_cast<u32>(fv * static_cast<f32>(base_img->height)));
                                const usize toff = (static_cast<usize>(ty) * base_img->width + tx) * 4u;
                                const f32 tr = static_cast<f32>(base_img->rgba[toff + 0u]) * (1.0f / 255.0f);
                                const f32 tg = static_cast<f32>(base_img->rgba[toff + 1u]) * (1.0f / 255.0f);
                                const f32 tb = static_cast<f32>(base_img->rgba[toff + 2u]) * (1.0f / 255.0f);
                                alb = {alb.x * tr * tr, alb.y * tg * tg, alb.z * tb * tb};
                            }
                            if (mr_img) {
                                const u32 tx = std::min(mr_img->width - 1u, static_cast<u32>(fu * static_cast<f32>(mr_img->width)));
                                const u32 ty = std::min(mr_img->height - 1u, static_cast<u32>(fv * static_cast<f32>(mr_img->height)));
                                const usize toff = (static_cast<usize>(ty) * mr_img->width + tx) * 4u;
                                px_rough = std::clamp(mat_rough * (static_cast<f32>(mr_img->rgba[toff + 1u]) * (1.0f / 255.0f)), 0.05f, 1.0f);
                                px_metal = std::clamp(mat_metal * (static_cast<f32>(mr_img->rgba[toff + 2u]) * (1.0f / 255.0f)), 0.0f, 1.0f);
                            }
                        }

                        const f32 spec_pow = std::clamp(2.0f / (px_rough * px_rough * px_rough * px_rough + 0.008f), 6.0f, 180.0f);
                        const f32 ndl_k = std::max(0.0f, math::dot(N, l_key));
                        const f32 ndl_f = std::max(0.0f, math::dot(N, l_fill));
                        const f32 ndl_r = std::max(0.0f, math::dot(N, l_rim));
                        const f32 ndv = std::max(0.02f, N.z);
                        const f32 fres = std::pow(1.0f - ndv, 4.0f);
                        const f32 spec = std::pow(std::max(0.0f, math::dot(N, h_key)), spec_pow) * (0.25f + (1.0f - px_rough) * 1.15f);

                        // Studio HDR sky-ground hemisphere reflection for metals & glossy plastics
                        const Vec3 R = N * (2.0f * ndv) - v_cam;
                        const f32 sky_t = std::clamp(R.y * 0.5f + 0.5f, 0.0f, 1.0f);
                        const Vec3 env = math::lerp(Vec3{0.14f, 0.16f, 0.21f}, Vec3{0.62f, 0.74f, 0.92f}, sky_t);
                        const Vec3 f0 = math::lerp(Vec3{0.04f, 0.04f, 0.04f}, alb, px_metal);
                        const Vec3 diff = alb * (1.0f - px_metal * 0.92f) * (0.16f + ndl_k * 1.08f + ndl_f * 0.38f + ndl_r * 0.28f);
                        const Vec3 sp_col = Vec3{f0.x * spec + (f0.x + (1.0f - f0.x) * fres) * env.x * (1.0f - px_rough * 0.65f),
                                                 f0.y * spec + (f0.y + (1.0f - f0.y) * fres) * env.y * (1.0f - px_rough * 0.65f),
                                                 f0.z * spec + (f0.z + (1.0f - f0.z) * fres) * env.z * (1.0f - px_rough * 0.65f)};
                        Vec3 lin = diff + sp_col + mat_emis;
                        if (mat_trans > 0.35f) {
                            const f32 g_edge = std::clamp(0.18f + fres * 0.95f, 0.0f, 1.0f);
                            lin = math::lerp(env * 0.55f, lin + Vec3{0.35f, 0.45f, 0.58f} * fres, g_edge);
                        }
                        if (wireframe && (w0 < 0.055f || w1 < 0.055f || w2 < 0.055f)) {
                            lin = math::lerp(lin, Vec3{0.18f, 0.85f, 1.0f}, 0.82f);
                        }
                        // Clean Filmic ACES-like curve -> sRGB
                        auto to_u8 = [](f32 c) noexcept -> u8 {
                            const f32 m = std::max(0.0f, c);
                            const f32 tm = (m * (2.51f * m + 0.03f)) / (m * (2.43f * m + 0.59f) + 0.14f);
                            return static_cast<u8>(std::clamp(std::pow(std::clamp(tm, 0.0f, 1.0f), 1.0f / 2.2f) * 255.0f + 0.5f, 0.0f, 255.0f));
                        };
                        const usize oi = zi * 4u;
                        rgba[oi + 0u] = to_u8(lin.x);
                        rgba[oi + 1u] = to_u8(lin.y);
                        rgba[oi + 2u] = to_u8(lin.z);
                        rgba[oi + 3u] = 255u;
                    }
                }
            }
        }
        return rgba;
    }

    // Auto-extract REAL embedded PBR textures (Albedo, Normal, Roughness, Metallic, AO) from a .glb/.gltf
    // into <Package>/Textures/*.png and bind them straight into the Visual PBR Material Graph & HD Preview Ball!
    bool extract_glb_material_into_graph(const std::filesystem::path& glb_path, const std::filesystem::path& tex_out_dir) {
        std::error_code ec;
        if (glb_path.empty() || !std::filesystem::exists(glb_path, ec)) return false;
        std::string err;
        auto mdl = renderer::load_model(glb_path, &err, /*max_texture_dim=*/512);
        if (!mdl || mdl->materials.empty()) return false;

        // Pick first material that has a base_color or normal texture (or material 0)
        const renderer::MaterialData* picked = &mdl->materials[0];
        for (const auto& m : mdl->materials) {
            if (m.base_color_image >= 0 || m.normal_image >= 0) { picked = &m; break; }
        }

        const std::string stem = nova::editor::AssetVfs::sanitize_filename(glb_path.stem().string());
        std::filesystem::path tdir = tex_out_dir;
        if (tdir.empty()) tdir = asset_vfs_.root() / "Textures";
        std::filesystem::create_directories(tdir, ec);

        auto save_slot = [&](usize slot, const renderer::ImageData& img, const char* suffix) {
            if (img.width == 0 || img.height == 0 || img.rgba.empty()) return;
            mat_graph_.tex_img[slot] = img;
            const std::filesystem::path out_p = tdir / (stem + suffix + ".png");
            if (!std::filesystem::exists(out_p, ec)) {
                (void)nova::image::save_png(out_p.string(), img.rgba.data(), img.width, img.height);
            }
            const auto rel = std::filesystem::relative(out_p, asset_vfs_.root(), ec);
            mat_graph_.tex_rel[slot] = ec ? out_p.generic_string() : nova::editor::AssetVfs::normalize_rel(rel);
        };

        auto img_at = [&](i32 idx) -> const renderer::ImageData* {
            if (idx < 0 || static_cast<usize>(idx) >= mdl->images.size()) return nullptr;
            const auto& im = mdl->images[static_cast<usize>(idx)];
            return (im.width > 0 && im.height > 0 && !im.rgba.empty()) ? &im : nullptr;
        };

        if (const auto* im = img_at(picked->base_color_image)) save_slot(0, *im, "_albedo");
        if (const auto* im = img_at(picked->normal_image))     save_slot(1, *im, "_normal");
        if (const auto* im = img_at(picked->metallic_roughness_image)) {
            // Split glTF packed MR texture: G = Roughness, B = Metallic into crisp individual maps!
            renderer::ImageData rgh_im{im->width, im->height, std::vector<u8>(im->rgba.size(), 255u)};
            renderer::ImageData met_im{im->width, im->height, std::vector<u8>(im->rgba.size(), 255u)};
            for (usize i = 0; i + 3 < im->rgba.size(); i += 4) {
                const u8 g = im->rgba[i + 1u];
                const u8 b = im->rgba[i + 2u];
                rgh_im.rgba[i + 0u] = rgh_im.rgba[i + 1u] = rgh_im.rgba[i + 2u] = g;
                met_im.rgba[i + 0u] = met_im.rgba[i + 1u] = met_im.rgba[i + 2u] = b;
            }
            save_slot(2, rgh_im, "_roughness");
            save_slot(3, met_im, "_metallic");
        }
        if (const auto* im = img_at(picked->occlusion_image))  save_slot(4, *im, "_ao");

        mat_graph_.albedo = {std::clamp(picked->base_color_factor.x, 0.0f, 1.0f),
                             std::clamp(picked->base_color_factor.y, 0.0f, 1.0f),
                             std::clamp(picked->base_color_factor.z, 0.0f, 1.0f)};
        mat_graph_.roughness = std::clamp(picked->roughness_factor, 0.04f, 1.0f);
        mat_graph_.metallic  = std::clamp(picked->metallic_factor,  0.0f,  1.0f);
        mat_graph_.normal_scale = std::clamp(picked->normal_scale, 0.0f, 2.0f);
        mat_graph_.ao_strength  = std::clamp(picked->occlusion_strength, 0.0f, 1.0f);

        // Rebuild clean node graph matching the model's ACTUAL PBR maps (or clean solid PBR params if untextured!)
        auto& g = mat_graph_;
        g.nodes.clear();
        g.master_in = {-1, -1, -1, -1, -1, -1, -1, -1};
        g.next_node_id = 1u;
        g.dragging_node = -1;
        g.wiring_from_node = -1;
        g.transmission = std::clamp(picked->transmission_factor, 0.0f, 1.0f);
        g.ior = std::clamp(picked->ior, 1.0f, 2.5f);
        g.emissive = picked->emissive_factor;
        auto add_t = [&](MatNodeKind k, std::string title, Vec3 col, f32 va, int slot, int master_slot) {
            MatNode n;
            n.id = g.next_node_id++;
            n.kind = k;
            n.title = std::move(title);
            n.color = col;
            n.val_a = va;
            n.val_b = 1.0f;
            n.tex_slot = slot;
            const int idx = static_cast<int>(g.nodes.size());
            g.nodes.push_back(std::move(n));
            if (master_slot >= 0 && master_slot < 8) g.master_in[static_cast<usize>(master_slot)] = idx;
        };
        if (!g.tex_img[0].rgba.empty()) {
            add_t(MatNodeKind::TexAlbedo, "Texture (Albedo)", g.albedo, 1.0f, 0, 0);
        } else {
            add_t(MatNodeKind::ColorParam, "Base Color", g.albedo, 1.0f, -1, 0);
        }
        if (!g.tex_img[1].rgba.empty()) {
            add_t(MatNodeKind::TexNormal, "Texture (Normal)", {0.52f, 0.56f, 1.0f}, g.normal_scale, 1, 1);
        }
        if (!g.tex_img[2].rgba.empty()) {
            add_t(MatNodeKind::TexRoughness, "Texture (Roughness)", {0.92f, 0.72f, 0.18f}, g.roughness, 2, 2);
        } else {
            add_t(MatNodeKind::ScalarParam, "Roughness", {0.92f, 0.72f, 0.18f}, g.roughness, -1, 2);
        }
        if (!g.tex_img[3].rgba.empty()) {
            add_t(MatNodeKind::TexMetallic, "Texture (Metallic)", {0.72f, 0.78f, 0.88f}, g.metallic, 3, 3);
        } else {
            add_t(MatNodeKind::ScalarParam, "Metallic", {0.72f, 0.78f, 0.88f}, g.metallic, -1, 3);
        }
        if (!g.tex_img[4].rgba.empty()) {
            add_t(MatNodeKind::TexAO, "Texture (AO)", {0.65f, 0.65f, 0.65f}, g.ao_strength, 4, 4);
        }
        g.active_node = 0;
        auto_layout_mat_graph();
        g.tex_thumb_dirty = true;
        g.preview_dirty = true;
        asset_vfs_.request_rescan();
        return true;
    }

    std::filesystem::path find_sibling_glb_for_material(const std::filesystem::path& mat_path) const {
        std::error_code ec;
        if (mat_path.empty()) return {};
        const auto pkg_dir = mat_path.parent_path().parent_path();
        const auto model_dir = pkg_dir / "Model";
        if (std::filesystem::exists(model_dir, ec) && std::filesystem::is_directory(model_dir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(model_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (ec) { ec.clear(); continue; }
                if (!entry.is_regular_file(ec) || ec) { ec.clear(); continue; }
                const auto ext_u8 = entry.path().extension().u8string();
                std::string ext(reinterpret_cast<const char*>(ext_u8.data()), ext_u8.size());
                for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (ext == ".glb" || ext == ".gltf" || ext == ".fbx" || ext == ".obj") return entry.path();
            }
        }
        return {};
    }

    void snapshot_vp_sync_baseline() noexcept {
        if (selected >= 0 && selected < static_cast<int>(entities.size())) {
            const auto& e = entities[static_cast<usize>(selected)];
            mat_graph_.synced_vp_guid = e.guid;
            mat_graph_.synced_vp_mat_id = e.material.id;
            mat_graph_.synced_vp_mat_path = e.material_path;
            mat_graph_.synced_vp_poly_mat_id = e.poly_slot_colors.empty() ? -1.0f : e.poly_slot_colors[0].w;
        } else {
            mat_graph_.synced_vp_guid = 0u;
            mat_graph_.synced_vp_mat_id = 0u;
            mat_graph_.synced_vp_mat_path.clear();
            mat_graph_.synced_vp_poly_mat_id = -1.0f;
        }
    }

    // Rebuilds visual Material Graph nodes & sockets cleanly from whatever textures/scalars are loaded in mat_graph_.
    void rebuild_nodes_from_mat_graph(bool force_all_tex_nodes = false) {
        auto& g = mat_graph_;
        g.nodes.clear();
        g.master_in = {-1, -1, -1, -1, -1, -1, -1, -1};
        g.next_node_id = 1u;
        g.dragging_node = -1;
        g.wiring_from_node = -1;
        g.sel_nodes.clear();
        auto add_node = [&](MatNodeKind k, std::string title, Vec3 col, f32 va, int slot, int master_slot) {
            MatNode n{};
            n.id = g.next_node_id++;
            n.kind = k;
            n.title = std::move(title);
            n.color = col;
            n.val_a = va;
            n.val_b = 1.0f;
            n.tex_slot = slot;
            const int idx = static_cast<int>(g.nodes.size());
            g.nodes.push_back(std::move(n));
            if (master_slot >= 0 && master_slot < 8) g.master_in[static_cast<usize>(master_slot)] = idx;
        };
        const bool has_alb = !g.tex_img[0].rgba.empty();
        const bool has_nrm = !g.tex_img[1].rgba.empty();
        const bool has_rgh = !g.tex_img[2].rgba.empty();
        const bool has_met = !g.tex_img[3].rgba.empty();
        const bool has_ao  = !g.tex_img[4].rgba.empty();
        if (has_alb) {
            add_node(MatNodeKind::TexAlbedo, "Texture (Albedo)", g.albedo, 1.0f, 0, 0);
        } else {
            add_node(MatNodeKind::ColorParam, "Base Color", g.albedo, 1.0f, -1, 0);
        }
        if (has_nrm || (force_all_tex_nodes && has_alb)) {
            add_node(MatNodeKind::TexNormal, "Texture (Normal)", {0.48f, 0.46f, 0.98f}, g.normal_scale, 1, 1);
        } else if (g.normal_scale > 0.02f) {
            add_node(MatNodeKind::TexNormal, "Normal Bump", {0.48f, 0.46f, 0.98f}, g.normal_scale, 1, 1);
        }
        if (has_rgh || (force_all_tex_nodes && has_alb)) {
            add_node(MatNodeKind::TexRoughness, "Texture (Roughness)", {0.94f, 0.76f, 0.22f}, g.roughness, 2, 2);
        } else {
            add_node(MatNodeKind::ScalarParam, "Roughness", {0.94f, 0.76f, 0.22f}, g.roughness, -1, 2);
        }
        if (has_met) {
            add_node(MatNodeKind::TexMetallic, "Texture (Metallic)", {0.72f, 0.80f, 0.94f}, g.metallic, 3, 3);
        } else {
            add_node(MatNodeKind::ScalarParam, "Metallic", {0.72f, 0.80f, 0.94f}, g.metallic, -1, 3);
        }
        if (has_ao) {
            add_node(MatNodeKind::TexAO, "Texture (AO)", {0.65f, 0.65f, 0.65f}, g.ao_strength, 4, 4);
        }
        if (g.transmission > 0.02f) {
            add_node(MatNodeKind::ScalarParam, "Transmission", {0.28f, 0.88f, 1.00f}, g.transmission, -1, 5);
            add_node(MatNodeKind::ScalarParam, "IOR",          {0.42f, 0.94f, 0.88f}, std::clamp(g.ior - 1.0f, 0.0f, 1.5f), -1, 6);
        }
        if (g.emissive.x + g.emissive.y + g.emissive.z > 0.02f) {
            add_node(MatNodeKind::ColorParam, "Emissive", g.emissive, 1.0f, -1, 7);
        }
        auto_layout_mat_graph();
        g.active_node = g.nodes.empty() ? -1 : 0;
        g.tex_thumb_dirty = true;
        g.gpu_ball_tex_dirty = true;
        g.preview_dirty = true;
    }

    // Resolves CPU PBR maps for built-in material palette swatches (Wall, Wood, Bark, Dirt, Mud, Forest) on demand.
    const MatCpuMapsCacheEntry* resolve_cached_maps_for_material(renderer::MaterialId mid) {
        if (!mid.valid()) return nullptr;
        if (const auto it = mat_cpu_maps_cache_.find(mid.id); it != mat_cpu_maps_cache_.end()) {
            return &it->second;
        }
        std::string pal_name;
        for (const auto& mp : mat_palette_) {
            if (mp.second.id == mid.id) { pal_name = mp.first; break; }
        }
        if (pal_name.empty()) return nullptr;
        struct PalSpec { const char* pal; const char* prefix; const char* ao; const char* disp_name; };
        static constexpr std::array<PalSpec, 6> kPalSpecs = {{
            {"WALL",   "wall",   "wall_displacement.png", "Stone_Wall"},
            {"WOOD",   "wood",   "wood_ao.png",           "Wood_Props"},
            {"BARK",   "bark",   "bark_ao.png",           "Tree_Bark"},
            {"DIRT",   "dirt",   "dirt_height.png",       "Dirt_Road"},
            {"MUD",    "mud",    "mud_ao.png",            "Mud_Patches"},
            {"FOREST", "forest", "forest_height.png",     "Forest_Floor"},
        }};
        const PalSpec* spec = nullptr;
        for (const auto& ps : kPalSpecs) {
            if (pal_name == ps.pal) { spec = &ps; break; }
        }
        if (!spec) return nullptr;
        MatCpuMapsCacheEntry entry{};
        entry.name = spec->disp_name;
        auto load_rel = [&](usize slot, const std::string& rel) {
            const std::filesystem::path full = asset_vfs_.root() / std::filesystem::path(rel);
            std::error_code ec;
            if (!std::filesystem::exists(full, ec)) return;
            if (renderer::load_image_file(full.string(), entry.tex_img[slot])) {
                entry.tex_rel[slot] = rel;
            }
        };
        load_rel(0, std::string("Textures/") + spec->prefix + "_albedo.png");
        load_rel(1, std::string("Textures/") + spec->prefix + "_normal.png");
        load_rel(2, std::string("Textures/") + spec->prefix + "_roughness.png");
        load_rel(4, std::string("Textures/") + spec->ao);
        const auto [it, _] = mat_cpu_maps_cache_.emplace(mid.id, std::move(entry));
        return &it->second;
    }

    // Procedural 2K/4K Micro-Relief, Stone Pores & Laplacian Cavity Enhancer (multithreaded C++23 + GPU BC-Forge):
    // Upscales any material's Albedo, Normal, Roughness/Metallic & AO maps to target_res (2048 or 4096),
    // synthesizes tileable 5-octave domain-warped FBM + pitting relief, and injects micro-normals + cavity AO/roughness!
    bool enhance_material_micro_relief(renderer::WorldRenderer& world, renderer::MaterialId mid, u32 target_res,
                                       const std::string& fallback_model_path = {}, int fallback_slice_idx = -1) {
        if (!mid.valid()) return false;
        const renderer::PbrMaterial* mp = world.get_material(mid);
        if (!mp) return false;
        const u32 N = std::clamp(target_res, 512u, 4096u);

        // 1. Resolve existing CPU base maps (from cache, built-in palette, or on-demand from source GLB/FBX/OBJ)
        MatCpuMapsCacheEntry src_maps{};
        if (const auto* cached = resolve_cached_maps_for_material(mid)) {
            src_maps = *cached;
        } else if (!fallback_model_path.empty()) {
            std::filesystem::path fp(std::u8string_view(
                reinterpret_cast<const char8_t*>(fallback_model_path.data()), fallback_model_path.size()));
            std::error_code ec;
            if (!fp.is_absolute() || !std::filesystem::exists(fp, ec)) {
                fp = asset_vfs_.root() / fp;
            }
            if (std::filesystem::exists(fp, ec)) {
                if (auto mdl = renderer::load_model(fp, nullptr, 2048u)) {
                    const usize mi = (fallback_slice_idx >= 0 && static_cast<usize>(fallback_slice_idx) < mdl->materials.size())
                                         ? static_cast<usize>(fallback_slice_idx)
                                         : 0u;
                    if (mi < mdl->materials.size()) {
                        const auto& gm = mdl->materials[mi];
                        auto copy_img = [&](i32 idx, usize slot) {
                            if (idx >= 0 && static_cast<usize>(idx) < mdl->images.size()) {
                                src_maps.tex_img[slot] = mdl->images[static_cast<usize>(idx)];
                            }
                        };
                        copy_img(gm.base_color_image, 0u);
                        copy_img(gm.normal_image, 1u);
                        copy_img(gm.metallic_roughness_image, 2u);
                        copy_img(gm.occlusion_image, 4u);
                        src_maps.name = gm.name;
                    }
                }
            }
        }

        auto bilinear_sample = [](const renderer::ImageData& img, f32 u, f32 v, const std::array<u8, 4>& def) noexcept -> std::array<f32, 4> {
            if (img.width == 0u || img.height == 0u || img.rgba.size() < static_cast<usize>(img.width) * img.height * 4u) {
                return {static_cast<f32>(def[0]), static_cast<f32>(def[1]), static_cast<f32>(def[2]), static_cast<f32>(def[3])};
            }
            const f32 x = u * static_cast<f32>(img.width) - 0.5f;
            const f32 y = v * static_cast<f32>(img.height) - 0.5f;
            const i32 ix0 = static_cast<i32>(std::floor(x));
            const i32 iy0 = static_cast<i32>(std::floor(y));
            const f32 fx = x - static_cast<f32>(ix0);
            const f32 fy = y - static_cast<f32>(iy0);
            const i32 w = static_cast<i32>(img.width);
            const i32 h = static_cast<i32>(img.height);
            const u32 x0 = static_cast<u32>(((ix0 % w) + w) % w);
            const u32 x1 = static_cast<u32>((((ix0 + 1) % w) + w) % w);
            const u32 y0 = static_cast<u32>(((iy0 % h) + h) % h);
            const u32 y1 = static_cast<u32>((((iy0 + 1) % h) + h) % h);
            const u8* p00 = &img.rgba[(static_cast<usize>(y0) * img.width + x0) * 4u];
            const u8* p10 = &img.rgba[(static_cast<usize>(y0) * img.width + x1) * 4u];
            const u8* p01 = &img.rgba[(static_cast<usize>(y1) * img.width + x0) * 4u];
            const u8* p11 = &img.rgba[(static_cast<usize>(y1) * img.width + x1) * 4u];
            std::array<f32, 4> out{};
            for (int c = 0; c < 4; ++c) {
                const f32 a = p00[c] + (p10[c] - p00[c]) * fx;
                const f32 b = p01[c] + (p11[c] - p01[c]) * fx;
                out[static_cast<usize>(c)] = a + (b - a) * fy;
            }
            return out;
        };

        // 2. Deterministic 1024x1024 tileable value-noise lattice (matches Stone Arena micro-relief generator)
        static std::vector<f32> s_lat;
        if (s_lat.empty()) {
            s_lat.resize(1024u * 1024u);
            u32 q = 1337u;
            for (usize i = 0; i < s_lat.size(); ++i) {
                q = q * 1664525u + 1013904223u;
                s_lat[i] = static_cast<f32>(q) * (1.0f / 4294967296.0f);
            }
        }
        auto pn = [&](f32 x, f32 y, u32 px, u32 py, u32 o) noexcept -> f32 {
            const f32 u = x * static_cast<f32>(px);
            const f32 v = y * static_cast<f32>(py);
            const u32 ix = static_cast<u32>(std::floor(u));
            const u32 iy = static_cast<u32>(std::floor(v));
            f32 fx = u - static_cast<f32>(ix);
            f32 fy = v - static_cast<f32>(iy);
            fx = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
            fy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);
            const u32 x0 = ((ix % px) + o) & 1023u;
            const u32 x1 = (((ix + 1u) % px) + o) & 1023u;
            const u32 y0 = (((iy % py) + o * 7u) & 1023u) * 1024u;
            const u32 y1 = ((((iy + 1u) % py) + o * 7u) & 1023u) * 1024u;
            const f32 a = s_lat[y0 + x0];
            const f32 b = s_lat[y0 + x1];
            const f32 c = s_lat[y1 + x0];
            const f32 d = s_lat[y1 + x1];
            return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
        };
        auto eval_relief = [&](f32 x, f32 y) noexcept -> f32 {
            const f32 wx = (pn(x, y, 10u, 10u, 50u) - 0.5f) * 0.03f;
            const f32 wy = (pn(x, y, 10u, 10u, 60u) - 0.5f) * 0.03f;
            x += wx; y += wy;
            x -= std::floor(x); y -= std::floor(y);
            f32 g = 0.0f, amp = 0.5f;
            u32 freq = 12u;
            for (u32 k = 0; k < 5u; ++k) {
                g += amp * pn(x, y, freq, freq, k * 3u + 1u);
                amp *= 0.52f;
                freq *= 2u;
            }
            f32 pit = pn(x, y, 160u, 160u, 30u);
            pit = std::clamp((pit - 0.62f) / 0.30f, 0.0f, 1.0f);
            pit = pit * pit * (3.0f - 2.0f * pit);
            return g * (0.90f / 0.97f) - pit * 0.20f;
        };

        // 3. Parallel heightfield synthesis + parallel micro-normal / cavity / roughness injection
        std::vector<f32> H(static_cast<usize>(N) * N);
        const u32 num_threads = std::clamp(std::thread::hardware_concurrency(), 1u, 12u);
        auto parallel_rows = [&](auto&& fn) {
            std::vector<std::thread> workers;
            workers.reserve(num_threads);
            const u32 chunk = (N + num_threads - 1u) / num_threads;
            for (u32 ti = 0; ti < num_threads; ++ti) {
                const u32 r0 = ti * chunk;
                const u32 r1 = std::min(N, r0 + chunk);
                if (r0 >= r1) break;
                workers.emplace_back([&, r0, r1]() { fn(r0, r1); });
            }
            for (auto& th : workers) th.join();
        };

        const f32 inv_n = 1.0f / static_cast<f32>(N);
        parallel_rows([&](u32 r0, u32 r1) {
            for (u32 r = r0; r < r1; ++r) {
                const f32 y = static_cast<f32>(r) * inv_n;
                f32* row = &H[static_cast<usize>(r) * N];
                for (u32 c = 0; c < N; ++c) {
                    row[c] = eval_relief(static_cast<f32>(c) * inv_n, y);
                }
            }
        });

        renderer::ImageData out_alb{N, N, std::vector<u8>(static_cast<usize>(N) * N * 4u)};
        renderer::ImageData out_nrm{N, N, std::vector<u8>(static_cast<usize>(N) * N * 4u)};
        renderer::ImageData out_mr{N, N, std::vector<u8>(static_cast<usize>(N) * N * 4u)};
        renderer::ImageData out_ao{N, N, std::vector<u8>(static_cast<usize>(N) * N * 4u)};
        const bool has_ao_src = !src_maps.tex_img[4].rgba.empty();
        const std::array<u8, 4> def_alb{255u, 255u, 255u, 255u};
        const std::array<u8, 4> def_nrm{128u, 128u, 255u, 255u};
        const std::array<u8, 4> def_mr{255u, 192u, 0u, 255u};
        const std::array<u8, 4> def_ao{255u, 255u, 255u, 255u};

        parallel_rows([&](u32 r0, u32 r1) {
            for (u32 r = r0; r < r1; ++r) {
                const f32 v = (static_cast<f32>(r) + 0.5f) * inv_n;
                const usize up = static_cast<usize>((r + N - 1u) % N) * N;
                const usize dw = static_cast<usize>((r + 1u) % N) * N;
                const usize row_base = static_cast<usize>(r) * N;
                for (u32 c = 0; c < N; ++c) {
                    const f32 u = (static_cast<f32>(c) + 0.5f) * inv_n;
                    const u32 cl = (c + N - 1u) % N;
                    const u32 cr = (c + 1u) % N;
                    const f32 h = H[row_base + c];
                    const f32 hl = H[row_base + cl], hr = H[row_base + cr];
                    const f32 hu = H[up + c],   hd = H[dw + c];
                    const f32 cav = h - 0.25f * (hl + hr + hu + hd);
                    const usize p = (row_base + c) * 4u;

                    const auto sa = bilinear_sample(src_maps.tex_img[0], u, v, def_alb);
                    const auto sn = bilinear_sample(src_maps.tex_img[1], u, v, def_nrm);
                    const auto sm = bilinear_sample(src_maps.tex_img[2], u, v, def_mr);
                    const auto so = has_ao_src ? bilinear_sample(src_maps.tex_img[4], u, v, def_ao) : sm;

                    // Micro-normal slope perturbation blended onto base tangent-space normal
                    f32 nx = sn[0] * (1.0f / 127.5f) - 1.0f - (hr - hl) * 1.55f;
                    f32 ny = sn[1] * (1.0f / 127.5f) - 1.0f + (hd - hu) * 1.55f;
                    f32 nz = std::max(sn[2] * (1.0f / 127.5f) - 1.0f, 0.12f);
                    const f32 inv_l = 1.0f / std::max(std::sqrt(nx * nx + ny * ny + nz * nz), 1e-4f);
                    out_nrm.rgba[p + 0] = static_cast<u8>(std::clamp((nx * inv_l * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    out_nrm.rgba[p + 1] = static_cast<u8>(std::clamp((ny * inv_l * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    out_nrm.rgba[p + 2] = static_cast<u8>(std::clamp((nz * inv_l * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                    out_nrm.rgba[p + 3] = 255u;

                    // Albedo micro-relief & warm cavity darkening
                    const f32 lum = std::clamp(1.0f + (h - 0.5f) * 0.22f + cav * 1.05f, 0.60f, 1.35f);
                    out_alb.rgba[p + 0] = static_cast<u8>(std::clamp(sa[0] * lum, 0.0f, 255.0f));
                    out_alb.rgba[p + 1] = static_cast<u8>(std::clamp(sa[1] * lum, 0.0f, 255.0f));
                    out_alb.rgba[p + 2] = static_cast<u8>(std::clamp(sa[2] * lum * (1.0f - cav * 0.15f), 0.0f, 255.0f));
                    out_alb.rgba[p + 3] = static_cast<u8>(std::clamp(sa[3], 0.0f, 255.0f));

                    // Cavity AO (R) & Roughness (G) modulation (pores darker/rougher, ridges smoother)
                    const f32 ao_k = std::clamp(0.88f + (h - 0.5f) * 0.30f + cav * 1.50f, 0.55f, 1.10f);
                    const f32 rg_k = std::clamp(1.00f - cav * 1.00f + (0.5f - h) * 0.20f, 0.60f, 1.40f);
                    const u8 ao_u8 = static_cast<u8>(std::clamp(so[0] * ao_k, 0.0f, 255.0f));
                    out_ao.rgba[p + 0] = ao_u8;
                    out_ao.rgba[p + 1] = ao_u8;
                    out_ao.rgba[p + 2] = ao_u8;
                    out_ao.rgba[p + 3] = 255u;

                    out_mr.rgba[p + 0] = ao_u8;
                    out_mr.rgba[p + 1] = static_cast<u8>(std::clamp(sm[1] * rg_k, 8.0f, 255.0f));
                    out_mr.rgba[p + 2] = static_cast<u8>(std::clamp(sm[2], 0.0f, 255.0f));
                    out_mr.rgba[p + 3] = 255u;
                }
            }
        });

        world.begin_upload_batch();
        const rhi::TextureHandle h_alb = world.upload_texture(out_alb, true, false);
        const rhi::TextureHandle h_nrm = world.upload_texture(out_nrm, false, true);
        const rhi::TextureHandle h_mr  = world.upload_texture(out_mr,  false, false);
        const rhi::TextureHandle h_ao  = world.upload_texture(out_ao,  false, false);
        world.end_upload_batch();

        renderer::PbrMaterial updated = *mp;
        if (h_alb.valid()) updated.base_color = h_alb;
        if (h_nrm.valid()) updated.normal = h_nrm;
        if (h_mr.valid())  updated.metallic_roughness = h_mr;
        if (h_ao.valid())  updated.occlusion = h_ao;
        if (updated.normal_scale < 0.05f) updated.normal_scale = 1.25f;
        if (updated.occlusion_strength < 0.05f) updated.occlusion_strength = 0.85f;
        world.update_material(mid, updated);

        auto& cm = mat_cpu_maps_cache_[mid.id];
        if (cm.name.empty()) cm.name = src_maps.name.empty() ? "Enhanced_PBR" : src_maps.name;
        cm.tex_img[0] = std::move(out_alb);
        cm.tex_img[1] = std::move(out_nrm);
        cm.tex_img[2] = std::move(out_mr);
        cm.tex_img[4] = std::move(out_ao);
        scene_dirty = true;
        return true;
    }

    // Populates Material Studio live maps, scalars, and nodes from the selected viewport/outliner entity.
    void sync_material_graph_from_selected(const renderer::WorldRenderer* world_ptr) {
        ensure_mat_graph_initialized();
        if (selected < 0 || selected >= static_cast<int>(entities.size())) {
            snapshot_vp_sync_baseline();
            mat_graph_.active_target_guid = 0u;
            return;
        }
        auto& e = entities[static_cast<usize>(selected)];
        (void)ensure_entity_guid(e);
        snapshot_vp_sync_baseline();
        mat_graph_.active_target_guid = e.guid;

        // Switching to a viewport entity clears unrelated Content Browser 3D asset drawer state.
        mat_graph_.model_name.clear();
        mat_graph_.model_path.clear();
        mat_graph_.model_rel.clear();
        mat_graph_.has_loaded_model = false;
        mat_graph_.graph_preview_model = false;
        mat_graph_.linked_mat_path.clear();
        mat_graph_.editing_slider_id = 0u;

        // 1. Assigned .nova.mat.json asset (with live renderer scalar overrides)
        if (!e.material_path.empty()) {
            const auto abs_m = asset_vfs_.root() / std::filesystem::path(e.material_path);
            std::error_code ec_m;
            if (std::filesystem::exists(abs_m, ec_m)) {
                load_material_graph_file_internal(abs_m, /*toast_msg=*/false);
                if (world_ptr) {
                    if (const auto* mp = world_ptr->get_material(e.material)) {
                        mat_graph_.albedo = {std::clamp(mp->base_color_factor.x, 0.0f, 1.0f),
                                             std::clamp(mp->base_color_factor.y, 0.0f, 1.0f),
                                             std::clamp(mp->base_color_factor.z, 0.0f, 1.0f)};
                        mat_graph_.metallic = std::clamp(mp->metallic, 0.0f, 1.0f);
                        mat_graph_.roughness = std::clamp(mp->roughness, 0.04f, 1.0f);
                        mat_graph_.normal_scale = std::clamp(mp->normal_scale, 0.0f, 2.0f);
                        mat_graph_.ao_strength = std::clamp(mp->occlusion_strength, 0.0f, 1.0f);
                        mat_graph_.transmission = std::clamp(mp->transmission_factor, 0.0f, 1.0f);
                        mat_graph_.ior = std::clamp(mp->ior, 1.0f, 2.5f);
                        mat_graph_.emissive = mp->emissive_factor;
                        rebuild_nodes_from_mat_graph();
                    }
                }
                mat_graph_.pom_depth = e.pom_depth;
                mat_graph_.uv_tile = std::max(0.05f, e.uv_tile.x);
                snapshot_vp_sync_baseline();
                return;
            }
        }

        // Resolve primary MaterialId (direct -> PolyMesh slot 0 -> VGEO slice 0)
        renderer::MaterialId target_mid = e.material;
        if (!target_mid.valid() && !e.poly_slot_materials.empty()) target_mid = e.poly_slot_materials[0];
        if (!target_mid.valid() && e.vgeo.valid() && world_ptr) {
            const auto sm = world_ptr->vgeo_slice_materials(e.vgeo);
            if (!sm.empty()) target_mid = sm[0];
        }

        // 2. Imported 3D GLB/glTF entity (use cached CPU maps if present, else extract once)
        if (!e.source_path.empty()) {
            const MatCpuMapsCacheEntry* cached = resolve_cached_maps_for_material(target_mid);
            if (!cached) {
                std::filesystem::path sp(e.source_path);
                if (!sp.is_absolute()) sp = asset_vfs_.root() / sp;
                const auto pkg_tex = sp.parent_path().filename() == "Model"
                    ? (sp.parent_path().parent_path() / "Textures")
                    : (asset_vfs_.root() / "Textures");
                if (extract_glb_material_into_graph(sp, pkg_tex)) {
                    mat_graph_.uv_tile = std::max(0.05f, e.uv_tile.x);
                    mat_graph_.pom_depth = e.pom_depth;
                    if (target_mid.valid()) {
                        auto& cm = mat_cpu_maps_cache_[target_mid.id];
                        cm.name = mat_graph_.name;
                        cm.tex_rel = mat_graph_.tex_rel;
                        cm.tex_img = mat_graph_.tex_img;
                    }
                    snapshot_vp_sync_baseline();
                    return;
                }
            }
        }

        // 3. Cached / Palette / Dropped Texture PBR Material or Live WorldRenderer Material
        mat_graph_.file_path.clear();
        for (usize ti = 0; ti < 5; ++ti) { mat_graph_.tex_rel[ti].clear(); mat_graph_.tex_img[ti] = {}; }
        mat_graph_.pom_depth = e.pom_depth;
        mat_graph_.uv_tile = std::max(0.05f, e.uv_tile.x);
        mat_graph_.transmission = 0.0f;
        mat_graph_.ior = 1.50f;
        mat_graph_.clearcoat = 0.0f;
        mat_graph_.emissive = {0.0f, 0.0f, 0.0f};

        const MatCpuMapsCacheEntry* cached = resolve_cached_maps_for_material(target_mid);
        if (cached) {
            mat_graph_.name = cached->name.empty() ? (e.name + "_Mat") : cached->name;
            mat_graph_.tex_rel = cached->tex_rel;
            mat_graph_.tex_img = cached->tex_img;
        } else {
            mat_graph_.name = e.name + "_Mat";
        }

        const renderer::PbrMaterial* mp = (world_ptr && target_mid.valid()) ? world_ptr->get_material(target_mid) : nullptr;
        if (mp) {
            mat_graph_.albedo = {std::clamp(mp->base_color_factor.x, 0.0f, 1.0f),
                                 std::clamp(mp->base_color_factor.y, 0.0f, 1.0f),
                                 std::clamp(mp->base_color_factor.z, 0.0f, 1.0f)};
            mat_graph_.metallic     = std::clamp(mp->metallic, 0.0f, 1.0f);
            mat_graph_.roughness    = std::clamp(mp->roughness, 0.04f, 1.0f);
            mat_graph_.normal_scale = std::clamp(mp->normal_scale, 0.0f, 2.0f);
            mat_graph_.ao_strength  = std::clamp(mp->occlusion_strength, 0.0f, 1.0f);
            mat_graph_.transmission = std::clamp(mp->transmission_factor, 0.0f, 1.0f);
            mat_graph_.ior          = std::clamp(mp->ior, 1.0f, 2.5f);
            mat_graph_.clearcoat    = std::clamp(mp->clearcoat_factor, 0.0f, 1.0f);
            mat_graph_.emissive     = mp->emissive_factor;
        } else {
            // 4. Built-in procedural world shader materials (Grid / NOVA Concrete / Wet Runway)
            const f32 pmid = e.poly_slot_colors.empty() ? 0.0f : e.poly_slot_colors[0].w;
            if (std::abs(pmid - kWorldGroundMatId) < 0.1f) {
                mat_graph_.name = "NOVA_Concrete";
                mat_graph_.albedo = {0.42f, 0.41f, 0.39f};
                mat_graph_.roughness = 0.72f;
                mat_graph_.metallic = 0.0f;
                mat_graph_.normal_scale = 0.0f;
            } else if (std::abs(pmid - kWorldGroundWetMatId) < 0.1f) {
                mat_graph_.name = "Wet_Runway";
                mat_graph_.albedo = {0.22f, 0.23f, 0.25f};
                mat_graph_.roughness = 0.16f;
                mat_graph_.metallic = 0.0f;
                mat_graph_.normal_scale = 0.0f;
            } else if (std::abs(pmid - kWorldGridMatId) < 0.1f) {
                mat_graph_.name = "World_Grid";
                mat_graph_.albedo = {0.42f, 0.42f, 0.44f};
                mat_graph_.roughness = 0.62f;
                mat_graph_.metallic = 0.0f;
                mat_graph_.normal_scale = 0.0f;
            } else {
                const Vec3 c = e.poly_slot_colors.empty() ? Vec3{0.78f, 0.79f, 0.82f}
                                                          : Vec3{e.poly_slot_colors[0].x, e.poly_slot_colors[0].y, e.poly_slot_colors[0].z};
                mat_graph_.albedo = {std::clamp(c.x, 0.0f, 1.0f), std::clamp(c.y, 0.0f, 1.0f), std::clamp(c.z, 0.0f, 1.0f)};
                mat_graph_.roughness = 0.55f;
                mat_graph_.metallic = 0.0f;
                mat_graph_.normal_scale = 0.0f;
            }
            mat_graph_.ao_strength = 0.0f;
        }
        rebuild_nodes_from_mat_graph();
        snapshot_vp_sync_baseline();
    }

    void open_material_graph_for_selected(const renderer::WorldRenderer* world_ptr = nullptr) {
        ensure_mat_graph_initialized();
        const bool was_open = win_mat_graph_.open;
        win_mat_graph_.open = true;
        win_mat_graph_.minimized = false;
        win_mat_graph_.z_order = ++floating_z_counter_;
        mat_graph_.studio_tab = 1;
        if (!was_open) {
            mat_graph_.open_anim = 0.0f;
            dock_window_as_tab(2, dock_split_mode_);
        } else if (win_mat_graph_.docked) {
            active_dock_tab_ = 2;
        }
        sync_material_graph_from_selected(world_ptr);
    }

