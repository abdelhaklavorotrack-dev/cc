    // ---- 4. Edit a Landmark Position with Automatic Left/Right Symmetry Mirroring!
    // Centre-line rule: the body's centre line (x = 0 in the fit frame) never moves. Centre joints (root, pelvis,
    // spine, neck, head) can only slide up/down and front/back; side joints can never cross to the other side.
    [[nodiscard]] Vec3 constrain_landmark(u32 idx, Vec3 p) const noexcept {
        const f32 min_side = 0.01f * std::max(report.height_m, 0.25f);
        const BodyRegion reg = kBones[idx].region;
        if (reg == BodyRegion::ArmL || reg == BodyRegion::LegL) p.x = std::max(p.x, min_side);
        else if (reg == BodyRegion::ArmR || reg == BodyRegion::LegR) p.x = std::min(p.x, -min_side);
        else p.x = 0.0f;
        return p;
    }
    void lock_center_line() noexcept {
        for (u32 i = 0; i < kBoneCount; ++i) joints[i].rest_pos = constrain_landmark(i, joints[i].rest_pos);
    }

    void move_landmark(u32 idx, const Vec3& new_pos_in) noexcept {
        if (idx >= kBoneCount) return;
        const Vec3 new_pos = constrain_landmark(idx, new_pos_in);
        joints[idx].rest_pos = new_pos;
        user_locked_[idx] = true; // hand-placed: Smart Refine keeps it
        if (symmetry_lock && kBones[idx].mirror_bone >= 0) {
            const u32 m = static_cast<u32>(kBones[idx].mirror_bone);
            joints[m].rest_pos = Vec3{-new_pos.x, new_pos.y, new_pos.z};
            user_locked_[m] = true;
        }
        // Moving an anchor (shoulder, wrist, pelvis, hip, ankle) re-derives the joints between them live.
        if (!refine_pts_.empty() && symmetry_lock) {
            const BoneId b = static_cast<BoneId>(idx);
            const bool anchor = b == BoneId::UpperArmL || b == BoneId::UpperArmR || b == BoneId::HandL ||
                                b == BoneId::HandR || b == BoneId::Pelvis || b == BoneId::FootL || b == BoneId::FootR ||
                                b == BoneId::ThighL || b == BoneId::ThighR;
            if (anchor) {
                // work on the left side (mirror source); a moved right-side anchor was mirrored above
                smart_refine();
                mirror_left_to_right();
            }
        }
        finalize_bind_pose();
    }

    // ---- 4b. Directly Reposition Any Finger Joint (pt_idx: 0=Base, 1=J1, 2=J2, 3=Tip) with Live Symmetry Mirroring!
    void move_finger_point(u8 side, u32 finger, u32 pt_idx, const Vec3& new_world_pos) noexcept {
        if (side >= 2u || finger >= 5u || pt_idx >= 4u) return;

        auto ensure_side_chain = [&](u8 s) noexcept {
            const BoneId hb = (s == 0u) ? BoneId::HandL : BoneId::HandR;
            const BoneId fb = (s == 0u) ? BoneId::ForearmL : BoneId::ForearmR;
            const f32 sgn = (s == 0u) ? 1.0f : -1.0f;
            const Vec3 wrist = joints[static_cast<u32>(hb)].rest_pos;
            const Vec3 elbow = joints[static_cast<u32>(fb)].rest_pos;
            Vec3 along = wrist - elbow;
            const f32 al = nova::math::length(along);
            along = (al > 1e-4f) ? (along * (1.0f / al)) : Vec3{0.0f, -1.0f, 0.0f};

            auto& hf = hand_fit[s];
            if (!hf.valid) {
                const bool hanging = (along.y < -0.45f);
                Vec3 palm_in = hanging
                    ? nova::math::normalize(Vec3{-sgn * 0.90f, -0.10f, 0.30f})
                    : nova::math::normalize(Vec3{-sgn * 0.20f, -0.82f, 0.45f});
                Vec3 lateral = nova::math::cross(along, palm_in);
                const f32 ll = nova::math::length(lateral);
                lateral = (ll > 1e-4f) ? (lateral * (1.0f / ll)) : Vec3{0.0f, 0.0f, 1.0f};
                if (lateral.z < 0.0f && std::abs(lateral.z) > 0.35f) lateral = lateral * -1.0f;
                palm_in = nova::math::normalize(palm_in - along * nova::math::dot(palm_in, along)
                                                        - lateral * nova::math::dot(palm_in, lateral));
                hf.valid = true;
                hf.along_axis = along;
                hf.lateral_axis = lateral;
                hf.palm_in_axis = palm_in;
            }
            for (u32 f = 0u; f < 5u; ++f) {
                auto& fd = hf.fdata[f];
                if (fd.has_chain) continue;
                const u32 idx0 = static_cast<u32>(s) * 15u + f * 3u;
                const std::array<Vec3, 4> wpts = {
                    fingers[idx0 + 0u].rest_pos,
                    fingers[idx0 + 1u].rest_pos,
                    fingers[idx0 + 2u].rest_pos,
                    fingers[idx0 + 2u].tip_pos
                };
                for (u32 k = 0u; k < 4u; ++k) {
                    const Vec3 rel = wpts[k] - wrist;
                    fd.chain_local[k] = {nova::math::dot(rel, hf.along_axis),
                                         nova::math::dot(rel, hf.lateral_axis),
                                         nova::math::dot(rel, hf.palm_in_axis)};
                }
                fd.has_chain = true;
            }
        };

        ensure_side_chain(side);
        auto set_point = [&](u8 s, const Vec3& wp) noexcept {
            const BoneId hb = (s == 0u) ? BoneId::HandL : BoneId::HandR;
            const Vec3 wrist = joints[static_cast<u32>(hb)].rest_pos;
            auto& hf = hand_fit[s];
            const Vec3 rel = wp - wrist;
            auto& fd = hf.fdata[finger];
            fd.chain_local[pt_idx] = {nova::math::dot(rel, hf.along_axis),
                                      nova::math::dot(rel, hf.lateral_axis),
                                      nova::math::dot(rel, hf.palm_in_axis)};
            fd.has_chain = true;
            fd.base_local = fd.chain_local[0];
            const Vec3 d10 = fd.chain_local[1] - fd.chain_local[0];
            const f32 d10l = nova::math::length(d10);
            fd.dir_local = (d10l > 1e-5f) ? (d10 * (1.0f / d10l)) : Vec3{1.0f, 0.0f, 0.0f};
            fd.length_m = nova::math::length(fd.chain_local[1] - fd.chain_local[0])
                        + nova::math::length(fd.chain_local[2] - fd.chain_local[1])
                        + nova::math::length(fd.chain_local[3] - fd.chain_local[2]);
        };

        set_point(side, new_world_pos);
        if (symmetry_lock) {
            const u8 other = static_cast<u8>(1u - side);
            ensure_side_chain(other);
            set_point(other, Vec3{-new_world_pos.x, new_world_pos.y, new_world_pos.z});
        }
        rebuild_fingers();
    }

    void mirror_left_to_right() noexcept {
        for (u32 i = 0; i < kBoneCount; ++i) {
            if (kBones[i].region == BodyRegion::ArmL || kBones[i].region == BodyRegion::LegL) {
                const i32 m = kBones[i].mirror_bone;
                if (m >= 0) {
                    const Vec3 p = joints[i].rest_pos;
                    joints[static_cast<u32>(m)].rest_pos = {-p.x, p.y, p.z};
                }
            }
        }
        lock_center_line();
    }

    // ---- 5. Finalize Bind Pose: Bone-Aligned Rest Frames, Lengths, Inverse-Bind & Default IK Targets
    void finalize_bind_pose() noexcept {
        lock_center_line(); // every path (auto-fit, drag, load) ends with the centre line fixed at x = 0
        const f32 H = std::max(report.height_m, 0.25f);
        for (u32 i = 0; i < kBoneCount; ++i) {
            auto& j = joints[i];
            const i32 p = kBones[i].parent;
            j.rest_offset = (p < 0) ? j.rest_pos : (j.rest_pos - joints[static_cast<u32>(p)].rest_pos);
            j.radius_m = kBones[i].radius_frac * H;
            j.local_rot = {};
            j.pose_pos = j.rest_pos;

            // Compute primary child direction (bone length / axial twist axis `by`)
            Vec3 bone_dir{0.0f, 1.0f, 0.0f};
            f32 best_l = 0.08f * H;
            bool found_child = false;
            for (u32 c = 0; c < kBoneCount; ++c) {
                if (kBones[c].parent == static_cast<i32>(i)) {
                    const Vec3 d = joints[c].rest_pos - j.rest_pos;
                    const f32 dl = nova::math::length(d);
                    best_l = std::max(dl, 0.02f * H);
                    if (dl > 1e-4f) { bone_dir = d * (1.0f / dl); found_child = true; }
                    break;
                }
            }
            if (!found_child && p >= 0) {
                const Vec3 d = j.rest_pos - joints[static_cast<u32>(p)].rest_pos;
                const f32 dl = nova::math::length(d);
                if (dl > 1e-4f) bone_dir = d * (1.0f / dl);
            }
            j.length_m = best_l;

            // Build orthonormal right-handed bone-aligned rest frame (by = bone axis/twist, bx = hinge flexion, bz = side-bend)
            const BodyRegion reg = kBones[i].region;
            Vec3 bx{1.0f, 0.0f, 0.0f}, by = bone_dir, bz{0.0f, 0.0f, 1.0f};
            if (reg == BodyRegion::Torso || reg == BodyRegion::HeadNeck) {
                // Keep spine/head aligned to world +X/+Y/+Z with `by` along spine axis (pitch=X, yaw=spine twist, roll=Z)
                Vec3 ref_z{0.0f, 0.0f, 1.0f};
                if (std::abs(nova::math::dot(by, ref_z)) > 0.95f) ref_z = {1.0f, 0.0f, 0.0f};
                bx = nova::math::normalize(nova::math::cross(by, ref_z));
                bz = nova::math::normalize(nova::math::cross(bx, by));
            } else if (reg == BodyRegion::LegL || reg == BodyRegion::LegR) {
                // Leg: `by` down thigh/shin, `bx` ~ +X so +pitch flexes knee backward and +yaw twists along leg!
                Vec3 ref_z{0.0f, 0.0f, 1.0f};
                if (std::abs(nova::math::dot(by, ref_z)) > 0.95f) ref_z = {0.0f, 1.0f, 0.0f};
                bx = nova::math::normalize(nova::math::cross(ref_z, by));
                bz = nova::math::normalize(nova::math::cross(bx, by));
            } else {
                // Arm: `by` along upperarm/forearm, `bx` ~ -X so +pitch flexes elbow forward (+Z) and +yaw twists forearm!
                Vec3 ref_z{0.0f, 0.0f, 1.0f};
                if (std::abs(nova::math::dot(by, ref_z)) > 0.95f) ref_z = {0.0f, 1.0f, 0.0f};
                bx = nova::math::normalize(nova::math::cross(by, ref_z));
                bz = nova::math::normalize(nova::math::cross(bx, by));
            }
            j.rest_world = make_frame(bx, by, bz, j.rest_pos);
            j.inv_bind = inverse_rigid(j.rest_world);
            j.rest_local = (p < 0) ? j.rest_world : mul(joints[static_cast<u32>(p)].inv_bind, j.rest_world);
            j.world = j.rest_world;
            j.skin_mat = Mat4::identity();
            j.skin_dq  = {};
        }
        target_hand_l = joints[static_cast<u32>(BoneId::HandL)].rest_pos;
        target_hand_r = joints[static_cast<u32>(BoneId::HandR)].rest_pos;
        target_foot_l = joints[static_cast<u32>(BoneId::FootL)].rest_pos;
        target_foot_r = joints[static_cast<u32>(BoneId::FootR)].rest_pos;
        pelvis_offset = {0.0f, 0.0f, 0.0f};
        rebuild_fingers();
    }
    // ---- 5b. Auto-Generate & Pose 30 Finger Joints (Uses Smart 3D PCA Hand Fit when available!)
    void rebuild_fingers() noexcept {
        const f32 H = std::max(report.height_m, 0.25f);
        const f32 def_hand_len = 0.095f * H;
        static constexpr f32 kFingerScale[5] = {0.68f, 0.94f, 1.00f, 0.92f, 0.74f};
        static constexpr f32 kLatOff[5]      = {0.32f, 0.18f, 0.02f, -0.14f, -0.28f};
        static constexpr f32 kFwdOff[5]      = {0.28f, 0.52f, 0.56f,  0.52f,  0.46f};

        for (u8 side = 0; side < 2u; ++side) {
            const BoneId hb = (side == 0u) ? BoneId::HandL : BoneId::HandR;
            const BoneId fb = (side == 0u) ? BoneId::ForearmL : BoneId::ForearmR;
            const f32 sgn = (side == 0u) ? 1.0f : -1.0f;
            const auto& hf = hand_fit[side];

            auto build_hand = [&](bool posed) {
                const Vec3 wrist = posed ? joints[static_cast<u32>(hb)].pose_pos : joints[static_cast<u32>(hb)].rest_pos;
                const Vec3 elbow = posed ? joints[static_cast<u32>(fb)].pose_pos : joints[static_cast<u32>(fb)].rest_pos;
                Vec3 along = wrist - elbow;
                const f32 al = nova::math::length(along);
                along = (al > 1e-4f) ? (along * (1.0f / al)) : Vec3{sgn * 0.7f, -0.7f, 0.0f};

                const Vec3 rest_along = nova::math::normalize(
                    joints[static_cast<u32>(hb)].rest_pos - joints[static_cast<u32>(fb)].rest_pos);
                Vec3 rest_lateral{}, rest_palm_in{};
                if (hf.valid) {
                    rest_lateral = hf.lateral_axis;
                    rest_palm_in = hf.palm_in_axis;
                } else {
                    const bool hanging = (rest_along.y < -0.45f);
                    rest_palm_in = hanging
                        ? nova::math::normalize(Vec3{-sgn * 0.90f, -0.10f, 0.30f})
                        : nova::math::normalize(Vec3{-sgn * 0.20f, -0.82f, 0.45f});
                    rest_lateral = nova::math::cross(rest_along, rest_palm_in);
                    const f32 ll = nova::math::length(rest_lateral);
                    rest_lateral = (ll > 1e-4f) ? (rest_lateral * (1.0f / ll)) : Vec3{0.0f, 0.0f, 1.0f};
                    if (rest_lateral.z < 0.0f && std::abs(rest_lateral.z) > 0.35f) rest_lateral = rest_lateral * -1.0f;
                    rest_palm_in = nova::math::normalize(rest_palm_in - rest_along * nova::math::dot(rest_palm_in, rest_along)
                                                                         - rest_lateral * nova::math::dot(rest_palm_in, rest_lateral));
                }

                // Apply the hand's complete posed rotation, including wrist twist.
                const Mat4& hand_delta = joints[static_cast<u32>(hb)].skin_mat;
                auto rotate_hand_axis = [&](const Vec3& v) noexcept -> Vec3 {
                    return {
                        hand_delta.m[0][0] * v.x + hand_delta.m[1][0] * v.y + hand_delta.m[2][0] * v.z,
                        hand_delta.m[0][1] * v.x + hand_delta.m[1][1] * v.y + hand_delta.m[2][1] * v.z,
                        hand_delta.m[0][2] * v.x + hand_delta.m[1][2] * v.y + hand_delta.m[2][2] * v.z
                    };
                };
                if (posed) {
                    along = nova::math::normalize(rotate_hand_axis(hf.valid ? hf.along_axis : rest_along));
                } else {
                    along = hf.valid ? hf.along_axis : rest_along;
                }
                Vec3 lateral = posed ? rotate_hand_axis(rest_lateral) : rest_lateral;
                Vec3 palm_in = posed ? rotate_hand_axis(rest_palm_in) : rest_palm_in;
                lateral = nova::math::normalize(lateral - along * nova::math::dot(lateral, along));
                palm_in = nova::math::normalize(palm_in - along * nova::math::dot(palm_in, along)
                                                        - lateral * nova::math::dot(palm_in, lateral));

                for (u8 f = 0; f < 5u; ++f) {
                    if (hf.valid && hf.fdata[f].has_chain) {
                        const auto& fd = hf.fdata[f];
                        std::array<Vec3, 4> pts{};
                        for (u32 k = 0u; k < 4u; ++k) {
                            const Vec3& c = fd.chain_local[k];
                            pts[k] = wrist + along * c.x + lateral * c.y + palm_in * c.z;
                        }
                        if (!posed) {
                            for (u8 s = 0; s < 3u; ++s) {
                                const u32 idx = static_cast<u32>(side) * 15u + static_cast<u32>(f) * 3u + static_cast<u32>(s);
                                auto& fj = fingers[idx];
                                fj.side = side; fj.finger = f; fj.seg = s;
                                fj.rest_pos = pts[s];
                                fj.pose_pos = pts[s];
                                fj.tip_pos  = pts[s + 1u];
                            }
                        } else {
                            const f32 spread_delta = (static_cast<f32>(f) - 2.0f) * (-0.16f * (finger_spread - 0.15f));
                            Vec3 cur = pts[0];
                            for (u8 s = 0; s < 3u; ++s) {
                                const Vec3 seg_v = pts[s + 1u] - pts[s];
                                const f32 len_s = nova::math::length(seg_v);
                                Vec3 dir_s = (len_s > 1e-5f) ? (seg_v * (1.0f / len_s)) : along;
                                if (s == 0u) {
                                    dir_s = nova::math::normalize(dir_s * std::cos(spread_delta) + lateral * std::sin(spread_delta));
                                }
                                const f32 a = (finger_curl - 0.15f) * 52.0f * kDeg * static_cast<f32>(s + 1u) * (f == 0u ? 0.68f : 1.0f);
                                const Vec3 seg_dir = nova::math::normalize(dir_s * std::cos(a) + palm_in * std::sin(a));
                                const Vec3 nxt = cur + seg_dir * len_s;
                                const u32 idx = static_cast<u32>(side) * 15u + static_cast<u32>(f) * 3u + static_cast<u32>(s);
                                auto& fj = fingers[idx];
                                fj.side = side; fj.finger = f; fj.seg = s;
                                fj.pose_pos = cur;
                                fj.tip_pos  = nxt;
                                cur = nxt;
                            }
                        }
                        continue;
                    }

                    Vec3 cur{};
                    Vec3 dir{};
                    f32 fl = def_hand_len * 0.52f * kFingerScale[f];
                    f32 curl_amt = posed ? finger_curl : 0.14f;

                    if (hf.valid) {
                        const auto& fd = hf.fdata[f];
                        fl = fd.length_m;
                        const f32 spread_delta = (static_cast<f32>(f) - 2.0f) * (-0.16f * (finger_spread - 0.15f));
                        cur = wrist + along * fd.base_local.x + lateral * fd.base_local.y + palm_in * fd.base_local.z;
                        Vec3 base_d = nova::math::normalize(along * fd.dir_local.x + lateral * fd.dir_local.y + palm_in * fd.dir_local.z);
                        dir = nova::math::normalize(base_d * std::cos(spread_delta) + lateral * std::sin(spread_delta));
                        curl_amt = posed ? clampf(fd.base_curl + (finger_curl - 0.15f), 0.0f, 1.0f) : fd.base_curl;
                    } else {
                        const f32 spread_ang = (static_cast<f32>(f) - 2.0f) * (-0.14f * finger_spread);
                        dir = nova::math::normalize(along * std::cos(spread_ang) + lateral * std::sin(spread_ang));
                        if (f == 0u) {
                            dir = nova::math::normalize(along * 0.66f + lateral * 0.62f + palm_in * 0.42f);
                        }
                        cur = wrist + along * (kFwdOff[f] * def_hand_len) + lateral * (kLatOff[f] * def_hand_len * 0.65f);
                    }

                    const f32 curl_step = curl_amt * 52.0f * kDeg;
                    for (u8 s = 0; s < 3u; ++s) {
                        const u32 idx = static_cast<u32>(side) * 15u + static_cast<u32>(f) * 3u + static_cast<u32>(s);
                        auto& fj = fingers[idx];
                        fj.side = side; fj.finger = f; fj.seg = s;
                        const f32 slen = fl * (s == 0u ? 0.45f : (s == 1u ? 0.33f : 0.22f));
                        const f32 ang = curl_step * static_cast<f32>(s + 1u) * (f == 0u ? 0.68f : 1.0f);
                        const Vec3 seg_dir = nova::math::normalize(dir * std::cos(ang) + palm_in * std::sin(ang));
                        const Vec3 nxt = cur + seg_dir * slen;
                        if (posed) { fj.pose_pos = cur; fj.tip_pos = nxt; }
                        else       { fj.rest_pos = cur; fj.pose_pos = cur; fj.tip_pos = nxt; }
                        cur = nxt;
                    }
                }
            };
            build_hand(false);
            build_hand(true);
        }
    }

    // ---- 6. Set Local Joint Rotation with Strict Biomechanical Limits
    void set_local_rot(u32 idx, EulerDeg r) noexcept {
        if (idx >= kBoneCount) return;
        if (strict_limits) {
            const auto& lim = kBones[idx].limits;
            r.pitch = clampf(r.pitch, lim.pitch_min, lim.pitch_max);
            r.yaw   = clampf(r.yaw,   lim.yaw_min,   lim.yaw_max);
            r.roll  = clampf(r.roll,  lim.roll_min,  lim.roll_max);
        }
        joints[idx].local_rot = r;
    }

    void reset_pose() noexcept {
        for (auto& j : joints) j.local_rot = {};
        pelvis_offset = {0.0f, 0.0f, 0.0f};
        ik_hand_l = ik_hand_r = ik_foot_l = ik_foot_r = false;
        evaluate_pose();
    }

    // ---- 7. Full Forward Kinematics + Analytic 2-Bone Soft IK + Dynamic Poles + Precomputed Skin Matrices!
    void evaluate_pose() noexcept {
        for (u32 i = 0; i < kBoneCount; ++i) {
            auto& j = joints[i];
            const i32 p = kBones[i].parent;
            const Mat4 R = euler_mat(j.local_rot);
            Mat4 local = mul(j.rest_local, R);
            if (i == static_cast<u32>(BoneId::Pelvis)) {
                local.m[3][0] += pelvis_offset.x;
                local.m[3][1] += pelvis_offset.y;
                local.m[3][2] += pelvis_offset.z;
            }
            j.world = (p < 0) ? local : mul(joints[static_cast<u32>(p)].world, local);
            j.pose_pos = {j.world.m[3][0], j.world.m[3][1], j.world.m[3][2]};
        }

        auto rotate_vec3 = [](const Mat4& m, const Vec3& v) noexcept -> Vec3 {
            return {m.m[0][0] * v.x + m.m[1][0] * v.y + m.m[2][0] * v.z,
                    m.m[0][1] * v.x + m.m[1][1] * v.y + m.m[2][1] * v.z,
                    m.m[0][2] * v.x + m.m[1][2] * v.y + m.m[2][2] * v.z};
        };

        auto reorient_bone_frame = [&](u32 bi, const Vec3& new_pos, const Vec3& new_dir) noexcept {
            auto& j = joints[bi];
            const Vec3 cur_x{j.world.m[0][0], j.world.m[0][1], j.world.m[0][2]};
            const Vec3 cur_y{j.world.m[1][0], j.world.m[1][1], j.world.m[1][2]};
            const Vec3 cur_z{j.world.m[2][0], j.world.m[2][1], j.world.m[2][2]};
            const f32 ndl = nova::math::length(new_dir);
            if (ndl <= 1e-5f) {
                j.world.m[3][0] = new_pos.x; j.world.m[3][1] = new_pos.y; j.world.m[3][2] = new_pos.z;
                j.pose_pos = new_pos;
                return;
            }
            const Vec3 ny = new_dir * (1.0f / ndl);
            const f32 c = clampf(nova::math::dot(cur_y, ny), -1.0f, 1.0f);
            const Vec3 ax = nova::math::cross(cur_y, ny);
            const f32 sl = nova::math::length(ax);
            Vec3 nx = cur_x, nz = cur_z;
            if (sl > 1e-5f) {
                const Vec3 k = ax * (1.0f / sl);
                auto rot_v = [&](const Vec3& v) noexcept -> Vec3 {
                    return v * c + nova::math::cross(k, v) * sl + k * (nova::math::dot(k, v) * (1.0f - c));
                };
                nx = nova::math::normalize(rot_v(cur_x));
                nz = nova::math::normalize(nova::math::cross(nx, ny));
                nx = nova::math::normalize(nova::math::cross(ny, nz));
            }
            j.world = make_frame(nx, ny, nz, new_pos);
            j.pose_pos = new_pos;
        };

        // Apply analytic 2-Bone Soft IK with FK-derived dynamic pole vectors + full child rotation propagation!
        auto apply_limb_ik = [&](BoneId upper, BoneId mid, BoneId end, const Vec3& target, const Vec3& fallback_pole, bool is_leg) {
            const u32 iu = static_cast<u32>(upper);
            const u32 im = static_cast<u32>(mid);
            const u32 ie = static_cast<u32>(end);
            const f32 L1 = nova::math::length(joints[im].rest_pos - joints[iu].rest_pos);
            const f32 L2 = nova::math::length(joints[ie].rest_pos - joints[im].rest_pos);
            Vec3 tgt = target;
            if (is_leg && floor_lock_ik) {
                tgt.y = std::max(tgt.y, joints[ie].rest_pos.y);
            }

            // Derive dynamic pole from FK-posed mid-joint (automatically rotates with Pelvis/Chest twist!)
            const Vec3 root_p = joints[iu].pose_pos;
            const Vec3 fk_mid = joints[im].pose_pos;
            const Vec3 to_t = tgt - root_p;
            const f32 td = nova::math::length(to_t);
            const Vec3 dir = (td > 1e-5f) ? (to_t * (1.0f / td)) : Vec3{0.0f, -1.0f, 0.0f};
            Vec3 pole = fk_mid - (root_p + dir * nova::math::dot(fk_mid - root_p, dir));
            {
                const i32 pu = kBones[iu].parent;
                const Mat4& pw = (pu >= 0) ? joints[static_cast<u32>(pu)].world : Mat4::identity();
                const Vec3 anat = nova::math::normalize(rotate_vec3(pw, fallback_pole));
                const f32 pl = nova::math::length(pole);
                if (is_leg) {
                    // Knee hinge rule: the knee may only point forward (and slightly out) relative to the pelvis.
                    // A nearly straight FK leg gives a noise pole (backward / inward when the pelvis drops or moves
                    // back) -> crossed legs in squats and runs. Trust FK only when it is clearly bent the right way.
                    if (pl > 0.05f * L1 && nova::math::dot(pole, anat) > 0.25f * pl) pole = pole * (1.0f / pl) + anat;
                    else pole = anat;
                } else if (pl < 1e-3f || nova::math::dot(pole, anat) < -0.5f * pl) {
                    pole = anat; // elbows never flip forward
                }
            }

            const auto sol = solve_two_bone_ik(root_p, tgt, L1, L2, pole);
            // Reorient Upper & Mid frames so Hands, Fingers, Feet & Toes inherit true solved 3D rotation!
            reorient_bone_frame(iu, root_p, sol.mid_pos - root_p);
            reorient_bone_frame(im, sol.mid_pos, sol.end_pos - sol.mid_pos);
            joints[ie].world = mul(joints[im].world, joints[ie].rest_local);
            if (is_leg && floor_lock_ik) {
                // Planted foot: keeps its rest orientation on the floor (no tilting / yawing with the shin).
                // The pelvis yaw is applied so the foot still turns with the body.
                const Mat4& rw0 = joints[ie].rest_world;
                const Mat4& pw = joints[static_cast<u32>(BoneId::Pelvis)].world;
                const Mat4& pr = joints[static_cast<u32>(BoneId::Pelvis)].rest_world;
                const Vec3 fwd_now{pw.m[2][0], 0.0f, pw.m[2][2]}, fwd_rest{pr.m[2][0], 0.0f, pr.m[2][2]};
                const f32 yaw = std::atan2(fwd_now.x, fwd_now.z) - std::atan2(fwd_rest.x, fwd_rest.z);
                const f32 cy = std::cos(yaw), sy = std::sin(yaw);
                for (int a = 0; a < 3; ++a) {
                    const f32 x = rw0.m[a][0], z = rw0.m[a][2];
                    joints[ie].world.m[a][0] = cy * x + sy * z;
                    joints[ie].world.m[a][1] = rw0.m[a][1];
                    joints[ie].world.m[a][2] = -sy * x + cy * z;
                }
            }
            joints[ie].world.m[3][0] = sol.end_pos.x;
            joints[ie].world.m[3][1] = sol.end_pos.y;
            joints[ie].world.m[3][2] = sol.end_pos.z;
            joints[ie].pose_pos = sol.end_pos;

            if (is_leg) {
                const u32 itoe = ie + 1u;
                if (itoe < kBoneCount) {
                    joints[itoe].world = mul(joints[ie].world, joints[itoe].rest_local);
                    joints[itoe].pose_pos = {joints[itoe].world.m[3][0], joints[itoe].world.m[3][1], joints[itoe].world.m[3][2]};
                    if (floor_lock_ik) {
                        joints[itoe].pose_pos.y = std::max(joints[itoe].pose_pos.y, 0.014f * report.height_m);
                        joints[itoe].world.m[3][1] = joints[itoe].pose_pos.y;
                    }
                }
            }
        };

        if (ik_hand_l) apply_limb_ik(BoneId::UpperArmL, BoneId::ForearmL, BoneId::HandL, target_hand_l, { 0.25f, -0.15f, -1.0f}, false);
        if (ik_hand_r) apply_limb_ik(BoneId::UpperArmR, BoneId::ForearmR, BoneId::HandR, target_hand_r, {-0.25f, -0.15f, -1.0f}, false);
        if (ik_foot_l) apply_limb_ik(BoneId::ThighL,    BoneId::ShinL,    BoneId::FootL, target_foot_l, { 0.10f,  0.00f,  1.0f}, true);
        if (ik_foot_r) apply_limb_ik(BoneId::ThighR,    BoneId::ShinR,    BoneId::FootR, target_foot_r, {-0.10f,  0.00f,  1.0f}, true);

        // Precompute full 4x4 skinning matrices + Dual-Quaternions ONCE per joint per frame (zero candy-wrapper collapse!)
        for (u32 i = 0; i < kBoneCount; ++i) {
            joints[i].skin_mat = mul(joints[i].world, joints[i].inv_bind);
            joints[i].skin_dq  = mat_to_dq(joints[i].skin_mat);
        }
        rebuild_fingers();
    }

    // ---- 7b. Volume-Preserving Dual-Quaternion Skinning (DQS — zero elbow/shoulder/forearm candy-wrapper collapse!)
    [[nodiscard]] Vec3 skin_point(const Vec3& bind_p, const SkinWeight4& sw) const noexcept {
        const Vec3 p = bind_p - fit_origin;
        Dq a{{0.0f, 0.0f, 0.0f}, 0.0f, {0.0f, 0.0f, 0.0f}, 0.0f};
        Dq pivot{};
        bool first = true;
        for (int k = 0; k < 4; ++k) {
            f32 w = sw.weights[k];
            if (w <= 1e-5f) continue;
            const Dq& q = joints[std::min<u32>(sw.joints[k], kBoneCount - 1u)].skin_dq;
            if (first) { pivot = q; first = false; }
            if (nova::math::dot(q.rv, pivot.rv) + q.rw * pivot.rw < 0.0f) w = -w; // shortest-arc blend
            a.rv = a.rv + q.rv * w; a.rw += q.rw * w;
            a.dv = a.dv + q.dv * w; a.dw += q.dw * w;
        }
        const f32 len = std::sqrt(nova::math::dot(a.rv, a.rv) + a.rw * a.rw);
        if (len < 1e-6f) return bind_p;
        const f32 il = 1.0f / len;
        a.rv = a.rv * il; a.rw *= il; a.dv = a.dv * il; a.dw *= il;
        // Keep the dual part orthogonal to the normalized real part after blending.
        const f32 dual_proj = nova::math::dot(a.rv, a.dv) + a.rw * a.dw;
        a.dv = a.dv - a.rv * dual_proj;
        a.dw -= a.rw * dual_proj;
        const Vec3 rot = p + nova::math::cross(a.rv, nova::math::cross(a.rv, p) + p * a.rw) * 2.0f;
        const Vec3 tr  = (a.dv * a.rw + a.rv * -a.dw + nova::math::cross(a.rv, a.dv)) * 2.0f;
        return rot + tr + fit_origin;
    }

    [[nodiscard]] Vec3 skin_normal(const Vec3& bind_n, const SkinWeight4& sw) const noexcept {
        Vec3 rv{0.0f, 0.0f, 0.0f};
        f32 rw = 0.0f;
        Dq pivot{};
        bool first = true;
        for (int k = 0; k < 4; ++k) {
            f32 w = sw.weights[k];
            if (w <= 1e-5f) continue;
            const Dq& q = joints[std::min<u32>(sw.joints[k], kBoneCount - 1u)].skin_dq;
            if (first) { pivot = q; first = false; }
            if (nova::math::dot(q.rv, pivot.rv) + q.rw * pivot.rw < 0.0f) w = -w; // shortest-arc blend
            rv = rv + q.rv * w;
            rw += q.rw * w;
        }
        const f32 len = std::sqrt(nova::math::dot(rv, rv) + rw * rw);
        if (len < 1e-6f) return bind_n;
        const f32 il = 1.0f / len;
        rv = rv * il;
        rw *= il;
        const Vec3 out = bind_n + nova::math::cross(rv, nova::math::cross(rv, bind_n) + bind_n * rw) * 2.0f;
        const f32 nl = nova::math::length(out);
        return (nl > 1e-5f) ? (out * (1.0f / nl)) : bind_n;
    }

    // ---- 8. Evaluate One of 6 Built-In Procedural Stress-Test Scenarios (Instant Rig QA!)
    void evaluate_scenario(TestScenario sc, f32 time_sec) noexcept {
        for (auto& j : joints) j.local_rot = {};
        pelvis_offset = {0.0f, 0.0f, 0.0f};
        ik_hand_l = ik_hand_r = ik_foot_l = ik_foot_r = false;
        const f32 H = report.height_m;
        const Vec3 fl0 = joints[static_cast<u32>(BoneId::FootL)].rest_pos;
        const Vec3 fr0 = joints[static_cast<u32>(BoneId::FootR)].rest_pos;

        const f32 relax_roll = std::max(0.0f, 68.0f - report.arm_angle_deg);

        switch (sc) {
        case TestScenario::BindPose:
            break;

        case TestScenario::WalkCycle: {
            // ---- Biomechanical walk (FK from normative human gait curves, Winter / Perry), strict ranges:
            //   hip   +30 deg flexion at heel strike ... -10 deg extension at toe-off
            //   knee  ~5 at contact, ~18 loading response, ~5 mid-stance, ~38 at toe-off, ~62 peak in swing
            //   ankle 0 at contact, -7 foot-flat, +10 dorsiflexion late stance, -18 plantarflexion at push-off
            //   arms  swing opposite to the legs (+/- ~20 deg), elbow 12..35 deg (more bent when forward)
            //   pelvis +/-4 deg rotation, +/-4 deg drop on the swing side, weight shift over the stance foot,
            //   vertical bob from the actual leg geometry (lowest stance foot always on the floor -> no sinking).
            const f32 cycle_hz = 0.95f;                               // ~1.9 steps per second
            const f32 phase = time_sec * cycle_hz - std::floor(time_sec * cycle_hz);
            auto curve = [](const f32* kp, const f32* kv, int n, f32 t) noexcept {
                t -= std::floor(t);
                for (int i = 0; i < n - 1; ++i) {
                    if (t >= kp[i] && t <= kp[i + 1]) {
                        const f32 u = (t - kp[i]) / std::max(kp[i + 1] - kp[i], 1e-5f);
                        const f32 sm = u * u * (3.0f - 2.0f * u);       // C1 between keys: no snapping
                        return kv[i] + (kv[i + 1] - kv[i]) * sm;
                    }
                }
                return kv[n - 1];
            };
            static constexpr f32 kHipP[]   = {0.00f, 0.10f, 0.30f, 0.50f, 0.60f, 0.75f, 0.87f, 1.00f};
            // thigh angle to vertical (pelvic tilt removed): ~22 deg at contact, ~-12 deg at terminal stance
            static constexpr f32 kHipV[]   = {22.0f, 20.0f,  3.0f, -12.0f, -6.0f, 18.0f, 25.0f, 22.0f};
            static constexpr f32 kKneeP[]  = {0.00f, 0.15f, 0.35f, 0.50f, 0.62f, 0.73f, 0.88f, 1.00f};
            static constexpr f32 kKneeV[]  = { 5.0f, 18.0f,  5.0f,  8.0f, 38.0f, 62.0f, 25.0f,  5.0f};
            static constexpr f32 kAnkP[]   = {0.00f, 0.07f, 0.35f, 0.50f, 0.62f, 0.75f, 0.88f, 1.00f};
            static constexpr f32 kAnkV[]   = { 0.0f, -7.0f,  8.0f,  4.0f, -18.0f, -4.0f,  0.0f,  0.0f};
            constexpr int kN = 8;
            const f32 pl = phase, pr = phase + 0.5f;                  // legs half a cycle apart
            const f32 hipL  = clampf(curve(kHipP, kHipV, kN, pl), -14.0f, 28.0f);
            const f32 hipR  = clampf(curve(kHipP, kHipV, kN, pr), -14.0f, 28.0f);
            const f32 kneeL = clampf(curve(kKneeP, kKneeV, kN, pl), 2.0f, 65.0f);   // never hyper-extends
            const f32 kneeR = clampf(curve(kKneeP, kKneeV, kN, pr), 2.0f, 65.0f);
            const f32 ankL  = clampf(curve(kAnkP, kAnkV, kN, pl), -20.0f, 12.0f);
            const f32 ankR  = clampf(curve(kAnkP, kAnkV, kN, pr), -20.0f, 12.0f);
            // engine convention: thigh pitch < 0 = flexion (forward), shin pitch > 0 = knee bend,
            // foot pitch > 0 = plantarflexion (toes down)
            set_local_rot(static_cast<u32>(BoneId::ThighL), {-hipL, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::ThighR), {-hipR, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::ShinL),  {kneeL, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::ShinR),  {kneeR, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::FootL),  {-ankL, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::FootR),  {-ankR, 0.0f, 0.0f});

            // Pelvis height from the real leg geometry: the lower (stance) ankle sits exactly at its rest height.
            const auto bone_len = [&](BoneId a, BoneId b) {
                return nova::math::length(joints[static_cast<u32>(b)].rest_pos - joints[static_cast<u32>(a)].rest_pos);
            };
            const f32 L1 = bone_len(BoneId::ThighL, BoneId::ShinL);
            const f32 L2 = bone_len(BoneId::ShinL, BoneId::FootL);
            const f32 d2r = 0.01745329f;
            const auto ankle_drop = [&](f32 hip, f32 knee) {
                return L1 * std::cos(hip * d2r) + L2 * std::cos((hip - knee) * d2r);
            };
            (void)ankle_drop;
            const f32 side_l = (fl0.x >= fr0.x) ? 1.0f : -1.0f;
            const f32 w = 6.2831853f * phase;
            pelvis_offset = {side_l * 0.012f * H * std::sin(w), 0.0f, 0.0f}; // over the stance foot
            // pelvis: yaw toward the swinging leg, drop (roll) on the swing side
            set_local_rot(static_cast<u32>(BoneId::Pelvis), {2.0f, 4.0f * std::cos(w), -side_l * 4.0f * std::sin(w)});
            set_local_rot(static_cast<u32>(BoneId::Chest),  {3.0f, -5.0f * std::cos(w), side_l * 1.5f * std::sin(w)});
            set_local_rot(static_cast<u32>(BoneId::Head),   {0.0f, 2.0f * std::cos(w), 0.0f});

            // Arms swing with the OPPOSITE leg: forward when the contralateral hip flexes.
            const f32 armL = clampf(0.62f * (hipR - 10.0f), -18.0f, 22.0f);   // + = forward
            const f32 armR = clampf(0.62f * (hipL - 10.0f), -18.0f, 22.0f);
            const f32 elbL = clampf(14.0f + 0.85f * std::max(0.0f, armL), 12.0f, 35.0f);
            const f32 elbR = clampf(14.0f + 0.85f * std::max(0.0f, armR), 12.0f, 35.0f);
            set_local_rot(static_cast<u32>(BoneId::UpperArmL), {armL, 0.0f, -relax_roll});
            set_local_rot(static_cast<u32>(BoneId::UpperArmR), {armR, 0.0f,  relax_roll});
            set_local_rot(static_cast<u32>(BoneId::ForearmL),  {elbL, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::ForearmR),  {elbR, 0.0f, 0.0f});
            ik_foot_l = ik_foot_r = false; // pure FK: joint angles stay inside the human ranges above
            // Ground contact, measured on the posed skeleton: the lowest point of either foot (ankle or toe,
            // relative to its rest height) is placed exactly on the floor -> no floating, no sinking, no foot slide in Y.
            evaluate_pose();
            {
                const auto rel = [&](BoneId b) {
                    const u32 i = static_cast<u32>(b);
                    return joints[i].pose_pos.y - joints[i].rest_pos.y;
                };
                const f32 lowest = std::min(std::min(rel(BoneId::FootL), rel(BoneId::ToeL)),
                                            std::min(rel(BoneId::FootR), rel(BoneId::ToeR)));
                pelvis_offset.y -= lowest;
            }
            break;
        }

        case TestScenario::SprintRun: {
            // ---- Biomechanical run (FK from normative running curves), strict ranges:
            //   stance ~35% of the cycle, then flight; hip +45..+55 deg flexion in late swing, -12 at toe-off
            //   knee ~20 at contact, ~40 mid-stance (shock absorption), ~15 at toe-off, 100-110 peak in swing
            //   ankle +5 at contact, +18 dorsiflexion mid-stance, -22 plantarflexion at toe-off
            //   arms opposite to the legs (+/-40 deg), elbows held at ~85-95 deg, trunk leans ~8 deg forward
            const f32 cycle_hz = 1.45f;                              // ~2.9 steps per second
            const f32 phase = time_sec * cycle_hz - std::floor(time_sec * cycle_hz);
            auto curve = [](const f32* kp, const f32* kv, int n, f32 t) noexcept {
                t -= std::floor(t);
                for (int i = 0; i < n - 1; ++i) {
                    if (t >= kp[i] && t <= kp[i + 1]) {
                        const f32 u = (t - kp[i]) / std::max(kp[i + 1] - kp[i], 1e-5f);
                        return kv[i] + (kv[i + 1] - kv[i]) * (u * u * (3.0f - 2.0f * u));
                    }
                }
                return kv[n - 1];
            };
            static constexpr f32 kHipP[]  = {0.00f, 0.15f, 0.35f, 0.45f, 0.60f, 0.80f, 0.92f, 1.00f};
            static constexpr f32 kHipV[]  = {36.0f, 24.0f, -12.0f, -8.0f, 18.0f, 50.0f, 44.0f, 36.0f};
            static constexpr f32 kKneeP[] = {0.00f, 0.13f, 0.35f, 0.50f, 0.68f, 0.85f, 0.95f, 1.00f};
            static constexpr f32 kKneeV[] = {20.0f, 40.0f, 15.0f, 62.0f, 108.0f, 60.0f, 26.0f, 20.0f};
            static constexpr f32 kAnkP[]  = {0.00f, 0.13f, 0.30f, 0.40f, 0.55f, 0.75f, 0.90f, 1.00f};
            static constexpr f32 kAnkV[]  = { 5.0f, 18.0f,  2.0f, -22.0f, -10.0f, 4.0f,  6.0f,  5.0f};
            constexpr int kN = 8;
            const f32 pl = phase, pr = phase + 0.5f;
            const f32 hipL  = clampf(curve(kHipP, kHipV, kN, pl), -15.0f, 55.0f);
            const f32 hipR  = clampf(curve(kHipP, kHipV, kN, pr), -15.0f, 55.0f);
            const f32 kneeL = clampf(curve(kKneeP, kKneeV, kN, pl), 8.0f, 115.0f);
            const f32 kneeR = clampf(curve(kKneeP, kKneeV, kN, pr), 8.0f, 115.0f);
            const f32 ankL  = clampf(curve(kAnkP, kAnkV, kN, pl), -25.0f, 20.0f);
            const f32 ankR  = clampf(curve(kAnkP, kAnkV, kN, pr), -25.0f, 20.0f);
            set_local_rot(static_cast<u32>(BoneId::ThighL), {-hipL, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::ThighR), {-hipR, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::ShinL),  {kneeL, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::ShinR),  {kneeR, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::FootL),  {-ankL, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::FootR),  {-ankR, 0.0f, 0.0f});

            const f32 side_l = (fl0.x >= fr0.x) ? 1.0f : -1.0f;
            const f32 w = 6.2831853f * phase;
            pelvis_offset = {side_l * 0.008f * H * std::sin(w), 0.0f, 0.0f};
            set_local_rot(static_cast<u32>(BoneId::Pelvis), {6.0f, 7.0f * std::cos(w), -side_l * 3.0f * std::sin(w)});
            set_local_rot(static_cast<u32>(BoneId::Spine1), {4.0f, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::Chest),  {4.0f, -10.0f * std::cos(w), 0.0f});
            set_local_rot(static_cast<u32>(BoneId::Head),   {-12.0f, 3.0f * std::cos(w), 0.0f});

            const f32 armL = clampf(0.85f * (hipR - 18.0f), -38.0f, 45.0f);   // + = forward
            const f32 armR = clampf(0.85f * (hipL - 18.0f), -38.0f, 45.0f);
            set_local_rot(static_cast<u32>(BoneId::UpperArmL), {armL, 0.0f, -relax_roll * 0.9f});
            set_local_rot(static_cast<u32>(BoneId::UpperArmR), {armR, 0.0f,  relax_roll * 0.9f});
            set_local_rot(static_cast<u32>(BoneId::ForearmL),  {clampf(82.0f + 0.25f * armL, 75.0f, 100.0f), 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::ForearmR),  {clampf(82.0f + 0.25f * armR, 75.0f, 100.0f), 0.0f, 0.0f});
            ik_foot_l = ik_foot_r = false;
            evaluate_pose();
            {
                const auto rel = [&](BoneId b) {
                    const u32 i = static_cast<u32>(b);
                    return joints[i].pose_pos.y - joints[i].rest_pos.y;
                };
                const f32 lowest = std::min(std::min(rel(BoneId::FootL), rel(BoneId::ToeL)),
                                            std::min(rel(BoneId::FootR), rel(BoneId::ToeR)));
                // flight phases (both feet off the ground) lift the body a little
                auto bump = [](f32 t, f32 c0) { const f32 d = std::abs(t - c0) / 0.08f; return d < 1.0f ? 0.5f + 0.5f * std::cos(d * 3.14159265f) : 0.0f; };
                const f32 flight = std::max(bump(phase, 0.42f), bump(phase, 0.92f));
                pelvis_offset.y += -lowest + 0.022f * H * flight;
            }
            break;
        }

        case TestScenario::SquatFloorIK: {
            const f32 k = 0.5f - 0.5f * std::cos(time_sec * 2.4f);
            // Real squat balance: hips travel back, pelvis tips forward, trunk leans ~40 deg so the centre of
            // mass stays over the mid-foot; the head counter-rotates to keep the eyes level.
            pelvis_offset = {0.0f, -0.22f * H * k, -0.10f * H * k};
            set_local_rot(static_cast<u32>(BoneId::Pelvis), {14.0f * k, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::Spine1), {16.0f * k, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::Chest),  {8.0f * k, 0.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::Head),   {-30.0f * k, 0.0f, 0.0f});
            // arms reach FORWARD as counterweight (+ pitch = forward for the upper arm)
            set_local_rot(static_cast<u32>(BoneId::UpperArmL), {70.0f * k, 0.0f, -relax_roll * 0.7f});
            set_local_rot(static_cast<u32>(BoneId::UpperArmR), {70.0f * k, 0.0f,  relax_roll * 0.7f});
            ik_foot_l = ik_foot_r = true;
            target_foot_l = fl0;
            target_foot_r = fr0;
            break;
        }

        case TestScenario::ArmRaiseStretch: {
            const f32 k = 0.5f - 0.5f * std::cos(time_sec * 2.2f);
            const f32 lift_roll = clampf(55.0f + report.arm_angle_deg * 0.85f, 60.0f, 120.0f);
            // scapulohumeral rhythm ~2:1: the shoulder girdle carries ~1/3 of the elevation, the ball joint 2/3
            const f32 clav = std::min(0.32f * lift_roll, 32.0f) * k;
            const f32 gh = lift_roll * k - clav;
            set_local_rot(static_cast<u32>(BoneId::ClavicleL), {0.0f, 0.0f,  clav});
            set_local_rot(static_cast<u32>(BoneId::ClavicleR), {0.0f, 0.0f, -clav});
            set_local_rot(static_cast<u32>(BoneId::UpperArmL), {0.0f, 0.0f,  gh});
            set_local_rot(static_cast<u32>(BoneId::UpperArmR), {0.0f, 0.0f, -gh});
            set_local_rot(static_cast<u32>(BoneId::Spine2),    {-10.0f * k, 0.0f, 0.0f});
            break;
        }

        case TestScenario::CombatAimIK: {
            const f32 sway = std::sin(time_sec * 1.8f);
            pelvis_offset = {0.0f, -0.06f * H, 0.0f};
            set_local_rot(static_cast<u32>(BoneId::Pelvis), {4.0f, -24.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::Chest),  {6.0f,  22.0f, 0.0f});
            set_local_rot(static_cast<u32>(BoneId::Head),   {-6.0f, 4.0f + sway * 5.0f, 0.0f});
            ik_hand_l = ik_hand_r = ik_foot_l = ik_foot_r = true;
            target_hand_r = {-0.05f * H, 0.72f * H + sway * 0.015f * H, 0.24f * H};
            target_hand_l = { 0.02f * H, 0.71f * H + sway * 0.015f * H, 0.40f * H};
            target_foot_l = {fl0.x + 0.04f * H, fl0.y, fl0.z + 0.10f * H};
            target_foot_r = {fr0.x - 0.04f * H, fr0.y, fr0.z - 0.12f * H};
            break;
        }

        default:
            break;
        }
        evaluate_pose();
    }

