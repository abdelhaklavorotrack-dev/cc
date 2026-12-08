    // =========================================================================
    // NOVA STUDIO 1.0 — INTERACTIVE STUDIO HDRI CREATOR & COLOR/CONTRAST EDITOR
    // Features:
    //   - Live 2D Equirectangular 360° x 180° Interactive Studio Softbox Canvas
    //     (Click & Drag Key / Fill / Rim / Strip Softboxes in real time!)
    //   - 6 Built-in Studio Photography Presets (Pixar Pastel Clay, Softbox Pro,
    //     Automotive Showroom, Cyberpunk Neon, Golden Loft, Pure White Cove)
    //   - Non-Destructive HDR Color Grading (Intensity, HDR Contrast, Saturation,
    //     Warmth/Kelvin, RGB Tint, Cyclorama Zenith/Horizon/Floor Bounce)
    //     working on BOTH Procedural Studio Domes AND Imported .hdr/.exr files!
    //   - Automatic Key-Softbox -> Hardware RT Soft Sun Shadow coupling + .hdr Export!
    // =========================================================================

    static u16 hdri_f32_to_f16(f32 val) noexcept {
        const u32 f = std::bit_cast<u32>(val);
        const u32 sign = (f >> 16u) & 0x8000u;
        const i32 exp = static_cast<i32>((f >> 23u) & 0xFFu) - 127 + 15;
        u32 mant = f & 0x007FFFFFu;
        if (exp <= 0) {
            if (exp < -10) return static_cast<u16>(sign);
            mant = (mant | 0x00800000u) >> static_cast<u32>(1 - exp);
            return static_cast<u16>(sign | ((mant + 0x00001000u) >> 13u));
        }
        if (exp >= 31) {
            return static_cast<u16>(sign | 0x7BFFu); // clamp finite max half-float (65504) -> zero Inf/NaN!
        }
        return static_cast<u16>(sign | (static_cast<u32>(exp) << 10u) | ((mant + 0x00001000u) >> 13u));
    }

    static f32 hdri_f16_to_f32(u16 h) noexcept {
        const u32 sign = (static_cast<u32>(h) & 0x8000u) << 16u;
        const u32 exp  = (static_cast<u32>(h) >> 10u) & 0x1Fu;
        const u32 mant = static_cast<u32>(h) & 0x03FFu;
        u32 bits = 0u;
        if (exp == 0u) {
            if (mant == 0u) bits = sign;
            else {
                u32 m = mant, e = 127u - 14u;
                while ((m & 0x0400u) == 0u) { m <<= 1u; --e; }
                bits = sign | (e << 23u) | ((m & 0x03FFu) << 13u);
            }
        } else if (exp == 31u) {
            bits = sign | 0x7F800000u | (mant << 13u);
        } else {
            bits = sign | ((exp + 127u - 15u) << 23u) | (mant << 13u);
        }
        return std::bit_cast<f32>(bits);
    }

    static Vec3 hdri_dir_from_angles_deg(f32 az_deg, f32 el_deg) noexcept {
        const f32 phi = math::radians(az_deg);
        const f32 lat = math::radians(std::clamp(el_deg, -89.0f, 89.0f));
        const f32 cl = std::cos(lat);
        return {cl * std::cos(phi), std::sin(lat), cl * std::sin(phi)};
    }

    void apply_hdri_studio_preset(int preset_id) {
        auto& hs = hdri_studio_;
        hs.initialized = true;
        hs.active = true;
        sky.dynamic_360_sky = false;
        sky.animate_day_cycle = false;
        sky.hdri_path.clear();
        hs.preset_idx = preset_id;
        hs.has_external_base = false;
        hs.external_name.clear();
        hs.ext_rgb.clear();
        hs.exposure_gain = 1.00f;
        hs.hdr_contrast = 1.00f;
        hs.saturation = 1.00f;
        hs.warmth = 0.00f;
        hs.color_tint = {1.0f, 1.0f, 1.0f};
        hs.lights.clear();

        auto add_box = [&](std::string nm, u8 shp, f32 az, f32 el, f32 w, f32 h, f32 fth, f32 tilt, Vec3 col, f32 inten) {
            StudioSoftbox sb;
            sb.name = std::move(nm);
            sb.enabled = true;
            sb.shape = shp;
            sb.azimuth_deg = az;
            sb.elevation_deg = el;
            sb.width_deg = w;
            sb.height_deg = h;
            sb.feather = fth;
            sb.tilt_deg = tilt;
            sb.color = col;
            sb.intensity = inten;
            hs.lights.push_back(std::move(sb));
        };

        if (preset_id == 0) {
            // 0: PIXAR PASTEL CLAY STUDIO (Warm Cream Infinity Cyclorama + Buttery Giant Softbox + Rose Fill!)
            hs.zenith_color  = {0.95f, 0.85f, 0.80f};
            hs.horizon_color = {0.98f, 0.89f, 0.84f};
            hs.ground_color  = {0.94f, 0.81f, 0.74f};
            hs.hdr_contrast  = 1.05f;
            add_box("Key Softbox (Warm)", 0, -48.0f, 40.0f, 54.0f, 44.0f, 0.72f,  0.0f, {1.00f, 0.93f, 0.84f}, 4.8f);
            add_box("Rose Fill Dish",     1,  58.0f, 22.0f, 48.0f, 42.0f, 0.82f,  0.0f, {1.00f, 0.82f, 0.84f}, 2.1f);
            add_box("Top Velvet Bounce",  1,   0.0f, 78.0f, 70.0f, 52.0f, 0.90f,  0.0f, {1.00f, 0.95f, 0.91f}, 1.6f);
            sky.hdri_intensity = 1.00f;
            sky.hdri_backdrop_blur = 0.25f;
            sky.hdri_bg_brightness = 1.05f;
            sky.tonemap_mode = 2; // Khronos PBR Neutral -> pure creamy oranges, pinks & reds!
            sky.bloom = 0.02f;
        } else if (preset_id == 1) {
            // 1: PRODUCT SOFTBOX PRO (Apple / Commercial Dark Slate LookDev)
            hs.zenith_color  = {0.06f, 0.08f, 0.12f};
            hs.horizon_color = {0.04f, 0.05f, 0.08f};
            hs.ground_color  = {0.03f, 0.04f, 0.06f};
            hs.hdr_contrast  = 1.18f;
            add_box("Main Key Softbox",   0, -42.0f, 38.0f, 38.0f, 28.0f, 0.28f, -8.0f, {1.00f, 0.96f, 0.90f}, 9.5f);
            add_box("Cool Fill Softbox",  0,  55.0f, 20.0f, 42.0f, 32.0f, 0.45f,  6.0f, {0.72f, 0.86f, 1.00f}, 3.6f);
            add_box("Crisp Rim Strip",    2, 148.0f, 34.0f, 52.0f, 12.0f, 0.18f,  0.0f, {0.90f, 0.96f, 1.00f}, 8.2f);
            sky.hdri_intensity = 1.00f;
            sky.hdri_backdrop_blur = 0.0f;
            sky.hdri_bg_brightness = 0.95f;
            sky.tonemap_mode = 0; // AgX Filmic
        } else if (preset_id == 2) {
            // 2: AUTOMOTIVE SHOWROOM (Long Ceiling Strips + Glossy Dark Horizon)
            hs.zenith_color  = {0.05f, 0.06f, 0.09f};
            hs.horizon_color = {0.02f, 0.025f, 0.04f};
            hs.ground_color  = {0.04f, 0.045f, 0.06f};
            hs.hdr_contrast  = 1.28f;
            add_box("Ceiling Strip L",    2, -32.0f, 64.0f, 92.0f, 11.0f, 0.12f,  0.0f, {1.00f, 0.98f, 0.95f}, 11.5f);
            add_box("Ceiling Strip R",    2,  32.0f, 64.0f, 92.0f, 11.0f, 0.12f,  0.0f, {0.92f, 0.96f, 1.00f}, 10.5f);
            add_box("Horizon Belt Warm",  2, -85.0f, 12.0f, 64.0f,  9.0f, 0.30f,  0.0f, {1.00f, 0.74f, 0.42f}, 4.8f);
            add_box("Horizon Belt Cool",  2,  88.0f, 14.0f, 64.0f,  9.0f, 0.30f,  0.0f, {0.38f, 0.72f, 1.00f}, 4.8f);
            sky.hdri_intensity = 1.05f;
            sky.hdri_backdrop_blur = 0.0f;
            sky.hdri_bg_brightness = 1.0f;
        } else if (preset_id == 3) {
            // 3: CYBERPUNK NEON LAB (Deep Midnight + Electric Cyan & Magenta/Amber Tubes)
            hs.zenith_color  = {0.015f, 0.020f, 0.045f};
            hs.horizon_color = {0.025f, 0.018f, 0.050f};
            hs.ground_color  = {0.012f, 0.015f, 0.030f};
            hs.hdr_contrast  = 1.32f;
            add_box("Cyan Laser Strip",   2, -52.0f, 28.0f, 56.0f, 10.0f, 0.16f, -15.0f, {0.12f, 0.92f, 1.00f}, 12.0f);
            add_box("Magenta Rim Tube",   2,  62.0f, 24.0f, 52.0f, 11.0f, 0.20f,  15.0f, {1.00f, 0.20f, 0.72f}, 10.5f);
            add_box("Amber Overhead",     0,   5.0f, 70.0f, 34.0f, 20.0f, 0.42f,   0.0f, {1.00f, 0.68f, 0.22f}, 5.5f);
            sky.hdri_intensity = 1.05f;
            sky.hdri_bg_brightness = 1.0f;
        } else if (preset_id == 4) {
            // 4: WARM GOLDEN ATELIER (Sunlit Artist Window + Sky Fill + Wood Bounce)
            hs.zenith_color  = {0.32f, 0.48f, 0.74f};
            hs.horizon_color = {0.58f, 0.62f, 0.68f};
            hs.ground_color  = {0.42f, 0.30f, 0.20f};
            hs.hdr_contrast  = 1.12f;
            add_box("Atelier Window Key", 0, -38.0f, 32.0f, 34.0f, 44.0f, 0.24f,  0.0f, {1.00f, 0.85f, 0.64f}, 11.0f);
            add_box("North Sky Fill",     1,  72.0f, 36.0f, 58.0f, 46.0f, 0.75f,  0.0f, {0.62f, 0.80f, 1.00f}, 3.2f);
            sky.hdri_intensity = 1.00f;
            sky.hdri_backdrop_blur = 1.2f;
            sky.hdri_bg_brightness = 0.90f;
        } else {
            // 5: PURE WHITE CYCLORAMA (Clean E-Commerce High-Key Infinity Cove)
            hs.zenith_color  = {0.96f, 0.97f, 0.99f};
            hs.horizon_color = {1.00f, 1.00f, 1.00f};
            hs.ground_color  = {0.92f, 0.93f, 0.95f};
            hs.hdr_contrast  = 1.02f;
            add_box("High-Key Softbox",   0, -40.0f, 46.0f, 52.0f, 40.0f, 0.65f,  0.0f, {1.00f, 0.99f, 0.97f}, 4.5f);
            add_box("Wrap Fill R",        1,  55.0f, 28.0f, 50.0f, 44.0f, 0.80f,  0.0f, {0.96f, 0.98f, 1.00f}, 2.4f);
            sky.hdri_intensity = 1.00f;
            sky.hdri_backdrop_blur = 0.2f;
            sky.hdri_bg_brightness = 1.10f;
            sky.tonemap_mode = 2; // PBR Neutral keeps white cyclorama pure!
        }
        hs.selected_light = hs.lights.empty() ? -1 : 0;
        hs.dirty = true;
    }

    void open_hdri_studio(bool dock_split = true) {
        if (!hdri_studio_.initialized) {
            apply_hdri_studio_preset(0);
        }
        win_hdri_studio_.open = true;
        win_hdri_studio_.minimized = false;
        win_hdri_studio_.z_order = ++floating_z_counter_;
        if (dock_split) {
            dock_window_as_tab(5, true);
        }
    }

    bool import_external_base_into_hdri_studio(const std::filesystem::path& p) {
        renderer::HdriImage raw;
        std::string err;
        if (!renderer::load_hdri_image(p, raw, &err, 1024u) || raw.width == 0u || raw.height == 0u) {
            toast("HDRI load failed: " + err);
            return false;
        }
        auto& hs = hdri_studio_;
        hs.initialized = true;
        hs.active = true;
        sky.dynamic_360_sky = false;
        sky.animate_day_cycle = false;
        sky.hdri_path.clear();
        hs.has_external_base = true;
        hs.external_name = p.filename().string();
        hs.ext_w = 512u;
        hs.ext_h = 256u;
        hs.ext_rgb.resize(static_cast<usize>(hs.ext_w) * hs.ext_h * 3u);
        for (u32 y = 0; y < hs.ext_h; ++y) {
            const u32 sy = std::min(raw.height - 1u, (y * raw.height) / hs.ext_h);
            for (u32 x = 0; x < hs.ext_w; ++x) {
                const u32 sx = std::min(raw.width - 1u, (x * raw.width) / hs.ext_w);
                const usize si = (static_cast<usize>(sy) * raw.width + sx) * 4u;
                const usize di = (static_cast<usize>(y) * hs.ext_w + x) * 3u;
                hs.ext_rgb[di + 0u] = hdri_f16_to_f32(raw.rgba16f[si + 0u]);
                hs.ext_rgb[di + 1u] = hdri_f16_to_f32(raw.rgba16f[si + 1u]);
                hs.ext_rgb[di + 2u] = hdri_f16_to_f32(raw.rgba16f[si + 2u]);
            }
        }
        hs.lights.clear(); // Start clean so user grades the imported HDRI or adds extra rim/key softboxes on top!
        hs.selected_light = -1;
        hs.exposure_gain = 1.0f;
        hs.hdr_contrast = 1.0f;
        hs.saturation = 1.0f;
        hs.warmth = 0.0f;
        hs.color_tint = {1.0f, 1.0f, 1.0f};
        hs.dirty = true;
        toast("Loaded into HDRI Studio: " + hs.external_name);
        return true;
    }

    // Exports the synthesized + color-graded 360° Studio HDRI as a lossless Radiance .hdr (RGBE) file!
    bool export_studio_hdri_to_disk(const std::filesystem::path& out_path) {
        const auto& img = hdri_studio_.working_hdri;
        if (img.width == 0u || img.height == 0u || img.rgba16f.empty()) return false;
        std::ofstream f(out_path, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        const std::string hdr = std::format("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {} +X {}\n", img.height, img.width);
        f.write(hdr.data(), static_cast<std::streamsize>(hdr.size()));
        std::vector<u8> row(static_cast<usize>(img.width) * 4u);
        for (u32 y = 0; y < img.height; ++y) {
            for (u32 x = 0; x < img.width; ++x) {
                const usize si = (static_cast<usize>(y) * img.width + x) * 4u;
                const f32 r = std::max(0.0f, hdri_f16_to_f32(img.rgba16f[si + 0u]));
                const f32 g = std::max(0.0f, hdri_f16_to_f32(img.rgba16f[si + 1u]));
                const f32 b = std::max(0.0f, hdri_f16_to_f32(img.rgba16f[si + 2u]));
                const f32 v = std::max({r, g, b});
                const usize di = static_cast<usize>(x) * 4u;
                if (v < 1e-32f) {
                    row[di] = row[di + 1] = row[di + 2] = row[di + 3] = 0u;
                } else {
                    int e = 0;
                    const f32 m = std::frexp(v, &e) * 256.0f / v;
                    row[di + 0u] = static_cast<u8>(std::clamp(r * m, 0.0f, 255.0f));
                    row[di + 1u] = static_cast<u8>(std::clamp(g * m, 0.0f, 255.0f));
                    row[di + 2u] = static_cast<u8>(std::clamp(b * m, 0.0f, 255.0f));
                    row[di + 3u] = static_cast<u8>(std::clamp(e + 128, 0, 255));
                }
            }
            f.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
        }
        return true;
    }

    // Synthesizes the 512x256 RGBA16F Studio HDRI + applies HDR Color/Contrast/Intensity Grading + uploads zero-stall!
    void rebuild_studio_hdri(renderer::WorldRenderer& world, rhi::Device& dev) {
        auto& hs = hdri_studio_;
        constexpr u32 kW = 512u;
        constexpr u32 kH = 256u;
        hs.working_hdri.width = kW;
        hs.working_hdri.height = kH;
        hs.working_hdri.rgba16f.resize(static_cast<usize>(kW) * kH * 4u);
        hs.working_hdri.info.width = kW;
        hs.working_hdri.info.height = kH;
        hs.working_hdri.info.format_label = hs.has_external_base ? ("Graded " + hs.external_name) : "NOVA Studio HDRI";

        // Precompute orthonormal frames for active studio softboxes (fast tangent-plane projection!)
        struct BakedBox {
            Vec3 dir, right, up, rad;
            f32 tan_hw, tan_hh, fth;
            u8 shape;
        };
        std::vector<BakedBox> boxes;
        boxes.reserve(hs.lights.size());
        f32 best_power = -1.0f;
        Vec3 dom_dir{0.42f, 0.68f, -0.52f};
        Vec3 dom_col{1.0f, 0.94f, 0.88f};
        f32 dom_soft = 0.12f;
        f32 dom_sun_i = 1.8f;

        for (const auto& sb : hs.lights) {
            if (!sb.enabled || sb.intensity <= 0.001f) continue;
            const Vec3 d = math::normalize(hdri_dir_from_angles_deg(sb.azimuth_deg, sb.elevation_deg));
            const Vec3 ref_up = (std::abs(d.y) > 0.97f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{0.0f, 1.0f, 0.0f};
            const Vec3 r0 = math::normalize(math::cross(ref_up, d));
            const Vec3 u0 = math::cross(d, r0);
            const f32 tr = math::radians(sb.tilt_deg);
            const f32 ct = std::cos(tr), st = std::sin(tr);
            BakedBox bb{};
            bb.dir = d;
            bb.right = r0 * ct + u0 * st;
            bb.up    = u0 * ct - r0 * st;
            bb.tan_hw = std::tan(math::radians(std::clamp(sb.width_deg * 0.5f, 1.5f, 82.0f)));
            bb.tan_hh = std::tan(math::radians(std::clamp(sb.height_deg * 0.5f, 1.5f, 82.0f)));
            bb.fth = std::clamp(sb.feather, 0.02f, 1.0f);
            bb.rad = sb.color * sb.intensity;
            bb.shape = sb.shape;
            boxes.push_back(bb);

            const f32 lum = (sb.color.x * 0.2126f + sb.color.y * 0.7152f + sb.color.z * 0.0722f) * sb.intensity *
                            (sb.width_deg * sb.height_deg * 0.001f);
            if (lum > best_power && d.y > 0.02f) {
                best_power = lum;
                dom_dir = d;
                dom_col = sb.color;
                const f32 avg_deg = 0.5f * (sb.width_deg + sb.height_deg);
                dom_soft = std::clamp(math::radians(avg_deg * 0.16f) + sb.feather * 0.055f, 0.015f, 0.19f);
                dom_sun_i = std::clamp(sb.intensity * 0.34f, 0.35f, 4.2f);
            }
        }

        // Precompute sin/cos tables across 512 columns for ultra-fast <0.7 ms synthesis!
        std::array<f32, kW> cos_phi{}, sin_phi{};
        for (u32 x = 0; x < kW; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kW);
            const f32 phi = (u - 0.5f) * (2.0f * math::kPi);
            cos_phi[x] = std::cos(phi);
            sin_phi[x] = std::sin(phi);
        }

        // Kelvin warmth multiplier
        const Vec3 warm_wb{
            std::max(0.1f, 1.0f + hs.warmth * 0.28f) * hs.color_tint.x,
            std::max(0.1f, 1.0f + hs.warmth * 0.04f) * hs.color_tint.y,
            std::max(0.1f, 1.0f - hs.warmth * 0.30f) * hs.color_tint.z,
        };
        const f32 gain = std::max(0.02f, hs.exposure_gain);
        const f32 contrast = std::clamp(hs.hdr_contrast, 0.35f, 2.60f);
        const f32 sat = std::clamp(hs.saturation, 0.0f, 2.20f);

        constexpr u32 kPrevW = 256u;
        constexpr u32 kPrevH = 128u;
        std::vector<u8> prev_rgba(static_cast<usize>(kPrevW) * kPrevH * 4u, 255u);
        f64 sum_lum = 0.0;
        f32 peak_lum = 0.0f;

        for (u32 y = 0; y < kH; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kH);
            const f32 lat = (0.5f - v) * math::kPi;
            const f32 cl = std::cos(lat);
            const f32 dy = std::sin(lat);

            for (u32 x = 0; x < kW; ++x) {
                const Vec3 d{cl * cos_phi[x], dy, cl * sin_phi[x]};

                // 1. Base Panorama: either External .hdr/.exr OR Smooth 3-Zone Studio Cyclorama!
                Vec3 c{0.0f, 0.0f, 0.0f};
                if (hs.has_external_base && hs.ext_w == kW && hs.ext_h == kH) {
                    const usize ei = (static_cast<usize>(y) * kW + x) * 3u;
                    c = {hs.ext_rgb[ei + 0u], hs.ext_rgb[ei + 1u], hs.ext_rgb[ei + 2u]};
                } else {
                    if (dy >= 0.0f) {
                        const f32 t = std::pow(dy, 0.62f);
                        c = math::lerp(hs.horizon_color, hs.zenith_color, t);
                    } else {
                        const f32 t = std::pow(-dy, 0.55f);
                        c = math::lerp(hs.horizon_color, hs.ground_color, t);
                    }
                }

                // 2. Additive Studio Softbox / Dish / Strip Emitters in Tangent Space
                for (const BakedBox& bb : boxes) {
                    const f32 dz = math::dot(d, bb.dir);
                    if (dz <= 0.05f) continue;
                    const f32 inv_z = 1.0f / dz;
                    const f32 su = math::dot(d, bb.right) * inv_z / bb.tan_hw;
                    const f32 sv = math::dot(d, bb.up) * inv_z / bb.tan_hh;
                    f32 dist_norm = 0.0f;
                    if (bb.shape == 1u) {
                        // Round Studio Dish / Umbrella
                        dist_norm = std::sqrt(su * su + sv * sv);
                    } else if (bb.shape == 2u) {
                        // Linear Light Strip / Neon Tube (rounded stadium ends)
                        const f32 ax = std::max(0.0f, std::abs(su) - 0.65f) / 0.35f;
                        dist_norm = std::sqrt(ax * ax + sv * sv);
                    } else {
                        // Photographer's Feathered Rectangular Softbox (rounded superellipse corners)
                        const f32 ax = std::abs(su), ay = std::abs(sv);
                        dist_norm = std::pow(std::pow(ax, 4.0f) + std::pow(ay, 4.0f), 0.25f);
                    }
                    if (dist_norm < 1.0f + bb.fth) {
                        const f32 inner = 1.0f - bb.fth * 0.75f;
                        const f32 t = std::clamp((dist_norm - inner) / std::max(1.0f + bb.fth - inner, 1e-3f), 0.0f, 1.0f);
                        const f32 falloff = 1.0f - t * t * (3.0f - 2.0f * t);
                        c = c + bb.rad * (falloff * falloff);
                    }
                }

                // 3. Global Non-Destructive HDR Grading: Warmth/Tint -> Intensity -> HDR Contrast (pivot 0.18) -> Saturation!
                c = {c.x * warm_wb.x * gain, c.y * warm_wb.y * gain, c.z * warm_wb.z * gain};
                if (std::abs(contrast - 1.0f) > 0.005f) {
                    auto piv = [&](f32 v_in) noexcept -> f32 {
                        return 0.18f * std::pow(std::max(v_in / 0.18f, 1e-5f), contrast);
                    };
                    c = {piv(c.x), piv(c.y), piv(c.z)};
                }
                const f32 luma = c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
                c = {std::max(0.0f, luma + (c.x - luma) * sat),
                     std::max(0.0f, luma + (c.y - luma) * sat),
                     std::max(0.0f, luma + (c.z - luma) * sat)};

                const f32 fin_lum = c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
                sum_lum += static_cast<f64>(fin_lum);
                peak_lum = std::max(peak_lum, fin_lum);

                const usize oi = (static_cast<usize>(y) * kW + x) * 4u;
                hs.working_hdri.rgba16f[oi + 0u] = hdri_f32_to_f16(c.x);
                hs.working_hdri.rgba16f[oi + 1u] = hdri_f32_to_f16(c.y);
                hs.working_hdri.rgba16f[oi + 2u] = hdri_f32_to_f16(c.z);
                hs.working_hdri.rgba16f[oi + 3u] = hdri_f32_to_f16(1.0f);

                // Downsample 2x2 directly into the 256x128 UI Panorama Map texture!
                if ((x & 1u) == 0u && (y & 1u) == 0u) {
                    auto tm_u8 = [](f32 hdr_v) noexcept -> u8 {
                        const f32 m = std::max(0.0f, hdr_v * 0.75f);
                        const f32 tm = (m * (2.51f * m + 0.03f)) / (m * (2.43f * m + 0.59f) + 0.14f);
                        return static_cast<u8>(std::clamp(std::pow(std::clamp(tm, 0.0f, 1.0f), 1.0f / 2.2f) * 255.0f + 0.5f, 0.0f, 255.0f));
                    };
                    const usize pi = (static_cast<usize>(y >> 1u) * kPrevW + (x >> 1u)) * 4u;
                    prev_rgba[pi + 0u] = tm_u8(c.x);
                    prev_rgba[pi + 1u] = tm_u8(c.y);
                    prev_rgba[pi + 2u] = tm_u8(c.z);
                    prev_rgba[pi + 3u] = 255u;
                }
            }
        }

        hs.key_dir = dom_dir;
        hs.key_color = dom_col;
        hs.key_softness_rad = dom_soft;
        hs.key_sun_intensity = dom_sun_i * gain;
        hs.working_hdri.info.dominant_dir = dom_dir;
        hs.working_hdri.info.dominant_color = dom_col;
        hs.working_hdri.info.peak_luminance = peak_lum;
        hs.working_hdri.info.avg_luminance = static_cast<f32>(sum_lum / static_cast<f64>(kW * kH));

        if (hs.active) {
            (void)world.set_hdri_image(hs.working_hdri);
            if (sky.hdri_intensity <= 0.02f) sky.hdri_intensity = 1.0f;
        }

        const u32 rslot = hs.map_ring_idx++ & 3u;
        if (hs.map_tex_ring[rslot].valid()) {
            dev.destroy(hs.map_tex_ring[rslot]);
        }
        hs.map_tex_ring[rslot] = dev.create_texture({kPrevW, kPrevH, rhi::Format::RGBA8_sRGB, false, true, prev_rgba.data(), false});
        hs.map_tex = hs.map_tex_ring[rslot];
        hs.dirty = false;
    }

    void draw_hdri_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                 const platform::Input& input, f32 sc, bool focused, bool lmb_dbl) {
        if (!hdri_studio_.initialized) {
            apply_hdri_studio_preset(0);
        }
        const auto& theme = renderer::kNovaStudioTheme;
        const Vec4 col_bg      = theme.well;
        const Vec4 col_card    = theme.card;
        const Vec4 col_hover   = theme.card_hover;
        const Vec4 col_border  = theme.border;
        const Vec4 col_text    = theme.text;
        const Vec4 col_muted   = theme.muted_text;
        const Vec4 col_accent  = theme.accent;
        const Vec4 col_green   = theme.positive;
        const Vec4 col_amber   = theme.warning;
        const Vec4 col_danger  = theme.danger;
        const Vec4 col_violet  = Vec4{0.70f, 0.44f, 1.00f, 1.0f};
        const Vec4 col_cyan    = Vec4{0.22f, 0.88f, 0.96f, 1.0f};

        const std::string title = hdri_studio_.has_external_base
            ? ("NOVA HDRI Light Studio  -  " + hdri_studio_.external_name)
            : "NOVA HDRI Light Studio  -  360 Studio Softbox & Color Grading";
        if (!uictx.begin_floating_window(win_hdri_studio_, title, renderer::UiIcon::Sun, col_amber,
                                         floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }

        if (hdri_studio_.dirty || !hdri_studio_.map_tex.valid()) {
            rebuild_studio_hdri(world, ui.device());
        }

        const f32 cx = uictx.x;
        const f32 cy = uictx.y;
        const f32 cw = uictx.w;
        const f32 ch = std::max(300.0f * sc, (win_hdri_studio_.y + win_hdri_studio_.h) * sc - cy - 6.0f * sc);
        const f32 mx = uictx.mx;
        const f32 my = uictx.my;
        const bool lmb_p = uictx.lmb_press && !uictx.blocked;
        const bool lmb_d = uictx.lmb_down;
        if (!lmb_d) {
            hdri_studio_.dragging_light = -1;
            hdri_studio_.active_slider = -1;
        }

        auto hit = [&](f32 x, f32 y, f32 w, f32 h) noexcept -> bool {
            return !uictx.blocked && mx >= x && mx <= x + w && my >= y && my <= y + h;
        };
        auto pill = [&](f32 x, f32 y, f32 w, f32 h, std::string_view lbl, bool act, const Vec4& acc, f32 fsz = 10.0f) -> bool {
            const bool hov = hit(x, y, w, h);
            ui.rect_rounded(x, y, w, h, 5.0f * sc,
                            act ? renderer::ui_tint(col_card, acc, 0.32f) : (hov ? col_hover : col_card),
                            act ? acc : (hov ? theme.border_strong : col_border), 1.0f * sc);
            const std::string fit = renderer::ui_fit_label(ui, lbl, fsz * sc, std::max(8.0f * sc, w - 8.0f * sc));
            const f32 tw = ui.measure_text(fit, fsz * sc);
            ui.text(x + (w - tw) * 0.5f, uictx.text_y(y, h, fsz * sc), fit, fsz * sc, act ? col_text : (hov ? col_text : col_muted));
            return hov && lmb_p;
        };
        auto scrub = [&](int sid, f32 x, f32 y, f32 w, f32 h, std::string_view lbl, f32& val,
                         f32 mn, f32 mxv, const Vec4& acc, const char* fmt = "%.2f") -> bool {
            const bool hov = hit(x, y, w, h);
            if (hov && lmb_p) {
                hdri_studio_.active_slider = sid;
                active_slider_id_ = static_cast<u32>(9700 + sid);
                // Relative scrub: a click alone never changes the value; dragging moves it from where it was.
                hdri_studio_.scrub_start_mx = mx;
                hdri_studio_.scrub_start_val = val;
            }
            const bool drag = (hdri_studio_.active_slider == sid && lmb_d);
            bool chg = false;
            if (drag) {
                const bool fine = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
                const f32 span = std::max(w - 6.0f * sc, 1.0f);
                const f32 dt_frac = (mx - hdri_studio_.scrub_start_mx) / span * (fine ? 0.1f : 1.0f);
                const f32 nv = std::clamp(hdri_studio_.scrub_start_val + dt_frac * (mxv - mn), mn, mxv);
                if (std::abs(nv - val) > 1e-4f) { val = nv; chg = true; }
            }
            const f32 frac = std::clamp((val - mn) / std::max(mxv - mn, 1e-5f), 0.0f, 1.0f);
            ui.rect_rounded(x, y, w, h, 4.0f * sc, col_bg, (drag || hov) ? acc : col_border, 1.0f * sc);
            if (frac > 0.003f) {
                ui.rect_rounded(x + 1.0f * sc, y + 1.0f * sc, std::max(3.0f * sc, (w - 2.0f * sc) * frac),
                                h - 2.0f * sc, 3.0f * sc, renderer::ui_alpha(acc, drag ? 0.46f : 0.28f));
            }
            char buf[48]{};
            std::snprintf(buf, sizeof(buf), fmt, static_cast<double>(val));
            ui.text(x + 6.0f * sc, uictx.text_y(y, h, 9.8f * sc), lbl, 9.8f * sc, col_text);
            const f32 vw = ui.measure_text(buf, 9.8f * sc);
            ui.text(x + w - vw - 6.0f * sc, uictx.text_y(y, h, 9.8f * sc), buf, 9.8f * sc, acc);
            return chg;
        };

        bool dirty = false;

        // =====================================================================
        // TOP BAR: 6 STUDIO PRESETS + [Import HDR] + [Save .hdr] + [Active Toggle]
        // =====================================================================
        const f32 bar_h = 26.0f * sc;
        ui.rect_rounded(cx, cy, cw, bar_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
        {
            static constexpr const char* kPresets[6] = {
                "Clay", "Softbox Pro", "Showroom", "Neon Lab", "Golden Loft", "White Cove"
            };
            const Vec4 pcols[6] = {col_amber, col_accent, col_cyan, col_violet, col_amber, col_green};
            f32 px = cx + 3.0f * sc;
            const f32 py = cy + 3.0f * sc;
            const f32 ph = bar_h - 6.0f * sc;
            const f32 right_res = 208.0f * sc;
            const f32 pw = std::clamp((cw - right_res - 24.0f * sc) / 6.0f, 54.0f * sc, 92.0f * sc);
            for (int i = 0; i < 6; ++i) {
                if (px + pw > cx + cw - right_res) break;
                const bool is_cur = (!hdri_studio_.has_external_base && hdri_studio_.preset_idx == i && hdri_studio_.active);
                if (pill(px, py, pw, ph, kPresets[i], is_cur, pcols[i], 9.4f)) {
                    apply_hdri_studio_preset(i);
                    dirty = true;
                }
                px += pw + 3.0f * sc;
            }

            f32 rx = cx + cw - 3.0f * sc;
            const f32 on_w = 60.0f * sc;
            rx -= on_w;
            if (pill(rx, py, on_w, ph, hdri_studio_.active ? "HDRI: ON" : "HDRI: OFF", hdri_studio_.active, col_green, 9.4f)) {
                hdri_studio_.active = !hdri_studio_.active;
                if (hdri_studio_.active) {
                    sky.dynamic_360_sky = false;
                    sky.animate_day_cycle = false;
                    sky.hdri_path.clear();
                    dirty = true;
                } else {
                    world.clear_hdri_environment();
                    apply_sky_preset(sky.preset_id);
                    world.invalidate_shadows();
                    world.invalidate_contact_ao();
                    toast("Studio HDRI disabled -> Physical Sky restored");
                }
            }
            rx -= 66.0f * sc + 3.0f * sc;
            if (pill(rx, py, 66.0f * sc, ph, "Save .hdr", false, col_cyan, 9.4f)) {
                std::error_code ec;
                const auto dir = asset_vfs_.root() / "Textures";
                std::filesystem::create_directories(dir, ec);
                const auto dst = dir / std::format("Studio_HDRI_{}.hdr", hdri_studio_.preset_idx + 1);
                if (export_studio_hdri_to_disk(dst)) {
                    asset_vfs_.request_rescan();
                    toast("Saved 32-bit Studio HDRI -> Assets/Textures/" + dst.filename().string());
                }
            }
            rx -= 72.0f * sc + 3.0f * sc;
            if (pill(rx, py, 72.0f * sc, ph, "Import HDR", hdri_studio_.has_external_base, col_violet, 9.4f)) {
                const auto p = open_hdri_file_dialog();
                if (!p.empty()) {
                    import_external_base_into_hdri_studio(p);
                    dirty = true;
                }
            }
        }

        const f32 body_y = cy + bar_h + 6.0f * sc;
        const f32 body_h = std::max(240.0f * sc, ch - bar_h - 6.0f * sc);
        const f32 right_w = std::clamp(cw * 0.39f, 240.0f * sc, 330.0f * sc);
        const f32 left_w  = std::max(220.0f * sc, cw - right_w - 8.0f * sc);
        const f32 right_x = cx + left_w + 8.0f * sc;

        // =====================================================================
        // LEFT COLUMN: INTERACTIVE 360° PANORAMA CANVAS + GLOBAL COLOR/CONTRAST
        // =====================================================================
        {
            ui.rect_rounded(cx, body_y, left_w, body_h, 7.0f * sc, col_bg, col_border, 1.0f * sc);
            const f32 pad = 8.0f * sc;
            const f32 map_x = cx + pad;
            const f32 map_y = body_y + pad;
            const f32 map_w = left_w - pad * 2.0f;
            // Keep clean 2:1 Equirectangular aspect clamped so grading controls below always fit!
            const f32 map_h = std::clamp(map_w * 0.48f, 110.0f * sc, std::max(115.0f * sc, body_h - 196.0f * sc));

            ui.rect_rounded(map_x - 1.0f * sc, map_y - 1.0f * sc, map_w + 2.0f * sc, map_h + 2.0f * sc,
                            5.0f * sc, renderer::kNovaStudioTheme.well, theme.border_strong, 1.2f * sc);
            if (hdri_studio_.map_tex.valid()) {
                ui.textured_rect(map_x, map_y, map_w, map_h, hdri_studio_.map_tex);
            }
            // Horizon equator line & 90-deg meridian guides
            ui.line(map_x, map_y + map_h * 0.5f, map_x + map_w, map_y + map_h * 0.5f, 1.0f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.22f});
            for (int m = 1; m < 4; ++m) {
                const f32 gx = map_x + map_w * (static_cast<f32>(m) * 0.25f);
                ui.line(gx, map_y, gx, map_y + map_h, 1.0f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.12f});
            }

            // Draw & Drag Softbox Handles directly on the 360° Panorama!
            const bool over_map = hit(map_x, map_y, map_w, map_h);
            int clicked_light = -1;
            for (int li = 0; li < static_cast<int>(hdri_studio_.lights.size()); ++li) {
                const auto& sb = hdri_studio_.lights[static_cast<usize>(li)];
                const f32 u = (sb.azimuth_deg + 180.0f) / 360.0f;
                const f32 v = (90.0f - sb.elevation_deg) / 180.0f;
                const f32 hx = map_x + std::clamp(u, 0.02f, 0.98f) * map_w;
                const f32 hy = map_y + std::clamp(v, 0.04f, 0.96f) * map_h;
                const bool sel = (hdri_studio_.selected_light == li);
                const f32 rad = (sel ? 7.5f : 5.8f) * sc;
                const bool hov_h = over_map && (std::hypot(mx - hx, my - hy) <= 11.0f * sc);

                // Footprint outline preview
                const f32 fw = std::max(10.0f * sc, (sb.width_deg / 360.0f) * map_w);
                const f32 fh = std::max(8.0f * sc,  (sb.height_deg / 180.0f) * map_h);
                ui.rect_rounded(hx - fw * 0.5f, hy - fh * 0.5f, fw, fh, (sb.shape == 1u ? fw * 0.5f : 3.0f * sc),
                                Vec4{0, 0, 0, 0},
                                sel ? col_amber : Vec4{1.0f, 1.0f, 1.0f, sb.enabled ? 0.45f : 0.15f},
                                (sel ? 1.5f : 0.9f) * sc);

                ui.circle_filled(hx, hy, rad, Vec4{sb.color.x, sb.color.y, sb.color.z, sb.enabled ? 1.0f : 0.35f}, 14);
                ui.circle_outline(hx, hy, rad + 1.0f * sc, 1.6f * sc, sel ? col_amber : renderer::ui_alpha(renderer::kNovaStudioTheme.chrome, 0.95f), 14);
                if (hov_h && lmb_p) {
                    clicked_light = li;
                }
            }
            if (clicked_light >= 0) {
                hdri_studio_.selected_light = clicked_light;
                hdri_studio_.dragging_light = clicked_light;
            } else if (over_map && lmb_p && hdri_studio_.selected_light >= 0 &&
                       hdri_studio_.selected_light < static_cast<int>(hdri_studio_.lights.size())) {
                // Click anywhere on 360° map to snap & drag selected softbox there immediately!
                hdri_studio_.dragging_light = hdri_studio_.selected_light;
            }
            if (hdri_studio_.dragging_light >= 0 && hdri_studio_.dragging_light < static_cast<int>(hdri_studio_.lights.size()) && lmb_d) {
                auto& sb = hdri_studio_.lights[static_cast<usize>(hdri_studio_.dragging_light)];
                const f32 nu = std::clamp((mx - map_x) / std::max(map_w, 1.0f), 0.0f, 1.0f);
                const f32 nv = std::clamp((my - map_y) / std::max(map_h, 1.0f), 0.02f, 0.98f);
                sb.azimuth_deg   = nu * 360.0f - 180.0f;
                sb.elevation_deg = 90.0f - nv * 180.0f;
                dirty = true;
            }

            ui.text(map_x + 6.0f * sc, map_y + map_h - 15.0f * sc,
                    "Click or Drag Softboxes on 360 Map to Aim Studio Reflections & Shadows Live!",
                    9.0f * sc, Vec4{0.94f, 0.96f, 1.0f, 0.85f});

            // ---- GLOBAL HDR COLOR, INTENSITY & CONTRAST GRADING ----
            f32 gy = map_y + map_h + 8.0f * sc;
            const f32 half_w = (map_w - 6.0f * sc) * 0.5f;
            const f32 sh = 20.0f * sc;

            ui.text(map_x, gy, "STUDIO COLOR, INTENSITY & CONTRAST GRADING", 9.6f * sc, col_cyan);
            // Sync Key Sun Shadow toggle on right of section header
            if (pill(map_x + map_w - 134.0f * sc, gy - 2.0f * sc, 134.0f * sc, 17.0f * sc,
                     hdri_studio_.sync_key_sun ? "RT Soft Shadow: ON" : "RT Soft Shadow: OFF",
                     hdri_studio_.sync_key_sun, col_green, 8.8f)) {
                hdri_studio_.sync_key_sun = !hdri_studio_.sync_key_sun;
            }
            gy += 18.0f * sc;

            dirty |= scrub(1, map_x,                  gy, half_w, sh, "Intensity",    hdri_studio_.exposure_gain, 0.10f, 5.00f, col_amber);
            dirty |= scrub(2, map_x + half_w + 6*sc,  gy, half_w, sh, "HDR Contrast", hdri_studio_.hdr_contrast,  0.45f, 2.20f, col_violet);
            gy += sh + 4.0f * sc;

            dirty |= scrub(3, map_x,                  gy, half_w, sh, "Saturation",   hdri_studio_.saturation,    0.00f, 2.00f, col_cyan);
            dirty |= scrub(4, map_x + half_w + 6*sc,  gy, half_w, sh, "Warmth",       hdri_studio_.warmth,       -1.00f, 1.00f, col_amber);
            gy += sh + 4.0f * sc;

            (void)scrub(5, map_x,                  gy, half_w, sh, "Rotate 360",   sky.hdri_rotation_deg,      0.0f, 360.0f, col_accent, "%.0f deg");
            (void)scrub(6, map_x + half_w + 6*sc,  gy, half_w, sh, "BG Blur",      sky.hdri_backdrop_blur,     0.0f,   6.0f, col_accent);
            gy += sh + 4.0f * sc;

            (void)scrub(7, map_x,                  gy, half_w, sh, "BG Bright",    sky.hdri_bg_brightness,     0.0f,   3.0f, col_green);
            (void)scrub(8, map_x + half_w + 6*sc,  gy, half_w, sh, "Scene Exp",    sky.exposure,               0.15f,  2.20f, col_green);
            gy += sh + 6.0f * sc;

            // Cyclorama 3-Zone Color Editor (Zenith / Horizon / Floor Bounce) or Global Tint when External HDRI active
            if (gy + 42.0f * sc <= body_y + body_h) {
                if (!hdri_studio_.has_external_base) {
                    const f32 zw = (map_w - 8.0f * sc) / 3.0f;
                    const char* znames[3] = {"Dome Top", "Horizon Cove", "Floor Bounce"};
                    Vec3* zcols[3] = {&hdri_studio_.zenith_color, &hdri_studio_.horizon_color, &hdri_studio_.ground_color};
                    for (int zi = 0; zi < 3; ++zi) {
                        const f32 zx = map_x + static_cast<f32>(zi) * (zw + 4.0f * sc);
                        if (pill(zx, gy, zw, 18.0f * sc, znames[zi], hdri_studio_.active_cyclorama_zone == zi,
                                 Vec4{zcols[zi]->x, zcols[zi]->y, zcols[zi]->z, 1.0f}, 9.0f)) {
                            hdri_studio_.active_cyclorama_zone = zi;
                        }
                    }
                    gy += 21.0f * sc;
                    Vec3& zc = *zcols[std::clamp(hdri_studio_.active_cyclorama_zone, 0, 2)];
                    const f32 cw3 = (map_w - 8.0f * sc) / 3.0f;
                    dirty |= scrub(9,  map_x,                    gy, cw3, 18.0f * sc, "R", zc.x, 0.0f, 1.2f, Vec4{0.98f, 0.36f, 0.36f, 1.0f});
                    dirty |= scrub(10, map_x + cw3 + 4.0f * sc,  gy, cw3, 18.0f * sc, "G", zc.y, 0.0f, 1.2f, Vec4{0.34f, 0.92f, 0.56f, 1.0f});
                    dirty |= scrub(11, map_x + (cw3+4.0f*sc)*2,  gy, cw3, 18.0f * sc, "B", zc.z, 0.0f, 1.2f, Vec4{0.38f, 0.68f, 1.00f, 1.0f});
                } else {
                    ui.text(map_x, gy, "HDR Color Filter Tint:", 9.2f * sc, col_muted);
                    gy += 15.0f * sc;
                    const f32 cw3 = (map_w - 8.0f * sc) / 3.0f;
                    dirty |= scrub(9,  map_x,                    gy, cw3, 18.0f * sc, "R", hdri_studio_.color_tint.x, 0.1f, 2.0f, Vec4{0.98f, 0.36f, 0.36f, 1.0f});
                    dirty |= scrub(10, map_x + cw3 + 4.0f * sc,  gy, cw3, 18.0f * sc, "G", hdri_studio_.color_tint.y, 0.1f, 2.0f, Vec4{0.34f, 0.92f, 0.56f, 1.0f});
                    dirty |= scrub(11, map_x + (cw3+4.0f*sc)*2,  gy, cw3, 18.0f * sc, "B", hdri_studio_.color_tint.z, 0.1f, 2.0f, Vec4{0.38f, 0.68f, 1.00f, 1.0f});
                }
            }
        }

        // =====================================================================
        // RIGHT COLUMN: STUDIO SOFTBOX LIST + SELECTED SOFTBOX DESIGNER
        // =====================================================================
        {
            ui.rect_rounded(right_x, body_y, right_w, body_h, 7.0f * sc, col_bg, col_border, 1.0f * sc);
            const f32 rx = right_x + 8.0f * sc;
            const f32 rw = right_w - 16.0f * sc;
            f32 ry = body_y + 7.0f * sc;

            ui.text(rx, ry + 2.0f * sc, std::format("STUDIO SOFTBOXES ({})", hdri_studio_.lights.size()), 9.8f * sc, col_amber);
            if (pill(rx + rw - 114.0f * sc, ry, 62.0f * sc, 19.0f * sc, "+ Softbox", false, col_green, 9.0f) &&
                hdri_studio_.lights.size() < 8u) {
                StudioSoftbox sb;
                sb.name = std::format("Softbox #{}", hdri_studio_.lights.size() + 1);
                sb.azimuth_deg = -25.0f + static_cast<f32>(hdri_studio_.lights.size()) * 32.0f;
                sb.elevation_deg = 35.0f;
                hdri_studio_.lights.push_back(std::move(sb));
                hdri_studio_.selected_light = static_cast<int>(hdri_studio_.lights.size()) - 1;
                dirty = true;
            }
            if (pill(rx + rw - 48.0f * sc, ry, 48.0f * sc, 19.0f * sc, "Delete", false, col_danger, 9.0f) &&
                hdri_studio_.selected_light >= 0 && hdri_studio_.selected_light < static_cast<int>(hdri_studio_.lights.size())) {
                hdri_studio_.lights.erase(hdri_studio_.lights.begin() + hdri_studio_.selected_light);
                hdri_studio_.selected_light = hdri_studio_.lights.empty() ? -1 : std::min(hdri_studio_.selected_light, static_cast<int>(hdri_studio_.lights.size()) - 1);
                dirty = true;
            }
            ry += 23.0f * sc;

            // Compact Softbox Selector Chips
            for (int li = 0; li < static_cast<int>(hdri_studio_.lights.size()); ++li) {
                auto& sb = hdri_studio_.lights[static_cast<usize>(li)];
                const bool sel = (hdri_studio_.selected_light == li);
                const f32 rh = 22.0f * sc;
                const bool hov = hit(rx, ry, rw - 32.0f * sc, rh);
                ui.rect_rounded(rx, ry, rw, rh, 4.5f * sc,
                                sel ? renderer::ui_tint(col_card, col_amber, 0.24f) : (hov ? col_hover : col_card),
                                sel ? col_amber : col_border, 1.0f * sc);
                ui.rect_rounded(rx + 4.0f * sc, ry + 4.0f * sc, 14.0f * sc, rh - 8.0f * sc, 3.0f * sc,
                                Vec4{sb.color.x, sb.color.y, sb.color.z, sb.enabled ? 1.0f : 0.3f});
                ui.text(rx + 23.0f * sc, uictx.text_y(ry, rh, 9.5f * sc),
                        renderer::ui_fit_label(ui, sb.name, 9.5f * sc, rw - 64.0f * sc),
                        9.5f * sc, sb.enabled ? col_text : col_muted);
                if (pill(rx + rw - 30.0f * sc, ry + 2.0f * sc, 28.0f * sc, rh - 4.0f * sc,
                         sb.enabled ? "ON" : "OFF", sb.enabled, col_green, 8.5f)) {
                    sb.enabled = !sb.enabled;
                    dirty = true;
                } else if (hov && lmb_p) {
                    hdri_studio_.selected_light = li;
                }
                ry += rh + 3.0f * sc;
                if (ry > body_y + body_h * 0.42f) break;
            }

            ry += 4.0f * sc;
            ui.rect(rx, ry, rw, 1.0f * sc, col_border);
            ry += 6.0f * sc;

            // Selected Softbox Inspector
            if (hdri_studio_.selected_light >= 0 && hdri_studio_.selected_light < static_cast<int>(hdri_studio_.lights.size())) {
                auto& sb = hdri_studio_.lights[static_cast<usize>(hdri_studio_.selected_light)];
                const f32 sh = 19.5f * sc;
                const f32 sw3 = (rw - 8.0f * sc) / 3.0f;
                const char* snames[3] = {"Rect Box", "Round Dish", "Strip Tube"};
                for (u8 si = 0; si < 3u; ++si) {
                    if (pill(rx + static_cast<f32>(si) * (sw3 + 4.0f * sc), ry, sw3, 19.0f * sc,
                             snames[si], sb.shape == si, col_accent, 9.0f)) {
                        sb.shape = si;
                        dirty = true;
                    }
                }
                ry += 23.0f * sc;

                dirty |= scrub(20, rx, ry, rw, sh, "Power (EV)", sb.intensity, 0.2f, 24.0f, col_amber);
                ry += sh + 4.0f * sc;

                const f32 hw = (rw - 4.0f * sc) * 0.5f;
                dirty |= scrub(21, rx,             ry, hw, sh, "Width",   sb.width_deg,  4.0f, 110.0f, col_cyan, "%.0f deg");
                dirty |= scrub(22, rx + hw + 4*sc, ry, hw, sh, "Height",  sb.height_deg, 4.0f,  95.0f, col_cyan, "%.0f deg");
                ry += sh + 4.0f * sc;

                dirty |= scrub(23, rx,             ry, hw, sh, "Feather", sb.feather,    0.02f,  1.00f, col_violet);
                dirty |= scrub(24, rx + hw + 4*sc, ry, hw, sh, "Tilt",    sb.tilt_deg, -90.0f,  90.0f, col_violet, "%.0f deg");
                ry += sh + 4.0f * sc;

                // Quick Studio Gel / Kelvin Swatches
                if (ry + 44.0f * sc <= body_y + body_h) {
                    const struct { const char* lbl; Vec3 c; } kGels[5] = {
                        {"3200K", {1.00f, 0.78f, 0.56f}},
                        {"5600K", {1.00f, 0.96f, 0.92f}},
                        {"7500K", {0.78f, 0.88f, 1.00f}},
                        {"Peach", {1.00f, 0.82f, 0.78f}},
                        {"Cyan",  {0.24f, 0.92f, 1.00f}},
                    };
                    const f32 gw = (rw - 12.0f * sc) / 5.0f;
                    for (int gi = 0; gi < 5; ++gi) {
                        if (pill(rx + static_cast<f32>(gi) * (gw + 3.0f * sc), ry, gw, 17.5f * sc,
                                 kGels[gi].lbl, false, Vec4{kGels[gi].c.x, kGels[gi].c.y, kGels[gi].c.z, 1.0f}, 8.6f)) {
                            sb.color = kGels[gi].c;
                            dirty = true;
                        }
                    }
                    ry += 21.0f * sc;
                    dirty |= scrub(25, rx,                    ry, sw3, 18.0f * sc, "R", sb.color.x, 0.0f, 1.0f, Vec4{0.98f, 0.36f, 0.36f, 1.0f});
                    dirty |= scrub(26, rx + sw3 + 4.0f * sc,  ry, sw3, 18.0f * sc, "G", sb.color.y, 0.0f, 1.0f, Vec4{0.34f, 0.92f, 0.56f, 1.0f});
                    dirty |= scrub(27, rx + (sw3+4.0f*sc)*2,  ry, sw3, 18.0f * sc, "B", sb.color.z, 0.0f, 1.0f, Vec4{0.38f, 0.68f, 1.00f, 1.0f});
                }
            } else {
                ui.text(rx, ry + 6.0f * sc, "Click [+ Softbox] to add a studio", 9.6f * sc, col_muted);
                ui.text(rx, ry + 21.0f * sc, "light emitter onto the 360 HDRI!", 9.6f * sc, col_muted);
            }
        }

        if (dirty) {
            hdri_studio_.active = true;
            hdri_studio_.dirty = true;
            rebuild_studio_hdri(world, ui.device());
        }

        uictx.y = cy + ch;
        uictx.end_floating_window(win_hdri_studio_);
    }
