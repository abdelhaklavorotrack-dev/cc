    // ---- 1. Build Ideal Anthropometric Canon for any Archetype & Pose (T / A / Mech)
    void build_archetype(Archetype arch, DetectedPose pose = DetectedPose::APose, f32 custom_height = 0.0f) {
        archetype = arch;
        f32 H = 1.78f;
        f32 sh_w = 0.215f; // half shoulder width / H
        f32 hip_w = 0.098f;
        f32 arm_len = 0.345f;
        switch (arch) {
            case Archetype::Realistic:   H = 1.78f; sh_w = 0.195f; hip_w = 0.095f; arm_len = 0.345f; break;
            case Archetype::Heroic:      H = 1.92f; sh_w = 0.215f; hip_w = 0.096f; arm_len = 0.355f; break;
            case Archetype::CyborgMech:  H = 2.05f; sh_w = 0.205f; hip_w = 0.100f; arm_len = 0.355f; break;
            case Archetype::AthleticFem: H = 1.68f; sh_w = 0.180f; hip_w = 0.102f; arm_len = 0.335f; break;
            case Archetype::Compact:     H = 1.25f; sh_w = 0.215f; hip_w = 0.112f; arm_len = 0.320f; break;
        }
        if (custom_height > 0.2f) H = custom_height;

        const f32 arm_drop_deg = (pose == DetectedPose::TPose) ? 2.0f
                               : (pose == DetectedPose::APose) ? 42.0f : 79.0f;
        const f32 rad = arm_drop_deg * kDeg;
        const f32 ca = std::cos(rad), sa = std::sin(rad);

        auto set_r = [&](BoneId id, const Vec3& p) { joints[static_cast<u32>(id)].rest_pos = p; };

        set_r(BoneId::Root,      {0.0f, 0.0f, 0.0f});
        set_r(BoneId::Pelvis,    {0.0f, 0.530f * H, 0.0f});
        set_r(BoneId::Spine1,    {0.0f, 0.605f * H, -0.008f * H});
        set_r(BoneId::Spine2,    {0.0f, 0.695f * H, -0.012f * H});
        set_r(BoneId::Chest,     {0.0f, 0.785f * H, -0.006f * H});
        set_r(BoneId::Neck,      {0.0f, 0.848f * H,  0.002f * H});
        set_r(BoneId::Head,      {0.0f, 0.905f * H,  0.010f * H});
        set_r(BoneId::HeadTop,   {0.0f, 1.000f * H,  0.010f * H});

        const f32 sh_y = 0.818f * H;
        const f32 u_len = arm_len * 0.48f * H;
        const f32 f_len = arm_len * 0.46f * H;

        // Left Arm (+X) & Right Arm (-X)
        set_r(BoneId::ClavicleL, { 0.055f * H, 0.812f * H,  0.005f * H});
        set_r(BoneId::UpperArmL, { sh_w   * H, sh_y,       -0.010f * H});
        set_r(BoneId::ForearmL,  { sh_w   * H + u_len * ca, sh_y - u_len * sa, -0.022f * H});
        set_r(BoneId::HandL,     { sh_w   * H + (u_len + f_len) * ca, sh_y - (u_len + f_len) * sa, -0.005f * H});

        set_r(BoneId::ClavicleR, {-0.055f * H, 0.812f * H,  0.005f * H});
        set_r(BoneId::UpperArmR, {-sh_w   * H, sh_y,       -0.010f * H});
        set_r(BoneId::ForearmR,  {-sh_w   * H - u_len * ca, sh_y - u_len * sa, -0.022f * H});
        set_r(BoneId::HandR,     {-sh_w   * H - (u_len + f_len) * ca, sh_y - (u_len + f_len) * sa, -0.005f * H});

        // Left Leg (+X) & Right Leg (-X)
        set_r(BoneId::ThighL,    { hip_w * H, 0.505f * H,  0.000f * H});
        set_r(BoneId::ShinL,     { hip_w * H, 0.278f * H,  0.018f * H});
        set_r(BoneId::FootL,     { hip_w * H, 0.052f * H, -0.014f * H});
        set_r(BoneId::ToeL,      { hip_w * H, 0.016f * H,  0.088f * H});

        set_r(BoneId::ThighR,    {-hip_w * H, 0.505f * H,  0.000f * H});
        set_r(BoneId::ShinR,     {-hip_w * H, 0.278f * H,  0.018f * H});
        set_r(BoneId::FootR,     {-hip_w * H, 0.052f * H, -0.014f * H});
        set_r(BoneId::ToeR,      {-hip_w * H, 0.016f * H,  0.088f * H});

        report = {};
        fit_origin = {0.0f, 0.0f, 0.0f};
        report.height_m = H;
        report.width_m = std::abs(joints[static_cast<u32>(BoneId::HandL)].rest_pos.x) * 2.0f;
        report.depth_m = 0.26f * H;
        report.arm_angle_deg = arm_drop_deg;
        report.detected_pose = pose;
        report.symmetry_score = 1.0f;

        finalize_bind_pose();
    }

    // ---- 2. Auto-Fit from World Bounding Box (Instant 0.01 ms calibration for any selected entity!)
    void auto_fit_from_bounds(const Vec3& bmin, const Vec3& bmax) {
        const Vec3 sz = bmax - bmin;
        const f32 H = std::max(sz.y, 0.25f);
        const f32 W = std::max(sz.x, 0.15f);
        const f32 ratio = W / H;

        DetectedPose pose = DetectedPose::APose;
        Archetype arch = Archetype::Realistic;
        if (ratio > 0.78f) {
            pose = DetectedPose::TPose;
        } else if (ratio > 0.44f) {
            pose = DetectedPose::APose;
        } else {
            pose = DetectedPose::NarrowMech;
            arch = Archetype::CyborgMech;
        }
        if (H > 1.98f) arch = Archetype::CyborgMech;
        build_archetype(arch, pose, H);
        report.width_m = W;
        report.depth_m = std::max(sz.z, 0.15f);
        report.used_mesh_slices = false;
    }

    // ---- 3. Full 3D Mesh Slice & Gap-Aware Limb-Cluster Auto-Fitter
    // Accurately locates Shoulders, Elbows, Wrists, Hips, Knees & Ankles across T-Pose, A-Pose, AND Relaxed Arms-Down!
    void auto_fit_from_vertices(const std::vector<Vec3>& verts, std::optional<DetectedPose> pose_override = std::nullopt) {
        if (verts.size() < 16u) {
            build_archetype(Archetype::Realistic, pose_override.value_or(DetectedPose::APose));
            return;
        }
        Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
        for (const auto& v : verts) {
            bmin.x = std::min(bmin.x, v.x); bmin.y = std::min(bmin.y, v.y); bmin.z = std::min(bmin.z, v.z);
            bmax.x = std::max(bmax.x, v.x); bmax.y = std::max(bmax.y, v.y); bmax.z = std::max(bmax.z, v.z);
        }
        const f32 H = std::max(bmax.y - bmin.y, 0.25f);
        const f32 W = std::max(bmax.x - bmin.x, 0.15f);

        // Compute true torso centerline (cx, cz) from upper-torso/head band for consistent 3D framing!
        f64 trunk_x_sum = 0.0, trunk_z_sum = 0.0; u32 trunk_cnt = 0;
        const f32 init_cx = 0.5f * (bmin.x + bmax.x);
        const f32 init_cz = 0.5f * (bmin.z + bmax.z);
        for (const auto& v : verts) {
            const f32 ly = (v.y - bmin.y) / H;
            if (ly >= 0.56f && ly <= 0.96f && std::abs(v.x - init_cx) < 0.14f * H) {
                trunk_x_sum += v.x;
                trunk_z_sum += v.z;
                ++trunk_cnt;
            }
        }
        const f32 cx = (trunk_cnt > 16u) ? static_cast<f32>(trunk_x_sum / static_cast<f64>(trunk_cnt)) : init_cx;
        const f32 cz = (trunk_cnt > 16u) ? static_cast<f32>(trunk_z_sum / static_cast<f64>(trunk_cnt)) : init_cz;

        // Pass 1: Measure horizontal slice half-widths & build 1D radial histograms at waist & hip to find the torso-arm air gap!
        f32 max_x_sh = 0.0f;  // ly in [0.77, 0.85]
        f32 max_x_mid = 0.0f; // ly in [0.60, 0.73]
        f32 max_x_low = 0.0f; // ly in [0.46, 0.58]
        f32 sym_l = 0.0f, sym_r = 0.0f;
        std::array<u32, 60> hist_sh{};    // shoulder-height radial distribution
        std::array<u32, 60> hist_waist{}; // bins over |x|/H in [0.00, 0.60], bin width = 0.01 * H
        std::array<u32, 60> hist_hip{};

        for (const auto& v : verts) {
            const f32 lx = v.x - cx;
            const f32 ax = std::abs(lx);
            const f32 ly = (v.y - bmin.y) / H;
            if (lx >= 0.0f) sym_l += ax; else sym_r += ax;

            const usize bin = static_cast<usize>(clampf((ax / H) * 100.0f, 0.0f, 59.0f));
            if (ly >= 0.77f && ly <= 0.85f) {
                max_x_sh = std::max(max_x_sh, ax);
                ++hist_sh[bin];
            }
            if (ly >= 0.60f && ly <= 0.73f) max_x_mid = std::max(max_x_mid, ax);
            if (ly >= 0.46f && ly <= 0.58f) max_x_low = std::max(max_x_low, ax);

            if (ly >= 0.58f && ly <= 0.67f) ++hist_waist[bin];
            if (ly >= 0.47f && ly <= 0.55f) ++hist_hip[bin];
        }

        // Smooth histograms with [1, 2, 1] kernel to reduce noise sensitivity before air-gap detection
        auto smooth_hist = [](const std::array<u32, 60>& src) noexcept {
            std::array<u32, 60> dst{};
            for (usize i = 0; i < 60u; ++i) {
                const u32 l = (i > 0u) ? src[i - 1u] : src[i];
                const u32 r = (i + 1u < 60u) ? src[i + 1u] : src[i];
                dst[i] = (l + 2u * src[i] + r) >> 2u;
            }
            return dst;
        };
        const auto s_sh     = smooth_hist(hist_sh);
        const auto s_waist  = smooth_hist(hist_waist);
        const auto s_hip    = smooth_hist(hist_hip);

        // Trim isolated shoulder-band outliers (hair, accessories, detached geometry) without
        // discarding the outer arm silhouette. Keep a high percentile because arm vertices
        // are naturally fewer than torso vertices in this horizontal slice.
        const u32 sh_total = std::accumulate(s_sh.begin(), s_sh.end(), 0u);
        if (sh_total > 32u) {
            const u32 sh_target = static_cast<u32>(std::ceil(static_cast<f32>(sh_total) * 0.998f));
            u32 sh_cum = 0u;
            for (usize b = 0u; b < s_sh.size(); ++b) {
                sh_cum += s_sh[b];
                if (sh_cum >= sh_target) {
                    max_x_sh = std::min(max_x_sh, (static_cast<f32>(b) + 1.0f) * 0.01f * H);
                    break;
                }
            }
        }

        // Classify true pose from horizontal spans (distinguishes T-Pose, 45-deg A-Pose, and Relaxed Arms-Down!)
        DetectedPose pose = DetectedPose::APose;
        Archetype arch = (H > 1.88f) ? Archetype::Heroic : Archetype::Realistic;
        if (max_x_sh > 0.38f * H) {
            pose = DetectedPose::TPose;
        } else if (std::max(max_x_mid, max_x_low) > 0.30f * H) {
            pose = DetectedPose::APose;
        } else {
            pose = DetectedPose::NarrowMech;
            if (H > 1.85f) arch = Archetype::CyborgMech;
        }
        if (pose_override.has_value()) {
            pose = *pose_override;
            if (pose == DetectedPose::NarrowMech) arch = Archetype::CyborgMech;
        }
        build_archetype(arch, pose, H);
        fit_origin = {cx, bmin.y, cz};

        // Locate empty/minimum density air-gap between Torso/Hip trunk and Hanging Arms!
        auto find_gap_frac = [](const std::array<u32, 60>& h, usize b_lo, usize b_hi, f32 fallback) -> f32 {
            u32 core_peak = 0;
            for (usize b = 2; b < b_lo; ++b) core_peak = std::max(core_peak, h[b]);
            if (core_peak == 0u) return fallback;
            usize best_b = 0;
            u32 min_v = ~0u;
            for (usize b = b_lo; b <= b_hi; ++b) {
                if (h[b] < min_v) { min_v = h[b]; best_b = b; }
                if (h[b] == 0u && b >= b_lo + 1u) { best_b = b; min_v = 0u; break; }
            }
            // Verify there is actual arm geometry outside the gap!
            u32 outer_sum = 0;
            for (usize b = best_b + 1u; b < 55u; ++b) outer_sum += h[b];
            if (outer_sum < 6u) return fallback;
            return (static_cast<f32>(best_b) + 0.5f) * 0.01f;
        };
        const f32 waist_gap = find_gap_frac(s_waist, 10u, 20u, 0.145f) * H;
        const f32 hip_gap   = find_gap_frac(s_hip,   11u, 21u, 0.155f) * H;

        // Pass 2: Accumulate true 3D centroids (in consistent fit_origin-centered frame!)
        struct Acc3 {
            f64 x = 0, y = 0, z = 0; u32 n = 0;
            void add(f32 px, f32 py, f32 pz) noexcept { x += px; y += py; z += pz; ++n; }
            [[nodiscard]] Vec3 mean() const noexcept {
                const f64 inv = 1.0 / static_cast<f64>(std::max(n, 1u));
                return {static_cast<f32>(x * inv), static_cast<f32>(y * inv), static_cast<f32>(z * inv)};
            }
        };
        Acc3 acc_sh{}, acc_el{}, acc_wr{}, acc_thigh{}, acc_knee{}, acc_ank{};
        f32 min_hand_y = H;
        u32 hand_outer_cnt = 0;

        for (const auto& v : verts) {
            const f32 ax = std::abs(v.x - cx);
            const f32 py = v.y - bmin.y;
            const f32 pz = v.z - cz;
            const f32 ly = py / H;

            // Legs (strictly inside hip_gap when above knee so hanging hands/fingers are NEVER mistaken for legs!)
            const f32 leg_max_x = (ly > 0.35f) ? hip_gap : (0.24f * H);
            if (ax > 0.022f * H && ax < leg_max_x) {
                if (ly >= 0.36f && ly <= 0.45f) acc_thigh.add(ax, py, pz);
                if (ly >= 0.25f && ly <= 0.31f) acc_knee.add(ax, py, pz);
                if (ly >= 0.055f && ly <= 0.115f) acc_ank.add(ax, py, pz);
            }

            // Arms
            if (pose == DetectedPose::TPose) {
                if (ly >= 0.74f && ly <= 0.88f) {
                    // Use fractions of the measured arm span instead of fixed world-space
                    // X bands. This remains stable across different character heights/widths.
                    const f32 sh_lo = 0.30f * max_x_sh;
                    const f32 sh_hi = 0.53f * max_x_sh;
                    const f32 el_lo = 0.55f * max_x_sh;
                    const f32 el_hi = 0.78f * max_x_sh;
                    const f32 wr_lo = 0.80f * max_x_sh;
                    const f32 wr_hi = 0.995f * max_x_sh;
                    if (ax >= sh_lo && ax <= sh_hi) acc_sh.add(ax, py, pz);
                    if (ax >= el_lo && ax <= el_hi) acc_el.add(ax, py, pz);
                    if (ax >= wr_lo && ax <= wr_hi) acc_wr.add(ax, py, pz);
                }
            } else {
                // A-Pose OR Relaxed Arms-Down: outer cluster beyond torso/hip trunk gap!
                if (ly >= 0.77f && ly <= 0.835f && ax > waist_gap * 0.95f) {
                    acc_sh.add(ax, py, pz);
                }
                if (ly >= 0.61f && ly <= 0.68f && ax > waist_gap) {
                    acc_el.add(ax, py, pz);
                }
                if (ly >= 0.475f && ly <= 0.545f && ax > hip_gap) {
                    acc_wr.add(ax, py, pz);
                }
                if (ly >= 0.36f && ly <= 0.55f && ax > hip_gap) {
                    min_hand_y = std::min(min_hand_y, py);
                    ++hand_outer_cnt;
                }
            }
        }

        // Apply refined Leg Landmarks (symmetric in character space centered at X=0)
        if (acc_thigh.n >= 6u) {
            const Vec3 m = acc_thigh.mean();
            const f32 tx = clampf(m.x, 0.065f * H, 0.145f * H);
            joints[static_cast<u32>(BoneId::ThighL)].rest_pos = {tx, 0.502f * H, m.z};
        }
        if (acc_knee.n >= 6u) {
            const Vec3 m = acc_knee.mean();
            const f32 kx = clampf(m.x, 0.065f * H, 0.155f * H);
            joints[static_cast<u32>(BoneId::ShinL)].rest_pos = {kx, 0.280f * H, m.z + 0.008f * H};
        }
        if (acc_ank.n >= 6u) {
            const Vec3 m = acc_ank.mean();
            const f32 akx = clampf(m.x, 0.060f * H, 0.165f * H);
            joints[static_cast<u32>(BoneId::FootL)].rest_pos = {akx, 0.072f * H, m.z};
            joints[static_cast<u32>(BoneId::ToeL)].rest_pos  = {akx, 0.018f * H, m.z + 0.085f * H};
        }

        // Apply refined Shoulder, Elbow & Wrist Landmarks!
        if (pose == DetectedPose::TPose) {
            if (acc_sh.n >= 4u) joints[static_cast<u32>(BoneId::UpperArmL)].rest_pos = acc_sh.mean();
            if (acc_el.n >= 4u) joints[static_cast<u32>(BoneId::ForearmL)].rest_pos  = acc_el.mean();
            if (acc_wr.n >= 4u) joints[static_cast<u32>(BoneId::HandL)].rest_pos     = acc_wr.mean();
        } else {
            // Use the actual shoulder slice centroid for all three coordinates. The outer
            // silhouette remains a stabilizer, not the sole source of the pivot location.
            if (acc_sh.n >= 4u) {
                const Vec3 sm = acc_sh.mean();
                const f32 silhouette_x = max_x_sh * 0.77f;
                const f32 sh_x = clampf(0.68f * sm.x + 0.32f * silhouette_x,
                                        0.145f * H, 0.255f * H);
                const f32 sh_y = clampf(sm.y, 0.775f * H, 0.835f * H);
                joints[static_cast<u32>(BoneId::UpperArmL)].rest_pos = {sh_x, sh_y, sm.z};
            } else if (max_x_sh > 0.14f * H) {
                // Geometric fallback for sparse meshes or meshes with disconnected shoulder parts.
                const f32 sh_x = clampf(max_x_sh * 0.77f, 0.145f * H, 0.255f * H);
                joints[static_cast<u32>(BoneId::UpperArmL)].rest_pos = {sh_x, 0.808f * H, -0.008f * H};
            }
            if (acc_el.n >= 4u) {
                Vec3 el = acc_el.mean();
                el.x = clampf(el.x, waist_gap + 0.02f * H, 0.38f * H);
                joints[static_cast<u32>(BoneId::ForearmL)].rest_pos = el;
            }
            if (acc_wr.n >= 4u) {
                Vec3 wr = acc_wr.mean();
                wr.x = clampf(wr.x, hip_gap + 0.018f * H, 0.48f * H);
                if (hand_outer_cnt >= 8u && min_hand_y < 0.48f * H) {
                    // Anchor wrist cuff ~8.5% H above lowest fingertip so all 5 fingers sit cleanly inside the hand mesh!
                    wr.y = 0.5f * wr.y + 0.5f * clampf(min_hand_y + 0.085f * H, 0.45f * H, 0.55f * H);
                }
                joints[static_cast<u32>(BoneId::HandL)].rest_pos = wr;
            }
        }

        // Refit clavicle pivots along the Chest -> Shoulder line. Keeping the old fixed
        // clavicle coordinates while moving the shoulder creates a kink at the shoulder root.
        {
            const Vec3 chest = joints[static_cast<u32>(BoneId::Chest)].rest_pos;
            const Vec3 shoulder = joints[static_cast<u32>(BoneId::UpperArmL)].rest_pos;
            joints[static_cast<u32>(BoneId::ClavicleL)].rest_pos = chest + (shoulder - chest) * 0.36f;
        }
        // Smart Refine: derive depth, elbows, knees, hips and toes from the actual geometry around the anchors.
        refine_pts_.clear();
        refine_pts_.reserve(verts.size());
        for (const auto& v : verts) refine_pts_.push_back({std::abs(v.x - cx), v.y - bmin.y, v.z - cz});
        user_locked_.fill(false);
        smart_refine();
        mirror_left_to_right();

        // Update measured arm drop angle from final Shoulder -> Wrist vector!
        {
            const Vec3 sh = joints[static_cast<u32>(BoneId::UpperArmL)].rest_pos;
            const Vec3 wr = joints[static_cast<u32>(BoneId::HandL)].rest_pos;
            const f32 dx = std::max(wr.x - sh.x, 0.005f * H);
            const f32 dy = std::max(sh.y - wr.y, 0.0f);
            report.arm_angle_deg = clampf(std::atan2(dy, dx) * kRadToDeg, 0.0f, 88.0f);
        }

        const f32 sym_den = std::max(sym_l + sym_r, 1e-4f);
        report.symmetry_score = clampf(1.0f - std::abs(sym_l - sym_r) / sym_den, 0.0f, 1.0f);
        report.analyzed_vertices = static_cast<u32>(verts.size());
        report.width_m = W;
        report.depth_m = std::max(bmax.z - bmin.z, 0.15f);
        report.used_mesh_slices = true;
        finalize_bind_pose();
        auto_fit_fingers_from_vertices(verts);
    }

    // ---- 3a. Smart Refine (anchor-driven, geometry-measured joint placement)
    // Anchors: shoulder, wrist, pelvis, ankle (auto-detected or placed by the user). From them:
    //  * depth of every joint from the mesh's front/back extent at that spot, ALL layers included (coats, armour,
    //    skin) -> placed at an anatomical fraction: shoulder/wrist 40% from the back, elbow 30% (hinge sits toward
    //    the back), knee 75% (toward the kneecap), pelvis / hip / neck at the centre;
    //  * elbow / knee from the limb's own cross-section, measured perpendicular to the limb (works for T-pose,
    //    A-pose, arms down); kept on the straight line unless the mesh is clearly bent (> 3.6 deg) so IK stays clean;
    //  * hip joints from the pelvis width, toes from the foot tip.
    // Joints the user placed by hand are never moved. Everything is in the fit frame with x folded to |x|.
    void smart_refine() noexcept {
        if (refine_pts_.size() < 64u) return;
        const f32 H = std::max(report.height_m, 0.3f);
        auto J = [&](BoneId b) -> Vec3& { return joints[static_cast<u32>(b)].rest_pos; };
        auto locked = [&](BoneId b) { return user_locked_[static_cast<u32>(b)]; };

        // Front/back (z) extent of the mesh in a small column around (x, y); grows until it finds geometry.
        auto depth_bounds = [&](f32 x, f32 y, f32& back, f32& front) -> bool {
            f32 r = 0.012f * H;
            for (int it = 0; it < 5; ++it, r *= 2.0f) {
                back = 1e9f; front = -1e9f;
                u32 n = 0;
                for (const auto& p : refine_pts_) {
                    if (std::abs(p.x - x) < r && std::abs(p.y - y) < r) {
                        back = std::min(back, p.z); front = std::max(front, p.z); ++n;
                    }
                }
                if (n >= 4u) return true;
            }
            return false;
        };
        auto set_depth = [&](BoneId b, f32 frac) {
            if (locked(b)) return;
            Vec3& p = J(b);
            f32 bk, fr;
            if (depth_bounds(p.x, p.y, bk, fr)) p.z = bk + (fr - bk) * frac;
        };

        // Cross-section of a limb (a -> b) at parameter t, measured perpendicular to the limb in the front plane.
        // Returns the section centre (x, y) and its depth extent.
        struct Section { bool ok = false; f32 cx = 0, cy = 0, back = 0, front = 0, half_w = 0; };
        auto section = [&](const Vec3& a, const Vec3& b, f32 t, f32 max_radius) -> Section {
            Section s;
            const f32 dx = b.x - a.x, dy = b.y - a.y;
            const f32 len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-4f) return s;
            const f32 ux = dx / len, uy = dy / len;      // along the limb
            const f32 px = -uy, py = ux;                  // perpendicular, in the front plane
            const f32 mx = a.x + dx * t, my = a.y + dy * t;
            f32 half = 0.010f * H;
            for (int it = 0; it < 4; ++it, half *= 1.8f) {
                f32 pmin = 1e9f, pmax = -1e9f, zmin = 1e9f, zmax = -1e9f;
                u32 n = 0;
                for (const auto& q : refine_pts_) {
                    const f32 rx = q.x - mx, ry = q.y - my;
                    const f32 along = rx * ux + ry * uy;
                    if (std::abs(along) > half) continue;
                    const f32 perp = rx * px + ry * py;
                    if (std::abs(perp) > max_radius) continue;   // ignore the torso / the other limb
                    pmin = std::min(pmin, perp); pmax = std::max(pmax, perp);
                    zmin = std::min(zmin, q.z); zmax = std::max(zmax, q.z);
                    ++n;
                }
                if (n >= 6u) {
                    const f32 pc = 0.5f * (pmin + pmax);
                    s.ok = true; s.cx = mx + px * pc; s.cy = my + py * pc; s.back = zmin; s.front = zmax;
                    s.half_w = 0.5f * (pmax - pmin);
                    return s;
                }
            }
            return s;
        };
        auto bend_deg = [&](const Vec3& a, const Vec3& m, const Vec3& b) {
            const Vec3 u = m - a, w = b - a;
            const f32 lu = nova::math::length(u), lw = nova::math::length(w);
            if (lu < 1e-5f || lw < 1e-5f) return 0.0f;
            return std::acos(clampf(nova::math::dot(u, w) / (lu * lw), -1.0f, 1.0f)) * kRadToDeg;
        };

        // 0. Shoulder ball joint: the detector finds the OUTER top corner of the deltoid; the real joint sits about
        //    one upper-arm radius inside it (in from the outer surface, down from the top of the shoulder).
        //    Otherwise the whole deltoid is closer to the clavicle and stays behind when the arm is raised.
        if (!locked(BoneId::UpperArmL)) {
            Vec3& sh = J(BoneId::UpperArmL);
            const Vec3 el = J(BoneId::ForearmL);
            const Section s = section(sh, el, 0.40f, 0.07f * H);
            const f32 r = s.ok ? s.half_w : 0.0f;
            if (r > 0.012f * H && r < 0.06f * H) {
                f32 y_top = -1e9f, x_out = -1e9f;
                for (const auto& p : refine_pts_) {
                    if (std::abs(p.x - sh.x) < 0.5f * r && p.y > sh.y - 3.0f * r) y_top = std::max(y_top, p.y);
                    if (std::abs(p.y - sh.y) < 0.5f * r && p.x < sh.x + 3.0f * r) x_out = std::max(x_out, p.x);
                }
                if (y_top > -1e8f && x_out > -1e8f) {
                    const f32 nx = clampf(x_out - 1.05f * r, sh.x - 0.05f * H, sh.x + 0.02f * H);
                    const f32 ny = clampf(y_top - 1.05f * r, sh.y - 0.05f * H, sh.y + 0.02f * H);
                    sh.x = std::max(nx, J(BoneId::ClavicleL).x + 0.03f * H);
                    sh.y = ny;
                }
            }
        }

        // 1. Anchor depths
        set_depth(BoneId::UpperArmL, 0.40f);
        set_depth(BoneId::HandL, 0.40f);
        set_depth(BoneId::Pelvis, 0.50f);
        set_depth(BoneId::Neck, 0.50f);
        set_depth(BoneId::FootL, 0.45f);

        // 2. Hip joints from the pelvis width (half way from the centre to the hip side), pelvis depth.
        //    Height from the crotch: the femoral head sits ~5% of the body height above it (anthropometric:
        //    crotch ~0.47 H, hip joint ~0.52 H). A hip pivot that is too low folds the groin and flattens the
        //    thigh in squats / high knees.
        if (!locked(BoneId::ThighL)) {
            f32 crotch = 1e9f;
            for (const auto& p : refine_pts_) {
                if (p.x < 0.012f * H && p.y > 0.30f * H && p.y < 0.70f * H) crotch = std::min(crotch, p.y);
            }
            if (crotch < 0.65f * H && crotch > 0.35f * H) {
                J(BoneId::ThighL).y = clampf(crotch + 0.05f * H, J(BoneId::ThighL).y - 0.04f * H, J(BoneId::ThighL).y + 0.05f * H);
                if (!locked(BoneId::Pelvis))
                    J(BoneId::Pelvis).y = std::max(J(BoneId::Pelvis).y, J(BoneId::ThighL).y + 0.02f * H);
            }
        }
        if (!locked(BoneId::ThighL)) {
            const f32 py = J(BoneId::ThighL).y;
            f32 side = 0.0f;
            for (const auto& p : refine_pts_) {
                if (std::abs(p.y - py) < 0.02f * H && p.x < 0.22f * H) side = std::max(side, p.x);
            }
            if (side > 0.05f * H) J(BoneId::ThighL).x = clampf(0.5f * side, 0.055f * H, 0.14f * H);
            J(BoneId::ThighL).z = J(BoneId::Pelvis).z;
        }

        // 3. Elbow: anatomical split of the arm (upper arm ~55% of shoulder->wrist), section centre, 30% depth
        if (!locked(BoneId::ForearmL)) {
            const Vec3 sh = J(BoneId::UpperArmL), wr = J(BoneId::HandL);
            const f32 t = 0.55f;
            Vec3 el = sh + (wr - sh) * t;
            const Section s = section(sh, wr, t, 0.075f * H);
            if (s.ok) {
                const Vec3 cand{s.cx, s.cy, el.z};
                if (bend_deg(sh, cand, wr) > 3.6f) { el.x = cand.x; el.y = cand.y; } // only a real bend moves it
                el.z = s.back + (s.front - s.back) * 0.42f; // flexion axis through the trochlea, just behind centre
                // never further than 6% H from the straight shoulder-wrist depth line
                const f32 line_z = sh.z + (wr.z - sh.z) * t;
                el.z = clampf(el.z, line_z - 0.06f * H, line_z + 0.06f * H);
            }
            J(BoneId::ForearmL) = el;
        }

        // 4. Knee: half way hip -> ankle (femur ~= tibia), section centre, 75% depth toward the kneecap
        if (!locked(BoneId::ShinL)) {
            const Vec3 hp = J(BoneId::ThighL), an = J(BoneId::FootL);
            const f32 t = 0.50f;
            Vec3 kn = hp + (an - hp) * t;
            const Section s = section(hp, an, t, 0.085f * H);
            if (s.ok) {
                const Vec3 cand{s.cx, s.cy, kn.z};
                if (bend_deg(hp, cand, an) > 3.6f) { kn.x = cand.x; kn.y = cand.y; }
                kn.z = s.back + (s.front - s.back) * 0.55f; // flexion axis through the femoral condyles (not the kneecap)
                const f32 line_z = hp.z + (an.z - hp.z) * t;
                kn.z = clampf(kn.z, line_z - 0.05f * H, line_z + 0.07f * H); // coats can't drag the knee away
            }
            J(BoneId::ShinL) = kn;
        }

        // 5. Toes: foot tip = front-most geometry below the ankle on this side; toe joint at 70% ankle -> tip
        if (!locked(BoneId::ToeL)) {
            const Vec3 an = J(BoneId::FootL);
            f32 tip = -1e9f;
            for (const auto& p : refine_pts_) {
                if (p.y < an.y && std::abs(p.x - an.x) < 0.06f * H) tip = std::max(tip, p.z);
            }
            if (tip > an.z + 0.03f * H && tip < an.z + 0.25f * H) {
                Vec3& toe = J(BoneId::ToeL);
                toe.x = an.x;
                toe.z = an.z + (tip - an.z) * 0.70f;
                toe.y = clampf(toe.y, 0.008f * H, an.y);
            }
        }

        // 6. Clavicle follows chest -> shoulder (no kink at the shoulder root)
        if (!locked(BoneId::ClavicleL)) {
            const Vec3 chest = J(BoneId::Chest);
            J(BoneId::ClavicleL) = chest + (J(BoneId::UpperArmL) - chest) * 0.36f;
        }
    }

    // ---- 3b. Ultra-Smart 3D PCA Palm-Plane & 5-Finger Geometric Auto-Detector!
    // Automatically detects palm orientation (Palm-Inward relaxed mech, Palm-Down T-Pose, Palm-Forward A-Pose)
    // via 2D cross-section PCA and traces each of the 5 individual fingers (knuckle -> mid -> fingertip)!
    void auto_fit_fingers_from_vertices(const std::vector<Vec3>& verts) {
        hand_fit[0].valid = false;
        hand_fit[1].valid = false;
        if (verts.size() < 32u) {
            rebuild_fingers();
            return;
        }
        const f32 H = std::max(report.height_m, 0.25f);
        const f32 thigh_x = std::abs(joints[static_cast<u32>(BoneId::ThighL)].rest_pos.x);

        auto fit_side = [&](u8 side) -> bool {
            const BoneId hb = (side == 0u) ? BoneId::HandL : BoneId::HandR;
            const BoneId fb = (side == 0u) ? BoneId::ForearmL : BoneId::ForearmR;
            const f32 sgn = (side == 0u) ? 1.0f : -1.0f;
            const Vec3 wrist = joints[static_cast<u32>(hb)].rest_pos;
            const Vec3 elbow = joints[static_cast<u32>(fb)].rest_pos;
            Vec3 along = wrist - elbow;
            const f32 al = nova::math::length(along);
            along = (al > 1e-4f) ? (along * (1.0f / al)) : Vec3{0.0f, -1.0f, 0.0f};

            // Initial arbitrary orthonormal basis (e1, e2) perpendicular to `along`
            const Vec3 ref_up = (std::abs(along.z) < 0.85f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
            const Vec3 e1 = nova::math::normalize(nova::math::cross(along, ref_up));
            const Vec3 e2 = nova::math::normalize(nova::math::cross(along, e1));

            // Exclude central thigh/pelvis when arms hang down near the hips
            const bool hanging_arm = (along.y < -0.45f);
            const f32 arm_cut_x = hanging_arm ? std::max(thigh_x + 0.042f * H, std::abs(wrist.x) - 0.052f * H) : 0.0f;

            struct HandPt { f32 t, u, w; };
            std::vector<HandPt> pts;
            pts.reserve(512u);

            f64 mu_u = 0.0, mu_w = 0.0;
            u32 pca_n = 0;
            f32 max_t = 0.0f;

            for (const auto& v_raw : verts) {
                const Vec3 v = v_raw - fit_origin;
                if (hanging_arm && (sgn * v.x) < arm_cut_x) continue;
                const Vec3 d = v - wrist;
                const f32 t = nova::math::dot(d, along);
                if (t < -0.012f * H || t > 0.145f * H) continue;
                const Vec3 perp = d - along * t;
                if (nova::math::length(perp) > 0.078f * H) continue;
                const f32 u = nova::math::dot(perp, e1);
                const f32 w = nova::math::dot(perp, e2);
                pts.push_back({t, u, w});
                if (t > 0.012f * H) {
                    mu_u += u; mu_w += w; ++pca_n;
                    max_t = std::max(max_t, t);
                }
            }
            if (pca_n < 14u || max_t < 0.045f * H) return false;
            mu_u /= static_cast<f64>(pca_n);
            mu_w /= static_cast<f64>(pca_n);

            // 2D Cross-Section PCA: major eigenvector = Palm Width (lateral), minor eigenvector = Palm Thickness (palm_in)!
            f64 c_uu = 0.0, c_uw = 0.0, c_ww = 0.0;
            for (const auto& p : pts) {
                if (p.t <= 0.012f * H) continue;
                const f64 du = p.u - mu_u, dw = p.w - mu_w;
                c_uu += du * du;
                c_uw += du * dw;
                c_ww += dw * dw;
            }
            const f32 theta = 0.5f * static_cast<f32>(std::atan2(2.0 * c_uw, c_uu - c_ww));
            const f32 ct = std::cos(theta), st = std::sin(theta);
            Vec3 ax_a = nova::math::normalize(e1 * ct + e2 * st);
            Vec3 ax_b = nova::math::normalize(e2 * ct - e1 * st);
            // Verify which eigenvector has larger variance
            const f64 var_a = ct * ct * c_uu + 2.0 * ct * st * c_uw + st * st * c_ww;
            const f64 var_b = st * st * c_uu - 2.0 * ct * st * c_uw + ct * ct * c_ww;
            Vec3 lateral = (var_a >= var_b) ? ax_a : ax_b;
            Vec3 palm_in = (var_a >= var_b) ? ax_b : ax_a;

            // Anatomical Sign Disambiguation:
            // +lateral points from Pinky -> Thumb (+Z forward for hanging/T-pose hands; upward/inward for palm-forward)
            if (std::abs(lateral.z) > 0.35f) {
                if (lateral.z < 0.0f) lateral = lateral * -1.0f;
            } else if (lateral.y < 0.0f) {
                lateral = lateral * -1.0f;
            }
            // +palm_in points toward palm curl direction (inward toward thigh for hanging arms; downward/forward for T-pose)
            const Vec3 expected_palm = hanging_arm
                ? nova::math::normalize(Vec3{-sgn * 0.88f, -0.10f, 0.32f})
                : nova::math::normalize(Vec3{-sgn * 0.15f, -0.82f, 0.45f});
            if (nova::math::dot(palm_in, expected_palm) < 0.0f) {
                palm_in = palm_in * -1.0f;
            }
            // Strict orthonormalization
            palm_in = nova::math::normalize(palm_in - along * nova::math::dot(palm_in, along) - lateral * nova::math::dot(palm_in, lateral));

            // Re-project hand points into true (t = along, u = lateral [Pinky..Thumb], p = palm_in) coordinates!
            struct LocalPt { f32 t, u, p; };
            std::vector<LocalPt> lpts;
            lpts.reserve(pts.size());
            f32 u_min = 1e9f, u_max = -1e9f;
            f32 hand_len = clampf(max_t, 0.068f * H, 0.130f * H);
            for (const auto& pt : pts) {
                const Vec3 perp = e1 * pt.u + e2 * pt.w;
                const f32 lu = nova::math::dot(perp, lateral);
                const f32 lp = nova::math::dot(perp, palm_in);
                lpts.push_back({pt.t, lu, lp});
                if (pt.t >= 0.25f * hand_len && pt.t <= 0.92f * hand_len) {
                    u_min = std::min(u_min, lu);
                    u_max = std::max(u_max, lu);
                }
            }
            const f32 u_span = std::max(u_max - u_min, 0.032f * H);

            auto& prof = hand_fit[side];
            prof.valid = true;
            prof.along_axis = along;
            prof.lateral_axis = lateral;
            prof.palm_in_axis = palm_in;
            prof.hand_len = hand_len;

            // Trace each of the 5 individual fingers (0=Thumb .. 4=Pinky) directly from the 3D mesh!
            static constexpr f32 kLaneFrac[5]   = {0.88f, 0.68f, 0.48f, 0.28f, 0.10f};
            static constexpr f32 kDefStartT[5]  = {0.22f, 0.46f, 0.48f, 0.46f, 0.42f};
            static constexpr f32 kDefLenFrac[5] = {0.36f, 0.48f, 0.52f, 0.48f, 0.38f};

            for (u32 f = 0; f < 5u; ++f) {
                const f32 u_c = u_min + kLaneFrac[f] * u_span;
                const f32 u_hw = (f == 0u ? 0.18f : 0.13f) * u_span;
                const f32 t_base_lo = (f == 0u ? 0.14f : 0.36f) * hand_len;
                const f32 t_base_hi = (f == 0u ? 0.34f : 0.54f) * hand_len;
                const f32 t_mid_lo  = (f == 0u ? 0.34f : 0.54f) * hand_len;
                const f32 t_mid_hi  = (f == 0u ? 0.62f : 0.80f) * hand_len;
                const f32 t_tip_max_lim = (f == 0u ? 0.74f : 1.04f) * hand_len;

                Vec3 sum_base{0, 0, 0}, sum_mid{0, 0, 0};
                u32 cnt_base = 0, cnt_mid = 0;
                f32 best_tip_t = 0.0f;
                Vec3 best_tip{0, 0, 0};

                for (const auto& lp : lpts) {
                    if (std::abs(lp.u - u_c) > u_hw) continue;
                    if (lp.t >= t_base_lo && lp.t <= t_base_hi) {
                        sum_base = sum_base + Vec3{lp.t, lp.u, lp.p};
                        ++cnt_base;
                    }
                    if (lp.t >= t_mid_lo && lp.t <= t_mid_hi) {
                        sum_mid = sum_mid + Vec3{lp.t, lp.u, lp.p};
                        ++cnt_mid;
                    }
                    if (lp.t > best_tip_t && lp.t <= t_tip_max_lim) {
                        best_tip_t = lp.t;
                        best_tip = {lp.t, lp.u, lp.p};
                    }
                }

                FingerFitData fd{};
                const Vec3 def_base{kDefStartT[f] * hand_len, u_c, 0.0f};
                fd.base_local = (cnt_base >= 3u) ? (sum_base * (1.0f / static_cast<f32>(cnt_base))) : def_base;
                fd.length_m = clampf(
                    (best_tip_t > fd.base_local.x + 0.18f * hand_len)
                        ? (best_tip_t - fd.base_local.x)
                        : (kDefLenFrac[f] * hand_len),
                    0.22f * hand_len, 0.58f * hand_len);

                if (cnt_mid >= 3u) {
                    const Vec3 mid_p = sum_mid * (1.0f / static_cast<f32>(cnt_mid));
                    const Vec3 d1 = mid_p - fd.base_local;
                    const f32 dl = nova::math::length(d1);
                    fd.dir_local = (dl > 1e-4f) ? (d1 * (1.0f / dl)) : Vec3{1.0f, 0.0f, 0.0f};
                    // Measure natural palmward curvature from mid->tip!
                    if (best_tip_t > mid_p.x + 0.06f * hand_len) {
                        const f32 palm_curve = (best_tip.z - mid_p.z) / std::max(best_tip.x - mid_p.x, 1e-4f);
                        fd.base_curl = clampf(0.10f + palm_curve * 0.42f, 0.04f, 0.55f);
                    } else {
                        fd.base_curl = 0.15f;
                    }
                } else {
                    fd.dir_local = (f == 0u) ? nova::math::normalize(Vec3{0.82f, 0.45f, 0.34f}) : Vec3{1.0f, 0.0f, 0.0f};
                    fd.base_curl = 0.15f;
                }
                prof.fdata[f] = fd;
            }
            return true;
        };

        const bool ok_l = fit_side(0u);
        const bool ok_r = fit_side(1u);
        // Mirror cleanly when symmetry_lock is enabled (or if only one hand had enough vertices)
        if (ok_l && (symmetry_lock || !ok_r)) {
            hand_fit[1] = hand_fit[0];
            hand_fit[1].along_axis   = {-hand_fit[0].along_axis.x,   hand_fit[0].along_axis.y,   hand_fit[0].along_axis.z};
            hand_fit[1].lateral_axis = {-hand_fit[0].lateral_axis.x, hand_fit[0].lateral_axis.y, hand_fit[0].lateral_axis.z};
            hand_fit[1].palm_in_axis = {-hand_fit[0].palm_in_axis.x, hand_fit[0].palm_in_axis.y, hand_fit[0].palm_in_axis.z};
        } else if (ok_r && !ok_l) {
            hand_fit[0] = hand_fit[1];
            hand_fit[0].along_axis   = {-hand_fit[1].along_axis.x,   hand_fit[1].along_axis.y,   hand_fit[1].along_axis.z};
            hand_fit[0].lateral_axis = {-hand_fit[1].lateral_axis.x, hand_fit[1].lateral_axis.y, hand_fit[1].lateral_axis.z};
            hand_fit[0].palm_in_axis = {-hand_fit[1].palm_in_axis.x, hand_fit[1].palm_in_axis.y, hand_fit[1].palm_in_axis.z};
        }
        rebuild_fingers();
    }

