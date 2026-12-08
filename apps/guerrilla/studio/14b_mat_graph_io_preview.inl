    void load_material_graph_file_internal(const std::filesystem::path& abs_path, bool toast_msg = true) {
        mat_graph_.file_path = abs_path;
        mat_graph_.name = abs_path.stem().string();
        if (mat_graph_.name.ends_with(".nova.mat")) {
            mat_graph_.name.resize(mat_graph_.name.size() - 9);
        }

        std::ifstream f(abs_path, std::ios::binary);
        if (f) {
            std::string txt((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            auto parse_float = [&](std::string_view key, f32& out) {
                const std::string pat = "\"" + std::string(key) + "\"";
                const usize pos = txt.find(pat);
                if (pos == std::string::npos) return;
                const usize col = txt.find(':', pos + pat.size());
                if (col == std::string::npos) return;
                const char* s = txt.c_str() + col + 1;
                char* endp = nullptr;
                const f32 v = std::strtof(s, &endp);
                if (endp != s) out = v;
            };
            auto parse_vec3 = [&](std::string_view key, Vec3& out) {
                const std::string pat = "\"" + std::string(key) + "\"";
                const usize pos = txt.find(pat);
                if (pos == std::string::npos) return;
                const usize lb = txt.find('[', pos + pat.size());
                if (lb == std::string::npos) return;
                const char* p = txt.c_str() + lb + 1;
                char* e1 = nullptr; f32 x = std::strtof(p, &e1); if (e1 == p) return;
                const char* p2 = std::strchr(e1, ','); if (!p2) return;
                char* e2 = nullptr; f32 y = std::strtof(p2 + 1, &e2); if (e2 == p2 + 1) return;
                const char* p3 = std::strchr(e2, ','); if (!p3) return;
                char* e3 = nullptr; f32 z = std::strtof(p3 + 1, &e3); if (e3 == p3 + 1) return;
                out = {std::clamp(x, 0.0f, 1.0f), std::clamp(y, 0.0f, 1.0f), std::clamp(z, 0.0f, 1.0f)};
            };
            auto parse_str_after = [&](usize from, std::string_view key, std::string& out) {
                const std::string pat = "\"" + std::string(key) + "\"";
                const usize pos = txt.find(pat, from);
                if (pos == std::string::npos) return;
                const usize col = txt.find(':', pos + pat.size());
                if (col == std::string::npos) return;
                const usize q1 = txt.find('"', col + 1);
                if (q1 == std::string::npos) return;
                const usize q2 = txt.find('"', q1 + 1);
                if (q2 == std::string::npos) return;
                out = txt.substr(q1 + 1, q2 - q1 - 1);
            };
            mat_graph_.transmission = 0.0f;
            mat_graph_.ior = 1.50f;
            mat_graph_.emissive = {0.0f, 0.0f, 0.0f};
            auto parse_emissive = [&](std::string_view key, Vec3& out) {
                const std::string pat = "\"" + std::string(key) + "\"";
                const usize pos = txt.find(pat);
                if (pos == std::string::npos) return;
                const usize lb = txt.find('[', pos + pat.size());
                if (lb == std::string::npos) return;
                const char* p = txt.c_str() + lb + 1;
                char* e1 = nullptr; f32 x = std::strtof(p, &e1); if (e1 == p) return;
                const char* p2 = std::strchr(e1, ','); if (!p2) return;
                char* e2 = nullptr; f32 y = std::strtof(p2 + 1, &e2); if (e2 == p2 + 1) return;
                const char* p3 = std::strchr(e2, ','); if (!p3) return;
                char* e3 = nullptr; f32 z = std::strtof(p3 + 1, &e3); if (e3 == p3 + 1) return;
                out = {std::clamp(x, 0.0f, 64.0f), std::clamp(y, 0.0f, 64.0f), std::clamp(z, 0.0f, 64.0f)};
            };
            parse_vec3("albedo", mat_graph_.albedo);
            parse_emissive("emissive", mat_graph_.emissive);
            parse_float("metallic", mat_graph_.metallic);
            parse_float("roughness", mat_graph_.roughness);
            parse_float("normal_scale", mat_graph_.normal_scale);
            parse_float("ao_strength", mat_graph_.ao_strength);
            parse_float("pom_depth", mat_graph_.pom_depth);
            parse_float("uv_tile", mat_graph_.uv_tile);
            parse_float("transmission", mat_graph_.transmission);
            parse_float("ior", mat_graph_.ior);

            bool any_tex_loaded = false;
            const usize tex_pos = txt.find("\"textures\"");
            if (tex_pos != std::string::npos) {
                constexpr std::array<std::string_view, 5> kTexKeys = {"albedo", "normal", "roughness", "metallic", "ao"};
                for (usize ti = 0; ti < 5; ++ti) {
                    mat_graph_.tex_rel[ti].clear();
                    mat_graph_.tex_img[ti] = {};
                    parse_str_after(tex_pos, kTexKeys[ti], mat_graph_.tex_rel[ti]);
                    if (!mat_graph_.tex_rel[ti].empty()) {
                        const auto full = asset_vfs_.root() / std::filesystem::path(mat_graph_.tex_rel[ti]);
                        if (renderer::load_image_file(full.string(), mat_graph_.tex_img[ti])) {
                            any_tex_loaded = true;
                        }
                    }
                }
            }
            if (!any_tex_loaded) {
                const auto sibling_glb = find_sibling_glb_for_material(abs_path);
                if (!sibling_glb.empty()) {
                    const auto tex_dir = abs_path.parent_path().parent_path() / "Textures";
                    if (extract_glb_material_into_graph(sibling_glb, tex_dir)) {
                        save_material_graph_json();
                        if (toast_msg) toast("Extracted real PBR textures from " + sibling_glb.filename().string() + "!");
                        return;
                    }
                }
            }
            rebuild_nodes_from_mat_graph();
        }
        mat_graph_.preview_dirty = true;
        if (toast_msg) toast("Opened Material Graph: " + mat_graph_.name);
    }

    void open_material_graph_file(const std::filesystem::path& abs_path) {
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
        snapshot_vp_sync_baseline();
        load_material_graph_file_internal(abs_path, /*toast_msg=*/true);
    }

    Vec3 eval_mat_node(int idx, f32 u, f32 v, f32 vein, f32 crack, f32 ndv, int depth = 0, bool for_gpu_factors = false) const noexcept {
        if (idx < 0 || idx >= static_cast<int>(mat_graph_.nodes.size()) || depth > 8) {
            return {0.5f, 0.5f, 0.5f};
        }
        const auto& n = mat_graph_.nodes[static_cast<usize>(idx)];
        auto sample_img = [](const renderer::ImageData& img, f32 su, f32 sv) noexcept -> Vec3 {
            if (img.width == 0 || img.height == 0 || img.rgba.empty()) return {1.0f, 1.0f, 1.0f};
            const f32 fu = su - std::floor(su), fv = sv - std::floor(sv);
            const u32 ix = std::min(img.width - 1u, static_cast<u32>(fu * static_cast<f32>(img.width)));
            const u32 iy = std::min(img.height - 1u, static_cast<u32>(fv * static_cast<f32>(img.height)));
            const usize off = (static_cast<usize>(iy) * img.width + ix) * 4u;
            return {img.rgba[off] * (1.0f / 255.0f),
                    img.rgba[off + 1u] * (1.0f / 255.0f),
                    img.rgba[off + 2u] * (1.0f / 255.0f)};
        };

        switch (n.kind) {
        case MatNodeKind::TexAlbedo: {
            if (!for_gpu_factors && n.tex_slot >= 0 && n.tex_slot < 5 && !mat_graph_.tex_img[static_cast<usize>(n.tex_slot)].rgba.empty()) {
                const Vec3 ts = sample_img(mat_graph_.tex_img[static_cast<usize>(n.tex_slot)], u, v);
                return {ts.x * ts.x * n.color.x, ts.y * ts.y * n.color.y, ts.z * ts.z * n.color.z};
            }
            return n.color; // Clean solid albedo / GPU tint multiplier
        }
        case MatNodeKind::TexNormal:
            return {n.val_a, n.val_a, n.val_a};
        case MatNodeKind::TexRoughness: {
            if (!for_gpu_factors && n.tex_slot >= 0 && n.tex_slot < 5 && !mat_graph_.tex_img[static_cast<usize>(n.tex_slot)].rgba.empty()) {
                const f32 r = std::clamp(sample_img(mat_graph_.tex_img[static_cast<usize>(n.tex_slot)], u, v).y * n.val_a, 0.05f, 1.0f);
                return {r, r, r};
            }
            const f32 r = std::clamp(n.val_a, 0.04f, 1.0f);
            return {r, r, r};
        }
        case MatNodeKind::TexMetallic: {
            if (!for_gpu_factors && n.tex_slot >= 0 && n.tex_slot < 5 && !mat_graph_.tex_img[static_cast<usize>(n.tex_slot)].rgba.empty()) {
                const f32 m = std::clamp(sample_img(mat_graph_.tex_img[static_cast<usize>(n.tex_slot)], u, v).z * n.val_a, 0.0f, 1.0f);
                return {m, m, m};
            }
            return {n.val_a, n.val_a, n.val_a};
        }
        case MatNodeKind::TexAO: {
            if (!for_gpu_factors && n.tex_slot >= 0 && n.tex_slot < 5 && !mat_graph_.tex_img[static_cast<usize>(n.tex_slot)].rgba.empty()) {
                const f32 raw_ao = sample_img(mat_graph_.tex_img[static_cast<usize>(n.tex_slot)], u, v).x;
                const f32 ao = 1.0f - (1.0f - raw_ao) * std::clamp(n.val_a, 0.0f, 1.0f);
                return {ao, ao, ao};
            }
            if (for_gpu_factors) return {n.val_a, n.val_a, n.val_a};
            return {1.0f, 1.0f, 1.0f};
        }
        case MatNodeKind::ColorParam:
            return n.color;
        case MatNodeKind::ScalarParam:
            return {n.val_a, n.val_a, n.val_a};
        case MatNodeKind::Noise: {
            const f32 f = std::clamp((vein - 0.5f) * n.val_b + 0.5f, 0.0f, 1.0f);
            return {f, f, f};
        }
        case MatNodeKind::Fresnel: {
            const f32 fr = std::pow(std::clamp(1.0f - ndv, 0.0f, 1.0f), std::clamp(n.val_a, 0.5f, 8.0f));
            return {n.color.x * fr, n.color.y * fr, n.color.z * fr};
        }
        case MatNodeKind::Multiply: {
            const Vec3 a = (n.in_a >= 0) ? eval_mat_node(n.in_a, u, v, vein, crack, ndv, depth + 1, for_gpu_factors) : n.color;
            const Vec3 b = (n.in_b >= 0) ? eval_mat_node(n.in_b, u, v, vein, crack, ndv, depth + 1, for_gpu_factors) : Vec3{n.val_a, n.val_a, n.val_a};
            return {a.x * b.x, a.y * b.y, a.z * b.z};
        }
        case MatNodeKind::Lerp: {
            const Vec3 a = (n.in_a >= 0) ? eval_mat_node(n.in_a, u, v, vein, crack, ndv, depth + 1, for_gpu_factors) : Vec3{0.2f, 0.2f, 0.2f};
            const Vec3 b = (n.in_b >= 0) ? eval_mat_node(n.in_b, u, v, vein, crack, ndv, depth + 1, for_gpu_factors) : n.color;
            const f32 t = std::clamp(n.val_a, 0.0f, 1.0f);
            return a * (1.0f - t) + b * t;
        }
        case MatNodeKind::OneMinus: {
            const Vec3 a = (n.in_a >= 0) ? eval_mat_node(n.in_a, u, v, vein, crack, ndv, depth + 1, for_gpu_factors) : Vec3{n.val_a, n.val_a, n.val_a};
            return {std::clamp(1.0f - a.x, 0.04f, 1.0f), std::clamp(1.0f - a.y, 0.04f, 1.0f), std::clamp(1.0f - a.z, 0.04f, 1.0f)};
        }
        }
        return {0.5f, 0.5f, 0.5f};
    }

    void sync_graph_effective_scalars() noexcept {
        mat_graph_.albedo       = (mat_graph_.master_in[0] >= 0) ? eval_mat_node(mat_graph_.master_in[0], 0.5f, 0.5f, 0.5f, 0.0f, 0.7f, 0, true) : Vec3{0.72f, 0.74f, 0.78f};
        mat_graph_.normal_scale = (mat_graph_.master_in[1] >= 0) ? std::clamp(eval_mat_node(mat_graph_.master_in[1], 0.5f, 0.5f, 0.5f, 0.0f, 0.7f, 0, true).x, 0.0f, 2.0f) : 0.0f;
        mat_graph_.roughness    = (mat_graph_.master_in[2] >= 0) ? std::clamp(eval_mat_node(mat_graph_.master_in[2], 0.5f, 0.5f, 0.5f, 0.0f, 0.7f, 0, true).x, 0.04f, 1.0f) : 0.50f;
        mat_graph_.metallic     = (mat_graph_.master_in[3] >= 0) ? std::clamp(eval_mat_node(mat_graph_.master_in[3], 0.5f, 0.5f, 0.5f, 0.0f, 0.7f, 0, true).x, 0.0f, 1.0f) : 0.0f;
        mat_graph_.ao_strength  = (mat_graph_.master_in[4] >= 0) ? std::clamp(eval_mat_node(mat_graph_.master_in[4], 0.5f, 0.5f, 0.5f, 0.0f, 0.7f, 0, true).x, 0.0f, 1.0f) : 0.0f;
        mat_graph_.transmission = (mat_graph_.master_in[5] >= 0) ? std::clamp(eval_mat_node(mat_graph_.master_in[5], 0.5f, 0.5f, 0.5f, 0.0f, 0.7f, 0, true).x, 0.0f, 1.0f) : 0.0f;
        mat_graph_.ior          = (mat_graph_.master_in[6] >= 0) ? std::clamp(1.0f + eval_mat_node(mat_graph_.master_in[6], 0.5f, 0.5f, 0.5f, 0.0f, 0.7f, 0, true).x, 1.02f, 2.50f) : 1.50f;
        mat_graph_.emissive     = (mat_graph_.master_in[7] >= 0) ? eval_mat_node(mat_graph_.master_in[7], 0.5f, 0.5f, 0.5f, 0.0f, 0.7f, 0, true) : Vec3{0.0f, 0.0f, 0.0f};
    }

    // Uploads Material Graph's bound images (or seamless procedural maps when using Rock/Noise/TexNormal without files)
    // so both the LookDev Preview Ball AND any World mesh share the exact same live PBR maps & UV Scale/Normal Strength!
    void sync_graph_gpu_textures(renderer::WorldRenderer& world) {
        if (!mat_graph_.gpu_ball_tex_dirty) return;
        mat_graph_.gpu_ball_tex_dirty = false;

        world.retire_texture(mat_graph_.gpu_ball_albedo);
        world.retire_texture(mat_graph_.gpu_ball_normal);
        if (mat_graph_.gpu_ball_ao.valid() && mat_graph_.gpu_ball_ao.id != mat_graph_.gpu_ball_mr.id) {
            world.retire_texture(mat_graph_.gpu_ball_ao);
        }
        world.retire_texture(mat_graph_.gpu_ball_mr);
        mat_graph_.gpu_ball_albedo = {};
        mat_graph_.gpu_ball_normal = {};
        mat_graph_.gpu_ball_mr     = {};
        mat_graph_.gpu_ball_ao     = {};

        const bool has_img0 = !mat_graph_.tex_img[0].rgba.empty();
        const bool has_img1 = !mat_graph_.tex_img[1].rgba.empty();
        const bool has_img2 = !mat_graph_.tex_img[2].rgba.empty();
        const bool has_img3 = !mat_graph_.tex_img[3].rgba.empty();
        const bool has_img4 = !mat_graph_.tex_img[4].rgba.empty();

        if (has_img0) mat_graph_.gpu_ball_albedo = world.upload_texture(mat_graph_.tex_img[0], true, false);
        if (has_img1) mat_graph_.gpu_ball_normal = world.upload_texture(mat_graph_.tex_img[1], false, true);
        // glTF metallic-roughness: G = roughness, B = metallic. Separate (usually grayscale) maps are always packed:
        // uploading a lone grayscale roughness map as-is would also feed it to B and turn it into metallic.
        // A missing map stays at 255 so its factor alone decides. One packed ORM/ARM file is used as-is.
        const bool mr_same_file = has_img2 && has_img3 && mat_graph_.tex_rel[2] == mat_graph_.tex_rel[3];
        if ((has_img2 || has_img3) && !mr_same_file) {
            const u32 mw = std::max(has_img2 ? mat_graph_.tex_img[2].width : 0u, has_img3 ? mat_graph_.tex_img[3].width : 0u);
            const u32 mh = std::max(has_img2 ? mat_graph_.tex_img[2].height : 0u, has_img3 ? mat_graph_.tex_img[3].height : 0u);
            renderer::ImageData packed{mw, mh, std::vector<u8>(static_cast<usize>(mw) * mh * 4u, 255u)};
            auto sample_u8_g = [](const renderer::ImageData& im, u32 x, u32 y, u32 w, u32 h, usize ch) -> u8 {
                const u32 sx = std::min(im.width - 1u, (x * im.width) / std::max(w, 1u));
                const u32 sy = std::min(im.height - 1u, (y * im.height) / std::max(h, 1u));
                return im.rgba[(static_cast<usize>(sy) * im.width + sx) * 4u + ch];
            };
            for (u32 y = 0; y < mh; ++y) {
                for (u32 x = 0; x < mw; ++x) {
                    const usize di = (static_cast<usize>(y) * mw + x) * 4u;
                    packed.rgba[di + 0u] = 255u;
                    packed.rgba[di + 1u] = has_img2 ? sample_u8_g(mat_graph_.tex_img[2], x, y, mw, mh, 1u) : 255u;
                    packed.rgba[di + 2u] = has_img3 ? sample_u8_g(mat_graph_.tex_img[3], x, y, mw, mh, 2u) : 255u;
                    packed.rgba[di + 3u] = 255u;
                }
            }
            mat_graph_.gpu_ball_mr = world.upload_texture(packed, false, false);
        } else if (mr_same_file) {
            mat_graph_.gpu_ball_mr = world.upload_texture(mat_graph_.tex_img[2], false, false);
        }
        if (has_img4) mat_graph_.gpu_ball_ao     = world.upload_texture(mat_graph_.tex_img[4], false, false);

        // If graph uses procedural bump / detail (TexNormal or Noise wired without image files),
        // synthesize seamless 128x128 tileable procedural PBR maps so UV Scale & Normal Strength work vividly on World meshes!
        auto uses_procedural_maps = [&]() -> bool {
            if (has_img1) return false;
            const int in_n = mat_graph_.master_in[1];
            if (in_n >= 0 && in_n < static_cast<int>(mat_graph_.nodes.size())) {
                const auto nk = mat_graph_.nodes[static_cast<usize>(in_n)].kind;
                if (nk == MatNodeKind::TexNormal || nk == MatNodeKind::Noise) return true;
            }
            for (const auto& nd : mat_graph_.nodes) {
                if (nd.kind == MatNodeKind::TexNormal && mat_graph_.active_node >= 0 &&
                    &mat_graph_.nodes[static_cast<usize>(mat_graph_.active_node)] == &nd) {
                    return true;
                }
            }
            return false;
        };

        if (uses_procedural_maps()) {
            f32 noise_freq = 1.0f;
            f32 noise_contrast = 1.15f;
            for (const auto& nd : mat_graph_.nodes) {
                if (nd.kind == MatNodeKind::Noise) {
                    noise_freq = std::clamp(nd.val_a * 0.5f, 0.5f, 4.0f);
                    noise_contrast = std::clamp(nd.val_b, 0.3f, 2.5f);
                    break;
                }
            }
            constexpr u32 kS = 128u;
            std::vector<f32> hmap(static_cast<usize>(kS) * kS, 0.5f);
            renderer::ImageData nrm_img{kS, kS, std::vector<u8>(static_cast<usize>(kS) * kS * 4u, 255u)};
            renderer::ImageData alb_img{kS, kS, std::vector<u8>(static_cast<usize>(kS) * kS * 4u, 255u)};
            renderer::ImageData orm_img{kS, kS, std::vector<u8>(static_cast<usize>(kS) * kS * 4u, 255u)};

            constexpr f32 kTwoPi = 6.283185307f;
            for (u32 y = 0; y < kS; ++y) {
                const f32 v = static_cast<f32>(y) / static_cast<f32>(kS);
                const f32 ay = v * kTwoPi;
                for (u32 x = 0; x < kS; ++x) {
                    const f32 u = static_cast<f32>(x) / static_cast<f32>(kS);
                    const f32 ax = u * kTwoPi;
                    const f32 f1 = std::sin(ax * 2.0f * noise_freq + std::cos(ay * 2.0f * noise_freq) * 1.4f);
                    const f32 f2 = std::cos(ay * 4.0f * noise_freq - std::sin(ax * 3.0f * noise_freq) * 1.2f);
                    const f32 f3 = std::sin((ax + ay) * 6.0f * noise_freq) * 0.45f;
                    const f32 f4 = std::cos((ax * 2.0f - ay * 3.0f) * 5.0f * noise_freq) * 0.25f;
                    const f32 raw = 0.5f + 0.5f * std::clamp((f1 * 0.48f + f2 * 0.32f + f3 + f4) * 0.55f * noise_contrast, -1.0f, 1.0f);
                    hmap[static_cast<usize>(y) * kS + x] = raw;
                }
            }
            auto to_u8 = [](f32 x) -> u8 { return static_cast<u8>(std::clamp(std::round(x * 255.0f), 0.0f, 255.0f)); };
            for (u32 y = 0; y < kS; ++y) {
                const u32 ym = (y + kS - 1u) & (kS - 1u);
                const u32 yp = (y + 1u) & (kS - 1u);
                for (u32 x = 0; x < kS; ++x) {
                    const u32 xm = (x + kS - 1u) & (kS - 1u);
                    const u32 xp = (x + 1u) & (kS - 1u);
                    const usize idx = static_cast<usize>(y) * kS + x;
                    const usize px = idx * 4u;
                    const f32 h = hmap[idx];
                    const f32 dx = (hmap[static_cast<usize>(y) * kS + xp] - hmap[static_cast<usize>(y) * kS + xm]) * 4.5f;
                    const f32 dy = (hmap[static_cast<usize>(yp) * kS + x] - hmap[static_cast<usize>(ym) * kS + x]) * 4.5f;
                    const Vec3 nn = math::normalize(Vec3{-dx, -dy, 1.0f});
                    nrm_img.rgba[px + 0] = to_u8(nn.x * 0.5f + 0.5f);
                    nrm_img.rgba[px + 1] = to_u8(nn.y * 0.5f + 0.5f);
                    nrm_img.rgba[px + 2] = to_u8(nn.z * 0.5f + 0.5f);
                    nrm_img.rgba[px + 3] = 255u;

                    const f32 shade = 0.78f + 0.38f * h;
                    alb_img.rgba[px + 0] = to_u8(shade);
                    alb_img.rgba[px + 1] = to_u8(shade);
                    alb_img.rgba[px + 2] = to_u8(shade);
                    alb_img.rgba[px + 3] = 255u;

                    const f32 ao_v = std::clamp(0.60f + 0.40f * h, 0.35f, 1.0f);
                    const f32 rgh_v = std::clamp(0.70f + 0.55f * (1.0f - h), 0.35f, 1.0f);
                    orm_img.rgba[px + 0] = to_u8(ao_v);
                    orm_img.rgba[px + 1] = to_u8(rgh_v);
                    orm_img.rgba[px + 2] = 255u; // B=1.0 so mat.metallic scalar controls metal cleanly
                    orm_img.rgba[px + 3] = 255u;
                }
            }
            mat_graph_.gpu_ball_normal = world.upload_texture(nrm_img, false, true);
            if (!has_img0) mat_graph_.gpu_ball_albedo = world.upload_texture(alb_img, true, false);
            if (!has_img2 && !has_img3) mat_graph_.gpu_ball_mr = world.upload_texture(orm_img, false, false);
            if (!has_img4) mat_graph_.gpu_ball_ao = mat_graph_.gpu_ball_mr;
        }
    }

    void save_material_graph_json(renderer::WorldRenderer* world_ptr = nullptr) {
        sync_graph_effective_scalars();
        std::filesystem::path dst = mat_graph_.file_path;
        if (dst.empty()) {
            const std::string clean = nova::editor::AssetVfs::sanitize_filename(mat_graph_.name.empty() ? "PBR_Material" : mat_graph_.name);
            const std::filesystem::path dir = asset_vfs_.root() / "Materials";
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            dst = dir / (clean + ".nova.mat.json");
            mat_graph_.file_path = dst;
        }
        std::ostringstream f;
        f << "{\n"
          << "  \"name\": \"" << mat_graph_.name << "\",\n"
          << "  \"albedo\": [" << mat_graph_.albedo.x << ", " << mat_graph_.albedo.y << ", " << mat_graph_.albedo.z << ", 1.0],\n"
          << "  \"metallic\": " << mat_graph_.metallic << ",\n"
          << "  \"roughness\": " << mat_graph_.roughness << ",\n"
          << "  \"normal_scale\": " << mat_graph_.normal_scale << ",\n"
          << "  \"ao_strength\": " << mat_graph_.ao_strength << ",\n"
          << "  \"pom_depth\": " << mat_graph_.pom_depth << ",\n"
          << "  \"uv_tile\": " << mat_graph_.uv_tile << ",\n"
          << "  \"transmission\": " << mat_graph_.transmission << ",\n"
          << "  \"ior\": " << mat_graph_.ior << ",\n"
          << "  \"emissive\": [" << mat_graph_.emissive.x << ", " << mat_graph_.emissive.y << ", " << mat_graph_.emissive.z << "],\n"
          << "  \"textures\": {\n"
          << "    \"albedo\": \"" << mat_graph_.tex_rel[0] << "\",\n"
          << "    \"normal\": \"" << mat_graph_.tex_rel[1] << "\",\n"
          << "    \"roughness\": \"" << mat_graph_.tex_rel[2] << "\",\n"
          << "    \"metallic\": \"" << mat_graph_.tex_rel[3] << "\",\n"
          << "    \"ao\": \"" << mat_graph_.tex_rel[4] << "\"\n"
          << "  }\n"
          << "}\n";
        if (!core::write_file_atomic(dst, f.str())) { toast("Failed to save material JSON!"); return; }
        if (world_ptr) {
            std::string rel_p;
            f32 pom_v = 0.0f, uvt_v = 1.0f, tr_v = 0.0f;
            (void)load_or_update_material_asset(dst, *world_ptr, rel_p, pom_v, uvt_v, tr_v);
        }
        asset_vfs_.rescan_now();
        toast("Saved Material: " + dst.filename().string());
    }

    // ---- External texture maps -> Material Studio ----
    // Map type from the file name, the way texture packs name them (Poly Haven, ambientCG, Quixel, Substance ...):
    // 0 albedo, 1 normal, 2 roughness, 3 metallic, 4 AO, 5 packed ORM/ARM (R = AO, G = roughness, B = metallic),
    // -1 unknown (height, emissive, opacity ... are not graph slots).
    [[nodiscard]] static int mat_tex_role_from_name(const std::filesystem::path& p) {
        std::string s = p.stem().string();
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        std::vector<std::string> tok;
        std::string cur;
        for (char c : s) {
            if (std::isalnum(static_cast<unsigned char>(c))) cur += c;
            else if (!cur.empty()) { tok.push_back(cur); cur.clear(); }
        }
        if (!cur.empty()) tok.push_back(cur);
        // Trailing resolution / format tags ("2k", "4096", "png") are not part of the map name.
        auto is_tag = [](const std::string& t) {
            if (t == "png" || t == "jpg" || t == "jpeg" || t == "tga") return true;
            usize d = 0;
            while (d < t.size() && std::isdigit(static_cast<unsigned char>(t[d]))) ++d;
            return d > 0 && (d == t.size() || (d + 1 == t.size() && t[d] == 'k'));
        };
        while (tok.size() > 1 && is_tag(tok.back())) tok.pop_back();
        auto has = [&](std::initializer_list<const char*> keys) {
            for (const std::string& t : tok)
                for (const char* k : keys)
                    if (t == k) return true;
            return false;
        };
        auto last_is = [&](std::initializer_list<const char*> keys) {
            if (tok.size() < 2) return false; // a single short word is a name, not a suffix
            for (const char* k : keys)
                if (tok.back() == k) return true;
            return false;
        };
        if (has({"orm", "arm", "occlusionroughnessmetallic", "aorm"})) return 5;
        if (has({"normal", "normals", "normalgl", "normaldx", "nrm", "nor", "norm", "nmap", "normalmap"}) || last_is({"n"})) return 1;
        if (has({"roughness", "rough", "rgh"}) || last_is({"r"})) return 2;
        if (has({"ao", "occlusion", "ambientocclusion", "ambient", "occ"})) return 4;
        if (has({"height", "displacement", "disp", "bump", "emissive", "emission", "opacity", "alpha", "mask",
                 "specular", "spec", "gloss", "glossiness", "cavity", "translucency"})) return -1;
        if (has({"albedo", "basecolor", "base", "color", "colour", "diffuse", "diff", "col", "basemap"}) || last_is({"d", "c"})) return 0;
        // "metal" is also a common material NAME (metal_plate_diff), so the short forms only count as the suffix.
        if (has({"metallic", "metalness"}) || last_is({"metal", "mtl", "met", "m"})) return 3;
        return -1;
    }

    // The texture node of `slot` (created and wired to the PBR master input when missing). -1 if the graph is full.
    int ensure_mat_texture_node(int slot) {
        static constexpr const char* kTitles[5] = {"Texture (Albedo)", "Texture (Normal)", "Texture (Roughness)",
                                                   "Texture (Metallic)", "Texture (AO)"};
        static constexpr MatNodeKind kKinds[5] = {MatNodeKind::TexAlbedo, MatNodeKind::TexNormal, MatNodeKind::TexRoughness,
                                                  MatNodeKind::TexMetallic, MatNodeKind::TexAO};
        int idx = -1;
        for (usize i = 0; i < mat_graph_.nodes.size(); ++i) {
            if (mat_graph_.nodes[i].tex_slot == slot) { idx = static_cast<int>(i); break; }
        }
        if (idx < 0) {
            if (mat_graph_.nodes.size() >= 14u) return -1;
            MatNode nn{};
            nn.id = mat_graph_.next_node_id++;
            nn.kind = kKinds[slot];
            nn.title = kTitles[slot];
            nn.x = 16.0f;
            nn.y = 14.0f + static_cast<f32>(slot) * 70.0f;
            nn.color = slot == 0 ? Vec3{1.0f, 1.0f, 1.0f} : Vec3{0.62f, 0.66f, 0.92f};
            nn.val_a = 1.0f; // map multiplier / normal strength / AO strength
            nn.val_b = 1.0f;
            nn.tex_slot = slot;
            mat_graph_.nodes.push_back(std::move(nn));
            idx = static_cast<int>(mat_graph_.nodes.size()) - 1;
        }
        // A freshly loaded map should be used: wire it, replacing a constant (scalar / color) on that input.
        mat_graph_.master_in[static_cast<usize>(slot)] = idx;
        mat_graph_.active_node = idx;
        return idx;
    }

    // Loads image files as texture maps of the graph. `forced_slot` (0..4) applies to a single file (picked on a node
    // or dropped onto one); otherwise each file's role comes from its name (unknown with a single file -> albedo).
    // Returns the number of maps linked.
    int import_textures_into_graph(const std::vector<std::filesystem::path>& files, int forced_slot,
                                   renderer::WorldRenderer& world) {
        static constexpr const char* kNames[6] = {"Albedo", "Normal", "Roughness", "Metallic", "AO", "ORM"};
        ensure_vfs_initialized();
        int linked = 0;
        std::string names, skipped;
        for (const std::filesystem::path& src : files) {
            int role = (forced_slot >= 0 && files.size() == 1u) ? forced_slot : mat_tex_role_from_name(src);
            if (role < 0 && files.size() == 1u) role = 0;
            if (role < 0) {
                skipped += (skipped.empty() ? "" : ", ") + src.filename().string();
                continue;
            }
            const std::array<std::filesystem::path, 1> one{src};
            const auto imp = asset_vfs_.import_files_into("Textures", one, false);
            const std::filesystem::path chosen = !imp.empty() ? imp.front() : src;
            const std::filesystem::path full = chosen.is_absolute() ? chosen : (asset_vfs_.root() / chosen);
            renderer::ImageData img;
            if (!renderer::load_image_file(full.string(), img) || img.rgba.empty()) {
                skipped += (skipped.empty() ? "" : ", ") + src.filename().string() + " (unreadable)";
                continue;
            }
            std::error_code ec;
            const std::string rel = nova::editor::AssetVfs::normalize_rel(std::filesystem::relative(full, asset_vfs_.root(), ec));
            const int first = role == 5 ? 2 : role, last = role == 5 ? 4 : role;
            for (int s = first; s <= last; ++s) {
                if (ensure_mat_texture_node(s) < 0) continue;
                mat_graph_.tex_rel[static_cast<usize>(s)] = rel;
                mat_graph_.tex_img[static_cast<usize>(s)] = img;
            }
            if (role == 0 && mat_graph_.live_sync && selected >= 0) {
                (void)apply_texture_file_to_entity(full, selected, world);
            }
            names += (names.empty() ? "" : ", ") + std::string(kNames[role]);
            ++linked;
        }
        if (linked > 0) {
            mat_graph_.tex_thumb_dirty = true;
            mat_graph_.gpu_ball_tex_dirty = true;
            mat_graph_.preview_dirty = true;
            toast(std::format("Linked {} map(s): {}{}", linked, names,
                              mat_graph_.live_sync && linked > 0 ? " - press Apply to use them in the scene" : ""));
        }
        if (!skipped.empty()) {
            toast("Not a material map (height / emissive / ...): " + skipped);
        }
        return linked;
    }

    void apply_material_graph_to_selected(renderer::WorldRenderer& world, bool force_selected = false) {
        sync_graph_effective_scalars();
        sync_graph_gpu_textures(world);
        const bool is_glass = (mat_graph_.transmission > 0.05f);
        const f32 glass_alpha = is_glass ? std::clamp(1.0f - mat_graph_.transmission * 0.82f, 0.12f, 1.0f) : 1.0f;

        const bool clear_unused_slots = !mat_graph_.has_loaded_model && mat_graph_.file_path.empty();
        auto fill_mat = [&](renderer::PbrMaterial& mat) {
            if (mat_graph_.gpu_ball_albedo.valid() || clear_unused_slots) mat.base_color = mat_graph_.gpu_ball_albedo;
            if (mat_graph_.gpu_ball_normal.valid() || clear_unused_slots) mat.normal = mat_graph_.gpu_ball_normal;
            if (mat_graph_.gpu_ball_mr.valid()     || clear_unused_slots) mat.metallic_roughness = mat_graph_.gpu_ball_mr;
            if (mat_graph_.gpu_ball_ao.valid()     || clear_unused_slots) mat.occlusion = mat_graph_.gpu_ball_ao;
            mat.base_color_factor = {mat_graph_.albedo.x, mat_graph_.albedo.y, mat_graph_.albedo.z, glass_alpha};
            mat.roughness = mat_graph_.roughness;
            mat.metallic  = mat_graph_.metallic;
            mat.normal_scale = mat_graph_.normal_scale;
            mat.occlusion_strength = mat_graph_.ao_strength;
            mat.transmission_factor = mat_graph_.transmission;
            mat.ior = mat_graph_.ior;
            mat.clearcoat_factor = mat_graph_.clearcoat;
            mat.emissive_factor = mat_graph_.emissive;
            mat.alpha_blend = is_glass;
        };

        auto cache_updated_mat = [&](renderer::MaterialId mid) {
            if (!mid.valid()) return;
            auto& cm = mat_cpu_maps_cache_[mid.id];
            cm.name = mat_graph_.name;
            cm.tex_rel = mat_graph_.tex_rel;
            cm.tex_img = mat_graph_.tex_img;
        };
        auto patch_mat = [&](renderer::MaterialId mid) -> bool {
            if (!mid.valid()) return false;
            const auto* mat_ptr = world.get_material(mid);
            if (!mat_ptr) return false;
            renderer::PbrMaterial mat = *mat_ptr;
            fill_mat(mat);
            world.update_material(mid, mat);
            cache_updated_mat(mid);
            return true;
        };

        auto apply_one = [&](CraftEntity& ent, int slot_idx = -1) {
            ent.pom_depth = (mat_graph_.master_in[4] >= 0) ? mat_graph_.pom_depth : 0.0f;
            ent.uv_tile   = {mat_graph_.uv_tile, mat_graph_.uv_tile};
            if (ent.kind == EntityKind::Terrain) ent.terrain->alpine_shader = false;
            if (!mat_graph_.file_path.empty()) {
                std::error_code ec;
                const auto rel = std::filesystem::relative(mat_graph_.file_path, asset_vfs_.root(), ec);
                if (!ec && !rel.empty()) ent.material_path = rel.generic_string();
            }
            bool patched_any = false;
            // 1. VGEO / Nanite multi-slice GPU materials (used by imported .glb/.gltf models!)
            if (ent.vgeo.valid()) {
                const auto smats = world.vgeo_slice_materials(ent.vgeo);
                if (slot_idx >= 0 && static_cast<usize>(slot_idx) < smats.size()) {
                    patched_any |= patch_mat(smats[static_cast<usize>(slot_idx)]);
                } else {
                    for (const auto& sm : smats) patched_any |= patch_mat(sm);
                }
            }
            // 2. PolyMesh multi-slot materials (e.g. Editable Poly / SGB)
            if (!ent.poly_slot_materials.empty()) {
                if (slot_idx >= 0 && static_cast<usize>(slot_idx) < ent.poly_slot_materials.size()) {
                    patched_any |= patch_mat(ent.poly_slot_materials[static_cast<usize>(slot_idx)]);
                } else {
                    for (const auto& pm : ent.poly_slot_materials) patched_any |= patch_mat(pm);
                }
            }
            // 3. Direct single material on the entity
            if (patch_mat(ent.material)) {
                patched_any = true;
            } else if (!patched_any) {
                renderer::PbrMaterial mat{};
                fill_mat(mat);
                ent.material = world.add_material(mat);
                cache_updated_mat(ent.material);
            }
        };

        auto lower_str = [](std::string s) {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };

        // Match scene entities by open Content Browser 3D asset (e.g. Studio_Cyclorama.glb -> all instances in scene!)
        int matched_by_asset = 0;
        if (mat_graph_.has_loaded_model && !mat_graph_.model_path.empty()) {
            const std::string target_file = lower_str(mat_graph_.model_path.filename().string());
            const int slot = mat_graph_.model_selected_mat;
            for (auto& ent : entities) {
                if (ent.source_path.empty()) continue;
                const std::string ent_file = lower_str(std::filesystem::path(ent.source_path).filename().string());
                if (ent_file == target_file) {
                    apply_one(ent, slot);
                    ++matched_by_asset;
                }
            }
        }
        // Match scene entities referencing the same .nova.mat.json material asset
        if (!mat_graph_.file_path.empty()) {
            const std::string target_mat = lower_str(mat_graph_.file_path.filename().string());
            for (auto& ent : entities) {
                if (ent.material_path.empty()) continue;
                const std::string ent_mat = lower_str(std::filesystem::path(ent.material_path).filename().string());
                if (ent_mat == target_mat) {
                    apply_one(ent, -1);
                    ++matched_by_asset;
                }
            }
        }

        // Also apply to the currently selected viewport entity (+ multi-selection + group siblings)
        if (force_selected || matched_by_asset == 0) {
            const int sel_slot = (mat_graph_.has_loaded_model && mat_graph_.model_selected_mat >= 0)
                                     ? mat_graph_.model_selected_mat : -1;
            if (!multi_selected_.empty()) {
                for (int idx : multi_selected_) {
                    if (idx >= 0 && idx < static_cast<int>(entities.size())) {
                        apply_one(entities[static_cast<usize>(idx)], sel_slot);
                    }
                }
            } else if (selected >= 0 && selected < static_cast<int>(entities.size())) {
                const u32 sel_grp = entities[static_cast<usize>(selected)].group_id;
                apply_one(entities[static_cast<usize>(selected)], sel_slot);
                if (sel_grp != 0u) {
                    for (usize i = 0; i < entities.size(); ++i) {
                        if (static_cast<int>(i) != selected && entities[i].group_id == sel_grp) {
                            apply_one(entities[i], sel_slot);
                        }
                    }
                }
            }
        }
        snapshot_vp_sync_baseline();
        scene_dirty = true;
    }

    // Smooth UV Sphere with exact tangent frames for razor-sharp 512x512 GPU LookDev Material Ball!
    static renderer::MeshData make_lookdev_uv_sphere(u32 segs = 48u, u32 rings = 32u) {
        renderer::MeshData md;
        md.vertices.reserve((rings + 1u) * (segs + 1u));
        md.indices.reserve(rings * segs * 6u);
        for (u32 y = 0; y <= rings; ++y) {
            const f32 v = static_cast<f32>(y) / static_cast<f32>(rings);
            const f32 theta = v * 3.14159265359f;
            const f32 st = std::sin(theta), ct = std::cos(theta);
            for (u32 x = 0; x <= segs; ++x) {
                const f32 u = static_cast<f32>(x) / static_cast<f32>(segs);
                const f32 phi = u * 6.28318530718f;
                const f32 sp = std::sin(phi), cp = std::cos(phi);
                renderer::Vertex vt{};
                vt.position = {st * cp, ct, st * sp};
                vt.normal   = vt.position;
                vt.color    = {1.0f, 1.0f, 1.0f, 0.0f};
                vt.uv       = {u, v};
                vt.tangent  = {-sp, 0.0f, cp, 1.0f};
                md.vertices.push_back(vt);
            }
        }
        for (u32 y = 0; y < rings; ++y) {
            for (u32 x = 0; x < segs; ++x) {
                const u32 i0 = y * (segs + 1u) + x;
                const u32 i1 = i0 + 1u;
                const u32 i2 = i0 + (segs + 1u);
                const u32 i3 = i2 + 1u;
                md.indices.push_back(i0); md.indices.push_back(i2); md.indices.push_back(i1);
                md.indices.push_back(i1); md.indices.push_back(i2); md.indices.push_back(i3);
            }
        }
        return md;
    }

    // Progressive Time-Budgeted GPU Preview Streamer (<= 3.0 ms/frame -> ZERO main-thread freeze & ZERO audio stutter!)
    void ensure_gpu_model_preview_uploaded(renderer::WorldRenderer& world) {
        if (!mat_graph_.has_loaded_model || mat_graph_.gpu_model_uploaded) return;
        const auto& mdl = mat_graph_.loaded_model;
        const auto t0 = std::chrono::steady_clock::now();
        constexpr f64 kBudgetMs = 3.0;
        auto over_budget = [&]() noexcept {
            return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count() >= kBudgetMs;
        };

        // First frame initialization (0.05 ms)
        if (mat_graph_.gpu_stream_mats.empty() && mat_graph_.gpu_model_meshes.empty()) {
            const Vec3 ctr = (mdl.bounds_min + mdl.bounds_max) * 0.5f;
            const Vec3 ext = mdl.bounds_max - mdl.bounds_min;
            const f32 radius = std::max(0.001f, 0.5f * std::sqrt(ext.x * ext.x + ext.y * ext.y + ext.z * ext.z));
            const f32 s = 1.0f / radius;
            mat_graph_.gpu_model_norm_xf = math::scale({s, s, s}) * math::translate(-ctr);

            mat_graph_.gpu_stream_srgb.assign(mdl.images.size(), {});
            mat_graph_.gpu_stream_lin.assign(mdl.images.size(), {});
            mat_graph_.gpu_stream_nrm.assign(mdl.images.size(), {});
            mat_graph_.gpu_stream_mats.assign(mdl.materials.size(), {});
            mat_graph_.gpu_model_meshes.assign(mdl.primitives.size(), {});
            mat_graph_.gpu_model_mats.assign(mdl.primitives.size(), {});
            mat_graph_.gpu_stream_mat_idx = 0u;
            mat_graph_.gpu_stream_prim_idx = 0u;
            mat_graph_.gpu_stream_is_animated = !mdl.animations.empty();
            if (mat_graph_.gpu_stream_is_animated) {
                mat_graph_.gpu_skin_scratch.resize(mdl.primitives.size());
            } else {
                mat_graph_.gpu_skin_scratch.clear();
            }

            std::vector<renderer::NodeTransform> pose = renderer::rest_pose(mdl);
            if (mat_graph_.model_anim_idx >= 0 && static_cast<usize>(mat_graph_.model_anim_idx) < mdl.animations.size()) {
                renderer::sample_clip(mdl.animations[static_cast<usize>(mat_graph_.model_anim_idx)], mat_graph_.model_anim_time, pose);
            }
            renderer::node_world_matrices(mdl, pose, mat_graph_.gpu_stream_rest_worlds);
        }

        world.begin_upload_batch();

        // Phase A: Stream Materials + Textures incrementally under 3.0 ms/frame!
        auto upload_tex = [&](i32 idx, bool is_srgb, bool is_norm) -> rhi::TextureHandle {
            if (idx < 0 || static_cast<usize>(idx) >= mdl.images.size()) return {};
            auto& cache = is_srgb ? mat_graph_.gpu_stream_srgb : (is_norm ? mat_graph_.gpu_stream_nrm : mat_graph_.gpu_stream_lin);
            if (!cache[static_cast<usize>(idx)].valid() && !mdl.images[static_cast<usize>(idx)].rgba.empty()) {
                cache[static_cast<usize>(idx)] = world.upload_texture(mdl.images[static_cast<usize>(idx)], is_srgb, is_norm);
            }
            return cache[static_cast<usize>(idx)];
        };
        while (mat_graph_.gpu_stream_mat_idx < mdl.materials.size()) {
            const usize mi = mat_graph_.gpu_stream_mat_idx++;
            const auto& src = mdl.materials[mi];
            renderer::PbrMaterial m{};
            m.base_color = upload_tex(src.base_color_image, true, false);
            m.metallic_roughness = upload_tex(src.metallic_roughness_image, false, false);
            m.normal = upload_tex(src.normal_image, false, true);
            m.occlusion = upload_tex(src.occlusion_image, false, false);
            m.emissive = upload_tex(src.emissive_image, true, false);
            m.base_color_factor = src.base_color_factor;
            m.metallic = renderer::effective_metallic_factor(src, mdl.images); // 100%-metal map guard
            m.roughness = src.roughness_factor;
            m.emissive_factor = src.emissive_factor;
            m.normal_scale = src.normal_scale;
            m.occlusion_strength = src.occlusion_strength;
            m.ior = src.ior;
            m.specular_factor = src.specular_factor;
            m.clearcoat_factor = src.clearcoat_factor;
            m.clearcoat_roughness = src.clearcoat_roughness;
            m.transmission_factor = src.transmission_factor;
            m.attenuation_color = src.attenuation_color;      // KHR_materials_volume
            m.attenuation_distance = src.attenuation_distance;
            m.thin_walled = src.thin_walled;
            m.alpha_blend = (src.alpha_mode == renderer::AlphaMode::Blend) || (src.transmission_factor > 0.05f);
            m.alpha_cutoff = (!m.alpha_blend && src.alpha_mode == renderer::AlphaMode::Mask) ? std::max(src.alpha_cutoff, 1e-3f) : 0.0f;
            m.double_sided = src.double_sided || m.alpha_blend;
            mat_graph_.gpu_stream_mats[mi] = world.add_material(m);
            if (over_budget()) {
                world.end_upload_batch();
                return;
            }
        }

        // Phase B: Stream Meshes incrementally under 3.0 ms/frame!
        // Static models use ultra-fast 1x DEVICE_LOCAL upload_preview_static (NO BLAS, NO LOD, NO 3x dynamic copies!).
        // Animated models use upload_dynamic so live skeletal animations play at 60-240 FPS!
        while (mat_graph_.gpu_stream_prim_idx < mdl.primitives.size()) {
            const usize pi = mat_graph_.gpu_stream_prim_idx++;
            const auto& prim = mdl.primitives[pi];
            if (!prim.mesh.vertices.empty() && !prim.mesh.indices.empty()) {
                if (mat_graph_.gpu_stream_is_animated) {
                    renderer::MeshData md = prim.mesh;
                    renderer::skin_primitive(mdl, prim, mat_graph_.gpu_stream_rest_worlds, mat_graph_.gpu_skin_scratch[pi]);
                    if (mat_graph_.gpu_skin_scratch[pi].size() == md.vertices.size()) {
                        md.vertices = mat_graph_.gpu_skin_scratch[pi];
                    }
                    mat_graph_.gpu_model_meshes[pi] = world.upload_dynamic(md);
                } else {
                    // Static mesh: ZERO CPU vertex copy & ZERO CPU loop! Node transform is applied on GPU!
                    mat_graph_.gpu_model_meshes[pi] = world.upload_preview_static(prim.mesh);
                }
                const i32 mi = prim.material;
                mat_graph_.gpu_model_mats[pi] = (mi >= 0 && static_cast<usize>(mi) < mat_graph_.gpu_stream_mats.size())
                                                    ? mat_graph_.gpu_stream_mats[static_cast<usize>(mi)]
                                                    : renderer::MaterialId{};
            }
            if (over_budget()) {
                world.end_upload_batch();
                return;
            }
        }

        world.end_upload_batch();
        mat_graph_.gpu_model_uploaded = true;
        mat_graph_.gpu_anim_dirty = false;
    }

    // Evaluates skeletal animation pose and updates dynamic GPU vertex buffers at full 60-240 FPS!
    void update_gpu_model_preview_skinning(renderer::WorldRenderer& world) {
        if (!mat_graph_.has_loaded_model || !mat_graph_.gpu_model_uploaded || !mat_graph_.gpu_stream_is_animated || !mat_graph_.gpu_anim_dirty) return;
        const auto& mdl = mat_graph_.loaded_model;
        std::vector<renderer::NodeTransform> pose = renderer::rest_pose(mdl);
        if (mat_graph_.model_anim_idx >= 0 && static_cast<usize>(mat_graph_.model_anim_idx) < mdl.animations.size()) {
            renderer::sample_clip(mdl.animations[static_cast<usize>(mat_graph_.model_anim_idx)], mat_graph_.model_anim_time, pose);
        }
        std::vector<Mat4> worlds;
        renderer::node_world_matrices(mdl, pose, worlds);
        const usize n = std::min(mdl.primitives.size(), mat_graph_.gpu_model_meshes.size());
        for (usize pi = 0; pi < n; ++pi) {
            if (mat_graph_.gpu_model_meshes[pi].id == 0) continue;
            renderer::skin_primitive(mdl, mdl.primitives[pi], worlds, mat_graph_.gpu_skin_scratch[pi]);
            if (!mat_graph_.gpu_skin_scratch[pi].empty()) {
                world.update_vertices(mat_graph_.gpu_model_meshes[pi], mat_graph_.gpu_skin_scratch[pi]);
            }
        }
        mat_graph_.gpu_anim_dirty = false;
    }

    // Syncs the Material Graph's live PBR/Glass/Emissive/Textures onto the 512x512 GPU LookDev Preview Ball!
    rhi::TextureHandle queue_gpu_material_ball_preview(renderer::WorldRenderer& world) {
        sync_graph_effective_scalars();
        if (mat_graph_.gpu_ball_mesh.id == 0) {
            mat_graph_.gpu_ball_mesh = world.upload(make_lookdev_uv_sphere(48u, 32u));
        }
        sync_graph_gpu_textures(world);
        renderer::PbrMaterial bm{};
        bm.base_color = mat_graph_.gpu_ball_albedo;
        bm.normal = mat_graph_.gpu_ball_normal;
        bm.metallic_roughness = mat_graph_.gpu_ball_mr;
        bm.occlusion = mat_graph_.gpu_ball_ao;
        bm.base_color_factor = {mat_graph_.albedo.x, mat_graph_.albedo.y, mat_graph_.albedo.z, 1.0f};
        bm.roughness = mat_graph_.roughness;
        bm.metallic = mat_graph_.metallic;
        bm.normal_scale = (mat_graph_.master_in[1] >= 0) ? mat_graph_.normal_scale : 0.0f;
        bm.occlusion_strength = (mat_graph_.master_in[4] >= 0) ? mat_graph_.ao_strength : 0.0f;
        bm.transmission_factor = mat_graph_.transmission;
        bm.ior = mat_graph_.ior;
        bm.clearcoat_factor = mat_graph_.clearcoat;
        bm.emissive_factor = mat_graph_.emissive;
        bm.alpha_blend = (mat_graph_.transmission > 0.05f);
        if (!mat_graph_.gpu_ball_mat.valid()) {
            mat_graph_.gpu_ball_mat = world.add_material(bm);
        } else {
            world.update_material(mat_graph_.gpu_ball_mat, bm);
        }

        renderer::WorldRenderer::StudioPreviewDesc desc;
        desc.slot = 1u;
        desc.width = 512u;
        desc.height = 512u;
        desc.fov_y = 0.62f;
        desc.transparent_bg = true;
        desc.wireframe = false;
        const f32 dist = 3.25f;
        const f32 cy = std::cos(mat_graph_.sphere_yaw), sy = std::sin(mat_graph_.sphere_yaw);
        const f32 cp = std::cos(mat_graph_.sphere_pitch), sp = std::sin(mat_graph_.sphere_pitch);
        desc.camera_pos = {dist * cp * sy, dist * sp, dist * cp * cy};
        desc.camera_target = {0.0f, 0.0f, 0.0f};
        renderer::WorldRenderer::StudioPreviewItem item;
        item.mesh = mat_graph_.gpu_ball_mesh;
        item.material = mat_graph_.gpu_ball_mat;
        item.transform = Mat4::identity();
        item.uv_tile = mat_graph_.uv_tile;
        desc.items.push_back(item);
        return world.queue_studio_preview(std::move(desc));
    }

    // Zero-Stall HD 160x160 Studio Preview Ball (4-frame ring texture -> ZERO dev.wait_idle() stalls, ~0.55 ms!)
    void rebuild_mat_preview_sphere(rhi::Device& dev) {
        const auto t0 = std::chrono::steady_clock::now();
        constexpr u32 kS = 160u;
        std::vector<u8> rgba(static_cast<usize>(kS) * kS * 4u, 0u);

        const f32 cy = std::cos(mat_graph_.sphere_yaw),   sy = std::sin(mat_graph_.sphere_yaw);
        const f32 cp = std::cos(mat_graph_.sphere_pitch), sp = std::sin(mat_graph_.sphere_pitch);
        const Vec3 key_l = math::normalize(Vec3{0.56f, 0.66f, 0.50f});
        const Vec3 fill_l = math::normalize(Vec3{-0.72f, 0.25f, 0.64f});
        const Vec3 rim_l = math::normalize(Vec3{-0.45f, 0.55f, -0.70f});
        const Vec3 view_v{0.0f, 0.0f, 1.0f};

        auto proc_vein = [](f32 x, f32 y, f32 z) noexcept -> f32 {
            const f32 n1 = std::sin(x * 7.2f + std::cos(y * 5.8f + z * 6.4f) * 1.9f);
            const f32 n2 = std::cos(y * 11.4f - std::sin(x * 9.3f - z * 8.1f) * 1.6f);
            const f32 n3 = std::sin((x + y - z) * 18.0f) * 0.35f;
            return 0.5f + 0.5f * std::clamp(n1 * 0.52f + n2 * 0.36f + n3 * 0.25f, -1.0f, 1.0f);
        };
        auto sample_nrm_img = [](const renderer::ImageData& img, f32 u, f32 v) noexcept -> Vec3 {
            if (img.width == 0 || img.height == 0 || img.rgba.empty()) return {0.5f, 0.5f, 1.0f};
            const f32 fu = u - std::floor(u), fv = v - std::floor(v);
            const u32 ix = std::min(img.width - 1u, static_cast<u32>(fu * static_cast<f32>(img.width)));
            const u32 iy = std::min(img.height - 1u, static_cast<u32>(fv * static_cast<f32>(img.height)));
            const usize off = (static_cast<usize>(iy) * img.width + ix) * 4u;
            return {img.rgba[off] * (1.0f / 255.0f), img.rgba[off + 1u] * (1.0f / 255.0f), 1.0f};
        };

        const int in_alb = mat_graph_.master_in[0];
        const int in_nrm = mat_graph_.master_in[1];
        const int in_rgh = mat_graph_.master_in[2];
        const int in_met = mat_graph_.master_in[3];
        const int in_ao  = mat_graph_.master_in[4];
        const bool has_nrm_img = !mat_graph_.tex_img[1].rgba.empty();

        for (u32 py = 0; py < kS; ++py) {
            const f32 ny = 1.0f - (static_cast<f32>(py) + 0.5f) * (2.0f / static_cast<f32>(kS));
            for (u32 px = 0; px < kS; ++px) {
                const f32 nx = (static_cast<f32>(px) + 0.5f) * (2.0f / static_cast<f32>(kS)) - 1.0f;
                const f32 r2 = nx * nx + ny * ny;
                const usize out_i = (static_cast<usize>(py) * kS + px) * 4u;
                if (r2 > 1.0f) { rgba[out_i + 3u] = 0u; continue; }
                const f32 nz = std::sqrt(std::max(0.0f, 1.0f - r2));
                const f32 aa = std::clamp((1.0f - std::sqrt(r2)) * static_cast<f32>(kS) * 0.5f, 0.0f, 1.0f);

                const f32 rx1 =  nx * cy + nz * sy;
                const f32 rz1 = -nx * sy + nz * cy;
                const f32 ry2 =  ny * cp - rz1 * sp;
                const f32 rz2 =  ny * sp + rz1 * cp;
                const f32 su = (std::atan2(rx1, rz2) * (0.5f / 3.14159265f) + 0.5f) * mat_graph_.uv_tile;
                const f32 sv = (std::acos(std::clamp(ry2, -1.0f, 1.0f)) / 3.14159265f) * mat_graph_.uv_tile;

                const f32 vein = proc_vein(rx1 * mat_graph_.uv_tile, ry2 * mat_graph_.uv_tile, rz2 * mat_graph_.uv_tile);
                const f32 crack = std::clamp((0.28f - std::abs(vein - 0.5f)) * 5.2f, 0.0f, 1.0f);
                const f32 ndv0 = std::max(nz, 0.001f);

                const Vec3 alb   = (in_alb >= 0) ? eval_mat_node(in_alb, su, sv, vein, crack, ndv0) : Vec3{0.68f, 0.70f, 0.74f};
                const f32 n_str  = (in_nrm >= 0) ? std::clamp(eval_mat_node(in_nrm, su, sv, vein, crack, ndv0).x, 0.0f, 2.0f) : 0.0f;
                const f32 rough  = (in_rgh >= 0) ? std::clamp(eval_mat_node(in_rgh, su, sv, vein, crack, ndv0).x, 0.05f, 1.0f) : 0.45f;
                const f32 metal  = (in_met >= 0) ? std::clamp(eval_mat_node(in_met, su, sv, vein, crack, ndv0).x, 0.0f, 1.0f) : 0.0f;
                const f32 ao     = (in_ao  >= 0) ? std::clamp(eval_mat_node(in_ao,  su, sv, vein, crack, ndv0).x, 0.15f, 1.0f) : 1.0f;

                Vec3 N{nx, ny, nz};
                if (n_str > 0.01f) {
                    const Vec3 T = math::normalize(Vec3{nz, 0.0f, -nx + 1e-4f});
                    const Vec3 B = math::cross(N, T);
                    f32 gx = 0.0f, gy = 0.0f;
                    if (has_nrm_img && mat_graph_.nodes[static_cast<usize>(in_nrm)].kind == MatNodeKind::TexNormal) {
                        const Vec3 nm = sample_nrm_img(mat_graph_.tex_img[1], su, sv);
                        gx = (nm.x * 2.0f - 1.0f) * n_str * 0.85f;
                        gy = (nm.y * 2.0f - 1.0f) * n_str * 0.85f;
                    } else {
                        const f32 eps = 0.022f;
                        const f32 vx = proc_vein((rx1 + eps) * mat_graph_.uv_tile, ry2 * mat_graph_.uv_tile, rz2 * mat_graph_.uv_tile);
                        const f32 vy = proc_vein(rx1 * mat_graph_.uv_tile, (ry2 + eps) * mat_graph_.uv_tile, rz2 * mat_graph_.uv_tile);
                        gx = (vx - vein) * n_str * 1.45f;
                        gy = (vy - vein) * n_str * 1.45f;
                    }
                    N = math::normalize(N + T * gx + B * gy);
                }

                // True Studio HDR LookDev Lighting (rich dark horizon + softbox key + cool fill -> crisp 24K Gold & Chrome!)
                const f32 ndv = std::max(math::dot(N, view_v), 0.001f);
                const f32 ndl = std::max(math::dot(N, key_l), 0.0f);
                const Vec3 H = math::normalize(key_l + view_v);
                const f32 ndh = std::max(math::dot(N, H), 0.0f);
                const f32 vdh = std::max(math::dot(view_v, H), 0.0f);
                const f32 a = rough * rough;
                const f32 a2 = a * a;
                const f32 d_den = ndh * ndh * (a2 - 1.0f) + 1.0f;
                const f32 D = a2 / std::max(3.14159265f * d_den * d_den, 1e-4f);
                const f32 k = (rough + 1.0f) * (rough + 1.0f) * 0.125f;
                const f32 G = (ndv / (ndv * (1.0f - k) + k)) * (ndl / (ndl * (1.0f - k) + k));

                const Vec3 f0{0.04f * (1.0f - metal) + alb.x * metal,
                              0.04f * (1.0f - metal) + alb.y * metal,
                              0.04f * (1.0f - metal) + alb.z * metal};
                const f32 f_pow = std::pow(1.0f - vdh, 5.0f);
                const Vec3 F{f0.x + (1.0f - f0.x) * f_pow, f0.y + (1.0f - f0.y) * f_pow, f0.z + (1.0f - f0.z) * f_pow};
                const Vec3 diff = alb * ((1.0f - metal) / 3.14159265f);
                const Vec3 spec = F * ((D * G) / std::max(4.0f * ndv * ndl, 0.001f));
                const Vec3 direct = (diff + spec) * (ndl * 2.15f);

                // Studio Softbox HDR Environment Dome (sharp bright ceiling strip + deep dark studio horizon!)
                const Vec3 R = N * (2.0f * ndv) - view_v;
                const f32 hor_band = std::exp(-std::abs(R.y + 0.08f) * 7.5f);
                const f32 softbox = std::pow(std::max(math::dot(R, key_l), 0.0f), 4.0f + (1.0f - rough) * 38.0f);
                const f32 fillbox = std::pow(std::max(math::dot(R, fill_l), 0.0f), 3.0f + (1.0f - rough) * 14.0f);
                const Vec3 env_col = Vec3{0.05f, 0.06f, 0.09f} * (1.0f - hor_band * 0.7f)
                                   + Vec3{0.24f, 0.34f, 0.52f} * std::clamp(R.y * 0.5f + 0.35f, 0.0f, 1.0f)
                                   + Vec3{1.45f, 1.38f, 1.28f} * (softbox * (1.0f - rough * 0.55f))
                                   + Vec3{0.42f, 0.62f, 0.92f} * (fillbox * 0.55f);
                const f32 fr_v = std::pow(1.0f - ndv, 5.0f);
                const Vec3 Fv{f0.x + (1.0f - f0.x) * fr_v, f0.y + (1.0f - f0.y) * fr_v, f0.z + (1.0f - f0.z) * fr_v};
                const Vec3 amb = alb * ((1.0f - metal) * (0.14f + 0.18f * std::clamp(N.y * 0.5f + 0.5f, 0.0f, 1.0f)))
                               + Vec3{env_col.x * Fv.x, env_col.y * Fv.y, env_col.z * Fv.z} * (1.05f - rough * 0.55f);
                const f32 rim = std::pow(1.0f - ndv, 3.2f) * std::max(math::dot(N, rim_l) * 0.5f + 0.5f, 0.0f);
                const Vec3 hdr = (direct + amb * ao) + Vec3{0.28f, 0.38f, 0.68f} * (rim * 0.38f);

                auto to_srgb = [](f32 x) noexcept -> u8 {
                    const f32 tm = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
                    const f32 g = std::pow(std::clamp(tm, 0.0f, 1.0f), 1.0f / 2.2f);
                    return static_cast<u8>(std::clamp(g * 255.0f + 0.5f, 0.0f, 255.0f));
                };
                rgba[out_i + 0u] = to_srgb(hdr.x);
                rgba[out_i + 1u] = to_srgb(hdr.y);
                rgba[out_i + 2u] = to_srgb(hdr.z);
                rgba[out_i + 3u] = static_cast<u8>(aa * 255.0f);
            }
        }

        // Zero-stall 4-frame ring rotation: never calls wait_idle()!
        const u32 slot = mat_graph_.preview_ring_idx;
        mat_graph_.preview_ring_idx = (slot + 1u) % 4u;
        if (mat_graph_.preview_ring[slot].valid()) {
            dev.destroy(mat_graph_.preview_ring[slot]);
        }
        mat_graph_.preview_ring[slot] = dev.create_texture({kS, kS, rhi::Format::RGBA8_Unorm, false, true, rgba.data(), false});
        mat_graph_.preview_tex = mat_graph_.preview_ring[slot];
        mat_graph_.preview_dirty = false;
        const auto t1 = std::chrono::steady_clock::now();
        mat_graph_.last_render_ms = std::chrono::duration<f32, std::milli>(t1 - t0).count();
    }

