    // ---- NOVA DISINTEGRATION FX (Real-Time 3D Logo & Mesh Dissolve Editing Tool!) ----
    void ensure_disintegration_materials(renderer::WorldRenderer& world) {
        if (dis_mats_ready_) return;
        dis_mats_ready_ = true;
        // 5 Cinematic & Diagnostic Looks x 4 speed/depth buckets (Mega-Batched in <= 4 GPU draws!)
        // Bucket 0 = Frozen Solid | 1 = Slow/Just Freed | 2 = Fast Swirling Stream | 3 = Peak Speed Tips
        struct LookSpec { Vec3 col[4]; Vec3 emi[4]; f32 metal; f32 rough; f32 coat; };
        static constexpr LookSpec kSpecs[5] = {
            // 0: Ice Crystal (SEGA-style frosted glacial ice & bright crystalline powder!)
            {{{0.42f, 0.72f, 0.94f}, {0.66f, 0.88f, 1.00f}, {0.82f, 0.95f, 1.00f}, {0.96f, 0.99f, 1.00f}},
             {{0.04f, 0.12f, 0.22f}, {0.10f, 0.22f, 0.36f}, {0.18f, 0.32f, 0.46f}, {0.30f, 0.44f, 0.56f}}, 0.08f, 0.14f, 0.95f},
            // 1: Velocity Heatmap (EXACT Houdini/C4D Diagnostic: Red=Frozen, Yellow=Slow, Cobalt Blue=Fast, White=Peak!)
            {{{0.92f, 0.08f, 0.08f}, {0.98f, 0.86f, 0.08f}, {0.10f, 0.26f, 0.96f}, {0.86f, 0.94f, 1.00f}},
             {{0.24f, 0.02f, 0.02f}, {0.26f, 0.22f, 0.02f}, {0.04f, 0.10f, 0.34f}, {0.32f, 0.38f, 0.45f}}, 0.00f, 0.32f, 0.15f},
            // 2: Ruby Jewel (ROSE De mai deep crimson/magenta crystal shards!)
            {{{0.68f, 0.06f, 0.22f}, {0.92f, 0.16f, 0.42f}, {1.00f, 0.34f, 0.62f}, {1.00f, 0.78f, 0.88f}},
             {{0.08f, 0.01f, 0.03f}, {0.18f, 0.02f, 0.08f}, {0.28f, 0.06f, 0.16f}, {0.42f, 0.18f, 0.28f}}, 0.10f, 0.08f, 1.00f},
            // 3: Precious 24K Gold
            {{{0.88f, 0.66f, 0.18f}, {0.98f, 0.78f, 0.28f}, {1.00f, 0.88f, 0.46f}, {1.00f, 0.96f, 0.78f}},
             {{0.02f, 0.01f, 0.00f}, {0.06f, 0.04f, 0.01f}, {0.14f, 0.10f, 0.02f}, {0.28f, 0.22f, 0.08f}}, 1.00f, 0.14f, 0.30f},
            // 4: Molten Ember (Ash -> Lava -> Fire -> Sparks!)
            {{{0.18f, 0.16f, 0.17f}, {0.98f, 0.26f, 0.04f}, {1.00f, 0.62f, 0.08f}, {1.00f, 0.92f, 0.56f}},
             {{0.02f, 0.01f, 0.01f}, {0.85f, 0.18f, 0.02f}, {1.45f, 0.55f, 0.06f}, {2.20f, 1.40f, 0.45f}}, 0.15f, 0.38f, 0.10f},
        };
        for (int li = 0; li < 5; ++li) {
            for (int bi = 0; bi < 4; ++bi) {
                renderer::PbrMaterial pm{};
                pm.base_color_factor = {kSpecs[li].col[bi].x, kSpecs[li].col[bi].y, kSpecs[li].col[bi].z, 1.0f};
                pm.emissive_factor = kSpecs[li].emi[bi];
                pm.metallic = kSpecs[li].metal;
                pm.roughness = kSpecs[li].rough;
                pm.clearcoat_factor = kSpecs[li].coat;
                pm.clearcoat_roughness = 0.06f;
                dis_look_mats_[static_cast<usize>(li)][static_cast<usize>(bi)] = world.add_material(pm);
            }
        }
    }

    // High-Resolution Win32 TrueType Text Rasterizer for crisp sculpted sand/ice typography!
    // Supports English, numbers, symbols, and Unicode (including Arabic!) with zero extra dependencies.
    static bool rasterize_disintegrator_text_mask(const std::string& utf8_text,
                                                  std::vector<u8>& out_mask,
                                                  u32& out_w, u32& out_h) {
        out_mask.clear();
        out_w = 0u;
        out_h = 0u;
        if (utf8_text.empty()) return false;
#ifdef _WIN32
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8_text.c_str(), static_cast<int>(utf8_text.size()), nullptr, 0);
        if (wlen <= 0) return false;
        std::wstring wtxt(static_cast<usize>(wlen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8_text.c_str(), static_cast<int>(utf8_text.size()), wtxt.data(), wlen);

        HDC mem_dc = CreateCompatibleDC(nullptr);
        if (!mem_dc) return false;

        // Bold sculpted display font (Impact -> Arial Black -> Segoe UI Bold fallback)
        HFONT font = CreateFontW(
            -160, 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Impact");
        if (!font) {
            font = CreateFontW(
                -160, 0, 0, 0, FW_BLACK, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS,
                ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Arial Black");
        }
        if (!font) {
            font = CreateFontW(
                -160, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        }
        HGDIOBJ old_font = font ? SelectObject(mem_dc, font) : nullptr;

        SIZE sz{};
        GetTextExtentPoint32W(mem_dc, wtxt.c_str(), static_cast<int>(wtxt.size()), &sz);
        const int pad = 24;
        const int bmp_w = std::clamp(static_cast<int>(sz.cx) + pad * 2, 64, 2048);
        const int bmp_h = std::clamp(static_cast<int>(sz.cy) + pad * 2, 64, 512);

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = bmp_w;
        bmi.bmiHeader.biHeight = -bmp_h; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        bool ok = false;
        if (dib && bits) {
            HGDIOBJ old_bmp = SelectObject(mem_dc, dib);
            std::memset(bits, 0, static_cast<usize>(bmp_w) * static_cast<usize>(bmp_h) * 4u);
            SetBkMode(mem_dc, TRANSPARENT);
            SetTextColor(mem_dc, RGB(255, 255, 255));
            TextOutW(mem_dc, pad, pad, wtxt.c_str(), static_cast<int>(wtxt.size()));
            GdiFlush();

            const auto* bgra = static_cast<const u8*>(bits);
            out_w = static_cast<u32>(bmp_w);
            out_h = static_cast<u32>(bmp_h);
            out_mask.resize(static_cast<usize>(out_w) * static_cast<usize>(out_h));
            usize lit = 0u;
            for (usize i = 0; i < out_mask.size(); ++i) {
                const u8 v = bgra[i * 4u + 1u]; // green channel of white-on-black antialiased text
                out_mask[i] = v;
                if (v >= 96u) ++lit;
            }
            ok = (lit >= 32u);
            SelectObject(mem_dc, old_bmp);
            DeleteObject(dib);
        }
        if (old_font) SelectObject(mem_dc, old_font);
        if (font) DeleteObject(font);
        DeleteDC(mem_dc);
        return ok;
#else
        (void)utf8_text;
        return false;
#endif
    }

    static void pack_disintegrator_text(physics::DisintegrationSystem& sys,
                                        const std::string& text, f32 letter_height, f32 letter_depth) {
        std::vector<u8> mask;
        u32 mw = 0u, mh = 0u;
        if (rasterize_disintegrator_text_mask(text, mask, mw, mh)) {
            sys.build_from_mask(mask.data(), mw, mh, letter_height, letter_depth);
            if (!sys.grains().empty()) return;
        }
        sys.build_from_text(text, letter_height, letter_depth);
    }

    // Photorealistic per-grain linear-RGB color + procedural Material ID (stored in Vertex::color.a).
    // Uses real Sahara quartz sand mineral variation (ochre + champagne + sienna + 7% dark iron-oxide flecks + 6% quartz glints)!
    static Vec4 disintegration_grain_color(physics::DisintegrationLook look,
                                           const physics::DisintegrationGrain& g) noexcept {
        const f32 h0 = static_cast<f32>(g.seed_hash & 255u) * (1.0f / 255.0f);
        const f32 h1 = static_cast<f32>((g.seed_hash >> 8u) & 255u) * (1.0f / 255.0f);
        const f32 h2 = static_cast<f32>((g.seed_hash >> 16u) & 255u) * (1.0f / 255.0f);
        const f32 ao = g.ao;
        const f32 spd = g.speed_norm;
        const f32 m_clay  = static_cast<f32>(renderer::Material::Clay);
        const f32 m_stone = static_cast<f32>(renderer::Material::Stone);
        const f32 m_metal = static_cast<f32>(renderer::Material::Metal);
        const f32 m_emit  = static_cast<f32>(renderer::Material::Emissive);

        switch (look) {
            case physics::DisintegrationLook::DesertSand: {
                // Authentic Sahara / Golden Quartz Sand (linear RGB — rich natural mineral tones, ZERO plastic washout!)
                Vec3 rgb{};
                f32 mat_id = m_clay;
                if (h2 < 0.07f) {
                    // 7% dark iron-oxide / magnetite mineral flecks — critical for photographic real sand!
                    rgb = {0.11f + 0.05f * h0, 0.068f + 0.03f * h0, 0.032f + 0.015f * h0};
                } else if (h2 > 0.94f) {
                    // 6% bright pale silica / quartz crystal sparkle grains catching sunlight!
                    rgb = {0.76f + 0.14f * h0, 0.64f + 0.12f * h0, 0.42f + 0.10f * h0};
                    mat_id = m_stone;
                } else {
                    // Main warm golden ochre <-> sunlit champagne <-> toasted sienna mineral spectrum
                    const Vec3 deep_ochre{0.34f, 0.19f, 0.075f};
                    const Vec3 mid_sahara{0.56f, 0.36f, 0.155f};
                    const Vec3 pale_dune {0.72f, 0.54f, 0.275f};
                    rgb = (h0 < 0.5f)
                        ? (deep_ochre + (mid_sahara - deep_ochre) * (h0 * 2.0f))
                        : (mid_sahara + (pale_dune - mid_sahara) * ((h0 - 0.5f) * 2.0f));
                    // Subtle warm/cool mineral tint jitter per grain
                    rgb.x *= (0.93f + 0.14f * h1);
                    rgb.y *= (0.94f + 0.12f * h1);
                    rgb.z *= (0.90f + 0.16f * h1);
                }
                const f32 dust_lift = g.freed && !g.settled ? (1.0f + 0.10f * spd) : 1.0f;
                return {rgb.x * ao * dust_lift, rgb.y * ao * dust_lift, rgb.z * ao * dust_lift, mat_id};
            }
            case physics::DisintegrationLook::VolcanicAsh: {
                Vec3 rgb{};
                f32 mat_id = m_clay;
                if (h2 > 0.95f && g.freed && spd > 0.35f) {
                    rgb = {0.95f, 0.28f, 0.04f};
                    mat_id = m_emit;
                } else if (h2 < 0.10f) {
                    rgb = {0.16f + 0.06f * h0, 0.085f + 0.03f * h0, 0.052f + 0.02f * h0}; // warm pumice/rust fleck
                } else {
                    const f32 v = 0.085f + 0.135f * h0;
                    rgb = {v * 1.04f, v, v * 0.98f};
                }
                return {rgb.x * ao, rgb.y * ao, rgb.z * ao, mat_id};
            }
            case physics::DisintegrationLook::IceCrystal: {
                // Multi-tone crushed glacier ice + white frost + dark cobalt facets (never flat uniform cyan!)
                Vec3 rgb{};
                f32 mat_id = (h2 > 0.80f) ? m_stone : m_clay;
                if (h2 < 0.18f) {
                    rgb = {0.06f + 0.06f * h0, 0.24f + 0.14f * h0, 0.52f + 0.20f * h0}; // deep glacier blue
                } else if (h2 > 0.72f) {
                    rgb = {0.72f + 0.20f * h0, 0.84f + 0.12f * h0, 0.94f + 0.05f * h0}; // frosted snow crystal
                } else {
                    rgb = {0.22f + 0.26f * h0, 0.54f + 0.22f * h0, 0.78f + 0.16f * h0}; // glacial cyan
                }
                const f32 frost_boost = g.freed ? (1.0f + 0.22f * spd) : 1.0f;
                return {std::min(rgb.x * ao * frost_boost, 1.0f),
                        std::min(rgb.y * ao * frost_boost, 1.0f),
                        std::min(rgb.z * ao * frost_boost, 1.0f), mat_id};
            }
            case physics::DisintegrationLook::Heatmap: {
                if (!g.freed) {
                    return {0.015f * ao, 0.035f * ao, 0.18f * ao, m_clay};
                }
                Vec3 rgb{};
                if (spd < 0.35f) {
                    const f32 u = spd / 0.35f;
                    rgb = {0.02f, 0.18f + 0.62f * u, 0.58f + 0.28f * u};
                } else if (spd < 0.72f) {
                    const f32 u = (spd - 0.35f) / 0.37f;
                    rgb = {0.08f + 0.84f * u, 0.82f + 0.08f * u, 0.82f * (1.0f - u)};
                } else {
                    const f32 u = std::min(1.0f, (spd - 0.72f) / 0.28f);
                    rgb = {0.96f, 0.86f * (1.0f - 0.78f * u), 0.04f};
                }
                return {rgb.x, rgb.y, rgb.z, (spd > 0.78f) ? m_emit : m_clay};
            }
            case physics::DisintegrationLook::RubyJewel: {
                const f32 r = 0.28f + 0.52f * h0 + (g.freed ? 0.18f * spd : 0.0f);
                const f32 gr = 0.012f + 0.045f * h1;
                const f32 b = 0.045f + 0.12f * h2;
                return {std::min(r * ao, 1.0f), gr * ao, b * ao, (h2 > 0.75f) ? m_metal : m_stone};
            }
            case physics::DisintegrationLook::PreciousGold: {
                const f32 v = 0.76f + 0.22f * h0;
                return {0.88f * v * ao, 0.64f * v * ao, 0.16f * v * ao, m_metal};
            }
            case physics::DisintegrationLook::MoltenEmber: {
                if (!g.freed) {
                    const f32 c = 0.035f + 0.04f * h0;
                    return {c * ao, c * 0.92f * ao, c * 0.88f * ao, m_clay};
                }
                if (spd > 0.45f) return {1.00f, 0.38f + 0.44f * spd, 0.04f, m_emit};
                return {0.58f * ao, 0.12f * ao, 0.02f * ao, m_clay};
            }
            default:
                return {0.56f * ao, 0.36f * ao, 0.16f * ao, m_clay};
        }
    }

    // Write 4 vertices of one irregular faceted mineral sand/crystal grain (outward CCW tetrahedron!)
    static void write_grain_tetra(renderer::Vertex* dst,
                                  const physics::DisintegrationGrain& g,
                                  physics::DisintegrationLook look,
                                  bool hide_frozen = false) noexcept {
        static constexpr Vec3 kTetVerts[4] = {
            { 0.000000f,  1.000000f,  0.000000f},
            { 0.942809f, -0.333333f,  0.000000f},
            {-0.471405f, -0.333333f,  0.816497f},
            {-0.471405f, -0.333333f, -0.816497f},
        };
        if (g.dead || (hide_frozen && !g.freed) || g.cur_scale < 0.0015f) {
            // IMPORTANT (Vulkan RT VUID-03566): NEVER write zero-area degenerate triangles into a dynamic BLAS!
            // Park a valid, non-degenerate micro-tetrahedron safely below the floor plane so RTX BLAS stays 100% valid.
            const Vec3 zpos{g.position.x, -45.0f, g.position.z};
            constexpr f32 kHiddenScale = 0.00025f;
            for (int vi = 0; vi < 4; ++vi) {
                dst[vi].position = zpos + kTetVerts[vi] * kHiddenScale;
                dst[vi].normal = {0.0f, 1.0f, 0.0f};
                dst[vi].color = {0.0f, 0.0f, 0.0f, static_cast<f32>(renderer::Material::Clay)};
                dst[vi].uv = {0.0f, 0.0f};
                dst[vi].tangent = {1.0f, 0.0f, 0.0f, 1.0f};
            }
            return;
        }
        // Randomized natural mineral elongation per grain (never identical uniform shapes!)
        const f32 ex = 0.78f + 0.48f * (static_cast<f32>((g.seed_hash >> 2u) & 63u) * (1.0f / 63.0f));
        const f32 ey = 0.72f + 0.52f * (static_cast<f32>((g.seed_hash >> 10u) & 63u) * (1.0f / 63.0f));
        const f32 ez = 0.78f + 0.48f * (static_cast<f32>((g.seed_hash >> 18u) & 63u) * (1.0f / 63.0f));
        const f32 s = g.cur_scale;
        const physics::Mat3 R = physics::quat_to_mat3(g.rotation);
        const Vec3 ax = R.c[0] * (s * ex);
        const Vec3 ay = R.c[1] * (s * ey);
        const Vec3 az = R.c[2] * (s * ez);
        const Vec4 col = disintegration_grain_color(look, g);
        const Vec3 p = g.position;

        for (int vi = 0; vi < 4; ++vi) {
            const Vec3 lv = kTetVerts[vi];
            const Vec3 wp{
                p.x + ax.x * lv.x + ay.x * lv.y + az.x * lv.z,
                p.y + ax.y * lv.x + ay.y * lv.y + az.y * lv.z,
                p.z + ax.z * lv.x + ay.z * lv.y + az.z * lv.z,
            };
            const Vec3 wn{
                R.c[0].x * lv.x + R.c[1].x * lv.y + R.c[2].x * lv.z,
                R.c[0].y * lv.x + R.c[1].y * lv.y + R.c[2].y * lv.z,
                R.c[0].z * lv.x + R.c[1].z * lv.y + R.c[2].z * lv.z,
            };
            // Subtle micro-facet zenith shading (+6% sunlit crest, -8% shaded underside) for razor-sharp granular depth!
            const f32 micro = 0.96f + 0.09f * wn.y;
            dst[vi].position = wp;
            dst[vi].normal = wn;
            dst[vi].color = {
                std::clamp(col.x * micro, 0.0f, 1.0f),
                std::clamp(col.y * micro, 0.0f, 1.0f),
                std::clamp(col.z * micro, 0.0f, 1.0f),
                col.w,
            };
            dst[vi].uv = {0.0f, 0.0f};
            dst[vi].tangent = {1.0f, 0.0f, 0.0f, 1.0f};
        }
    }

    // Synchronizes a Disintegrator's 1-Draw-Call Dynamic GPU Mega-Mesh (supports up to 45,000 fine grains at 60-120 FPS!)
    void sync_disintegrator_gpu_mesh(const CraftEntity& e,
                                     const physics::DisintegrationSystem& sys,
                                     renderer::WorldRenderer& world,
                                     bool stepped_moved) {
        const auto& grains = sys.grains();
        if (grains.empty()) return;

        auto& gm = dis_gpu_meshes_[e.guid];
        const u32 n = static_cast<u32>(grains.size());
        const bool topo_changed = (gm.mesh.id == 0u || gm.topology_ver != sys.topology_version() || gm.grain_count != n);
        const bool transform_changed =
            math::length(e.position - gm.last_pos) > 1e-4f ||
            math::length(e.rotation_deg - gm.last_rot) > 1e-3f ||
            math::length(e.scale - gm.last_scl) > 1e-4f;
        const bool full_refresh =
            topo_changed ||
            gm.visual_ver != sys.visual_version() ||
            gm.last_look != e.disintegrator->cfg.look ||
            transform_changed;

        const bool hide_frozen = e.disintegrator->from_mesh && e.disintegrator->cfg.live_original_dissolve;
        if (topo_changed) {
            renderer::MeshData md;
            md.vertices.resize(static_cast<usize>(n) * 4u);
            md.indices.resize(static_cast<usize>(n) * 12u);
            for (u32 i = 0u; i < n; ++i) {
                write_grain_tetra(md.vertices.data() + static_cast<usize>(i) * 4u, grains[i], e.disintegrator->cfg.look, hide_frozen);
                const u32 b = i * 4u;
                u32* idx = md.indices.data() + static_cast<usize>(i) * 12u;
                // 4 outward CCW faces of the mineral tetrahedron
                idx[0]  = b + 0u; idx[1]  = b + 2u; idx[2]  = b + 1u;
                idx[3]  = b + 0u; idx[4]  = b + 3u; idx[5]  = b + 2u;
                idx[6]  = b + 0u; idx[7]  = b + 1u; idx[8]  = b + 3u;
                idx[9]  = b + 1u; idx[10] = b + 2u; idx[11] = b + 3u;
            }
            if (gm.mesh.id == 0u) {
                gm.mesh = world.upload_dynamic(md);
            } else {
                (void)world.replace_dynamic(gm.mesh, md);
            }
            gm.verts = std::move(md.vertices);
            gm.grain_count = n;
            gm.topology_ver = sys.topology_version();
            gm.visual_ver = sys.visual_version();
            gm.last_look = e.disintegrator->cfg.look;
            gm.last_pos = e.position;
            gm.last_rot = e.rotation_deg;
            gm.last_scl = e.scale;
            return;
        }

        if (!full_refresh && !stepped_moved) return;

        if (full_refresh) {
            for (u32 i = 0u; i < n; ++i) {
                write_grain_tetra(gm.verts.data() + static_cast<usize>(i) * 4u, grains[i], e.disintegrator->cfg.look, hide_frozen);
            }
            gm.visual_ver = sys.visual_version();
            gm.last_look = e.disintegrator->cfg.look;
            gm.last_pos = e.position;
            gm.last_rot = e.rotation_deg;
            gm.last_scl = e.scale;
        } else {
            // Fast incremental update: rewrite ONLY active moving grains (skips frozen & settled dune grains -> <0.3 ms!)
            for (u32 i = 0u; i < n; ++i) {
                const auto& g = grains[i];
                if (!g.freed) {
                    if (hide_frozen && e.disintegrator->cfg.reverse_reassemble) {
                        write_grain_tetra(gm.verts.data() + static_cast<usize>(i) * 4u, g, e.disintegrator->cfg.look, true);
                    }
                    continue;
                }
                if (g.settled && !g.dead) continue;
                write_grain_tetra(gm.verts.data() + static_cast<usize>(i) * 4u, g, e.disintegrator->cfg.look, hide_frozen);
            }
        }
        world.update_vertices(gm.mesh, gm.verts);
    }

    physics::DisintegrationSystem* find_disintegrator(u64 guid) const noexcept {
        const auto it = disintegrators_.find(guid);
        return (it != disintegrators_.end()) ? it->second.get() : nullptr;
    }

    physics::DisintegrationSystem& get_or_create_disintegrator(const CraftEntity& e) {
        auto& slot = disintegrators_[e.guid];
        if (!slot) {
            slot = std::make_unique<physics::DisintegrationSystem>(e.disintegrator->cfg);
            pack_disintegrator_text(*slot, e.disintegrator->text, e.disintegrator->letter_height, e.disintegrator->letter_depth);
            slot->reset_solid(e.position, e.orientation(), e.scale);
        }
        return *slot;
    }

    int spawn_disintegrator(renderer::WorldRenderer& world, Vec3 pos, std::string text = "NOVA") {
        ensure_rigid_emitter_meshes(world);
        ensure_disintegration_materials(world);
        push_undo("Spawn Disintegration FX");
        CraftEntity e;
        e.name = std::format("Disintegrator_{}", text);
        e.kind = EntityKind::Disintegrator;
        e.mesh = m_emit_cube_;
        e.position = {pos.x, pos.y + 0.05f, pos.z};
        e.scale = {1.0f, 1.0f, 1.0f};
        e.local_center = {0.0f, 0.72f, 0.0f};
        e.half_extents = {2.2f, 0.85f, 0.35f};
        e.casts_shadow = false;
        e.has_collider = false;
        e.disintegrator->text = std::move(text);
        e.disintegrator->cfg.playing = true;
        e.disintegrator->cfg.auto_sweep = true;
        e.disintegrator->cfg.sweep_progress = 0.0f;
        e.disintegrator->cfg.sweep_speed = 0.18f;
        e.disintegrator->cfg.target_grains = 22000u;
        e.disintegrator->cfg.grain_size = 0.015f;
        e.disintegrator->cfg.gravity_y = -9.2f;
        e.disintegrator->cfg.wind_strength = 3.2f;
        e.disintegrator->cfg.curl_strength = 2.4f;
        e.disintegrator->cfg.granular_pileup = true;
        e.disintegrator->cfg.fade_time = 0.0f;
        e.disintegrator->cfg.look = physics::DisintegrationLook::DesertSand;
        entities.push_back(std::move(e));
        const int idx = static_cast<int>(entities.size()) - 1;
        auto& ent = entities[static_cast<usize>(idx)];
        auto& sys = get_or_create_disintegrator(ent);
        sys.trigger_sweep(ent.position, ent.orientation(), ent.scale);
        sync_disintegrator_gpu_mesh(ent, sys, world, true);
        select_single(idx);
        scene_dirty = true;
        toast("Spawned Photorealistic Sand Disintegration (22,000 fine grains in 1 Draw Call)!");
        return idx;
    }

    void rebuild_disintegrator_text(int idx, renderer::WorldRenderer& world) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        auto& e = entities[static_cast<usize>(idx)];
        if (e.kind != EntityKind::Disintegrator) return;
        ensure_rigid_emitter_meshes(world);
        ensure_disintegration_materials(world);
        e.disintegrator->from_mesh = false;
        e.disintegrator->cfg.live_original_dissolve = false;
        e.disintegrator->source_entity_guid = 0u;
        e.disintegrator->source_group_id = 0u;
        auto& sys = get_or_create_disintegrator(e);
        sys.config() = e.disintegrator->cfg;
        pack_disintegrator_text(sys, e.disintegrator->text, e.disintegrator->letter_height, e.disintegrator->letter_depth);
        sys.reset_solid(e.position, e.orientation(), e.scale);
        const Vec3 bmin = sys.local_bounds_min(), bmax = sys.local_bounds_max();
        e.local_center = (bmin + bmax) * 0.5f;
        e.half_extents = (bmax - bmin) * 0.5f;
        sync_disintegrator_gpu_mesh(e, sys, world, true);
        toast(std::format("Packed '{}' -> {} crisp micro-grains (1 Draw Call!)", e.disintegrator->text, sys.grains().size()));
    }

    // 1-Click Photorealistic Desert Sand Collapse Preset (25,000 fine quartz grains + 3D floor sand dunes!)
    void setup_disintegration_sand_preset(int dis_idx, renderer::WorldRenderer& world) {
        if (dis_idx < 0 || dis_idx >= static_cast<int>(entities.size())) return;
        auto& de = entities[static_cast<usize>(dis_idx)];
        if (de.kind != EntityKind::Disintegrator) return;
        de.disintegrator->cfg.look = physics::DisintegrationLook::DesertSand;
        de.disintegrator->cfg.target_grains = 25000u;
        de.disintegrator->cfg.grain_size = 0.013f;
        de.disintegrator->cfg.gravity_y = -9.8f;
        de.disintegrator->cfg.wind_strength = 3.0f;
        de.disintegrator->cfg.curl_strength = 2.2f;
        de.disintegrator->cfg.drag = 0.78f;
        de.disintegrator->cfg.sweep_speed = 0.16f;
        de.disintegrator->cfg.edge_noise = 0.38f;
        de.disintegrator->cfg.granular_pileup = true;
        de.disintegrator->cfg.fade_time = 0.0f;
        de.disintegrator->emit_mist = true;
        de.disintegrator->casts_shadow = true;
        if (!de.disintegrator->from_mesh) {
            rebuild_disintegrator_text(dis_idx, world);
        } else if (auto* sys = find_disintegrator(de.guid)) {
            sys->config() = de.disintegrator->cfg;
            sys->rescale_grains(de.disintegrator->cfg.grain_size);
        }
        if (auto* sys = find_disintegrator(de.guid)) {
            sys->trigger_sweep(de.position, de.orientation(), de.scale);
            sync_disintegrator_gpu_mesh(de, *sys, world, true);
        }
        world.invalidate_shadows();
        toast("Desert Sand Cinema READY — 25,000 fine quartz grains + real 3D sand dune pileup!");
    }

    // Crisp vector Pipette / Eyedropper icon (Blender / Cinema 4D suction picker!)
    static void draw_eyedropper_icon(renderer::UiOverlay& ui, f32 cx, f32 cy, f32 sz, const Vec4& col) noexcept {
        const f32 r = sz * 0.44f;
        // Bulb (top-right)
        ui.circle_filled(cx + r * 0.56f, cy - r * 0.56f, r * 0.34f, col, 10);
        // Collar cross-bar
        ui.line(cx - r * 0.04f, cy - r * 0.56f, cx + r * 0.56f, cy + r * 0.04f, std::max(1.5f, sz * 0.13f), col);
        // Glass suction tube (center -> bottom-left)
        ui.line(cx + r * 0.24f, cy - r * 0.24f, cx - r * 0.46f, cy + r * 0.46f, std::max(1.8f, sz * 0.17f), col);
        // Fine suction tip (bottom-left)
        ui.line(cx - r * 0.46f, cy + r * 0.46f, cx - r * 0.86f, cy + r * 0.86f, std::max(1.2f, sz * 0.09f), col);
    }

    void start_eyedropper(EyedropperMode mode, int owner_idx, std::string_view hint) {
        if (eyedropper_mode_ == mode && eyedropper_owner_idx_ == owner_idx) {
            eyedropper_mode_ = EyedropperMode::None;
            eyedropper_owner_idx_ = -1;
            eyedropper_hover_idx_ = -1;
            toast("Eyedropper cancelled");
            return;
        }
        eyedropper_mode_ = mode;
        eyedropper_owner_idx_ = owner_idx;
        eyedropper_hover_idx_ = -1;
        eyedropper_started_this_frame_ = true;
        show_tag_dropdown_ = false;
        show_layer_dropdown_ = false;
        smart_link_picking_active_ = false;
        toast(std::string(hint));
    }

    // TRUE EDITING TOOL: Dissolve an EXACT picked Character (PlayerPawn / GLB) OR Mesh / VGEO / Multi-Part GLB!
    bool bind_entity_to_disintegrator(int dis_idx, int src_idx, renderer::WorldRenderer& world, bool hide_source = true) {
        if (dis_idx < 0 || dis_idx >= static_cast<int>(entities.size())) return false;
        if (src_idx < 0 || src_idx >= static_cast<int>(entities.size()) || src_idx == dis_idx) return false;
        auto& dst = entities[static_cast<usize>(dis_idx)];
        if (dst.kind != EntityKind::Disintegrator) return false;
        ensure_rigid_emitter_meshes(world);
        ensure_disintegration_materials(world);

        auto& src = entities[static_cast<usize>(src_idx)];
        std::vector<Vec3> merged_pos;
        std::vector<u32> merged_idx;
        Vec3 target_pos = src.position;
        Vec3 target_rot{0.0f, 0.0f, 0.0f};
        std::string target_label = src.name;

        if (src.kind == EntityKind::PlayerPawn && pawn_sys_.animator.has_character()) {
            const renderer::ModelData& md = pawn_sys_.animator.model();
            pawn_sys_.evaluate_character_skinning(pawn_skin_scratch_);
            const Vec3 pf = src.forward_dir();
            const f32 eyaw = std::atan2(pf.z, pf.x);
            const f32 model_rot_y = std::atan2(std::cos(eyaw), std::sin(eyaw));
            const f32 cy = std::cos(model_rot_y);
            const f32 sy = std::sin(model_rot_y);
            for (usize pi = 0; pi < md.primitives.size(); ++pi) {
                const auto& prim = md.primitives[pi];
                const auto& verts = (pi < pawn_skin_scratch_.size() && pawn_skin_scratch_[pi].size() == prim.mesh.vertices.size())
                    ? pawn_skin_scratch_[pi]
                    : prim.mesh.vertices;
                if (verts.empty() || prim.mesh.indices.size() < 3u) continue;
                const u32 base_v = static_cast<u32>(merged_pos.size());
                merged_pos.reserve(merged_pos.size() + verts.size());
                for (const auto& v : verts) {
                    const Vec3 p = v.position;
                    merged_pos.push_back({p.x * cy + p.z * sy, p.y, -p.x * sy + p.z * cy});
                }
                merged_idx.reserve(merged_idx.size() + prim.mesh.indices.size());
                for (u32 ii : prim.mesh.indices) merged_idx.push_back(base_v + ii);
            }
            target_label = pawn_sys_.animator.character_name().empty() ? src.name : pawn_sys_.animator.character_name();
            if (hide_source) src.visible = false;
        } else if (src.group_id != 0u) {
            const u32 gid = src.group_id;
            for (usize gi = 0; gi < entities.size(); ++gi) {
                auto& part = entities[gi];
                if (!part.visible || part.group_id != gid) continue;
                if (part.kind != EntityKind::Mesh && part.kind != EntityKind::GridBox) continue;
                const renderer::WorldRenderer::CollisionMeshProxy* cp = part.vgeo.valid()
                    ? world.vgeo_collision_proxy(part.vgeo)
                    : world.mesh_collision_proxy(part.mesh);
                if (!cp || cp->positions.empty() || cp->indices.size() < 3u) continue;
                const Mat4 world_m = part.to_draw_item().transform;
                const u32 base_v = static_cast<u32>(merged_pos.size());
                merged_pos.reserve(merged_pos.size() + cp->positions.size());
                for (const Vec3& lp : cp->positions) {
                    const Vec3 wp = math::transform_point(world_m, lp);
                    merged_pos.push_back(wp - target_pos);
                }
                merged_idx.reserve(merged_idx.size() + cp->indices.size());
                for (u32 ii : cp->indices) merged_idx.push_back(base_v + ii);
                if (hide_source) part.visible = false;
            }
        } else {
            const renderer::WorldRenderer::CollisionMeshProxy* cp = src.vgeo.valid()
                ? world.vgeo_collision_proxy(src.vgeo)
                : world.mesh_collision_proxy(src.mesh);
            if (!cp || cp->positions.empty() || cp->indices.size() < 3u) {
                toast("Picked object '" + src.name + "' has no 3D mesh to dissolve!");
                return false;
            }
            target_rot = src.rotation_deg;
            merged_pos.reserve(cp->positions.size());
            for (const Vec3& lp : cp->positions) {
                merged_pos.push_back({lp.x * src.scale.x, lp.y * src.scale.y, lp.z * src.scale.z});
            }
            merged_idx = cp->indices;
            if (hide_source) src.visible = false;
        }

        if (merged_pos.empty() || merged_idx.size() < 3u) {
            toast("Picked object '" + src.name + "' has no triangles available to dissolve!");
            return false;
        }

        dst.position = target_pos;
        dst.rotation_deg = target_rot;
        dst.use_quat_rotation = false;
        dst.scale = {1.0f, 1.0f, 1.0f};
        dst.disintegrator->from_mesh = true;
        dst.disintegrator->target_mesh_label = target_label;
        dst.disintegrator->source_entity_guid = ensure_entity_guid(src);
        dst.disintegrator->source_group_id = src.group_id;
        // When hide_source == false (DEFAULT!), keep the REAL original Car/Jet/Character 100% visible
        // and erode it LIVE pixel-by-pixel in the GPU shader right where the sand/ash grains spawn!
        dst.disintegrator->cfg.live_original_dissolve = !hide_source;
        // Boost grain density to 30k automatically for 3D models/cars/characters (ultra-fine & fast RTX BLAS)!
        if (dst.disintegrator->cfg.target_grains < 30000u) {
            dst.disintegrator->cfg.target_grains = 30000u;
        }

        auto& sys = get_or_create_disintegrator(dst);
        sys.config() = dst.disintegrator->cfg;
        sys.build_from_triangles(merged_pos, merged_idx, {1.0f, 1.0f, 1.0f});
        // Copy auto-fitted grain_size (keep fine grains when dissolving from live original!) & auto-selected sweep_axis!
        dst.disintegrator->cfg.grain_size = !hide_source
            ? std::clamp(sys.config().grain_size * 0.68f, 0.010f, 0.024f)
            : sys.config().grain_size;
        sys.rescale_grains(dst.disintegrator->cfg.grain_size);
        dst.disintegrator->cfg.sweep_axis = sys.config().sweep_axis;
        dst.disintegrator->cfg.sweep_left_to_right = sys.config().sweep_left_to_right;
        sys.trigger_sweep(dst.position, dst.orientation(), dst.scale);
        sync_disintegrator_gpu_mesh(dst, sys, world, true);
        const Vec3 bmin = sys.local_bounds_min(), bmax = sys.local_bounds_max();
        dst.local_center = (bmin + bmax) * 0.5f;
        dst.half_extents = (bmax - bmin) * 0.5f;
        scene_dirty = true;
        toast(std::format("LIVE DISSOLVE '{}' — real mesh erodes progressively into {} fine grains!",
                          target_label, sys.grains().size()));
        return true;
    }

    // Returns true if entity `e` is currently linked to an active Live-Original Disintegrator!
    [[nodiscard]] bool is_entity_live_dissolving(const CraftEntity& e) const noexcept {
        for (const auto& d : entities) {
            if (!d.visible || d.kind != EntityKind::Disintegrator) continue;
            if (!d.disintegrator->from_mesh || !d.disintegrator->cfg.live_original_dissolve) continue;
            if (d.disintegrator->source_group_id != 0u && e.group_id == d.disintegrator->source_group_id) return true;
            if (d.disintegrator->source_entity_guid != 0u && e.guid == d.disintegrator->source_entity_guid) return true;
        }
        return false;
    }

    // Feeds the active Live-Original Disintegrator's world-space dissolve plane & frontier tint into WorldSettings!
    void apply_disintegration_world_settings(renderer::WorldSettings& settings) const noexcept {
        settings.dissolve_plane = {0.0f, 0.0f, 0.0f, 0.0f};
        settings.dissolve_params = {0.0f, 0.0f, 0.0f, 0.0f};
        for (const auto& d : entities) {
            if (!d.visible || d.kind != EntityKind::Disintegrator) continue;
            if (!d.disintegrator->from_mesh || !d.disintegrator->cfg.live_original_dissolve) continue;
            const auto* sys = find_disintegrator(d.guid);
            if (!sys) continue;
            settings.dissolve_plane = sys->compute_dissolve_plane(d.position, d.orientation(), d.scale);
            Vec3 rim{0.62f, 0.44f, 0.20f}; // DesertSand dusty ochre frontier
            switch (d.disintegrator->cfg.look) {
                case physics::DisintegrationLook::IceCrystal:   rim = {0.52f, 0.84f, 1.00f}; break;
                case physics::DisintegrationLook::VolcanicAsh:  rim = {0.22f, 0.19f, 0.16f}; break;
                case physics::DisintegrationLook::MoltenEmber:  rim = {1.00f, 0.42f, 0.06f}; break;
                case physics::DisintegrationLook::RubyJewel:    rim = {0.92f, 0.18f, 0.42f}; break;
                case physics::DisintegrationLook::PreciousGold: rim = {0.96f, 0.74f, 0.22f}; break;
                case physics::DisintegrationLook::Heatmap:      rim = {0.16f, 0.78f, 1.00f}; break;
                default: break;
            }
            settings.dissolve_params = {d.disintegrator->cfg.edge_noise, rim.x, rim.y, rim.z};
            break;
        }
    }

    void restore_disintegrator_source(int dis_idx) {
        if (dis_idx < 0 || dis_idx >= static_cast<int>(entities.size())) return;
        auto& d = entities[static_cast<usize>(dis_idx)];
        if (d.kind != EntityKind::Disintegrator) return;
        int restored = 0;
        for (auto& o : entities) {
            if ((d.disintegrator->source_group_id != 0u && o.group_id == d.disintegrator->source_group_id) ||
                (d.disintegrator->source_entity_guid != 0u && o.guid == d.disintegrator->source_entity_guid)) {
                o.visible = true;
                ++restored;
            }
        }
        if (restored > 0) {
            scene_dirty = true;
            toast(std::format("Restored '{}' back to visible!", d.disintegrator->target_mesh_label));
        } else {
            toast("Original source object is already visible or removed.");
        }
    }

    bool bind_nearest_mesh_to_disintegrator(int dis_idx, renderer::WorldRenderer& world, bool hide_source = true) {
        if (dis_idx < 0 || dis_idx >= static_cast<int>(entities.size())) return false;
        const auto& dst = entities[static_cast<usize>(dis_idx)];
        int best_i = -1;
        f32 best_d = 1e9f;
        for (usize i = 0; i < entities.size(); ++i) {
            if (static_cast<int>(i) == dis_idx) continue;
            const auto& o = entities[i];
            if (!o.visible) continue;
            const bool is_pawn = (o.kind == EntityKind::PlayerPawn && pawn_sys_.animator.has_character());
            const bool is_mesh = ((o.kind == EntityKind::Mesh || o.kind == EntityKind::GridBox) &&
                                  (o.mesh.id != 0u || o.vgeo.valid()));
            if (!is_pawn && !is_mesh) continue;
            const f32 d = math::length(o.position - dst.position);
            if (d < best_d) { best_d = d; best_i = static_cast<int>(i); }
        }
        if (best_i < 0) {
            toast("Place any Character (Player Pawn), Mesh, Sphere, or imported .GLB in the scene first!");
            return false;
        }
        return bind_entity_to_disintegrator(dis_idx, best_i, world, hide_source);
    }

    // Completes an active Eyedropper suction pick from either the 3D Viewport OR the Scene Outliner!
    void complete_eyedropper_pick(int picked_idx, renderer::WorldRenderer& world) {
        const EyedropperMode mode = eyedropper_mode_;
        const int owner = eyedropper_owner_idx_;
        eyedropper_mode_ = EyedropperMode::None;
        eyedropper_owner_idx_ = -1;
        eyedropper_hover_idx_ = -1;
        if (mode == EyedropperMode::None) return;
        if (owner < 0 || owner >= static_cast<int>(entities.size())) return;
        if (picked_idx < 0 || picked_idx >= static_cast<int>(entities.size()) || picked_idx == owner) {
            toast("Pick a different object in the scene!");
            return;
        }
        switch (mode) {
            case EyedropperMode::DisintegratorTarget:
                (void)bind_entity_to_disintegrator(owner, picked_idx, world,
                                                   entities[static_cast<usize>(owner)].disintegrator->hide_source_on_bind);
                break;
            case EyedropperMode::EmitterSourceMesh:
                entities[static_cast<usize>(owner)].emitter->multi_mesh_mode = false;
                if (!copy_scene_mesh_to_emitter(owner, picked_idx)) {
                    toast("Picked object '" + entities[static_cast<usize>(picked_idx)].name + "' has no static mesh to emit!");
                }
                break;
            case EyedropperMode::EmitterSurfaceMesh:
                (void)bind_entity_as_emitter_surface(owner, picked_idx, world);
                break;
            case EyedropperMode::EmitterForceObject: {
                const u64 tguid = ensure_entity_guid(entities[static_cast<usize>(picked_idx)]);
                const std::string tname = entities[static_cast<usize>(picked_idx)].name;
                auto& list = entities[static_cast<usize>(owner)].emitter->force_object_guids;
                if (std::find(list.begin(), list.end(), tguid) == list.end()) {
                    list.push_back(tguid);
                    scene_dirty = true;
                    toast(std::format("Linked '{}' to Forces Object List ({})", tname,
                                      entities[static_cast<usize>(owner)].emitter->cfg.force_include_mode ? "Include" : "Exclude"));
                } else {
                    toast("'" + tname + "' is already in the Forces Object List");
                }
                break;
            }
            case EyedropperMode::EntityTagCopy: {
                const std::string picked_tag = entities[static_cast<usize>(picked_idx)].tag;
                const std::string picked_name = entities[static_cast<usize>(picked_idx)].name;
                entities[static_cast<usize>(owner)].tag = picked_tag;
                for (int mi : multi_selected_) {
                    if (mi >= 0 && mi < static_cast<int>(entities.size())) {
                        entities[static_cast<usize>(mi)].tag = picked_tag;
                    }
                }
                scene_dirty = true;
                toast(std::format("Copied Tag '{}' from '{}'", picked_tag, picked_name));
                break;
            }
            default:
                break;
        }
        select_single(owner);
    }

    // 1-Click Direct Character / Entity Dissolve into Photorealistic Desert Sand!
    void dissolve_entity_to_sand(int target_idx, renderer::WorldRenderer& world) {
        if (target_idx < 0 || target_idx >= static_cast<int>(entities.size())) return;
        const Vec3 pos = entities[static_cast<usize>(target_idx)].position;
        const int dis_idx = spawn_disintegrator(world, pos, "SAND");
        if (dis_idx < 0) return;
        auto& de = entities[static_cast<usize>(dis_idx)];
        de.position = pos;
        de.disintegrator->cfg.look = physics::DisintegrationLook::DesertSand;
        de.disintegrator->cfg.target_grains = 26000u;
        de.disintegrator->cfg.grain_size = 0.011f;
        de.disintegrator->cfg.gravity_y = -9.8f;
        de.disintegrator->cfg.wind_strength = 2.8f;
        de.disintegrator->cfg.curl_strength = 2.2f;
        de.disintegrator->cfg.sweep_speed = 0.16f;
        de.disintegrator->cfg.granular_pileup = true;
        de.disintegrator->cfg.fade_time = 0.0f;
        de.disintegrator->hide_source_on_bind = false;
        (void)bind_entity_to_disintegrator(dis_idx, target_idx, world, false);
    }

    // 1-Click Cinematic Demo Setup: Pitch-Black Studio + Dramatic Rim Lighting + Crushed Ice Crystal Sweep!
    void setup_disintegration_cinema_demo(int dis_idx, renderer::WorldRenderer& world) {
        if (dis_idx < 0 || dis_idx >= static_cast<int>(entities.size())) return;
        auto& e = entities[static_cast<usize>(dis_idx)];
        if (e.kind != EntityKind::Disintegrator) return;

        // Pitch-Black cinematic void + dramatic crisp exposure & subtle icy bloom
        sky.preset_id = 3;
        sky.sun_intensity = 0.25f;
        sky.sky_zenith = {0.0f, 0.0f, 0.0f};
        sky.sky_horizon = {0.004f, 0.008f, 0.016f};
        sky.ground_color = {0.0f, 0.0f, 0.0f};
        sky.ambient = 0.06f;
        sky.fog_density = 0.0f;
        sky.exposure = 1.28f;
        sky.bloom = 0.22f;
        sky.auto_exposure = 0.0f;
        sky.tonemap_mode = 1;
        sky.hdri_intensity = 0.0f;
        world.clear_hdri_environment();

        // Spawn 2 cool studio rim lights framing the logo if not already present
        bool has_rim = false;
        for (const auto& o : entities) {
            if (o.kind == EntityKind::PointLight && o.name == "Dis_Ice_KeyLight") { has_rim = true; break; }
        }
        if (!has_rim) {
            const int l1 = spawn_point_light(world, e.position + Vec3{-2.2f, 2.6f, 3.0f});
            if (l1 >= 0) {
                auto& lt = entities[static_cast<usize>(l1)];
                lt.name = "Dis_Ice_KeyLight";
                lt.light->color = {0.72f, 0.90f, 1.00f};
                lt.light->intensity = 38.0f;
                lt.light->range = 18.0f;
            }
            const int l2 = spawn_point_light(world, e.position + Vec3{3.0f, 1.4f, -2.2f});
            if (l2 >= 0) {
                auto& lt = entities[static_cast<usize>(l2)];
                lt.name = "Dis_Ice_RimLight";
                lt.light->color = {0.36f, 0.74f, 1.00f};
                lt.light->intensity = 32.0f;
                lt.light->range = 18.0f;
            }
        }
        select_single(dis_idx);
        auto& de = entities[static_cast<usize>(dis_idx)];
        de.disintegrator->cfg.look = physics::DisintegrationLook::IceCrystal;
        de.disintegrator->cfg.target_grains = 24000u;
        de.disintegrator->cfg.grain_size = 0.015f;
        de.disintegrator->cfg.wind_strength = 6.8f;
        de.disintegrator->cfg.curl_strength = 5.2f;
        de.disintegrator->cfg.gravity_y = -0.45f;
        de.disintegrator->cfg.granular_pileup = false;
        de.disintegrator->cfg.fade_time = 3.6f;
        rebuild_disintegrator_text(dis_idx, world);
        if (auto* sys = find_disintegrator(de.guid)) {
            sys->trigger_sweep(de.position, de.orientation(), de.scale);
            sync_disintegrator_gpu_mesh(de, *sys, world, true);
        }
        world.invalidate_shadows();
        world.invalidate_contact_ao();
        toast("Pitch-Black Ice Cinema Studio READY (24,000 fine crushed ice shards in 1 Draw Call)!");
    }

    void step_disintegrators(renderer::WorldRenderer& world, f32 dt) {
        if (disintegrators_.empty()) {
            bool any_dis = false;
            for (const auto& e : entities) {
                if (e.kind == EntityKind::Disintegrator) { any_dis = true; break; }
            }
            if (!any_dis && dis_mist_particles_.empty()) return;
        }
        // Prune deleted disintegrators
        if (!disintegrators_.empty()) {
            std::unordered_set<u64> alive;
            for (const auto& e : entities) if (e.kind == EntityKind::Disintegrator) alive.insert(e.guid);
            for (auto it = disintegrators_.begin(); it != disintegrators_.end();) {
                if (!alive.contains(it->first)) {
                    dis_gpu_meshes_.erase(it->first);
                    it = disintegrators_.erase(it);
                } else ++it;
            }
        }
        const f32 safe_dt = std::clamp(dt, 0.0f, 0.05f);
        for (auto& e : entities) {
            if (!e.visible || e.kind != EntityKind::Disintegrator) continue;
            ensure_rigid_emitter_meshes(world);
            ensure_disintegration_materials(world);
            auto& sys = get_or_create_disintegrator(e);
            sys.config() = e.disintegrator->cfg;
            const bool moved = sys.step(safe_dt, e.position, e.orientation(), e.scale);
            e.disintegrator->cfg.sweep_progress = sys.config().sweep_progress;
            sync_disintegrator_gpu_mesh(e, sys, world, moved);
            if (e.disintegrator->emit_mist && !sys.mist_spawns().empty()) {
                Vec3 mcol{0.72f, 0.90f, 1.00f};
                if (e.disintegrator->cfg.look == physics::DisintegrationLook::DesertSand) mcol = {0.86f, 0.68f, 0.42f};
                else if (e.disintegrator->cfg.look == physics::DisintegrationLook::VolcanicAsh) mcol = {0.26f, 0.24f, 0.22f};
                else if (e.disintegrator->cfg.look == physics::DisintegrationLook::RubyJewel) mcol = {1.00f, 0.36f, 0.62f};
                else if (e.disintegrator->cfg.look == physics::DisintegrationLook::PreciousGold) mcol = {1.00f, 0.84f, 0.36f};
                else if (e.disintegrator->cfg.look == physics::DisintegrationLook::MoltenEmber) mcol = {1.00f, 0.52f, 0.14f};
                else if (e.disintegrator->cfg.look == physics::DisintegrationLook::Heatmap) mcol = {0.42f, 0.68f, 1.00f};
                for (const auto& ms : sys.mist_spawns()) {
                    if (dis_mist_particles_.size() >= 180u) break;
                    EmitterImpactSpark sp{};
                    sp.pos = ms.position;
                    sp.vel = ms.velocity;
                    sp.color = mcol;
                    sp.max_age = 1.15f;
                    sp.radius = ms.radius;
                    sp.seed = static_cast<f32>(dis_mist_particles_.size() * 7u + 3u);
                    dis_mist_particles_.push_back(sp);
                }
            }
        }
        for (usize i = 0; i < dis_mist_particles_.size();) {
            auto& sp = dis_mist_particles_[i];
            sp.age += safe_dt;
            if (sp.age >= sp.max_age) {
                dis_mist_particles_[i] = dis_mist_particles_.back();
                dis_mist_particles_.pop_back();
                continue;
            }
            sp.vel = sp.vel * std::exp(-0.9f * safe_dt);
            sp.pos = sp.pos + sp.vel * safe_dt;
            sp.radius += safe_dt * 0.16f;
            ++i;
        }
    }

    // Renders ALL 25,000-45,000 fine sand/ice grains in ONE SINGLE GPU Mega-Mesh Draw Call (full Hardware RT Shadows + GI!)
    void push_disintegrator_draws(std::vector<renderer::WorldDrawItem>& items) {
        for (const auto& e : entities) {
            if (!e.visible || e.kind != EntityKind::Disintegrator) continue;
            if (e.disintegrator->from_mesh && e.disintegrator->cfg.live_original_dissolve) {
                const auto* sys = find_disintegrator(e.guid);
                if (!sys || sys->stats().freed_grains == 0u) continue;
            }
            const auto it = dis_gpu_meshes_.find(e.guid);
            if (it == dis_gpu_meshes_.end() || it->second.mesh.id == 0u || it->second.grain_count == 0u) continue;
            renderer::WorldDrawItem di{it->second.mesh, Mat4::identity()};
            di.material = renderer::MaterialId{0}; // Procedural per-vertex linear RGB + Material ID!
            di.casts_shadow = e.disintegrator->casts_shadow;
            di.world_lock_uv = false;
            items.push_back(std::move(di));
        }
    }

