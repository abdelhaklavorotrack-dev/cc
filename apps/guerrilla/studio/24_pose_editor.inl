public:
    // ============================================================================
    // NOVA Pose Editor (AAA Control Rig) - Unreal / Maya-style live posing of the Pawn character on any clip,
    // saved as corrections that play back in game (PoseCorrection per clip, interpolated keys), plus weapon
    // grip (support-hand IK + finger shapes).
    //   Visual Rig:
    //     - Tapered 3D cyan octahedral bones + circular joint pivots + palm-to-finger fan rays
    //     - 3-Axis RGB Rotation Gizmo (Red X / Green Y / Cyan Z + outer screen ring + degree readout) on selection
    //     - Golden-yellow per-phalanx finger rings (auto-revealed on hand selection, armed grip, or close zoom)
    //     - Interactive Emerald IK Callouts: Weapon Hand IK (R), Support Hand IK (L), and Parent: Grip_L pill
    //   Controls:
    //     W: IK Move  |  E: Rotate Gizmo  |  F: FK/IK  |  H: Focus Hands  |  Space: Play  |  K: Key
    //     Del: Reset Joint  |  Ctrl+Z / Ctrl+Y: Undo/Redo  |  Ctrl: 15-deg Snap  |  Esc: Deselect / Exit
    // ============================================================================
    struct PoseEditUi {
        bool active = false;
        bool ik = true;
        bool auto_key = true;
        bool ghost = true;
        bool onion_skin = true;
        bool show_fingers = true;
        bool show_badges = true;
        bool gizmo_rotate = false;     // false = W (Move IK on end effectors + RGB rings), true = E (Rotate focus)
        bool focus_hands = false;      // toggled by Focus Hands button / [H]
        i32 selected = -1;             // model node
        i32 slot = 0;                  // AnimSlot shown
        f32 phase = 0.0f;
        i32 drag = 0;                  // 0 none, 1 trackball, 2 IK end, 3 pole, 4 hips, 5 twist, 6 swing, 7 finger curl, 8 gizmo rot, 9 gizmo move
        i32 drag_end = -1;             // HumanoidBone of the IK end being driven (orb / pole / move gizmo)
        i32 gizmo_axis = -1;           // 0=X, 1=Y, 2=Z, 3=Screen/Center
        f32 gizmo_angle_deg = 0.0f;    // live angle readout during RGB rotate drag
        f32 gizmo_move_start_t = 0.0f; // initial axis param for 3-axis RGB move drag
        f32 gizmo_move_delta_cm = 0.0f;// live distance readout (cm) during RGB move drag
        Vec3 gizmo_start_dir{1.0f, 0.0f, 0.0f};
        Vec2 gizmo_tangent_2d{1.0f, 0.0f};
        bool gizmo_edge_on = false;
        Vec3 plane_p{0.0f, 0.0f, 0.0f};
        Vec3 last_hit{0.0f, 0.0f, 0.0f};
        f32 last_mx = 0.0f, last_my = 0.0f;
        i32 active_slider = -1;
        f32 curl[2][5] = {};
        // Pose Mode + rig controls
        bool playing = false;
        // smooth transitions
        f32 card_t = 0.0f, menu_t = 0.0f, hint_t = 0.0f, hint_w = 0.0f, ctl_t = 0.0f, finger_t = 0.0f;
        f32 head_vis = 0.0f, card_h_vis = 0.0f;
        i32 card_node = -1, card_hand = -1, last_hand = -1;
        bool last_ik = true;
        std::string last_hint;
        bool menu_open = false;
        bool dirty = false;            // edits not yet on disk (auto-saved after 1 s)
        bool dirty_since_phase = false;
        f32 dirty_time = 0.0f;
        f32 saved_time = -100.0f;
        std::string save_error;
        f32 enter_t = 0.0f;            // fade-in of the isolation dim
        f32 last_time = -1.0f;
        bool cam_framed = false;
        bool has_prev_cam = false;
        Vec3 prev_cam_pos{0.0f, 0.0f, 0.0f};
        f32 prev_cam_yaw = 0.0f, prev_cam_pitch = 0.0f;
        i32 hand_focus = -1;           // -1 none, 0 left, 1 right
        i32 drag_finger = -1;
        bool drag_left = false;
        i64 drag_key = 0;
        Vec3 press_joint{0.0f, 0.0f, 0.0f}, press_tip{0.0f, 0.0f, 0.0f}, press_hit{0.0f, 0.0f, 0.0f}, press_axis{0.0f, 1.0f, 0.0f};
        f32 press_mx = 0.0f, press_my = 0.0f;
        f32 last_click_t = -10.0f;
        i32 last_click_node = -1;
        f32 last_click_x = 0.0f, last_click_y = 0.0f;
        bool has_press_snap = false;
        gameplay::CharacterAnimator::PoseEditSnapshot press_snap{};
        std::unordered_map<i64, f32> hover_anim;
        std::vector<gameplay::CharacterAnimator::PoseEditSnapshot> undo, redo;
        // Stage 1 AAA Animator tools: Pose Clipboard (Copy/Paste/Flip), Timeline Key Drag-Retiming & Tween Machine
        bool has_pose_clipboard = false;
        gameplay::CharacterAnimator::PoseEditSnapshot pose_clipboard{};
        i32 drag_tl_key_idx = -1;
        f32 drag_tl_key_mx0 = 0.0f;
        bool drag_tl_key_moved = false;
        f32 tween_ui_val = 0.5f;
        // Stage 2 AAA Animator tools: 3D Motion Arc Trail, World-Space IK Pinning & Pose Library
        bool motion_trail = true;
        bool lib_open = false;
        f32 lib_blend = 1.0f;          // 0..1 apply blend weight
        int lib_mask = 0;              // 0=Full, 1=Upper, 2=Hands
        bool lib_loaded = false;
        std::string status;
    } pose_ui_{};

    [[nodiscard]] bool pose_editor_active() const noexcept { return pose_ui_.active; }

    // Dynamic Alt+RMB orbit state & active viewport rect (used by main.cpp for zero-jump cursor/bone focus orbit)
    bool dynamic_orbit_active = false;
    Vec3 dynamic_orbit_pivot{0.0f, 0.0f, 0.0f};
    f32 dynamic_orbit_vp_x = 0.0f, dynamic_orbit_vp_y = 0.0f, dynamic_orbit_vp_w = 1280.0f, dynamic_orbit_vp_h = 720.0f;

    [[nodiscard]] bool pose_orbit_pivot(Vec3& out_world) const {
        if (!pose_ui_.active || !pawn_sys_.animator.has_character()) return false;
        const auto& an = pawn_sys_.animator;
        Vec3 d{};
        if (pose_ui_.selected >= 0 && an.node_draw_pos(pose_ui_.selected, d)) {
            out_world = pose_to_world(d);
            return true;
        }
        using HB = gameplay::HumanoidBone;
        if (pose_ui_.focus_hands || an.is_armed()) {
            Vec3 r{}, l{};
            const i32 rn = an.humanoid_node(HB::RightHand);
            const i32 ln = an.humanoid_node(HB::LeftHand);
            const bool hr = rn >= 0 && an.node_draw_pos(rn, r);
            const bool hl = ln >= 0 && an.node_draw_pos(ln, l);
            if (hr && hl) { out_world = pose_to_world((r + l) * 0.5f); return true; }
            if (hr) { out_world = pose_to_world(r); return true; }
            if (hl) { out_world = pose_to_world(l); return true; }
        }
        for (HB hb : {HB::Spine2, HB::Spine1, HB::Hips, HB::Head}) {
            const i32 n = an.humanoid_node(hb);
            if (n >= 0 && an.node_draw_pos(n, d)) {
                out_world = pose_to_world(d);
                return true;
            }
        }
        return false;
    }

    void start_pose_editor() {
        auto& an = pawn_sys_.animator;
        if (!an.has_character()) {
            toast("Pose Editor: load a Pawn character first (Pawn Studio)");
            return;
        }
        pose_ui_ = PoseEditUi{};
        pose_ui_.active = true;
        pose_ui_.slot = pawn_ui_.preview_slot >= 0 ? pawn_ui_.preview_slot : static_cast<i32>(gameplay::AnimSlot::Idle);
        pawn_ui_.preview_slot = pose_ui_.slot;
        an.preview_paused = true;
        an.preview_scrub_time = 0.0f;
        toast("POSE MODE: F / Dbl-Click: Zoom Bone | RGB rings rotate | Green IK orbs move | I: FK/IK | H: Hands | Esc: exit");
    }

    void stop_pose_editor() {
        auto& an = pawn_sys_.animator;
        if (pose_ui_.dirty) pose_save_now(); // auto-save on exit
        else if (pose_ui_.auto_key && an.pose_editing() && pose_ui_.dirty_since_phase) (void)an.pose_edit_commit();
        an.pose_edit_end();
        an.preview_paused = false;
        pose_ui_.active = false;
        if (pose_ui_.has_prev_cam) { // glide back to where the camera was before Pose Mode
            glide_target_pos = pose_ui_.prev_cam_pos;
            glide_target_yaw = pose_ui_.prev_cam_yaw;
            glide_target_pitch = pose_ui_.prev_cam_pitch;
            glide_duration = 0.55f;
            camera_glide_start_req = true;
            pose_ui_.has_prev_cam = false;
        }
    }

private:
    // Draw transform of the edited pawn (same as the editor draws it)
    void pose_char_frame(Vec3& feet, f32& yaw) const {
        feet = pawn_sys_.state.feet_pos;
        yaw = pawn_sys_.state.body_yaw;
        for (const auto& e : entities) {
            if (e.kind == EntityKind::PlayerPawn && e.visible) {
                const Vec3 pf = e.forward_dir();
                feet = e.position;
                yaw = std::atan2(pf.z, pf.x);
                return;
            }
        }
    }
    static Vec3 rot_y(const Vec3& v, f32 a) {
        const f32 c = std::cos(a), s = std::sin(a);
        return {c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
    }
    static Vec3 pose_qrot(const math::Quat& q, const Vec3& v) {
        const Vec3 u{q.x, q.y, q.z};
        const Vec3 t = math::cross(u, v) * 2.0f;
        return v + t * q.w + math::cross(u, t);
    }
    // draw space <-> world for the edited pawn
    f32 pose_char_rot_y() const {
        Vec3 feet; f32 yaw;
        pose_char_frame(feet, yaw);
        return std::atan2(std::cos(yaw), std::sin(yaw));
    }
    Vec3 pose_to_world(const Vec3& d) const {
        Vec3 feet; f32 yaw;
        pose_char_frame(feet, yaw);
        return feet + rot_y(d, std::atan2(std::cos(yaw), std::sin(yaw)));
    }
    Vec3 pose_to_draw_dir(const Vec3& w) const {
        Vec3 feet; f32 yaw;
        pose_char_frame(feet, yaw);
        return rot_y(w, -std::atan2(std::cos(yaw), std::sin(yaw)));
    }
    Vec3 pose_to_draw_point(const Vec3& w) const {
        Vec3 feet; f32 yaw;
        pose_char_frame(feet, yaw);
        return rot_y(w - feet, -std::atan2(std::cos(yaw), std::sin(yaw)));
    }
    gameplay::HumanoidBone pose_bone_of(i32 node) const {
        const auto& an = pawn_sys_.animator;
        for (usize b = 1; b < gameplay::kHumanoidBoneCount; ++b) {
            if (an.humanoid_node(static_cast<gameplay::HumanoidBone>(b)) == node) return static_cast<gameplay::HumanoidBone>(b);
        }
        return gameplay::HumanoidBone::Unknown;
    }
    void pose_push_undo() {
        pose_ui_.undo.push_back(pawn_sys_.animator.pose_edit_snapshot());
        if (pose_ui_.undo.size() > 64) pose_ui_.undo.erase(pose_ui_.undo.begin());
        pose_ui_.redo.clear();
    }
    void pose_after_edit() {
        if (pose_ui_.auto_key) (void)pawn_sys_.animator.pose_edit_commit();
        pose_mark_dirty();
    }

public:
    // Viewport overlay + interaction. Called from the editor viewport with its projection helpers.
    template <class ProjectFn, class RayFn>
    void draw_pose_editor_viewport(renderer::UiOverlay& ui, const platform::Input& input, const renderer::Camera& cam,
                                   f32 m_x, f32 m_y, f32 m_w, f32 m_h, f32 mx, f32 my, bool lmb_press, bool lmb_down,
                                   bool rmb, f32 sc, ProjectFn&& project_3d, RayFn&& screen_ray) {
        if (!pose_ui_.active) return;
        auto& an = pawn_sys_.animator;
        if (!an.has_character()) {
            stop_pose_editor();
            return;
        }
        const auto& theme = renderer::kNovaStudioTheme;
        const bool ctrl = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
        const bool shift = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
        const bool kb = focused_text_id == 0;
        const bool has_weapon = an.has_armed_set() || !pawn_sys_.weapon_model_path.empty();

        // ---- keep the session on the shown clip / phase
        pawn_ui_.preview_slot = pose_ui_.slot;
        an.preview_paused = true;
        const i32 clip = an.preview_clip_index();
        const f32 dur = (clip >= 0 && static_cast<usize>(clip) < an.clips().size()) ? an.clips()[static_cast<usize>(clip)].duration : 0.0f;
        if (clip >= 0 && (!an.pose_editing() || an.pose_edit_clip() != clip)) {
            if (an.pose_editing() && pose_ui_.auto_key && pose_ui_.dirty_since_phase) (void)an.pose_edit_commit();
            pose_ui_.dirty_since_phase = false;
            pose_ui_.playing = false;
            an.pose_edit_begin(clip, pose_ui_.phase);
            pose_ui_.undo.clear();
            pose_ui_.redo.clear();
            std::fill(&pose_ui_.curl[0][0], &pose_ui_.curl[0][0] + 10, 0.0f);
        }
        an.preview_scrub_time = pose_ui_.phase * dur;

        // ---- Pose Mode timing (hover / fade animations)
        const f32 now_t = ui_time_sec_;
        const f32 fdt = pose_ui_.last_time < 0.0f ? 0.016f : std::clamp(now_t - pose_ui_.last_time, 0.0f, 0.1f);
        pose_ui_.last_time = now_t;
        pose_ui_.enter_t = std::min(1.0f, pose_ui_.enter_t + fdt / 0.25f);
        const f32 ease_k = 1.0f - std::exp(-fdt * 28.0f);
        auto smooth01 = [](f32 t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
        auto approach = [&](f32& v, bool on, f32 secs) { v = on ? std::min(1.0f, v + fdt / secs) : std::max(0.0f, v - fdt / secs); };
        if (pose_ui_.ik != pose_ui_.last_ik) { pose_ui_.last_ik = pose_ui_.ik; pose_ui_.ctl_t = 0.0f; }
        if (pose_ui_.hand_focus != pose_ui_.last_hand) { pose_ui_.last_hand = pose_ui_.hand_focus; pose_ui_.finger_t = 0.0f; }
        approach(pose_ui_.ctl_t, true, 0.18f);
        approach(pose_ui_.finger_t, true, 0.22f);
        const f32 ctl_e = smooth01(pose_ui_.ctl_t), fin_e = smooth01(pose_ui_.finger_t);
        const bool alt = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);

        using HB = gameplay::HumanoidBone;
        auto wpos = [&](i32 n, bool base, Vec3& out) {
            Vec3 d;
            if (!(base ? an.node_draw_base_pos(n, d) : an.node_draw_pos(n, d))) return false;
            out = pose_to_world(d);
            return true;
        };
        auto hpos = [&](HB b, Vec3& out) {
            const i32 n = an.humanoid_node(b);
            return n >= 0 && wpos(n, false, out);
        };
        auto wrot_axes = [&](i32 n, Vec3& ax_x, Vec3& ax_y, Vec3& ax_z) -> bool {
            math::Quat dq{};
            if (!an.node_draw_world_rot(n, dq)) return false;
            const math::Quat cy = math::axis_angle({0.0f, 1.0f, 0.0f}, pose_char_rot_y());
            const math::Quat wq = math::normalize(cy * dq);
            ax_x = math::normalize(pose_qrot(wq, {1.0f, 0.0f, 0.0f}));
            ax_y = math::normalize(pose_qrot(wq, {0.0f, 1.0f, 0.0f}));
            ax_z = math::normalize(pose_qrot(wq, {0.0f, 0.0f, 1.0f}));
            return true;
        };
        const Vec3 cam_f = math::normalize(cam.target - cam.position);
        const Vec3 cam_r = math::normalize(math::cross(cam_f, cam.up));
        const Vec3 cam_u = math::cross(cam_r, cam_f);
        const Vec3 kUp{0.0f, 1.0f, 0.0f};

        // character scale: controls are sized for a ~1.8 m human
        f32 ks = 1.0f;
        {
            Vec3 hp, hd;
            if (hpos(HB::Hips, hp) && hpos(HB::Head, hd)) ks = std::clamp(math::length(hd - hp) / 0.62f, 0.35f, 3.0f);
        }
        const Vec3 ch_fwd = math::normalize(pose_to_world(Vec3{0.0f, 0.0f, 1.0f}) - pose_to_world(Vec3{0.0f, 0.0f, 0.0f}));
        const Vec3 ch_side = math::normalize(pose_to_world(Vec3{1.0f, 0.0f, 0.0f}) - pose_to_world(Vec3{0.0f, 0.0f, 0.0f}));

        // Camera framing helpers (Full Body vs Close-Up Hands / Weapon Grip)
        auto glide_to_body = [&]() {
            Vec3 feet; f32 yaw0;
            pose_char_frame(feet, yaw0);
            Vec3 center = feet + Vec3{0.0f, 0.95f * ks, 0.0f};
            Vec3 hp;
            if (hpos(HB::Hips, hp)) center = hp + Vec3{0.0f, 0.10f * ks, 0.0f};
            const Vec3 dir = math::normalize(ch_fwd * 0.88f + ch_side * 0.40f);
            Vec3 tp = center + dir * (2.6f * ks + 0.35f) + Vec3{0.0f, 0.32f * ks, 0.0f};
            tp.y = std::max(tp.y, ground_height_at(tp.x, tp.z) + 0.35f);
            const Vec3 to_c = math::normalize(center - tp);
            glide_target_pos = tp;
            glide_target_yaw = std::atan2(to_c.z, to_c.x);
            glide_target_pitch = std::clamp(std::asin(std::clamp(to_c.y, -0.98f, 0.98f)), -1.42f, 1.42f);
            glide_duration = 0.45f;
            camera_glide_start_req = true;
            pose_ui_.focus_hands = false;
        };
        auto glide_to_hands = [&]() {
            Vec3 rh{}, lh{}, hd{};
            const bool has_r = hpos(HB::RightHand, rh);
            const bool has_l = hpos(HB::LeftHand, lh);
            if (!has_r && !has_l) return;
            Vec3 mid = (has_r && has_l) ? (rh + lh) * 0.5f : (has_r ? rh : lh);
            if (hpos(HB::Head, hd)) mid = math::lerp(mid, hd, 0.18f); // frame hands + upper chest + head silhouette
            const Vec3 side_dir = math::normalize(ch_side * 0.86f + ch_fwd * 0.48f);
            Vec3 tp = mid + side_dir * (0.72f * ks) + Vec3{0.0f, 0.06f * ks, 0.0f};
            tp.y = std::max(tp.y, ground_height_at(tp.x, tp.z) + 0.25f);
            const Vec3 to_c = math::normalize(mid - tp);
            glide_target_pos = tp;
            glide_target_yaw = std::atan2(to_c.z, to_c.x);
            glide_target_pitch = std::clamp(std::asin(std::clamp(to_c.y, -0.98f, 0.98f)), -1.42f, 1.42f);
            glide_duration = 0.45f;
            camera_glide_start_req = true;
            pose_ui_.focus_hands = true;
            if (pose_ui_.hand_focus < 0) pose_ui_.hand_focus = 1;
        };
        // Smart Zoom / Frame Selected Bone Area (F key or Double-Click on any joint / IK orb / finger / badge!)
        auto glide_to_node = [&](i32 node) {
            Vec3 p{};
            if (node < 0 || !wpos(node, false, p)) {
                glide_to_body();
                return;
            }
            const HB hb = pose_bone_of(node);
            Vec3 center = p;
            f32 dist = 1.10f * ks;
            bool is_hand_area = false;
            switch (hb) {
            case HB::Unknown: // finger phalanx -> macro close-up
                dist = 0.36f * ks;
                is_hand_area = true;
                break;
            case HB::LeftHand:
            case HB::RightHand: {
                is_hand_area = true;
                dist = 0.64f * ks;
                Vec3 other{};
                if (an.is_armed() && hpos(hb == HB::RightHand ? HB::LeftHand : HB::RightHand, other)) {
                    center = math::lerp(p, other, 0.35f);
                    dist = 0.70f * ks;
                }
                break;
            }
            case HB::Head:
            case HB::Neck:
                center = p + kUp * (0.04f * ks);
                dist = 0.78f * ks;
                break;
            case HB::LeftShoulder:
            case HB::RightShoulder:
            case HB::LeftUpperArm:
            case HB::RightUpperArm:
            case HB::LeftLowerArm:
            case HB::RightLowerArm:
                dist = 1.05f * ks;
                break;
            case HB::LeftUpperLeg:
            case HB::RightUpperLeg:
            case HB::LeftLowerLeg:
            case HB::RightLowerLeg:
            case HB::LeftFoot:
            case HB::RightFoot:
                center = p + kUp * (0.06f * ks);
                dist = 1.25f * ks;
                break;
            case HB::Hips:
            case HB::Spine:
            case HB::Spine1:
            case HB::Spine2:
                dist = 1.65f * ks;
                break;
            default:
                break;
            }
            // Preserve the user's current viewing hemisphere so zooming never disorients or flips behind the character
            Vec3 view_dir = cam.position - center;
            view_dir.y *= 0.35f;
            if (math::length(view_dir) < 0.08f) view_dir = ch_fwd * 0.82f + ch_side * 0.56f;
            view_dir = math::normalize(view_dir);
            Vec3 tp = center + view_dir * dist + kUp * (0.08f * dist);
            tp.y = std::max(tp.y, ground_height_at(tp.x, tp.z) + 0.22f);
            const Vec3 to_c = math::normalize(center - tp);
            glide_target_pos = tp;
            glide_target_yaw = std::atan2(to_c.z, to_c.x);
            glide_target_pitch = std::clamp(std::asin(std::clamp(to_c.y, -0.98f, 0.98f)), -1.42f, 1.42f);
            glide_duration = 0.38f;
            camera_glide_start_req = true;
            pose_ui_.focus_hands = is_hand_area;
        };

        // ---- keys
        if (kb && input.was_pressed(platform::Key::Escape)) {
            if (pose_ui_.menu_open) pose_ui_.menu_open = false;
            else if (pose_ui_.selected >= 0) { pose_ui_.selected = -1; pose_ui_.hand_focus = -1; }
            else { stop_pose_editor(); return; }
        }
        if (kb && input.was_pressed(platform::Key::Space)) pose_toggle_play();
        if (kb && !ctrl && !alt && input.was_pressed(platform::Key::F)) {
            if (shift) {
                pose_ui_.ik = !pose_ui_.ik;
                toast(pose_ui_.ik ? "Pose Mode: IK" : "Pose Mode: FK");
            } else {
                glide_to_node(pose_ui_.selected);
            }
        }
        if (kb && !ctrl && !alt && input.was_pressed(platform::Key::I)) {
            pose_ui_.ik = !pose_ui_.ik;
            toast(pose_ui_.ik ? "Pose Mode: IK" : "Pose Mode: FK");
        }
        if (kb && !ctrl && !alt && input.was_pressed(platform::Key::W)) {
            pose_ui_.gizmo_rotate = false;
            toast("Gizmo: Move IK Pivot (W)");
        }
        if (kb && !ctrl && !alt && input.was_pressed(platform::Key::E)) {
            pose_ui_.gizmo_rotate = true;
            toast("Gizmo: Rotate Bone (E)");
        }
        if (kb && input.was_pressed(platform::Key::H)) {
            if (pose_ui_.focus_hands) glide_to_body();
            else glide_to_hands();
        }
        if (kb && input.was_pressed(platform::Key::K) && an.pose_edit_commit()) pose_mark_dirty();
        // Bulletproof Pose Undo (Ctrl+Z) & Redo (Ctrl+Y / Ctrl+Shift+Z) with hold-to-repeat!
        auto do_pose_undo = [&]() {
            if (pose_ui_.undo.empty()) {
                toast("Pose Undo: at start");
                return;
            }
            pose_ui_.redo.push_back(an.pose_edit_snapshot());
            an.pose_edit_restore(pose_ui_.undo.back());
            pose_ui_.undo.pop_back();
            pose_after_edit();
            toast(std::format("Pose Undo ({} left)", pose_ui_.undo.size()));
        };
        auto do_pose_redo = [&]() {
            if (pose_ui_.redo.empty()) {
                toast("Pose Redo: at latest");
                return;
            }
            pose_ui_.undo.push_back(an.pose_edit_snapshot());
            an.pose_edit_restore(pose_ui_.redo.back());
            pose_ui_.redo.pop_back();
            pose_after_edit();
            toast(std::format("Pose Redo ({} left)", pose_ui_.redo.size()));
        };
        if (kb && ctrl && !shift && input.was_pressed_or_repeat(platform::Key::Z)) {
            do_pose_undo();
        }
        if (kb && ctrl && ((shift && input.was_pressed_or_repeat(platform::Key::Z)) ||
                           input.was_pressed_or_repeat(platform::Key::Y))) {
            do_pose_redo();
        }
        // Copy / Paste / Paste-Mirrored (Flipped) Pose shortcuts: Ctrl+C / Ctrl+V / Ctrl+Shift+V
        auto do_pose_copy = [&]() {
            pose_ui_.pose_clipboard = an.pose_edit_snapshot();
            pose_ui_.has_pose_clipboard = true;
            toast("Pose Copied (Ctrl+V Paste | Ctrl+Shift+V Paste Flipped)");
        };
        auto do_pose_paste = [&](bool flipped) {
            if (!pose_ui_.has_pose_clipboard) {
                toast("Pose Clipboard empty — press Ctrl+C first");
                return;
            }
            pose_push_undo();
            an.pose_edit_restore(flipped ? an.pose_edit_flip_snapshot(pose_ui_.pose_clipboard)
                                         : pose_ui_.pose_clipboard);
            pose_after_edit();
            toast(flipped ? "Pasted Flipped (Mirrored) Pose" : "Pasted Pose");
        };
        if (kb && ctrl && !alt && input.was_pressed(platform::Key::C)) {
            do_pose_copy();
        }
        if (kb && ctrl && !alt && input.was_pressed(platform::Key::V)) {
            do_pose_paste(shift);
        }
        // Stage 2 hotkeys: P = Pin limb / Pin Feet | L = Pose Library | M = 3D Motion Arc Trail
        auto toggle_pin_feet = [&]() {
            const bool both_on = an.pose_edit_is_pinned(gameplay::IkPinSlot::LeftFoot) &&
                                 an.pose_edit_is_pinned(gameplay::IkPinSlot::RightFoot);
            an.pose_edit_set_pin(gameplay::IkPinSlot::LeftFoot, !both_on);
            an.pose_edit_set_pin(gameplay::IkPinSlot::RightFoot, !both_on);
            toast(!both_on ? "IK Pins: Both Feet LOCKED (move Hips freely!)" : "IK Pins: Feet unlocked");
        };
        auto pose_lib_file_path = [&]() -> std::filesystem::path {
            if (!pawn_sys_.pose_file_path.empty()) {
                std::filesystem::path p(pawn_sys_.pose_file_path);
                return p.parent_path() / (p.stem().string() + ".poselib.json");
            }
            return std::filesystem::path("assets/poses/default.nova.poselib.json");
        };
        if (!pose_ui_.lib_loaded) {
            pose_ui_.lib_loaded = true;
            (void)an.load_pose_library(pose_lib_file_path());
        }
        if (kb && !ctrl && !alt && input.was_pressed(platform::Key::P)) {
            const auto hb = pose_bone_of(pose_ui_.selected);
            if (hb == HB::LeftFoot) {
                const bool on = !an.pose_edit_is_pinned(gameplay::IkPinSlot::LeftFoot);
                an.pose_edit_set_pin(gameplay::IkPinSlot::LeftFoot, on);
                toast(on ? "IK Pin: Left Foot LOCKED" : "IK Pin: Left Foot unlocked");
            } else if (hb == HB::RightFoot) {
                const bool on = !an.pose_edit_is_pinned(gameplay::IkPinSlot::RightFoot);
                an.pose_edit_set_pin(gameplay::IkPinSlot::RightFoot, on);
                toast(on ? "IK Pin: Right Foot LOCKED" : "IK Pin: Right Foot unlocked");
            } else if (hb == HB::LeftHand) {
                const bool on = !an.pose_edit_is_pinned(gameplay::IkPinSlot::LeftHand);
                an.pose_edit_set_pin(gameplay::IkPinSlot::LeftHand, on);
                toast(on ? "IK Pin: Left Hand LOCKED" : "IK Pin: Left Hand unlocked");
            } else if (hb == HB::RightHand) {
                const bool on = !an.pose_edit_is_pinned(gameplay::IkPinSlot::RightHand);
                an.pose_edit_set_pin(gameplay::IkPinSlot::RightHand, on);
                toast(on ? "IK Pin: Right Hand LOCKED" : "IK Pin: Right Hand unlocked");
            } else {
                toggle_pin_feet();
            }
        }
        if (kb && !ctrl && !alt && input.was_pressed(platform::Key::L)) {
            pose_ui_.lib_open = !pose_ui_.lib_open;
        }
        if (kb && !ctrl && !alt && input.was_pressed(platform::Key::M)) {
            pose_ui_.motion_trail = !pose_ui_.motion_trail;
            toast(pose_ui_.motion_trail ? "3D Motion Arc Trail: ON" : "3D Motion Arc Trail: OFF");
        }
        if (kb && input.was_pressed(platform::Key::Delete) && pose_ui_.selected >= 0) {
            pose_push_undo();
            an.pose_edit_reset_node(pose_ui_.selected);
            pose_after_edit();
        }

        // ---- 1. Pose Mode isolation: glide the camera to frame the character once (restored on exit)
        if (!pose_ui_.cam_framed) {
            pose_ui_.cam_framed = true;
            const Vec3 f0 = math::normalize(cam.target - cam.position);
            pose_ui_.prev_cam_pos = cam.position;
            pose_ui_.prev_cam_yaw = std::atan2(f0.z, f0.x);
            pose_ui_.prev_cam_pitch = std::asin(std::clamp(f0.y, -0.98f, 0.98f));
            pose_ui_.has_prev_cam = true;
            glide_to_body();
        }

        // Determine close-up hand proximity (auto-reveals clean finger rings & dims torso clutter!)
        f32 cam_hand_dist = 99.0f;
        {
            Vec3 rh{}, lh{};
            if (hpos(HB::RightHand, rh)) cam_hand_dist = std::min(cam_hand_dist, math::length(cam.position - rh));
            if (hpos(HB::LeftHand, lh))  cam_hand_dist = std::min(cam_hand_dist, math::length(cam.position - lh));
        }
        const bool close_to_hands = cam_hand_dist < 1.05f * ks;
        const bool hand_mode = pose_ui_.hand_focus >= 0 || close_to_hands || an.is_armed();

        // ---- chrome layout first, so clicks on the bars / card never reach the rig
        const f32 tb_h = 40.0f * sc;
        const f32 tb_w = std::min(m_w - 24.0f * sc, (986.0f + (has_weapon ? 83.0f : 0.0f)) * sc);
        const f32 tb_x = m_x + (m_w - tb_w) * 0.5f, tb_y = m_y + 12.0f * sc;
        const f32 menu_w = 248.0f * sc, menu_h = (21.0f * 24.0f + 10.0f) * sc;
        const f32 menu_x = std::clamp(tb_x + tb_w - 68.0f * sc - menu_w, m_x + 8.0f * sc, m_x + m_w - menu_w - 8.0f * sc);
        const f32 tl_h = 54.0f * sc, tl_x = m_x + 14.0f * sc, tl_w = m_w - 28.0f * sc, tl_y = m_y + m_h - 14.0f * sc - tl_h;
        // Stage 2: Left floating Pose Library drawer rect
        const f32 pl_w = std::min(248.0f * sc, std::max(185.0f * sc, m_w * 0.25f));
        const f32 pl_x = m_x + 14.0f * sc;
        const f32 pl_y = tb_y + tb_h + 14.0f * sc;
        const f32 pl_h = std::min(340.0f * sc, std::max(160.0f * sc, tl_y - pl_y - 44.0f * sc));
        // Check if clip has >= 2 keys to show the compact animBot-style Tween Machine bar cleanly above Timeline
        usize clip_key_count = 0u;
        if (clip >= 0 && static_cast<usize>(clip) < an.clips().size()) {
            if (auto it_kc = an.pose_corrections().find(an.clips()[static_cast<usize>(clip)].name);
                it_kc != an.pose_corrections().end()) {
                clip_key_count = it_kc->second.keys.size();
            }
        }
        const bool show_tween_bar = (clip_key_count >= 2u);
        const f32 tw_h = 30.0f * sc;
        const f32 tw_w = std::min(tl_w, 436.0f * sc);
        const f32 tw_x = m_x + (m_w - tw_w) * 0.5f;
        const f32 tw_y = tl_y - tw_h - 6.0f * sc;
        const bool card_on = pose_ui_.selected >= 0;
        const f32 cd_w = std::min(254.0f * sc, std::max(180.0f * sc, m_w * 0.28f));
        const f32 cd_x = std::clamp(m_x + m_w - 14.0f * sc - cd_w, m_x + 10.0f * sc, m_x + m_w - cd_w - 10.0f * sc);
        const f32 cd_y = tb_y + tb_h + 14.0f * sc;
        f32 cd_h = 56.0f + 32.0f + 8.0f;
        if (pose_ui_.hand_focus >= 0 && pose_ui_.show_fingers) {
            cd_h += 128.0f;
            if (has_weapon) cd_h += 80.0f;
        }
        cd_h *= sc;
        auto in_box = [&](f32 bx, f32 by, f32 bw, f32 bh) { return mx >= bx && mx <= bx + bw && my >= by && my <= by + bh; };
        const bool in_menu = pose_ui_.menu_open && in_box(menu_x, tb_y + tb_h + 6.0f * sc, menu_w, menu_h);
        const bool over_ui = in_box(tb_x, tb_y, tb_w, tb_h) || in_box(tl_x, tl_y, tl_w, tl_h) ||
                             (show_tween_bar && in_box(tw_x, tw_y, tw_w, tw_h)) ||
                             (pose_ui_.lib_open && in_box(pl_x, pl_y, pl_w, pl_h)) ||
                             (card_on && in_box(cd_x, cd_y, cd_w, cd_h)) || in_menu;
        const bool in_vp = mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h && !over_ui && !rmb && !alt;

        // ---- auto-save (1 s after the last edit) and playback
        if (pose_ui_.dirty && pose_ui_.drag == 0 && pose_ui_.active_slider < 0 && now_t - pose_ui_.dirty_time > 1.0f) pose_save_now();
        if (pose_ui_.playing && dur > 1e-4f) {
            pose_ui_.phase += fdt / dur;
            while (pose_ui_.phase >= 1.0f) pose_ui_.phase -= 1.0f;
            pose_ui_.phase = std::clamp(pose_ui_.phase, 0.0f, 0.999f);
            an.pose_edit_set_phase(pose_ui_.phase);
            an.preview_scrub_time = pose_ui_.phase * dur;
        }

        // ---- soft vignette dim around the character (subtle when zoomed close on hands)
        if (!close_to_hands) {
            f32 bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
            for (usize b = 1; b < gameplay::kHumanoidBoneCount; ++b) {
                Vec3 w; Vec2 s;
                if (hpos(static_cast<HB>(b), w) && project_3d(w, s)) {
                    bx0 = std::min(bx0, s.x); by0 = std::min(by0, s.y);
                    bx1 = std::max(bx1, s.x); by1 = std::max(by1, s.y);
                }
            }
            if (bx1 > bx0) {
                const Vec4 dc{0.010f, 0.014f, 0.022f, 0.048f * pose_ui_.enter_t};
                for (int L = 0; L < 5; ++L) {
                    const f32 g = 68.0f * sc + static_cast<f32>(L) * 26.0f * sc;
                    const f32 hx0 = std::clamp(bx0 - g, m_x, m_x + m_w), hx1 = std::clamp(bx1 + g, m_x, m_x + m_w);
                    const f32 hy0 = std::clamp(by0 - g * 1.25f, m_y, m_y + m_h), hy1 = std::clamp(by1 + g, m_y, m_y + m_h);
                    if (hy0 > m_y) ui.rect(m_x, m_y, m_w, hy0 - m_y, dc);
                    if (m_y + m_h > hy1) ui.rect(m_x, hy1, m_w, m_y + m_h - hy1, dc);
                    if (hx0 > m_x && hy1 > hy0) ui.rect(m_x, hy0, hx0 - m_x, hy1 - hy0, dc);
                    if (m_x + m_w > hx1 && hy1 > hy0) ui.rect(hx1, hy0, m_x + m_w - hx1, hy1 - hy0, dc);
                }
            }
        }

        auto basis = [&](const Vec3& ax, Vec3& u, Vec3& v) {
            const Vec3 ref = std::abs(ax.y) < 0.9f ? kUp : Vec3{1.0f, 0.0f, 0.0f};
            u = math::normalize(math::cross(ax, ref));
            v = math::cross(ax, u);
        };

        // ============================================================================
        // PHASE 0.5: 3D Onion Skinning Ghosts (Prev Frame = Electric Blue, Next = Warm Amber)
        // ============================================================================
        if (pose_ui_.onion_skin && clip >= 0 && dur > 0.05f) {
            std::vector<std::pair<Vec3, Vec3>> ghost_segs;
            auto draw_onion = [&](f32 ph_sample, const Vec4& col) {
                if (!an.sample_humanoid_bones_at_phase(clip, ph_sample, ghost_segs)) return;
                for (const auto& [da, db] : ghost_segs) {
                    Vec2 sa{}, sb{};
                    if (project_3d(pose_to_world(da), sa) && project_3d(pose_to_world(db), sb)) {
                        ui.line(sa.x, sa.y, sb.x, sb.y, 2.0f * sc, col);
                        ui.circle_filled(sb.x, sb.y, 2.6f * sc, col, 8);
                    }
                }
            };
            const f32 ph_prev = std::clamp(pose_ui_.phase - 0.12f, 0.0f, 1.0f);
            const f32 ph_next = std::clamp(pose_ui_.phase + 0.12f, 0.0f, 1.0f);
            if (std::abs(ph_prev - pose_ui_.phase) > 0.01f) {
                draw_onion(ph_prev, Vec4{0.24f, 0.64f, 1.00f, 0.42f * pose_ui_.enter_t});
            }
            if (std::abs(ph_next - pose_ui_.phase) > 0.01f) {
                draw_onion(ph_next, Vec4{1.00f, 0.62f, 0.18f, 0.42f * pose_ui_.enter_t});
            }
        }

        // ============================================================================
        // PHASE 0.75: 3D Motion Arc Trail (Spacing Dots + Keyframe Diamonds) & World IK Pin Anchors
        // ============================================================================
        if (pose_ui_.motion_trail && pose_ui_.selected >= 0 && clip >= 0 && dur > 0.05f) {
            std::vector<Vec3> trail_pts;
            std::vector<f32> trail_keys;
            if (an.sample_node_motion_trail(clip, pose_ui_.selected, 32u, trail_pts, &trail_keys)) {
                const usize tn = trail_pts.size();
                Vec2 prev2{};
                bool has_prev2 = false;
                for (usize ti = 0; ti < tn; ++ti) {
                    const f32 ph_i = static_cast<f32>(ti) / static_cast<f32>(tn - 1u);
                    const bool is_past = (ph_i <= pose_ui_.phase);
                    const Vec4 seg_col = is_past ? Vec4{0.20f, 0.86f, 0.98f, 0.78f * pose_ui_.enter_t}
                                                 : Vec4{0.98f, 0.74f, 0.24f, 0.78f * pose_ui_.enter_t};
                    Vec2 cur2{};
                    if (project_3d(pose_to_world(trail_pts[ti]), cur2)) {
                        if (has_prev2) {
                            ui.line(prev2.x, prev2.y, cur2.x, cur2.y, 2.0f * sc, seg_col);
                        }
                        // Crisp spacing bead every sample so animators instantly read acceleration/deceleration!
                        ui.circle_filled(cur2.x, cur2.y, 2.3f * sc, seg_col, 8);
                        prev2 = cur2;
                        has_prev2 = true;
                    } else {
                        has_prev2 = false;
                    }
                }
                // Highlight authored Keyframe positions along the 3D arc with bright diamonds
                for (f32 kph_v : trail_keys) {
                    const usize ki = std::min(tn - 1u, static_cast<usize>(std::round(kph_v * static_cast<f32>(tn - 1u))));
                    Vec2 kp2{};
                    if (project_3d(pose_to_world(trail_pts[ki]), kp2)) {
                        const f32 dr = 5.2f * sc;
                        const Vec4 kc{1.0f, 0.92f, 0.36f, 0.95f * pose_ui_.enter_t};
                        ui.triangle(kp2.x, kp2.y - dr, kp2.x + dr, kp2.y, kp2.x, kp2.y + dr, kc);
                        ui.triangle(kp2.x, kp2.y - dr, kp2.x, kp2.y + dr, kp2.x - dr, kp2.y, kc);
                    }
                }
            }
        }
        // Draw glowing World-Space IK Pin anchors on pinned feet/hands
        {
            static constexpr const char* kPinLbl[4] = {"PIN L-FT", "PIN R-FT", "PIN L-HD", "PIN R-HD"};
            for (int ps_i = 0; ps_i < 4; ++ps_i) {
                const auto slot_e = static_cast<gameplay::IkPinSlot>(ps_i);
                if (!an.pose_edit_is_pinned(slot_e)) continue;
                Vec2 p2{};
                if (!project_3d(pose_to_world(an.pose_edit_pin_pos(slot_e)), p2)) continue;
                const f32 r = 9.0f * sc;
                const Vec4 pc{0.98f, 0.78f, 0.20f, 0.96f * pose_ui_.enter_t};
                ui.line(p2.x, p2.y - r, p2.x + r, p2.y, 2.0f * sc, pc);
                ui.line(p2.x + r, p2.y, p2.x, p2.y + r, 2.0f * sc, pc);
                ui.line(p2.x, p2.y + r, p2.x - r, p2.y, 2.0f * sc, pc);
                ui.line(p2.x - r, p2.y, p2.x, p2.y - r, 2.0f * sc, pc);
                ui.line(p2.x - r * 0.45f, p2.y - r * 0.45f, p2.x + r * 0.45f, p2.y + r * 0.45f, 1.5f * sc, pc);
                ui.line(p2.x + r * 0.45f, p2.y - r * 0.45f, p2.x - r * 0.45f, p2.y + r * 0.45f, 1.5f * sc, pc);
                const f32 pfs = 8.5f * sc;
                const f32 pw_t = ui.measure_text(kPinLbl[ps_i], pfs) + 8.0f * sc;
                ui.rect_rounded(p2.x - pw_t * 0.5f, p2.y + r + 3.0f * sc, pw_t, 14.0f * sc, 3.0f * sc,
                                Vec4{0.04f, 0.05f, 0.08f, 0.88f * pose_ui_.enter_t}, pc, 1.0f * sc);
                ui.text(p2.x - pw_t * 0.5f + 4.0f * sc, p2.y + r + 5.0f * sc, kPinLbl[ps_i], pfs, pc);
            }
        }

        // ============================================================================
        // PHASE 1: AAA Tapered 3D Cyan Bone Hierarchy + Joint Pivot Nodes + Palm Fan
        // ============================================================================
        {
            const Vec4 kBoneCyan{0.22f, 0.78f, 1.00f, 1.0f};
            const Vec4 kBoneSoft{0.42f, 0.72f, 0.95f, 1.0f};
            auto draw_tapered_bone = [&](const Vec3& a, const Vec3& b, f32 width_ratio, f32 min_w, f32 max_w, const Vec4& col, f32 line_w) {
                const Vec3 d = b - a;
                const f32 L = math::length(d);
                if (L < 1e-4f) return;
                Vec2 sa, sb;
                if (!project_3d(a, sa) || !project_3d(b, sb)) return;
                const Vec3 ax = d * (1.0f / L);
                Vec3 u, v;
                basis(ax, u, v);
                const f32 r = std::clamp(L * width_ratio, min_w * ks, max_w * ks);
                const Vec3 mid = a + ax * (L * 0.22f);
                Vec2 m[4];
                bool ok = true;
                const Vec3 pts[4] = {mid + u * r, mid + v * r, mid - u * r, mid - v * r};
                for (int i = 0; i < 4; ++i) {
                    if (!project_3d(pts[i], m[i])) { ok = false; break; }
                }
                if (!ok) {
                    ui.line(sa.x, sa.y, sb.x, sb.y, line_w, col);
                    return;
                }
                // Faint crystalline inner fill for depth readability
                const Vec4 fill{col.x, col.y, col.z, col.w * 0.10f};
                for (int i = 0; i < 4; ++i) {
                    const int j = (i + 1) & 3;
                    ui.triangle(sa.x, sa.y, m[i].x, m[i].y, m[j].x, m[j].y, fill);
                    ui.triangle(sb.x, sb.y, m[j].x, m[j].y, m[i].x, m[i].y, fill);
                }
                // Crisp wireframe octahedron edges
                for (int i = 0; i < 4; ++i) {
                    const int j = (i + 1) & 3;
                    ui.line(sa.x, sa.y, m[i].x, m[i].y, line_w, col);
                    ui.line(m[i].x, m[i].y, sb.x, sb.y, line_w, col);
                    ui.line(m[i].x, m[i].y, m[j].x, m[j].y, line_w * 0.85f, Vec4{col.x, col.y, col.z, col.w * 0.72f});
                }
            };
            auto draw_joint_dot = [&](const Vec3& p, f32 rad_px, const Vec4& col) {
                Vec2 s;
                if (!project_3d(p, s)) return;
                ui.circle_filled(s.x, s.y, rad_px * 0.55f, Vec4{col.x, col.y, col.z, col.w * 0.45f}, 12);
                ui.circle_outline(s.x, s.y, rad_px, 1.15f * sc, col, 16);
            };
            auto is_arm_bone = [](HB hb) {
                return hb == HB::LeftShoulder || hb == HB::LeftUpperArm || hb == HB::LeftLowerArm || hb == HB::LeftHand ||
                       hb == HB::RightShoulder || hb == HB::RightUpperArm || hb == HB::RightLowerArm || hb == HB::RightHand;
            };

            struct J { i32 node; HB hb; bool finger; };
            std::vector<J> joints;
            joints.reserve(64);
            for (usize b = 1; b < gameplay::kHumanoidBoneCount; ++b) {
                const auto hb = static_cast<HB>(b);
                if (hb == HB::LeftToe || hb == HB::RightToe) continue;
                const i32 n = an.humanoid_node(hb);
                if (n >= 0) joints.push_back({n, hb, false});
            }
            if (pose_ui_.show_fingers && hand_mode) {
                for (int side = 0; side < 2; ++side) {
                    const bool left = side == 0;
                    if (pose_ui_.hand_focus >= 0 && !close_to_hands && !an.is_armed() && pose_ui_.hand_focus != side) continue;
                    for (int f = 0; f < 5; ++f) {
                        for (i32 n : an.finger_nodes(left, f)) joints.push_back({n, HB::Unknown, true});
                    }
                }
            }
            auto is_joint = [&](i32 n) {
                for (const J& j : joints) if (j.node == n) return true;
                return false;
            };
            for (const J& j : joints) {
                i32 p = an.node_parent(j.node);
                while (p >= 0 && !is_joint(p)) p = an.node_parent(p);
                if (p < 0) continue;
                Vec3 a, b;
                Vec2 sa, sb;
                if (pose_ui_.ghost && !j.finger && wpos(j.node, true, a) && wpos(p, true, b) && project_3d(a, sa) && project_3d(b, sb)) {
                    ui.line(sa.x, sa.y, sb.x, sb.y, 1.0f * sc, Vec4{1.0f, 1.0f, 1.0f, close_to_hands ? 0.08f : 0.14f});
                }
                if (!wpos(p, false, a) || !wpos(j.node, false, b)) continue;
                if (j.finger) {
                    // Clean palm-fan and phalanx bone rays in soft cyan (matches AAA reference!)
                    if (project_3d(a, sa) && project_3d(b, sb)) {
                        const f32 fa = 0.58f * fin_e * pose_ui_.enter_t;
                        ui.line(sa.x, sa.y, sb.x, sb.y, 1.15f * sc, Vec4{kBoneCyan.x, kBoneCyan.y, kBoneCyan.z, fa});
                        draw_joint_dot(b, 3.0f * sc, Vec4{kBoneCyan.x, kBoneCyan.y, kBoneCyan.z, fa * 1.15f});
                    }
                } else {
                    const bool arm_focus = is_arm_bone(j.hb);
                    const f32 alpha = (close_to_hands && !arm_focus ? 0.16f : (arm_focus ? 0.68f : 0.36f)) * pose_ui_.enter_t;
                    const Vec4 col = arm_focus ? Vec4{kBoneCyan.x, kBoneCyan.y, kBoneCyan.z, alpha}
                                               : Vec4{kBoneSoft.x, kBoneSoft.y, kBoneSoft.z, alpha};
                    draw_tapered_bone(a, b, 0.085f, 0.012f, 0.036f, col, (arm_focus ? 1.35f : 1.05f) * sc);
                    if (arm_focus || !close_to_hands) {
                        draw_joint_dot(a, (arm_focus ? 5.0f : 3.5f) * sc, Vec4{col.x, col.y, col.z, std::min(1.0f, alpha * 1.25f)});
                    }
                }
            }
        }

        // ============================================================================
        // PHASE 2 & 3: Rig Controls (Clean Body Rings, Compact IK Orbs, Yellow Phalanx Rings)
        // ============================================================================
        struct Ctl {
            int kind = 0;           // 0 ring (FK rotate), 1 IK orb, 2 pole, 3 hips square, 4 finger ring
            i32 node = -1;
            HB hb = HB::Unknown;
            HB end = HB::Unknown;   // chain end (orb / pole)
            int side = 0;           // 0 centre, 1 left, 2 right
            int finger = -1;
            int phalanx = 0;        // 0 proximal, 1 middle, 2 distal
            Vec3 joint{0.0f, 0.0f, 0.0f}, c{0.0f, 0.0f, 0.0f}, axis{0.0f, 1.0f, 0.0f}, tip{0.0f, 0.0f, 0.0f};
            f32 radius = 0.0f;
            i64 key = 0;
        };
        auto side_of = [](HB b) {
            switch (b) {
            case HB::LeftShoulder: case HB::LeftUpperArm: case HB::LeftLowerArm: case HB::LeftHand:
            case HB::LeftUpperLeg: case HB::LeftLowerLeg: case HB::LeftFoot: case HB::LeftToe: return 1;
            case HB::RightShoulder: case HB::RightUpperArm: case HB::RightLowerArm: case HB::RightHand:
            case HB::RightUpperLeg: case HB::RightLowerLeg: case HB::RightFoot: case HB::RightToe: return 2;
            default: return 0;
            }
        };
        auto children_of = [](HB b) -> std::array<HB, 3> {
            switch (b) {
            case HB::Hips:          return {HB::Spine, HB::Spine1, HB::Spine2};
            case HB::Spine:         return {HB::Spine1, HB::Spine2, HB::Neck};
            case HB::Spine1:        return {HB::Spine2, HB::Neck, HB::Head};
            case HB::Spine2:        return {HB::Neck, HB::Head, HB::Unknown};
            case HB::Neck:          return {HB::Head, HB::Unknown, HB::Unknown};
            case HB::LeftShoulder:  return {HB::LeftUpperArm, HB::Unknown, HB::Unknown};
            case HB::LeftUpperArm:  return {HB::LeftLowerArm, HB::Unknown, HB::Unknown};
            case HB::LeftLowerArm:  return {HB::LeftHand, HB::Unknown, HB::Unknown};
            case HB::RightShoulder: return {HB::RightUpperArm, HB::Unknown, HB::Unknown};
            case HB::RightUpperArm: return {HB::RightLowerArm, HB::Unknown, HB::Unknown};
            case HB::RightLowerArm: return {HB::RightHand, HB::Unknown, HB::Unknown};
            case HB::LeftUpperLeg:  return {HB::LeftLowerLeg, HB::Unknown, HB::Unknown};
            case HB::LeftLowerLeg:  return {HB::LeftFoot, HB::Unknown, HB::Unknown};
            case HB::LeftFoot:      return {HB::LeftToe, HB::Unknown, HB::Unknown};
            case HB::RightUpperLeg: return {HB::RightLowerLeg, HB::Unknown, HB::Unknown};
            case HB::RightLowerLeg: return {HB::RightFoot, HB::Unknown, HB::Unknown};
            case HB::RightFoot:     return {HB::RightToe, HB::Unknown, HB::Unknown};
            default:                return {HB::Unknown, HB::Unknown, HB::Unknown};
            }
        };
        auto ring_r = [](HB b) -> f32 {
            switch (b) {
            case HB::Hips: return 0.19f;
            case HB::Spine: return 0.145f;
            case HB::Spine1: return 0.155f;
            case HB::Spine2: return 0.170f;
            case HB::Neck: return 0.070f;
            case HB::Head: return 0.125f;
            case HB::LeftShoulder: case HB::RightShoulder: return 0.062f;
            case HB::LeftUpperArm: case HB::RightUpperArm: return 0.068f;
            case HB::LeftLowerArm: case HB::RightLowerArm: return 0.055f;
            case HB::LeftHand: case HB::RightHand: return 0.056f;
            case HB::LeftUpperLeg: case HB::RightUpperLeg: return 0.090f;
            case HB::LeftLowerLeg: case HB::RightLowerLeg: return 0.072f;
            case HB::LeftFoot: case HB::RightFoot: return 0.068f;
            default: return 0.055f;
            }
        };
        auto bone_tip = [&](i32 node, HB b, const Vec3& jp, f32 virt_len) -> Vec3 {
            for (HB ch : children_of(b)) {
                Vec3 t;
                if (ch != HB::Unknown && hpos(ch, t) && math::length(t - jp) > 1e-4f) return t;
            }
            const i32 p = an.node_parent(node);
            Vec3 pp;
            if (p >= 0 && wpos(p, false, pp) && math::length(jp - pp) > 1e-4f) return jp + math::normalize(jp - pp) * virt_len;
            return jp + kUp * virt_len;
        };
        auto make_key = [](int kind, i32 node) { return (static_cast<i64>(kind) << 32) | static_cast<i64>(static_cast<u32>(node)); };

        std::vector<Ctl> ctls;
        ctls.reserve(72);
        const bool ikm = pose_ui_.ik;
        for (usize b = 1; b < gameplay::kHumanoidBoneCount; ++b) {
            const HB hb = static_cast<HB>(b);
            if (hb == HB::LeftToe || hb == HB::RightToe) continue;
            const i32 n = an.humanoid_node(hb);
            Vec3 jp;
            if (n < 0 || !wpos(n, false, jp)) continue;
            const bool hand = hb == HB::LeftHand || hb == HB::RightHand;
            const bool foot = hb == HB::LeftFoot || hb == HB::RightFoot;
            const bool upper = hb == HB::LeftUpperArm || hb == HB::RightUpperArm || hb == HB::LeftUpperLeg || hb == HB::RightUpperLeg;
            const bool lower = hb == HB::LeftLowerArm || hb == HB::RightLowerArm || hb == HB::LeftLowerLeg || hb == HB::RightLowerLeg;
            // When zoomed closely onto hands, hide lower torso & leg rings to keep the silhouette ultra-clean (keep Head, Neck, Arms/Hands)
            if (close_to_hands && (hb == HB::Hips || hb == HB::Spine || hb == HB::Spine1 || hb == HB::Spine2 ||
                                   hb == HB::LeftUpperLeg || hb == HB::LeftLowerLeg || hb == HB::LeftFoot ||
                                   hb == HB::RightUpperLeg || hb == HB::RightLowerLeg || hb == HB::RightFoot)) {
                continue;
            }
            Ctl k;
            k.node = n;
            k.hb = hb;
            k.side = side_of(hb);
            k.joint = jp;
            k.c = jp;
            k.tip = bone_tip(n, hb, jp, 0.12f * ks);
            k.axis = math::normalize(k.tip - jp);
            k.radius = ring_r(hb) * ks;
            if (hb == HB::Head) k.c = jp + k.axis * (0.09f * ks);
            if (ikm && hb == HB::Hips) {
                k.kind = 3;
                k.radius = 0.20f * ks;
            } else if (ikm && (hand || foot)) {
                k.kind = 1; // Compact glowing IK orb (replaces cluttered wireframe cubes!)
                k.end = hb;
                k.radius = (hand ? 0.032f : 0.042f) * ks;
            } else if (ikm && upper) {
                continue;
            } else if (ikm && lower) {
                const bool arm = hb == HB::LeftLowerArm || hb == HB::RightLowerArm;
                const HB root = hb == HB::LeftLowerArm ? HB::LeftUpperArm : hb == HB::RightLowerArm ? HB::RightUpperArm
                              : hb == HB::LeftLowerLeg ? HB::LeftUpperLeg : HB::RightUpperLeg;
                const HB end = hb == HB::LeftLowerArm ? HB::LeftHand : hb == HB::RightLowerArm ? HB::RightHand
                             : hb == HB::LeftLowerLeg ? HB::LeftFoot : HB::RightFoot;
                Vec3 a, e;
                if (!hpos(root, a) || !hpos(end, e)) continue;
                Vec3 bend = jp - (a + e) * 0.5f;
                if (math::length(bend) < 0.01f * ks) bend = arm ? ch_fwd * -1.0f : ch_fwd;
                k.kind = 2;
                k.end = end;
                k.tip = jp + math::normalize(bend) * (0.34f * ks);
            }
            k.key = make_key(k.kind, n);
            ctls.push_back(k);
        }

        // Phase 3: Golden-Yellow Per-Phalanx Finger Rings (auto-shown on hand focus, armed grip, or close zoom!)
        if (pose_ui_.show_fingers && hand_mode) {
            for (int side = 0; side < 2; ++side) {
                const bool left = side == 0;
                if (pose_ui_.hand_focus >= 0 && !close_to_hands && !an.is_armed() && pose_ui_.hand_focus != side) continue;
                for (int f = 0; f < 5; ++f) {
                    const std::vector<i32> fn = an.finger_nodes(left, f);
                    const usize cnt = std::min<usize>(fn.size(), 3);
                    for (usize i = 0; i < cnt; ++i) {
                        Vec3 jp;
                        if (!wpos(fn[i], false, jp)) continue;
                        Ctl k;
                        k.kind = 4;
                        k.node = fn[i];
                        k.side = left ? 1 : 2;
                        k.finger = f;
                        k.phalanx = static_cast<int>(i);
                        k.joint = jp;
                        Vec3 nx;
                        if (i + 1 < fn.size() && wpos(fn[i + 1], false, nx) && math::length(nx - jp) > 1e-5f) k.tip = nx;
                        else k.tip = bone_tip(fn[i], HB::Unknown, jp, 0.022f * ks);
                        k.axis = math::normalize(k.tip - jp);
                        // Seat ring right around the phalanx cylinder midpoint/knuckle
                        k.c = jp + k.axis * (math::length(k.tip - jp) * 0.25f);
                        const f32 base_r = (f == 0 ? 0.0145f : 0.0125f) * (i == 0 ? 1.05f : (i == 1 ? 0.90f : 0.78f));
                        k.radius = base_r * ks * (0.55f + 0.45f * fin_e);
                        k.key = make_key(4, fn[i]);
                        ctls.push_back(k);
                    }
                }
            }
        }

        // ---- project controls into screen segments
        struct Seg { Vec2 a, b; bool back; };
        struct Shape { std::vector<Seg> segs; Vec2 centre{0.0f, 0.0f}; f32 fill_r = 0.0f; bool ok = false; };
        auto add_seg = [&](Shape& sh, const Vec3& a, const Vec3& b, const Vec3& ref_c) {
            Vec2 sa, sb;
            if (!project_3d(a, sa) || !project_3d(b, sb)) return;
            sh.segs.push_back({sa, sb, math::dot((a + b) * 0.5f - ref_c, cam_f) > 0.0f});
        };
        std::vector<Shape> shapes(ctls.size());
        for (usize i = 0; i < ctls.size(); ++i) {
            const Ctl& k = ctls[i];
            Shape& sh = shapes[i];
            Vec2 cs;
            if (!project_3d(k.kind == 2 ? k.tip : k.c, cs)) continue;
            sh.centre = cs;
            sh.ok = true;
            if (k.kind == 0 || k.kind == 4) {
                Vec3 u, v;
                basis(k.axis, u, v);
                const int N = k.kind == 4 ? 18 : 40;
                Vec3 prev = k.c + u * k.radius;
                for (int s = 1; s <= N; ++s) {
                    const f32 t = static_cast<f32>(s) / static_cast<f32>(N) * 2.0f * math::kPi;
                    const Vec3 p = k.c + (u * std::cos(t) + v * std::sin(t)) * k.radius;
                    add_seg(sh, prev, p, k.c);
                    prev = p;
                }
            } else if (k.kind == 1) {
                // Clean compact IK target reticle (replaces overlapping wireframe boxes!)
                sh.fill_r = 12.0f * sc;
            } else if (k.kind == 3) {
                const Vec3 a0 = k.c + (ch_side + ch_fwd) * k.radius, a1 = k.c + (ch_side * -1.0f + ch_fwd) * k.radius;
                const Vec3 a2 = k.c + (ch_side * -1.0f - ch_fwd) * k.radius, a3 = k.c + (ch_side - ch_fwd) * k.radius;
                add_seg(sh, a0, a1, k.c);
                add_seg(sh, a1, a2, k.c);
                add_seg(sh, a2, a3, k.c);
                add_seg(sh, a3, a0, k.c);
            } else if (k.kind == 2) {
                sh.fill_r = 9.0f * sc;
            }
        }

        // ============================================================================
        // PHASE 2B: Build 3-Axis RGB Move (W on IK pivots) & Rotate (E / FK) Gizmo on Selected Joint
        // ============================================================================
        struct GizmoRing {
            int axis_id = 0; // 0=X Red, 1=Y Green, 2=Z Cyan, 3=Screen Outer / Center Move
            Vec3 axis{1.0f, 0.0f, 0.0f};
            Vec4 col{1.0f, 0.3f, 0.3f, 1.0f};
            std::vector<Seg> segs;
            Vec2 arrow_tip{0.0f, 0.0f}, arrow_dir{1.0f, 0.0f};
            bool has_arrow = false;
        };
        const HB sel_hb_gizmo = pose_ui_.selected >= 0 ? pose_bone_of(pose_ui_.selected) : HB::Unknown;
        const bool sel_is_ik_pivot = ikm && (sel_hb_gizmo == HB::LeftHand || sel_hb_gizmo == HB::RightHand ||
                                             sel_hb_gizmo == HB::LeftFoot || sel_hb_gizmo == HB::RightFoot ||
                                             sel_hb_gizmo == HB::Hips);
        const bool gizmo_is_move = sel_is_ik_pivot && !pose_ui_.gizmo_rotate;
        bool gizmo_active = false;
        Vec3 gizmo_pos{0.0f, 0.0f, 0.0f};
        Vec2 gizmo_pos_2d{0.0f, 0.0f};
        f32 gizmo_r_world = 0.085f * ks;
        std::array<GizmoRing, 4> gizmo_rings{};
        if (pose_ui_.selected >= 0 && wpos(pose_ui_.selected, false, gizmo_pos) && project_3d(gizmo_pos, gizmo_pos_2d)) {
            Vec3 gx{1.0f, 0.0f, 0.0f}, gy{0.0f, 1.0f, 0.0f}, gz{0.0f, 0.0f, 1.0f};
            if (gizmo_is_move) {
                // Character-aligned world axes for clean intuitive IK translation (X=side, Y=up, Z=forward)
                gx = ch_side; gy = kUp; gz = ch_fwd;
            } else if (!wrot_axes(pose_ui_.selected, gx, gy, gz)) {
                gx = ch_side; gy = kUp; gz = ch_fwd;
            }
            const bool sel_is_finger = sel_hb_gizmo == HB::Unknown;
            const f32 dist_cam = std::max(0.25f, math::length(cam.position - gizmo_pos));
            gizmo_r_world = std::clamp(dist_cam * (sel_is_finger ? 0.062f : 0.098f), 0.025f * ks, 0.19f * ks);
            gizmo_active = true;

            const Vec3 axes[4] = {gx, gy, gz, cam_f};
            const Vec4 cols[4] = {
                {0.98f, 0.25f, 0.28f, 1.0f}, // X: Bold Red
                {0.20f, 0.90f, 0.44f, 1.0f}, // Y: Bold Green
                {0.20f, 0.86f, 0.98f, 1.0f}, // Z: Bold Cyan-Blue
                {0.62f, 0.70f, 1.00f, 0.82f} // Outer screen ring / Center free-move orb
            };
            if (gizmo_is_move) {
                const f32 alen_w = gizmo_r_world * 1.25f;
                for (int a = 0; a < 3; ++a) {
                    GizmoRing& gr = gizmo_rings[static_cast<usize>(a)];
                    gr.axis_id = a;
                    gr.axis = axes[a];
                    gr.col = cols[a];
                    Vec2 tip2;
                    if (project_3d(gizmo_pos + axes[a] * alen_w, tip2)) {
                        gr.segs.push_back({gizmo_pos_2d, tip2, false});
                        const f32 sl = std::hypot(tip2.x - gizmo_pos_2d.x, tip2.y - gizmo_pos_2d.y);
                        if (sl > 4.0f) {
                            gr.arrow_tip = tip2;
                            gr.arrow_dir = {(tip2.x - gizmo_pos_2d.x) / sl, (tip2.y - gizmo_pos_2d.y) / sl};
                            gr.has_arrow = true;
                        }
                    }
                }
                gizmo_rings[3].axis_id = 3;
                gizmo_rings[3].axis = cam_f;
                gizmo_rings[3].col = Vec4{0.95f, 0.98f, 1.0f, 0.95f};
            } else {
                const f32 r_mult[4] = {1.0f, 1.0f, 1.0f, 1.20f};
                for (int a = 0; a < 4; ++a) {
                    GizmoRing& gr = gizmo_rings[static_cast<usize>(a)];
                    gr.axis_id = a;
                    gr.axis = axes[a];
                    gr.col = cols[a];
                    Vec3 u, v;
                    if (a == 3) { u = cam_r; v = cam_u; }
                    else basis(axes[a], u, v);
                    const f32 rad = gizmo_r_world * r_mult[a];
                    const int N = 48;
                    Vec3 prev = gizmo_pos + u * rad;
                    f32 best_front = 1e9f;
                    for (int s = 1; s <= N; ++s) {
                        const f32 t = static_cast<f32>(s) / static_cast<f32>(N) * 2.0f * math::kPi;
                        const Vec3 p = gizmo_pos + (u * std::cos(t) + v * std::sin(t)) * rad;
                        Vec2 sa, sb;
                        if (project_3d(prev, sa) && project_3d(p, sb)) {
                            const Vec3 mid = (prev + p) * 0.5f;
                            const f32 fd = math::dot(mid - gizmo_pos, cam_f);
                            const bool is_back = (a != 3) && (fd > 0.002f * rad);
                            gr.segs.push_back({sa, sb, is_back});
                            if (a < 3 && !is_back && fd < best_front && std::hypot(sb.x - sa.x, sb.y - sa.y) > 0.5f) {
                                best_front = fd;
                                gr.arrow_tip = sb;
                                const f32 sl = std::hypot(sb.x - sa.x, sb.y - sa.y);
                                gr.arrow_dir = {(sb.x - sa.x) / sl, (sb.y - sa.y) / sl};
                                gr.has_arrow = true;
                            }
                        }
                        prev = p;
                    }
                }
            }
        }

        // ============================================================================
        // PHASE 4: Interactive Emerald IK Callout Badges (Weapon Hand IK / Support Hand IK / Parent: Grip_L)
        // ============================================================================
        struct IkBadge {
            bool valid = false;
            bool is_right = true;
            Vec2 anchor{0.0f, 0.0f};
            f32 x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
            bool has_parent_pill = false;
            f32 px = 0.0f, py = 0.0f, pw = 0.0f, ph = 0.0f;
            std::string label;
            std::string parent_label;
            i32 hand_node = -1;
        };
        IkBadge badges[2];
        const HB sel_hb = pose_ui_.selected >= 0 ? pose_bone_of(pose_ui_.selected) : HB::Unknown;
        const bool editing_lower_body = sel_hb == HB::LeftUpperLeg || sel_hb == HB::LeftLowerLeg || sel_hb == HB::LeftFoot ||
                                        sel_hb == HB::RightUpperLeg || sel_hb == HB::RightLowerLeg || sel_hb == HB::RightFoot;
        if (pose_ui_.show_badges && !editing_lower_body && (ikm || an.is_armed()) && pose_ui_.enter_t > 0.05f) {
            const auto& grip = an.weapon_grip();
            const f32 bh = 26.0f * sc;
            const f32 bfs = 11.0f * sc;
            const f32 ph = 22.0f * sc;
            const f32 pfs = 10.0f * sc;
            // Right Hand: Weapon Hand IK (R)
            Vec3 rh_w{};
            if (hpos(HB::RightHand, rh_w)) {
                Vec3 anchor_w = rh_w;
                if (const auto* ws = an.find_socket("WeaponR"); ws && ws->resolved_node >= 0 && an.is_armed()) {
                    const Vec3 sp{ws->world_transform.m[3][0], ws->world_transform.m[3][1], ws->world_transform.m[3][2]};
                    anchor_w = math::lerp(rh_w, pose_to_world(sp), 0.5f);
                }
                Vec2 a2;
                if (project_3d(anchor_w, a2) && a2.x >= m_x && a2.x <= m_x + m_w && a2.y >= m_y && a2.y <= m_y + m_h) {
                    IkBadge& b = badges[0];
                    b.valid = true;
                    b.is_right = true;
                    b.hand_node = an.humanoid_node(HB::RightHand);
                    b.anchor = a2;
                    b.label = (an.is_armed() || has_weapon) ? "Weapon Hand IK (R)" : "Right Hand IK (R)";
                    b.w = ui.measure_text(b.label, bfs) + 34.0f * sc;
                    b.h = bh;
                    b.x = std::clamp(a2.x - b.w * 0.35f, m_x + 12.0f * sc, m_x + m_w - b.w - 12.0f * sc);
                    b.y = std::clamp(a2.y - 92.0f * sc, tb_y + tb_h + 14.0f * sc, tl_y - bh - 56.0f * sc);
                }
            }
            // Left Hand: Support Hand IK (L) + Parent: Grip_L
            Vec3 lh_w{};
            if (hpos(HB::LeftHand, lh_w)) {
                Vec2 a2;
                if (project_3d(lh_w, a2) && a2.x >= m_x && a2.x <= m_x + m_w && a2.y >= m_y && a2.y <= m_y + m_h) {
                    IkBadge& b = badges[1];
                    b.valid = true;
                    b.is_right = false;
                    b.hand_node = an.humanoid_node(HB::LeftHand);
                    b.anchor = a2;
                    b.label = (an.is_armed() || has_weapon) ? "Support Hand IK (L)" : "Left Hand IK (L)";
                    b.w = ui.measure_text(b.label, bfs) + 34.0f * sc;
                    b.h = bh;
                    b.x = std::clamp(a2.x - b.w * 0.65f, m_x + 12.0f * sc, m_x + m_w - b.w - 12.0f * sc);
                    b.y = std::clamp(a2.y + 78.0f * sc, tb_y + tb_h + 52.0f * sc, tl_y - bh - 68.0f * sc);
                    // Avoid overlapping with Right badge if hands are super close
                    if (badges[0].valid && std::abs(b.y - badges[0].y) < bh + 12.0f * sc &&
                        b.x < badges[0].x + badges[0].w + 8.0f * sc && b.x + b.w + 8.0f * sc > badges[0].x) {
                        b.y = std::clamp(badges[0].y + bh + 64.0f * sc, tb_y + tb_h + 52.0f * sc, tl_y - bh - 68.0f * sc);
                    }
                    if (has_weapon) {
                        b.has_parent_pill = true;
                        if (grip.left_hand_ik && grip.valid) b.parent_label = "Parent: Grip_L *";
                        else if (grip.left_hand_ik && an.is_armed()) b.parent_label = "Parent: Grip_L";
                        else b.parent_label = "Parent: Free";
                        b.pw = ui.measure_text(b.parent_label, pfs) + 20.0f * sc;
                        b.ph = ph;
                        b.px = b.x + (b.w - b.pw) * 0.5f;
                        b.py = b.y + b.h + 5.0f * sc;
                    }
                }
            }
        }

        // ---- hover pick (order: IK badges -> 3-Axis RGB Gizmo -> rig controls)
        auto seg_dist = [](const Vec2& p, const Vec2& a, const Vec2& b) {
            const f32 vx = b.x - a.x, vy = b.y - a.y;
            const f32 l2 = vx * vx + vy * vy;
            const f32 t = l2 > 1e-6f ? std::clamp(((p.x - a.x) * vx + (p.y - a.y) * vy) / l2, 0.0f, 1.0f) : 0.0f;
            return std::hypot(p.x - (a.x + vx * t), p.y - (a.y + vy * t));
        };
        int hov_badge = -1;       // 0=Right badge, 1=Left badge, 2=Parent pill
        int hov_gizmo_axis = -1;  // 0..3
        i32 hov = -1;
        if (in_vp && pose_ui_.drag == 0) {
            for (int bi = 0; bi < 2; ++bi) {
                if (!badges[bi].valid) continue;
                if (in_box(badges[bi].x, badges[bi].y, badges[bi].w, badges[bi].h)) { hov_badge = bi; break; }
                if (badges[bi].has_parent_pill && in_box(badges[bi].px, badges[bi].py, badges[bi].pw, badges[bi].ph)) { hov_badge = 2; break; }
            }
            if (hov_badge < 0 && gizmo_active) {
                if (gizmo_is_move) {
                    // Center free-move orb takes priority inside 11 px, otherwise pick closest X/Y/Z arrow shaft/tip
                    if (std::hypot(mx - gizmo_pos_2d.x, my - gizmo_pos_2d.y) < 11.5f * sc) {
                        hov_gizmo_axis = 3;
                    } else {
                        f32 best_g = 1e9f;
                        for (int a = 0; a < 3; ++a) {
                            const GizmoRing& gr = gizmo_rings[static_cast<usize>(a)];
                            f32 d = 1e9f;
                            for (const Seg& s : gr.segs) d = std::min(d, seg_dist(Vec2{mx, my}, s.a, s.b));
                            if (gr.has_arrow) d = std::min(d, std::hypot(mx - gr.arrow_tip.x, my - gr.arrow_tip.y) * 0.7f);
                            if (d < 13.0f * sc && d < best_g) { best_g = d; hov_gizmo_axis = a; }
                        }
                    }
                } else {
                    f32 best_g = 1e9f;
                    for (int a = 0; a < 4; ++a) {
                        const GizmoRing& gr = gizmo_rings[static_cast<usize>(a)];
                        f32 d = 1e9f;
                        for (const Seg& s : gr.segs) d = std::min(d, seg_dist(Vec2{mx, my}, s.a, s.b) + (s.back ? 4.5f * sc : 0.0f));
                        if (d < 12.5f * sc && d < best_g) { best_g = d; hov_gizmo_axis = a; }
                    }
                }
            }
            if (hov_badge < 0 && hov_gizmo_axis < 0) {
                f32 best = 1e9f;
                for (usize i = 0; i < ctls.size(); ++i) {
                    const Shape& sh = shapes[i];
                    if (!sh.ok) continue;
                    f32 d = 1e9f;
                    for (const Seg& s : sh.segs) d = std::min(d, seg_dist(Vec2{mx, my}, s.a, s.b) + (s.back ? 2.5f * sc : 0.0f));
                    if (sh.fill_r > 0.0f) d = std::min(d, std::max(0.0f, std::hypot(mx - sh.centre.x, my - sh.centre.y) - sh.fill_r));
                    if (ctls[i].kind == 4) d -= 2.5f * sc; // finger rings win ties
                    if (d < 10.5f * sc && d < best) { best = d; hov = static_cast<i32>(i); }
                }
            }
        }
        const i64 hov_key = hov >= 0 ? ctls[static_cast<usize>(hov)].key : 0;

        // ---- draw rig controls (yellow phalanx rings, clean head/neck halo rings, compact glowing IK orbs)
        auto side_col = [](int s, int kind) {
            if (kind == 4) return Vec4{1.0f, 0.86f, 0.22f, 1.0f}; // Golden-yellow finger rings (AAA reference!)
            if (kind == 1) return Vec4{0.20f, 0.88f, 0.48f, 1.0f}; // Emerald IK end-effector orbs
            return s == 1 ? Vec4{0.28f, 0.72f, 1.0f, 1.0f} : s == 2 ? Vec4{1.0f, 0.40f, 0.36f, 1.0f} : Vec4{1.0f, 0.84f, 0.24f, 1.0f};
        };
        for (usize i = 0; i < ctls.size(); ++i) {
            const Ctl& k = ctls[i];
            const Shape& sh = shapes[i];
            f32& h = pose_ui_.hover_anim[k.key];
            const bool lit = k.key == hov_key || (pose_ui_.drag != 0 && k.key == pose_ui_.drag_key);
            h += ((lit ? 1.0f : 0.0f) - h) * ease_k;
            if (!sh.ok) continue;
            const bool sel = k.node == pose_ui_.selected;
            Vec4 col = side_col(k.side, k.kind);
            if (sel) col = Vec4{col.x + (1.0f - col.x) * 0.30f, col.y + (1.0f - col.y) * 0.30f, col.z + (1.0f - col.z) * 0.30f, 1.0f};
            const f32 emph = std::max(h, sel ? 0.65f : 0.0f);
            const f32 am = ctl_e * (k.kind == 4 ? fin_e : 1.0f) * pose_ui_.enter_t;

            if (k.kind == 1) {
                // Bold emerald crosshair IK orb (clean & high-contrast!)
                const f32 r = (8.0f + 2.8f * emph) * sc;
                ui.circle_filled(sh.centre.x, sh.centre.y, r * 1.45f, Vec4{col.x, col.y, col.z, (0.18f + 0.18f * emph) * am}, 20);
                ui.circle_outline(sh.centre.x, sh.centre.y, r, (2.6f + 0.9f * emph) * sc, Vec4{0.02f, 0.04f, 0.06f, 0.55f * am}, 24);
                ui.circle_outline(sh.centre.x, sh.centre.y, r, (2.1f + 0.8f * emph) * sc, Vec4{col.x, col.y, col.z, (0.88f + 0.12f * emph) * am}, 24);
                ui.circle_filled(sh.centre.x, sh.centre.y, 3.0f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.96f * am}, 12);
                const f32 tk = r + 3.5f * sc;
                ui.line(sh.centre.x - tk, sh.centre.y, sh.centre.x - r * 0.45f, sh.centre.y, 1.8f * sc, Vec4{col.x, col.y, col.z, 0.92f * am});
                ui.line(sh.centre.x + r * 0.45f, sh.centre.y, sh.centre.x + tk, sh.centre.y, 1.8f * sc, Vec4{col.x, col.y, col.z, 0.92f * am});
                ui.line(sh.centre.x, sh.centre.y - tk, sh.centre.x, sh.centre.y - r * 0.45f, 1.8f * sc, Vec4{col.x, col.y, col.z, 0.92f * am});
                ui.line(sh.centre.x, sh.centre.y + r * 0.45f, sh.centre.x, sh.centre.y + tk, 1.8f * sc, Vec4{col.x, col.y, col.z, 0.92f * am});
                continue;
            }
            if (k.kind == 2) {
                // Elbow / knee pole sphere + dashed guide
                Vec2 a, b;
                if (project_3d(k.joint, a) && project_3d(k.tip, b)) {
                    for (int dsh = 0; dsh < 7; ++dsh) {
                        const f32 t0 = static_cast<f32>(dsh) / 7.0f, t1 = t0 + 0.52f / 7.0f;
                        ui.line(a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0, a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1,
                                1.6f * sc, Vec4{col.x, col.y, col.z, (0.48f + 0.35f * emph) * am});
                    }
                }
                const f32 r = (6.0f + 2.0f * emph) * sc;
                ui.circle_filled(sh.centre.x, sh.centre.y, r, Vec4{col.x, col.y, col.z, (0.38f + 0.45f * emph) * am}, 16);
                ui.circle_outline(sh.centre.x, sh.centre.y, r, 2.2f * sc, Vec4{col.x, col.y, col.z, (0.88f + 0.12f * emph) * am}, 18);
                continue;
            }
            // Bold, high-contrast Body / Head / Finger rings (dark contrast under-stroke makes rings pop on white armor!)
            const f32 base_t = (k.kind == 4 ? 2.55f : 2.85f) * sc;
            const f32 th = base_t + (1.6f * h + (sel ? 0.85f : 0.0f)) * sc;
            for (int pass = 0; pass < 2; ++pass) {
                for (const Seg& s : sh.segs) {
                    if (s.back != (pass == 0)) continue;
                    if (!s.back) {
                        ui.line(s.a.x, s.a.y, s.b.x, s.b.y, th + (k.kind == 4 ? 1.8f : 2.2f) * sc,
                                Vec4{0.02f, 0.03f, 0.05f, (k.kind == 4 ? 0.38f : 0.42f) * am});
                        if (emph > 0.01f) {
                            ui.line(s.a.x, s.a.y, s.b.x, s.b.y, th * 2.6f, Vec4{col.x, col.y, col.z, 0.22f * emph * am});
                        }
                    }
                    const f32 al = s.back ? (k.kind == 4 ? 0.34f : 0.36f) + 0.20f * emph : (k.kind == 4 ? 0.94f : 0.90f) + 0.10f * emph;
                    ui.line(s.a.x, s.a.y, s.b.x, s.b.y, s.back ? th * 0.72f : th, Vec4{col.x, col.y, col.z, std::min(1.0f, al) * am});
                }
            }
        }

        // ---- draw Bold 3-Axis RGB Move (W) OR Rotate (E) Gizmo on top of selected joint
        if (gizmo_active) {
            const f32 ga = pose_ui_.enter_t;
            if (gizmo_is_move) {
                // 3-Axis RGB Move Arrows for IK Pivot (Red X / Green Y / Cyan Z + Center Free-Move Orb)
                for (int a = 0; a < 3; ++a) {
                    const GizmoRing& gr = gizmo_rings[static_cast<usize>(a)];
                    const bool active_ax = (pose_ui_.drag == 9 && pose_ui_.gizmo_axis == a);
                    const bool hover_ax = (hov_gizmo_axis == a && pose_ui_.drag == 0);
                    const bool dimmed = (pose_ui_.drag == 9 && pose_ui_.gizmo_axis != a);
                    const f32 lit = active_ax ? 1.0f : (hover_ax ? 0.85f : 0.0f);
                    const Vec4 col = active_ax ? Vec4{1.0f, 0.94f, 0.35f, 1.0f} : gr.col;
                    const f32 th = (4.2f + 1.8f * lit) * sc;
                    const f32 mult = (dimmed ? 0.25f : 1.0f) * ga;
                    for (const Seg& s : gr.segs) {
                        ui.line(s.a.x, s.a.y, s.b.x, s.b.y, th + 2.6f * sc, Vec4{0.02f, 0.03f, 0.05f, 0.55f * mult});
                        if (lit > 0.01f) {
                            ui.line(s.a.x, s.a.y, s.b.x, s.b.y, th * 2.5f, Vec4{col.x, col.y, col.z, 0.24f * lit * mult});
                        }
                        ui.line(s.a.x, s.a.y, s.b.x, s.b.y, th, Vec4{col.x, col.y, col.z, 0.96f * mult});
                    }
                    if (gr.has_arrow && !dimmed) {
                        const Vec2 dir = gr.arrow_dir;
                        const Vec2 perp{-dir.y, dir.x};
                        const f32 alen = (14.5f + 3.0f * lit) * sc;
                        const f32 awid = (6.8f + 1.4f * lit) * sc;
                        const Vec2 tip{gr.arrow_tip.x + dir.x * (alen * 0.55f), gr.arrow_tip.y + dir.y * (alen * 0.55f)};
                        const Vec2 b0{tip.x - dir.x * alen + perp.x * awid, tip.y - dir.y * alen + perp.y * awid};
                        const Vec2 b1{tip.x - dir.x * alen - perp.x * awid, tip.y - dir.y * alen - perp.y * awid};
                        ui.triangle(tip.x, tip.y, b0.x, b0.y, b1.x, b1.y, Vec4{col.x, col.y, col.z, 0.98f * mult});
                    }
                }
                // Center free-move orb
                const bool hov_c = (hov_gizmo_axis == 3 && pose_ui_.drag == 0) || (pose_ui_.drag == 9 && pose_ui_.gizmo_axis == 3);
                const f32 cr = (hov_c ? 10.0f : 8.0f) * sc;
                ui.circle_filled(gizmo_pos_2d.x, gizmo_pos_2d.y, cr + 2.0f * sc, Vec4{0.02f, 0.04f, 0.06f, 0.65f * ga}, 18);
                ui.circle_filled(gizmo_pos_2d.x, gizmo_pos_2d.y, cr, hov_c ? Vec4{1.0f, 0.94f, 0.35f, 0.95f * ga} : Vec4{0.20f, 0.90f, 0.52f, 0.90f * ga}, 18);
                ui.circle_outline(gizmo_pos_2d.x, gizmo_pos_2d.y, cr, 2.0f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.92f * ga}, 20);
                // Live distance readout badge while dragging an RGB move axis
                if (pose_ui_.drag == 9 && pose_ui_.gizmo_axis >= 0) {
                    static constexpr const char* kAxM[] = {"X", "Y", "Z", "Free"};
                    char mbuf[36];
                    if (pose_ui_.gizmo_axis < 3) {
                        std::snprintf(mbuf, sizeof(mbuf), "%s %+.1f cm", kAxM[pose_ui_.gizmo_axis],
                                      static_cast<double>(pose_ui_.gizmo_move_delta_cm));
                    } else {
                        std::snprintf(mbuf, sizeof(mbuf), "IK Move (Free)");
                    }
                    const f32 fs = 11.0f * sc;
                    const f32 aw = ui.measure_text(mbuf, fs) + 16.0f * sc;
                    const f32 axp = gizmo_pos_2d.x - aw * 0.5f;
                    const f32 ayp = gizmo_pos_2d.y - 46.0f * sc;
                    ui.rect_rounded(axp, ayp, aw, 22.0f * sc, 11.0f * sc, renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.92f), Vec4{0.25f, 0.92f, 0.55f, 0.85f}, 1.3f * sc);
                    ui.text(axp + 8.0f * sc, ayp + 5.0f * sc, mbuf, fs, renderer::kNovaStudioTheme.text);
                }
            } else {
                // Bold 3-Axis RGB Rotation Rings (Red X / Green Y / Cyan Z + Outer Screen Ring)
                ui.circle_filled(gizmo_pos_2d.x, gizmo_pos_2d.y, 4.5f * sc, Vec4{0.30f, 0.88f, 1.0f, 0.90f * ga}, 14);
                ui.circle_outline(gizmo_pos_2d.x, gizmo_pos_2d.y, 7.2f * sc, 1.8f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.78f * ga}, 18);

                for (int pass = 0; pass < 2; ++pass) {
                    for (int a = 3; a >= 0; --a) {
                        const GizmoRing& gr = gizmo_rings[static_cast<usize>(a)];
                        const bool active_ax = (pose_ui_.drag == 8 && pose_ui_.gizmo_axis == a);
                        const bool hover_ax = (hov_gizmo_axis == a && pose_ui_.drag == 0);
                        const bool dimmed = (pose_ui_.drag == 8 && pose_ui_.gizmo_axis != a);
                        const f32 lit = active_ax ? 1.0f : (hover_ax ? 0.85f : 0.0f);
                        const Vec4 col = active_ax ? Vec4{1.0f, 0.94f, 0.35f, 1.0f} : gr.col;
                        const f32 th = (a == 3 ? 2.6f : 3.6f) * sc + lit * 1.8f * sc;
                        const f32 mult = (dimmed ? 0.22f : 1.0f) * ga;
                        for (const Seg& s : gr.segs) {
                            if (s.back != (pass == 0)) continue;
                            if (!s.back) {
                                ui.line(s.a.x, s.a.y, s.b.x, s.b.y, th + 2.4f * sc, Vec4{0.02f, 0.03f, 0.05f, 0.48f * mult});
                                if (lit > 0.01f) {
                                    ui.line(s.a.x, s.a.y, s.b.x, s.b.y, th * 2.5f, Vec4{col.x, col.y, col.z, 0.26f * lit * mult});
                                }
                            }
                            const f32 al = s.back ? 0.30f : (a == 3 ? 0.78f : 0.96f);
                            ui.line(s.a.x, s.a.y, s.b.x, s.b.y, s.back ? th * 0.65f : th, Vec4{col.x, col.y, col.z, al * mult});
                        }
                        // Bold directional arrowhead on front arc of X / Y / Z rings
                        if (pass == 1 && a < 3 && gr.has_arrow && !dimmed) {
                            const Vec2 dir = gr.arrow_dir;
                            const Vec2 perp{-dir.y, dir.x};
                            const f32 alen = (11.5f + 2.5f * lit) * sc;
                            const f32 awid = (5.8f + 1.2f * lit) * sc;
                            const Vec2 tip{gr.arrow_tip.x + dir.x * (alen * 0.45f), gr.arrow_tip.y + dir.y * (alen * 0.45f)};
                            const Vec2 b0{tip.x - dir.x * alen + perp.x * awid, tip.y - dir.y * alen + perp.y * awid};
                            const Vec2 b1{tip.x - dir.x * alen - perp.x * awid, tip.y - dir.y * alen - perp.y * awid};
                            ui.triangle(tip.x, tip.y, b0.x, b0.y, b1.x, b1.y, Vec4{col.x, col.y, col.z, 0.98f * mult});
                        }
                    }
                }
                // Live degree readout badge while dragging an RGB rotate axis
                if (pose_ui_.drag == 8 && pose_ui_.gizmo_axis >= 0) {
                    static constexpr const char* kAxN[] = {"X", "Y", "Z", "Free"};
                    char abuf[32];
                    std::snprintf(abuf, sizeof(abuf), "%s %+.1f deg", kAxN[std::clamp(pose_ui_.gizmo_axis, 0, 3)],
                                  static_cast<double>(pose_ui_.gizmo_angle_deg));
                    const f32 fs = 11.0f * sc;
                    const f32 aw = ui.measure_text(abuf, fs) + 16.0f * sc;
                    const f32 axp = gizmo_pos_2d.x - aw * 0.5f;
                    const f32 ayp = gizmo_pos_2d.y - 46.0f * sc;
                    ui.rect_rounded(axp, ayp, aw, 22.0f * sc, 11.0f * sc, renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.92f), Vec4{1.0f, 0.88f, 0.30f, 0.85f}, 1.3f * sc);
                    ui.text(axp + 8.0f * sc, ayp + 5.0f * sc, abuf, fs, Vec4{1.0f, 0.96f, 0.80f, 1.0f});
                }
            }
        }

        // ---- draw Emerald IK Callout Badges + Leader Lines + Parent Pill (AAA Reference!)
        {
            const Vec4 kEmFill{0.05f, 0.16f, 0.11f, 0.86f * pose_ui_.enter_t};
            const Vec4 kEmFillHv{0.08f, 0.25f, 0.17f, 0.94f * pose_ui_.enter_t};
            const Vec4 kEmBorder{0.20f, 0.88f, 0.50f, 0.92f * pose_ui_.enter_t};
            const Vec4 kEmLine{0.24f, 0.92f, 0.54f, 0.78f * pose_ui_.enter_t};
            const Vec4 kParFill{0.09f, 0.12f, 0.18f, 0.86f * pose_ui_.enter_t};
            const Vec4 kParBorder{0.50f, 0.60f, 0.78f, 0.45f * pose_ui_.enter_t};
            auto draw_crosshair_icon = [&](f32 cx, f32 cy, f32 r, const Vec4& col) {
                ui.circle_outline(cx, cy, r, 1.3f * sc, col, 16);
                ui.circle_filled(cx, cy, r * 0.30f, col, 10);
                ui.line(cx - r * 1.45f, cy, cx - r * 0.55f, cy, 1.2f * sc, col);
                ui.line(cx + r * 0.55f, cy, cx + r * 1.45f, cy, 1.2f * sc, col);
                ui.line(cx, cy - r * 1.45f, cx, cy - r * 0.55f, 1.2f * sc, col);
                ui.line(cx, cy + r * 0.55f, cx, cy + r * 1.45f, 1.2f * sc, col);
            };
            for (int bi = 0; bi < 2; ++bi) {
                const IkBadge& b = badges[bi];
                if (!b.valid) continue;
                const bool hv = hov_badge == bi;
                const bool sel_hand = (pose_ui_.selected == b.hand_node && b.hand_node >= 0);
                // Vertical / angled leader line from badge edge to anchor dot
                const f32 lx = std::clamp(b.anchor.x, b.x + 14.0f * sc, b.x + b.w - 14.0f * sc);
                const f32 ly = (b.y + b.h * 0.5f < b.anchor.y) ? (b.y + b.h) : b.y;
                ui.line(lx, ly, b.anchor.x, b.anchor.y, 1.4f * sc, kEmLine);
                ui.circle_filled(b.anchor.x, b.anchor.y, 4.0f * sc, Vec4{0.22f, 0.94f, 0.54f, 0.32f * pose_ui_.enter_t}, 12);
                ui.circle_filled(b.anchor.x, b.anchor.y, 2.3f * sc, kEmBorder, 12);
                // Emerald glass pill
                ui.rect_shadow(b.x, b.y, b.w, b.h, 6.0f * sc, 10.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.30f * pose_ui_.enter_t});
                ui.rect_rounded(b.x, b.y, b.w, b.h, 6.0f * sc, (hv || sel_hand) ? kEmFillHv : kEmFill,
                                sel_hand ? Vec4{0.45f, 1.0f, 0.68f, 1.0f * pose_ui_.enter_t} : kEmBorder, (sel_hand ? 1.5f : 1.15f) * sc);
                draw_crosshair_icon(b.x + 13.0f * sc, b.y + b.h * 0.5f, 4.8f * sc, kEmBorder);
                ui.text(b.x + 25.0f * sc, b.y + (b.h - 11.0f * sc) * 0.5f - 0.5f * sc, b.label, 11.0f * sc,
                        Vec4{0.94f, 0.98f, 0.96f, pose_ui_.enter_t});
                // Parent: Grip_L sub-pill
                if (b.has_parent_pill) {
                    const bool phv = hov_badge == 2;
                    ui.rect_rounded(b.px, b.py, b.pw, b.ph, 5.0f * sc,
                                    phv ? Vec4{0.14f, 0.20f, 0.30f, 0.94f * pose_ui_.enter_t} : kParFill,
                                    phv ? kEmBorder : kParBorder, 1.0f * sc);
                    ui.text(b.px + 10.0f * sc, b.py + (b.ph - 10.0f * sc) * 0.5f - 0.5f * sc, b.parent_label, 10.0f * sc,
                            Vec4{0.84f, 0.90f, 0.98f, pose_ui_.enter_t});
                }
            }
        }

        // ---- label + contextual hint (one line, bottom centre)
        auto ctl_label = [&](const Ctl& k) -> std::string {
            if (k.kind == 4) {
                static constexpr const char* kFN[] = {"Thumb", "Index", "Middle", "Ring", "Pinky"};
                return std::string(k.side == 1 ? "L " : "R ") + kFN[std::clamp(k.finger, 0, 4)] + " " + std::to_string(k.phalanx + 1);
            }
            std::string s = gameplay::to_string(k.hb);
            if (k.kind == 2) s += " pole";
            return s;
        };
        std::string hint;
        if (hov_badge == 0) {
            hint = "Click: select Weapon Hand IK (R) & show RGB wrist gizmo";
        } else if (hov_badge == 1) {
            hint = "Click: select Support Hand IK (L) & show finger rings";
        } else if (hov_badge == 2) {
            hint = "Click: toggle Support Hand Parent (Grip_L / Free)";
        } else if (hov_gizmo_axis >= 0 || pose_ui_.drag == 8 || pose_ui_.drag == 9) {
            if (gizmo_is_move || pose_ui_.drag == 9) {
                static constexpr const char* kAxMH[] = {
                    "Red X Arrow: drag to move IK pivot along X   |   Ctrl: 1cm snap   |   E: Rotate",
                    "Green Y Arrow: drag to move IK pivot up/down   |   Ctrl: 1cm snap   |   E: Rotate",
                    "Cyan Z Arrow: drag to move IK pivot forward/back   |   Ctrl: 1cm snap   |   E: Rotate",
                    "Center Orb: drag to move IK pivot freely   |   E: Switch to RGB Rotate"
                };
                const int ax = pose_ui_.drag == 9 ? pose_ui_.gizmo_axis : hov_gizmo_axis;
                hint = kAxMH[std::clamp(ax, 0, 3)];
            } else {
                static constexpr const char* kAxH[] = {
                    "Red X Ring: drag to pitch   |   Ctrl: 15-deg snap   |   W: Move IK",
                    "Green Y Ring: drag to twist / yaw   |   Ctrl: 15-deg snap   |   W: Move IK",
                    "Cyan Z Ring: drag to roll   |   Ctrl: 15-deg snap   |   W: Move IK",
                    "Outer Ring: drag to rotate in screen plane   |   Ctrl: 15-deg snap"
                };
                const int ax = pose_ui_.drag == 8 ? pose_ui_.gizmo_axis : hov_gizmo_axis;
                hint = kAxH[std::clamp(ax, 0, 3)];
            }
        } else if (hov >= 0 || pose_ui_.drag != 0) {
            const Ctl* k = nullptr;
            if (hov >= 0) k = &ctls[static_cast<usize>(hov)];
            else for (const Ctl& c : ctls) if (c.key == pose_ui_.drag_key) { k = &c; break; }
            if (k) {
                switch (k->kind) {
                case 0: hint = "Drag: rotate   |   Shift: twist   |   Ctrl: 15-deg snap"; break;
                case 1: hint = "Drag: move hand/foot (IK)   |   Use RGB rings to rotate"; break;
                case 2: hint = "Drag: aim elbow / knee pole"; break;
                case 3: hint = "Drag: move hips   |   Shift: turn hips"; break;
                case 4: hint = "Drag up/down or scroll: curl finger   |   Shift: rotate phalanx"; break;
                default: break;
                }
                if (hov >= 0 && pose_ui_.drag == 0) {
                    const std::string lbl = ctl_label(*k);
                    const Shape& sh = shapes[static_cast<usize>(hov)];
                    const f32 tw = ui.measure_text(lbl, 11.0f * sc) + 14.0f * sc;
                    const f32 lx = std::clamp(sh.centre.x + 14.0f * sc, m_x + 8.0f * sc, m_x + m_w - tw - 8.0f * sc);
                    const f32 ly = std::clamp(sh.centre.y - 22.0f * sc, tb_y + tb_h + 6.0f * sc, tl_y - 28.0f * sc);
                    ui.rect_rounded(lx, ly, tw, 20.0f * sc, 10.0f * sc, renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.88f));
                    ui.text(lx + 7.0f * sc, ly + 4.5f * sc, lbl, 11.0f * sc, renderer::kNovaStudioTheme.text);
                }
            }
        } else {
            hint = ikm ? "IK Rig   |   F / Dbl-Click: Zoom Bone   |   I: FK   |   H: Hands   |   K: Key   |   Esc: Exit"
                       : "FK Rig   |   F / Dbl-Click: Zoom Bone   |   I: IK   |   H: Hands   |   K: Key   |   Esc: Exit";
        }
        if (hint != pose_ui_.last_hint) { pose_ui_.last_hint = hint; pose_ui_.hint_t = 0.0f; }
        approach(pose_ui_.hint_t, true, 0.16f);
        if (!hint.empty()) {
            const f32 fs = 11.0f * sc;
            const f32 he = smooth01(pose_ui_.hint_t) * pose_ui_.enter_t;
            const f32 tw_txt = ui.measure_text(hint, fs);
            const f32 tw = std::min(m_w - 32.0f * sc, tw_txt + 28.0f * sc);
            pose_ui_.hint_w = pose_ui_.hint_w <= 0.0f ? tw : pose_ui_.hint_w + (tw - pose_ui_.hint_w) * ease_k;
            const f32 hw = pose_ui_.hint_w;
            const f32 hx = m_x + (m_w - hw) * 0.5f, hy = tl_y - 36.0f * sc;
            ui.rect_rounded(hx, hy, hw, 26.0f * sc, 13.0f * sc, Vec4{0.05f, 0.07f, 0.10f, 0.82f * pose_ui_.enter_t},
                            Vec4{1.0f, 1.0f, 1.0f, 0.08f * pose_ui_.enter_t}, 1.0f * sc);
            const std::string fit_h = renderer::ui_fit_label(ui, hint, fs, hw - 16.0f * sc);
            const f32 ftw = ui.measure_text(fit_h, fs);
            ui.text(m_x + (m_w - ftw) * 0.5f, hy + 7.0f * sc + (1.0f - he) * 3.0f * sc, fit_h, fs, renderer::ui_alpha(renderer::kNovaStudioTheme.text, he));
        }

        // ---- interaction
        auto plane_hit_n = [&](const Vec3& p0, const Vec3& nrm, Vec3& out) {
            Vec3 ro, rd;
            screen_ray(mx, my, ro, rd);
            const f32 den = math::dot(rd, nrm);
            if (std::abs(den) < 1e-5f) return false;
            const f32 t = math::dot(p0 - ro, nrm) / den;
            if (t <= 0.0f) return false;
            out = ro + rd * t;
            return true;
        };
        auto plane_hit = [&](Vec3& out) { return plane_hit_n(pose_ui_.plane_p, cam_f, out); };
        // Closest parameter `t` along 3D line (origin + axis * t) to the current mouse screen ray
        auto axis_ray_param = [&](const Vec3& origin, const Vec3& axis, f32& out_t) -> bool {
            Vec3 ro, rd;
            screen_ray(mx, my, ro, rd);
            const Vec3 w0 = origin - ro;
            const f32 b = math::dot(axis, rd);
            const f32 d_val = math::dot(axis, w0);
            const f32 e_val = math::dot(rd, w0);
            const f32 denom = 1.0f - b * b;
            if (denom < 1e-4f) return false;
            out_t = (b * e_val - d_val) / denom;
            return std::isfinite(out_t);
        };
        auto curl_finger = [&](bool left, int f, f32 rad) {
            an.pose_edit_curl_finger(left, f, rad);
            f32& cv = pose_ui_.curl[left ? 0 : 1][std::clamp(f, 0, 4)];
            cv = std::clamp(cv + math::degrees(rad), -30.0f, 90.0f);
        };
        if (hov >= 0 && ctls[static_cast<usize>(hov)].kind == 4 && pose_ui_.drag == 0) {
            pointer_over_ui_ = true; // wheel curls this finger instead of zooming
            const f32 wd = input.wheel_delta();
            if (std::abs(wd) > 0.01f) {
                const Ctl& k = ctls[static_cast<usize>(hov)];
                pose_push_undo();
                curl_finger(k.side == 1, k.finger, wd * 0.10f);
                pose_after_edit();
            }
        }
        if (lmb_press && in_vp) {
            pointer_over_ui_ = true;
            auto check_dbl_click = [&](i32 node) -> bool {
                const bool dbl = (node >= 0) && (node == pose_ui_.last_click_node) &&
                                 ((now_t - pose_ui_.last_click_t) < 0.35f) &&
                                 (std::hypot(mx - pose_ui_.last_click_x, my - pose_ui_.last_click_y) < 10.0f * sc);
                if (dbl) {
                    pose_ui_.last_click_t = -10.0f;
                    pose_ui_.last_click_node = -1;
                    return true;
                }
                pose_ui_.last_click_t = now_t;
                pose_ui_.last_click_node = node;
                pose_ui_.last_click_x = mx;
                pose_ui_.last_click_y = my;
                return false;
            };
            if (hov_badge == 0 || hov_badge == 1) {
                const IkBadge& b = badges[hov_badge];
                if (b.hand_node >= 0) {
                    pose_ui_.selected = b.hand_node;
                    pose_ui_.hand_focus = b.is_right ? 1 : 0;
                    pose_ui_.playing = false;
                    if (check_dbl_click(b.hand_node)) glide_to_node(b.hand_node);
                }
            } else if (hov_badge == 2) {
                auto& grip = an.weapon_grip();
                if (!grip.valid && an.is_armed()) {
                    if (an.capture_weapon_grip()) {
                        grip.left_hand_ik = true;
                        pose_mark_dirty();
                        toast("Parent: Grip_L captured & locked");
                    }
                } else {
                    grip.left_hand_ik = !grip.left_hand_ik;
                    pose_mark_dirty();
                    toast(grip.left_hand_ik ? "Support Hand Parent: Grip_L" : "Support Hand Parent: Free");
                }
            } else if (hov_gizmo_axis >= 0 && gizmo_active) {
                const GizmoRing& gr = gizmo_rings[static_cast<usize>(hov_gizmo_axis)];
                pose_push_undo();
                pose_ui_.press_snap = an.pose_edit_snapshot();
                pose_ui_.has_press_snap = true;
                pose_ui_.gizmo_axis = hov_gizmo_axis;
                pose_ui_.press_joint = gizmo_pos;
                pose_ui_.press_axis = gr.axis;
                pose_ui_.press_mx = mx;
                pose_ui_.press_my = my;
                pose_ui_.last_mx = mx;
                pose_ui_.last_my = my;
                pose_ui_.playing = false;
                if (gizmo_is_move) {
                    // Start 3-Axis RGB Move Gizmo drag on IK pivot!
                    pose_ui_.drag = 9;
                    pose_ui_.drag_end = static_cast<i32>(sel_hb_gizmo);
                    pose_ui_.gizmo_move_delta_cm = 0.0f;
                    if (hov_gizmo_axis < 3) {
                        f32 t0 = 0.0f;
                        pose_ui_.gizmo_move_start_t = axis_ray_param(gizmo_pos, gr.axis, t0) ? t0 : 0.0f;
                    } else {
                        pose_ui_.plane_p = gizmo_pos;
                        Vec3 hp;
                        pose_ui_.press_hit = plane_hit(hp) ? hp : gizmo_pos;
                    }
                } else {
                    // Start 3-Axis RGB Rotation Gizmo drag!
                    pose_ui_.drag = 8;
                    pose_ui_.gizmo_angle_deg = 0.0f;
                    const bool edge_on = (hov_gizmo_axis < 3) && (std::abs(math::dot(cam_f, gr.axis)) < 0.22f);
                    pose_ui_.gizmo_edge_on = edge_on;
                    if (!edge_on) {
                        Vec3 hp;
                        if (plane_hit_n(gizmo_pos, gr.axis, hp) && math::length(hp - gizmo_pos) > 1e-5f) {
                            pose_ui_.gizmo_start_dir = math::normalize(hp - gizmo_pos);
                        } else {
                            pose_ui_.gizmo_edge_on = true;
                        }
                    }
                    if (pose_ui_.gizmo_edge_on) {
                        Vec2 ax2{0.0f, 0.0f};
                        Vec2 tip2;
                        if (project_3d(gizmo_pos + gr.axis * gizmo_r_world, tip2)) {
                            ax2 = {tip2.x - gizmo_pos_2d.x, tip2.y - gizmo_pos_2d.y};
                            const f32 al = std::hypot(ax2.x, ax2.y);
                            if (al > 1e-3f) pose_ui_.gizmo_tangent_2d = {-ax2.y / al, ax2.x / al};
                            else pose_ui_.gizmo_tangent_2d = {1.0f, 0.0f};
                        } else {
                            pose_ui_.gizmo_tangent_2d = {1.0f, 0.0f};
                        }
                    }
                }
            } else if (hov >= 0) {
                const Ctl& k = ctls[static_cast<usize>(hov)];
                pose_ui_.selected = k.node;
                pose_ui_.drag_key = k.key;
                pose_ui_.playing = false;
                if (k.hb == HB::LeftHand || (k.kind == 4 && k.side == 1)) pose_ui_.hand_focus = 0;
                else if (k.hb == HB::RightHand || (k.kind == 4 && k.side == 2)) pose_ui_.hand_focus = 1;
                else if (k.kind != 4) pose_ui_.hand_focus = -1;
                // Double-click any bone / IK orb / pole / finger ring -> smoothly zoom to that bone area!
                if (check_dbl_click(k.node)) {
                    glide_to_node(k.node);
                } else {
                pose_push_undo();
                pose_ui_.press_snap = an.pose_edit_snapshot();
                pose_ui_.has_press_snap = true;
                pose_ui_.press_mx = mx;
                pose_ui_.press_my = my;
                pose_ui_.last_mx = mx;
                pose_ui_.last_my = my;
                pose_ui_.press_joint = k.joint;
                pose_ui_.press_tip = k.tip;
                pose_ui_.press_axis = k.axis;
                switch (k.kind) {
                case 0:
                    pose_ui_.drag = shift ? 5 : 6;
                    pose_ui_.plane_p = k.tip;
                    break;
                case 1:
                    if (shift || pose_ui_.gizmo_rotate) {
                        pose_ui_.drag = 6;
                        pose_ui_.press_tip = bone_tip(k.node, HB::Unknown, k.joint, 0.15f * ks);
                        pose_ui_.plane_p = pose_ui_.press_tip;
                    } else {
                        pose_ui_.drag = 2;
                        pose_ui_.drag_end = static_cast<i32>(k.end);
                        pose_ui_.plane_p = k.joint;
                    }
                    break;
                case 2:
                    pose_ui_.drag = 3;
                    pose_ui_.drag_end = static_cast<i32>(k.end);
                    pose_ui_.plane_p = k.tip;
                    break;
                case 3:
                    if (shift) {
                        pose_ui_.drag = 5;
                        pose_ui_.press_axis = kUp;
                    } else {
                        pose_ui_.drag = 4;
                        pose_ui_.plane_p = k.joint;
                        pose_ui_.last_hit = k.joint;
                    }
                    break;
                case 4:
                    pose_ui_.drag = shift ? 6 : 7;
                    pose_ui_.drag_finger = k.finger;
                    pose_ui_.drag_left = k.side == 1;
                    pose_ui_.plane_p = k.tip;
                    break;
                default: break;
                }
                if (pose_ui_.drag == 6) {
                    Vec3 h;
                    pose_ui_.press_hit = plane_hit(h) ? h : pose_ui_.plane_p;
                }
                }
            } else {
                pose_ui_.selected = -1;
                pose_ui_.hand_focus = -1;
            }
        }
        if (pose_ui_.drag != 0 && lmb_down) {
            pointer_over_ui_ = true;
            Vec3 hitp;
            const f32 snap = math::radians(15.0f);
            switch (pose_ui_.drag) {
            case 1: {
                const f32 dx = mx - pose_ui_.last_mx, dy = my - pose_ui_.last_my;
                if (std::abs(dx) + std::abs(dy) > 0.0f) {
                    an.pose_edit_rotate(pose_ui_.selected, pose_to_draw_dir(cam_u), dx * 0.008f);
                    an.pose_edit_rotate(pose_ui_.selected, pose_to_draw_dir(cam_r), dy * 0.008f);
                }
                break;
            }
            case 2:
                if (plane_hit(hitp)) {
                    (void)an.pose_edit_ik(static_cast<HB>(pose_ui_.drag_end), pose_to_draw_point(hitp), nullptr);
                }
                break;
            case 3:
                if (plane_hit(hitp)) {
                    Vec3 endp;
                    const i32 en = an.humanoid_node(static_cast<HB>(pose_ui_.drag_end));
                    if (an.node_draw_pos(en, endp)) {
                        const Vec3 pole = pose_to_draw_point(hitp);
                        (void)an.pose_edit_ik(static_cast<HB>(pose_ui_.drag_end), endp, &pole);
                    }
                }
                break;
            case 4:
                if (plane_hit(hitp)) {
                    an.pose_edit_move_hips(pose_to_draw_dir(hitp - pose_ui_.last_hit));
                    pose_ui_.last_hit = hitp;
                }
                break;
            case 5: {
                f32 ang = (mx - pose_ui_.press_mx) * 0.012f;
                if (ctrl) ang = std::round(ang / snap) * snap;
                if (pose_ui_.has_press_snap) an.pose_edit_restore(pose_ui_.press_snap);
                if (std::abs(ang) > 1e-5f) an.pose_edit_rotate(pose_ui_.selected, pose_to_draw_dir(pose_ui_.press_axis), ang);
                break;
            }
            case 6:
                if (plane_hit(hitp)) {
                    const Vec3 tgt = pose_ui_.press_tip + (hitp - pose_ui_.press_hit);
                    const Vec3 d0v = pose_ui_.press_tip - pose_ui_.press_joint, d1v = tgt - pose_ui_.press_joint;
                    if (math::length(d0v) > 1e-5f && math::length(d1v) > 1e-5f) {
                        const Vec3 d0 = math::normalize(d0v), d1 = math::normalize(d1v);
                        f32 ang = std::acos(std::clamp(math::dot(d0, d1), -1.0f, 1.0f));
                        const Vec3 ax = math::cross(d0, d1);
                        if (ctrl) ang = std::round(ang / snap) * snap;
                        if (pose_ui_.has_press_snap) an.pose_edit_restore(pose_ui_.press_snap);
                        if (ang > 1e-5f && math::length(ax) > 1e-6f) {
                            an.pose_edit_rotate(pose_ui_.selected, pose_to_draw_dir(math::normalize(ax)), ang);
                        }
                    }
                }
                break;
            case 7: {
                const f32 dy = my - pose_ui_.last_my;
                if (std::abs(dy) > 0.0f) curl_finger(pose_ui_.drag_left, pose_ui_.drag_finger, dy * 0.012f);
                break;
            }
            case 8: { // 3-Axis RGB Rotation Gizmo exact angular drag
                f32 ang = 0.0f;
                bool ok_ang = false;
                if (!pose_ui_.gizmo_edge_on) {
                    Vec3 hp;
                    if (plane_hit_n(pose_ui_.press_joint, pose_ui_.press_axis, hp) && math::length(hp - pose_ui_.press_joint) > 1e-5f) {
                        const Vec3 cur = math::normalize(hp - pose_ui_.press_joint);
                        const f32 s = math::dot(math::cross(pose_ui_.gizmo_start_dir, cur), pose_ui_.press_axis);
                        const f32 c = math::dot(pose_ui_.gizmo_start_dir, cur);
                        ang = std::atan2(s, c);
                        ok_ang = true;
                    }
                } else {
                    const f32 proj = (mx - pose_ui_.press_mx) * pose_ui_.gizmo_tangent_2d.x +
                                     (my - pose_ui_.press_my) * pose_ui_.gizmo_tangent_2d.y;
                    ang = proj * 0.012f;
                    ok_ang = true;
                }
                if (ok_ang) {
                    if (ctrl) ang = std::round(ang / snap) * snap;
                    pose_ui_.gizmo_angle_deg = math::degrees(ang);
                    if (pose_ui_.has_press_snap) an.pose_edit_restore(pose_ui_.press_snap);
                    if (std::abs(ang) > 1e-5f) {
                        an.pose_edit_rotate(pose_ui_.selected, pose_to_draw_dir(pose_ui_.press_axis), ang);
                    }
                }
                break;
            }
            case 9: { // 3-Axis RGB Move Gizmo exact IK pivot translation (with 1cm Ctrl snap!)
                Vec3 delta_w{0.0f, 0.0f, 0.0f};
                bool ok_move = false;
                if (pose_ui_.gizmo_axis < 3) {
                    f32 t_cur = 0.0f;
                    if (axis_ray_param(pose_ui_.press_joint, pose_ui_.press_axis, t_cur)) {
                        f32 dist = std::clamp(t_cur - pose_ui_.gizmo_move_start_t, -1.5f * ks, 1.5f * ks);
                        if (ctrl) dist = std::round(dist / 0.01f) * 0.01f; // 1 cm snap
                        pose_ui_.gizmo_move_delta_cm = dist * 100.0f;
                        delta_w = pose_ui_.press_axis * dist;
                        ok_move = true;
                    }
                } else if (plane_hit(hitp)) {
                    delta_w = hitp - pose_ui_.press_hit;
                    pose_ui_.gizmo_move_delta_cm = math::length(delta_w) * 100.0f;
                    ok_move = true;
                }
                if (ok_move) {
                    if (pose_ui_.has_press_snap) an.pose_edit_restore(pose_ui_.press_snap);
                    const HB end_hb = static_cast<HB>(pose_ui_.drag_end);
                    if (end_hb == HB::Hips) {
                        an.pose_edit_move_hips(pose_to_draw_dir(delta_w));
                    } else {
                        (void)an.pose_edit_ik(end_hb, pose_to_draw_point(pose_ui_.press_joint + delta_w), nullptr);
                    }
                }
                break;
            }
            default: break;
            }
            pose_ui_.last_mx = mx;
            pose_ui_.last_my = my;
        } else if (pose_ui_.drag != 0) {
            pose_ui_.drag = 0;
            pose_ui_.drag_key = 0;
            pose_ui_.gizmo_axis = -1;
            pose_ui_.has_press_snap = false;
            pose_after_edit();
        }

        // ============================================================================
        // PHASE 5: Clean Chrome (Top Bar, Clamped Contextual Card, Timeline, Menu)
        // ============================================================================
        if (over_ui) pointer_over_ui_ = true;
        auto hitb = [&](f32 bx, f32 by, f32 bw, f32 bh) { return mx >= bx && mx <= bx + bw && my >= by && my <= by + bh; };
        Vec4 glass{0.055f, 0.068f, 0.092f, 0.88f};
        Vec4 hair{1.0f, 1.0f, 1.0f, 0.09f};
        Vec4 txt{0.94f, 0.96f, 0.99f, 1.0f};
        Vec4 dim_txt{0.62f, 0.67f, 0.76f, 1.0f};
        bool btn_lock = false;
        const f32 enter_e = smooth01(pose_ui_.enter_t);
        auto set_alpha = [&](f32 a) { glass.w = 0.88f * a; hair.w = 0.09f * a; txt.w = a; dim_txt.w = a; };
        set_alpha(enter_e);
        auto btn = [&](f32 bx, f32 by, f32 bw, f32 bh, std::string_view lbl, bool on, const Vec4& acc) {
            const bool hv = hitb(bx, by, bw, bh) && !in_menu && !btn_lock && pose_ui_.drag == 0 && pose_ui_.active_slider < 0;
            if (on) ui.rect_rounded(bx, by, bw, bh, bh * 0.5f, Vec4{acc.x, acc.y, acc.z, 0.24f * txt.w}, Vec4{acc.x, acc.y, acc.z, 0.60f * txt.w}, 1.0f * sc);
            else if (hv) ui.rect_rounded(bx, by, bw, bh, bh * 0.5f, Vec4{1.0f, 1.0f, 1.0f, 0.09f * txt.w});
            const f32 fs = 11.0f * sc;
            const std::string fit = renderer::ui_fit_label(ui, lbl, fs, bw - 8.0f * sc);
            const f32 tw = ui.measure_text(fit, fs);
            ui.text(bx + (bw - tw) * 0.5f, by + (bh - fs) * 0.5f - 0.5f * sc, fit, fs, on || hv ? txt : dim_txt);
            return hv && lmb_press;
        };
        auto slider = [&](int id, f32 bx, f32 by, f32 bw, f32 bh, std::string_view lbl, f32& v, f32 mn, f32 mxv, const char* fmt) {
            const bool hv = hitb(bx, by, bw, bh) && !in_menu && !btn_lock;
            if (hv && lmb_press) pose_ui_.active_slider = id;
            bool changed = false;
            if (pose_ui_.active_slider == id && lmb_down) {
                const f32 t = std::clamp((mx - bx) / std::max(bw, 1.0f), 0.0f, 1.0f);
                const f32 nv = mn + t * (mxv - mn);
                if (std::abs(nv - v) > 1e-5f) { v = nv; changed = true; }
            }
            const f32 fr = std::clamp((v - mn) / std::max(mxv - mn, 1e-5f), 0.0f, 1.0f);
            ui.rect_rounded(bx, by, bw, bh, bh * 0.5f, Vec4{1.0f, 1.0f, 1.0f, (hv ? 0.09f : 0.06f) * txt.w});
            ui.rect_rounded(bx, by, std::max(bh, bw * fr), bh, bh * 0.5f, renderer::ui_alpha(theme.accent, 0.42f * txt.w));
            char buf[32];
            std::snprintf(buf, sizeof(buf), fmt, static_cast<double>(v));
            const f32 fs = 10.0f * sc;
            ui.text(bx + 8.0f * sc, by + (bh - fs) * 0.5f - 0.5f * sc, lbl, fs, txt);
            const f32 tw = ui.measure_text(buf, fs);
            ui.text(bx + bw - tw - 8.0f * sc, by + (bh - fs) * 0.5f - 0.5f * sc, buf, fs, dim_txt);
            return changed;
        };
        auto draw_check = [&](f32 cx, f32 cy, f32 s, const Vec4& c) {
            ui.line(cx - s * 0.50f, cy, cx - s * 0.12f, cy + s * 0.40f, 1.6f * sc, c);
            ui.line(cx - s * 0.12f, cy + s * 0.40f, cx + s * 0.55f, cy - s * 0.45f, 1.6f * sc, c);
        };
        if (!lmb_down) pose_ui_.active_slider = -1;

        // ---------------- TOP BAR ----------------
        {
            ui.rect_shadow(tb_x, tb_y, tb_w, tb_h, tb_h * 0.5f, 16.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.35f * pose_ui_.enter_t});
            ui.rect_rounded(tb_x, tb_y, tb_w, tb_h, tb_h * 0.5f, glass, hair, 1.0f * sc);
            ui.push_clip(tb_x, tb_y, tb_w, tb_h);
            f32 bx = tb_x + 8.0f * sc;
            const f32 by = tb_y + 5.0f * sc, bh = tb_h - 10.0f * sc;
            auto sep = [&]() {
                ui.rect(bx + 2.0f * sc, by + 5.0f * sc, 1.0f * sc, bh - 10.0f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.10f});
                bx += 7.0f * sc;
            };
            // clip selector
            std::vector<i32> slots;
            for (usize s = 0; s < gameplay::kAnimSlotCount; ++s) if (an.slot_bindings()[s].clip_index >= 0) slots.push_back(static_cast<i32>(s));
            auto cycle_slot = [&](int dir) {
                if (slots.empty()) return;
                usize k = 0;
                for (usize i = 0; i < slots.size(); ++i) if (slots[i] == pose_ui_.slot) k = i;
                k = (k + slots.size() + static_cast<usize>(dir + static_cast<int>(slots.size()))) % slots.size();
                pose_ui_.slot = slots[k];
                pose_ui_.phase = 0.0f;
                pose_ui_.playing = false;
            };
            if (btn(bx, by, 22.0f * sc, bh, "<", false, theme.accent)) cycle_slot(-1);
            bx += 22.0f * sc;
            {
                const std::string sname = gameplay::to_string(static_cast<gameplay::AnimSlot>(pose_ui_.slot));
                const std::string cname = clip >= 0 ? an.clips()[static_cast<usize>(clip)].name : std::string("no clip");
                const f32 lw = 172.0f * sc;
                const std::string a = renderer::ui_fit_label(ui, sname, 11.5f * sc, lw - 8.0f * sc);
                const std::string b = renderer::ui_fit_label(ui, cname, 9.5f * sc, lw - 8.0f * sc);
                ui.text(bx + (lw - ui.measure_text(a, 11.5f * sc)) * 0.5f, by + 1.0f * sc, a, 11.5f * sc, txt);
                ui.text(bx + (lw - ui.measure_text(b, 9.5f * sc)) * 0.5f, by + 14.5f * sc, b, 9.5f * sc, dim_txt);
                bx += lw;
            }
            if (btn(bx, by, 22.0f * sc, bh, ">", false, theme.accent)) cycle_slot(1);
            bx += 24.0f * sc;
            sep();
            if (has_weapon) {
                const bool armed = an.is_armed();
                if (btn(bx, by, 72.0f * sc, bh, armed ? "Pistol" : "Unarmed", armed, theme.warning)) {
                    if (an.pose_editing() && pose_ui_.auto_key) (void)an.pose_edit_commit();
                    pawn_sys_.set_armed(!armed);
                    pose_ui_.playing = false;
                }
                bx += 74.0f * sc;
                sep();
            }
            // FK | IK segmented
            {
                const f32 sw = 68.0f * sc;
                ui.rect_rounded(bx, by, sw, bh, bh * 0.5f, Vec4{1.0f, 1.0f, 1.0f, 0.05f});
                if (btn(bx, by, sw * 0.5f, bh, "FK", !pose_ui_.ik, theme.accent)) pose_ui_.ik = false;
                if (btn(bx + sw * 0.5f, by, sw * 0.5f, bh, "IK", pose_ui_.ik, theme.positive)) pose_ui_.ik = true;
                bx += sw + 4.0f * sc;
            }
            // Move (W) | Rot (E) quick toggle
            {
                const f32 sw = 76.0f * sc;
                ui.rect_rounded(bx, by, sw, bh, bh * 0.5f, Vec4{1.0f, 1.0f, 1.0f, 0.05f});
                if (btn(bx, by, sw * 0.5f, bh, "Move", !pose_ui_.gizmo_rotate, theme.accent)) pose_ui_.gizmo_rotate = false;
                if (btn(bx + sw * 0.5f, by, sw * 0.5f, bh, "Rot", pose_ui_.gizmo_rotate, theme.accent)) pose_ui_.gizmo_rotate = true;
                bx += sw + 4.0f * sc;
            }
            // Focus Hands [H] camera framing button
            if (btn(bx, by, 58.0f * sc, bh, pose_ui_.focus_hands ? "Body" : "Hands", pose_ui_.focus_hands, theme.positive)) {
                if (pose_ui_.focus_hands) glide_to_body();
                else glide_to_hands();
            }
            bx += 60.0f * sc;
            if (btn(bx, by, 52.0f * sc, bh, "Ghost", pose_ui_.ghost, theme.accent)) pose_ui_.ghost = !pose_ui_.ghost;
            bx += 54.0f * sc;
            const bool feet_pinned = an.pose_edit_is_pinned(gameplay::IkPinSlot::LeftFoot) ||
                                     an.pose_edit_is_pinned(gameplay::IkPinSlot::RightFoot);
            if (btn(bx, by, 62.0f * sc, bh, "Pin Feet", feet_pinned, theme.warning)) toggle_pin_feet();
            bx += 64.0f * sc;
            if (btn(bx, by, 54.0f * sc, bh, "Poses", pose_ui_.lib_open, theme.positive)) {
                pose_ui_.lib_open = !pose_ui_.lib_open;
            }
            bx += 56.0f * sc;
            sep();
            if (btn(bx, by, 42.0f * sc, bh, "Undo", !pose_ui_.undo.empty(), theme.accent)) do_pose_undo();
            bx += 42.0f * sc;
            if (btn(bx, by, 42.0f * sc, bh, "Redo", !pose_ui_.redo.empty(), theme.accent)) do_pose_redo();
            bx += 44.0f * sc;
            if (btn(bx, by, 72.0f * sc, bh, "Reset Clip", false, theme.warning)) {
                reset_current_clip_to_default();
            }
            bx += 74.0f * sc;
            sep();
            // auto-save state
            {
                const f32 sw = 66.0f * sc;
                const f32 fs = 10.5f * sc;
                const f32 cy = by + bh * 0.5f;
                if (!pose_ui_.save_error.empty()) {
                    ui.text(bx + 4.0f * sc, cy - fs * 0.5f - 0.5f * sc, "Error", fs, theme.danger);
                } else if (pose_ui_.dirty) {
                    ui.text(bx + 4.0f * sc, cy - fs * 0.5f - 0.5f * sc, "Saving...", fs, dim_txt);
                } else {
                    const f32 fl = std::clamp(1.0f - (now_t - pose_ui_.saved_time) / 1.5f, 0.0f, 1.0f);
                    const Vec4 c{theme.positive.x, theme.positive.y, theme.positive.z, 0.55f + 0.45f * fl};
                    draw_check(bx + 10.0f * sc, cy, 7.5f * sc, c);
                    ui.text(bx + 20.0f * sc, cy - fs * 0.5f - 0.5f * sc, "Saved", fs, fl > 0.0f ? txt : dim_txt);
                }
                bx += sw;
            }
            const f32 done_w = 54.0f * sc, dot_w = 28.0f * sc;
            const f32 rx = tb_x + tb_w - 8.0f * sc - done_w;
            if (btn(rx - dot_w - 4.0f * sc, by, dot_w, bh, "...", pose_ui_.menu_open, theme.accent)) pose_ui_.menu_open = !pose_ui_.menu_open;
            if (btn(rx, by, done_w, bh, "Done", true, theme.positive)) { ui.pop_clip(); stop_pose_editor(); return; }
            ui.pop_clip();
        }

        // ---------------- CONTEXTUAL CARD (strictly clamped inside viewport!) ----------------
        approach(pose_ui_.card_t, card_on, 0.16f);
        if (card_on) { pose_ui_.card_node = pose_ui_.selected; pose_ui_.card_hand = pose_ui_.hand_focus; }
        pose_ui_.card_h_vis = pose_ui_.card_h_vis <= 0.0f ? cd_h : pose_ui_.card_h_vis + (cd_h - pose_ui_.card_h_vis) * ease_k;
        if (pose_ui_.card_t > 0.01f && pose_ui_.card_node >= 0) {
            const f32 ce = smooth01(pose_ui_.card_t);
            const i32 csel = pose_ui_.card_node;
            const i32 chand = card_on ? pose_ui_.hand_focus : pose_ui_.card_hand;
            set_alpha(ce * enter_e);
            btn_lock = !card_on;
            const f32 cx0 = std::min(cd_x + (1.0f - ce) * 14.0f * sc, m_x + m_w - cd_w - 6.0f * sc);
            const f32 chh = pose_ui_.card_h_vis;
            ui.rect_shadow(cx0, cd_y, cd_w, chh, 12.0f * sc, 16.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.35f * ce});
            ui.rect_rounded(cx0, cd_y, cd_w, chh, 12.0f * sc, glass, hair, 1.0f * sc);
            ui.push_clip(cx0, cd_y, cd_w, chh);
            const f32 x = cx0 + 12.0f * sc, w = cd_w - 24.0f * sc;
            f32 y = cd_y + 12.0f * sc;
            {
                const auto hb = pose_bone_of(csel);
                std::string nm;
                if (hb != gameplay::HumanoidBone::Unknown) nm = gameplay::to_string(hb);
                else if (csel >= 0 && static_cast<usize>(csel) < an.model().nodes.size()) {
                    nm = an.model().nodes[static_cast<usize>(csel)].name;
                    nm = nm.substr(nm.rfind(':') == std::string::npos ? 0 : nm.rfind(':') + 1);
                }
                ui.text(x, y, renderer::ui_fit_label(ui, nm, 14.0f * sc, w - 76.0f * sc), 14.0f * sc, txt);
                if (btn(x + w - 72.0f * sc, y - 3.0f * sc, 46.0f * sc, 22.0f * sc, "Zoom", false, theme.positive)) {
                    glide_to_node(csel);
                }
                if (btn(x + w - 22.0f * sc, y - 3.0f * sc, 22.0f * sc, 22.0f * sc, "x", false, theme.accent)) {
                    pose_ui_.selected = -1;
                    pose_ui_.hand_focus = -1;
                }
                y += 22.0f * sc;
                const char* mode_sub = pose_ui_.ik ? (pose_ui_.gizmo_rotate ? "IK mode  |  RGB Rotate" : "IK mode  |  Move + RGB")
                                                   : "FK mode  |  RGB Rotate";
                ui.text(x, y, mode_sub, 9.5f * sc, dim_txt);
                y += 18.0f * sc;
            }
            if (csel >= 0) {
                const f32 b2 = (w - 6.0f * sc) * 0.5f;
                if (btn(x, y, b2, 24.0f * sc, "Reset joint", false, theme.warning)) { pose_push_undo(); an.pose_edit_reset_node(csel); pose_after_edit(); }
                if (btn(x + b2 + 6.0f * sc, y, b2, 24.0f * sc, "Mirror pose", false, theme.accent)) {
                    pose_push_undo();
                    const i32 s = chand;
                    const auto hb = pose_bone_of(csel);
                    const bool from_left = s == 0 || std::string_view(gameplay::to_string(hb)).starts_with("L_");
                    an.pose_edit_mirror(from_left);
                    pose_after_edit();
                }
                y += 32.0f * sc;
            }
            if (chand >= 0 && pose_ui_.show_fingers) {
                const int s = chand;
                ui.text(x, y, s == 0 ? "LEFT FINGERS (SUPPORT)" : "RIGHT FINGERS (WEAPON)", 9.5f * sc, Vec4{1.0f, 0.86f, 0.28f, txt.w});
                y += 16.0f * sc;
                static constexpr const char* kF[] = {"Thumb", "Index", "Middle", "Ring", "Pinky"};
                for (int f = 0; f < 5; ++f) {
                    f32 v = pose_ui_.curl[s][f];
                    const f32 before = v;
                    if (lmb_press && !btn_lock && hitb(x, y, w, 18.0f * sc)) pose_push_undo();
                    if (slider(9910 + s * 10 + f, x, y, w, 18.0f * sc, kF[f], v, -30.0f, 90.0f, "%.0f")) {
                        an.pose_edit_curl_finger(s == 0, f, math::radians(v - before));
                        pose_ui_.curl[s][f] = v;
                        pose_after_edit();
                    }
                    y += 22.0f * sc;
                }
                if (has_weapon) {
                    y += 6.0f * sc;
                    ui.text(x, y, "WEAPON GRIP & PARENT", 9.5f * sc, Vec4{0.28f, 0.92f, 0.56f, txt.w});
                    y += 16.0f * sc;
                    auto& grip = an.weapon_grip();
                    const f32 b2 = (w - 6.0f * sc) * 0.5f;
                    if (btn(x, y, b2, 24.0f * sc, "Capture grip", grip.valid, theme.positive)) {
                        if (an.capture_weapon_grip()) { grip.fingers = true; pose_mark_dirty(); toast("Grip captured: Grip_L + fingers"); }
                        else toast("Grip needs the pistol in hand (Pistol in the top bar)");
                    }
                    if (btn(x + b2 + 6.0f * sc, y, b2, 24.0f * sc, grip.left_hand_ik ? "Grip_L: ON" : "Grip_L: OFF", grip.left_hand_ik, theme.positive)) {
                        grip.left_hand_ik = !grip.left_hand_ik;
                        pose_mark_dirty();
                    }
                    y += 28.0f * sc;
                    if (btn(x, y, b2, 24.0f * sc, "Grip fingers", grip.fingers, theme.accent)) { grip.fingers = !grip.fingers; pose_mark_dirty(); }
                    if (btn(x + b2 + 6.0f * sc, y, b2, 24.0f * sc, "Clear grip", false, theme.danger)) { grip = gameplay::WeaponGripProfile{}; pose_mark_dirty(); toast("Grip cleared"); }
                    y += 28.0f * sc;
                }
            }
            ui.pop_clip();
            btn_lock = false;
            set_alpha(enter_e);
        }

        // ---------------- POSE LIBRARY DRAWER (Left side: Save / Blend 0..100% / Mask / Apply / Flip) ----------------
        if (pose_ui_.lib_open) {
            ui.rect_shadow(pl_x, pl_y, pl_w, pl_h, 12.0f * sc, 16.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.36f * pose_ui_.enter_t});
            ui.rect_rounded(pl_x, pl_y, pl_w, pl_h, 12.0f * sc, glass, hair, 1.0f * sc);
            ui.push_clip(pl_x, pl_y, pl_w, pl_h);
            const f32 lx = pl_x + 10.0f * sc, lw = pl_w - 20.0f * sc;
            f32 ly = pl_y + 10.0f * sc;
            ui.text(lx, ly, "POSE LIBRARY", 11.5f * sc, theme.positive);
            if (btn(lx + lw - 22.0f * sc, ly - 3.0f * sc, 22.0f * sc, 20.0f * sc, "x", false, theme.accent)) {
                pose_ui_.lib_open = false;
            }
            ly += 22.0f * sc;

            // + Save current pose button
            if (btn(lx, ly, lw, 24.0f * sc, "+ Save Current Pose", true, theme.positive)) {
                const std::string base = gameplay::to_string(static_cast<gameplay::AnimSlot>(pose_ui_.slot));
                const std::string pname = std::format("{}_{:02d}", base, an.pose_library().size() + 1u);
                if (an.pose_lib_save_current(pname)) {
                    (void)an.save_pose_library(pose_lib_file_path());
                    toast("Saved Pose '" + pname + "' to Pose Library");
                }
            }
            ly += 28.0f * sc;

            // Body Apply Mask: Full | Upper | Hands
            const f32 mw3 = (lw - 6.0f * sc) / 3.0f;
            if (btn(lx, ly, mw3, 20.0f * sc, "Full", pose_ui_.lib_mask == 0, theme.accent)) pose_ui_.lib_mask = 0;
            if (btn(lx + mw3 + 3.0f * sc, ly, mw3, 20.0f * sc, "Upper", pose_ui_.lib_mask == 1, theme.accent)) pose_ui_.lib_mask = 1;
            if (btn(lx + (mw3 + 3.0f * sc) * 2.0f, ly, mw3, 20.0f * sc, "Hands", pose_ui_.lib_mask == 2, theme.warning)) pose_ui_.lib_mask = 2;
            ly += 24.0f * sc;

            // Blend 0..100% slider
            f32 bpct = pose_ui_.lib_blend * 100.0f;
            if (slider(9904, lx, ly, lw, 18.0f * sc, "Blend", bpct, 5.0f, 100.0f, "%.0f%%")) {
                pose_ui_.lib_blend = std::clamp(bpct * 0.01f, 0.05f, 1.0f);
            }
            ly += 24.0f * sc;

            // Saved Poses List
            const auto& plib = an.pose_library();
            if (plib.empty()) {
                ui.text(lx, ly + 8.0f * sc, "No saved poses yet.", 10.0f * sc, dim_txt);
                ui.text(lx, ly + 22.0f * sc, "Pose the character & click", 9.2f * sc, dim_txt);
                ui.text(lx, ly + 35.0f * sc, "'+ Save Current Pose' above!", 9.2f * sc, dim_txt);
            } else {
                const auto mask_e = static_cast<gameplay::PoseApplyMask>(pose_ui_.lib_mask);
                for (usize pi = 0; pi < plib.size(); ++pi) {
                    if (ly + 24.0f * sc > pl_y + pl_h - 6.0f * sc) break;
                    const f32 del_w = 20.0f * sc, flp_w = 34.0f * sc, app_w = 42.0f * sc;
                    const f32 nm_w = std::max(40.0f * sc, lw - app_w - flp_w - del_w - 9.0f * sc);
                    ui.rect_rounded(lx, ly, lw, 22.0f * sc, 5.0f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.04f});
                    ui.text(lx + 6.0f * sc, ly + 5.0f * sc,
                            renderer::ui_fit_label(ui, plib[pi].name, 9.6f * sc, nm_w - 6.0f * sc),
                            9.6f * sc, txt);
                    const f32 ax = lx + nm_w + 3.0f * sc;
                    if (btn(ax, ly + 1.0f * sc, app_w, 20.0f * sc, "Apply", false, theme.positive)) {
                        pose_push_undo();
                        if (an.pose_lib_apply(pi, pose_ui_.lib_blend, mask_e, false)) {
                            pose_after_edit();
                            toast(std::format("Applied '{}' ({:.0f}%)", plib[pi].name, pose_ui_.lib_blend * 100.0f));
                        }
                    }
                    if (btn(ax + app_w + 3.0f * sc, ly + 1.0f * sc, flp_w, 20.0f * sc, "Flip", false, theme.accent)) {
                        pose_push_undo();
                        if (an.pose_lib_apply(pi, pose_ui_.lib_blend, mask_e, true)) {
                            pose_after_edit();
                            toast(std::format("Applied Flipped '{}' ({:.0f}%)", plib[pi].name, pose_ui_.lib_blend * 100.0f));
                        }
                    }
                    if (btn(ax + app_w + flp_w + 6.0f * sc, ly + 1.0f * sc, del_w, 20.0f * sc, "x", false, theme.danger)) {
                        if (an.pose_lib_remove(pi)) {
                            (void)an.save_pose_library(pose_lib_file_path());
                            break;
                        }
                    }
                    ly += 25.0f * sc;
                }
            }
            ui.pop_clip();
        }

        // ---------------- TWEEN MACHINE (Breakdown Slider: -25% Anticipation .. +125% Overshoot!) ----------------
        if (show_tween_bar) {
            ui.rect_shadow(tw_x, tw_y, tw_w, tw_h, 10.0f * sc, 12.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.30f * pose_ui_.enter_t});
            ui.rect_rounded(tw_x, tw_y, tw_w, tw_h, 10.0f * sc, glass, hair, 1.0f * sc);
            const f32 tcy = tw_y + tw_h * 0.5f;
            f32 tx0 = tw_x + 10.0f * sc;
            ui.text(tx0, tcy - 4.5f * sc, "TWEEN", 9.0f * sc, renderer::ui_alpha(theme.accent, 0.95f * pose_ui_.enter_t));
            tx0 += 44.0f * sc;
            struct TweenPreset { const char* lbl; f32 f; Vec4 col; };
            const TweenPreset kPresets[5] = {
                {"-15%", -0.15f, Vec4{0.84f, 0.44f, 0.98f, 1.0f}},
                {"25%",   0.25f, theme.accent},
                {"50%",   0.50f, theme.positive},
                {"75%",   0.75f, theme.accent},
                {"+115%", 1.15f, Vec4{0.84f, 0.44f, 0.98f, 1.0f}},
            };
            const f32 pbw = 36.0f * sc, pbh = 20.0f * sc;
            for (const auto& pr : kPresets) {
                if (btn(tx0, tcy - pbh * 0.5f, pbw, pbh, pr.lbl, false, pr.col)) {
                    pose_push_undo();
                    if (an.pose_edit_apply_tween(pr.f)) {
                        pose_ui_.tween_ui_val = pr.f;
                        pose_after_edit();
                    }
                }
                tx0 += pbw + 3.0f * sc;
            }
            const f32 sl_w = std::max(64.0f * sc, (tw_x + tw_w - 10.0f * sc) - tx0 - 4.0f * sc);
            if (lmb_press && hitb(tx0 + 4.0f * sc, tcy - 10.0f * sc, sl_w, 20.0f * sc)) {
                pose_push_undo();
            }
            f32 tv = pose_ui_.tween_ui_val * 100.0f;
            if (slider(9903, tx0 + 4.0f * sc, tcy - 9.0f * sc, sl_w, 18.0f * sc, "Mix", tv, -25.0f, 125.0f, "%.0f%%")) {
                pose_ui_.tween_ui_val = tv * 0.01f;
                if (an.pose_edit_apply_tween(pose_ui_.tween_ui_val)) {
                    pose_after_edit();
                }
            }
            if (!lmb_down && pose_ui_.active_slider != 9903) {
                pose_ui_.tween_ui_val = 0.5f;
            }
        }

        // ---------------- TIMELINE (with Drag-Retiming + Easing Curve Selector!) ----------------
        {
            ui.rect_shadow(tl_x, tl_y, tl_w, tl_h, 14.0f * sc, 16.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.35f * pose_ui_.enter_t});
            ui.rect_rounded(tl_x, tl_y, tl_w, tl_h, 14.0f * sc, glass, hair, 1.0f * sc);
            const f32 cy = tl_y + tl_h * 0.5f;
            const f32 pb = 34.0f * sc, pbx = tl_x + 10.0f * sc, pby = cy - pb * 0.5f;
            const bool phv = hitb(pbx, pby, pb, pb);
            ui.rect_rounded(pbx, pby, pb, pb, pb * 0.5f, Vec4{1.0f, 1.0f, 1.0f, phv ? 0.14f : 0.08f});
            if (pose_ui_.playing) {
                ui.rect(pbx + pb * 0.34f, pby + pb * 0.30f, pb * 0.11f, pb * 0.40f, txt);
                ui.rect(pbx + pb * 0.55f, pby + pb * 0.30f, pb * 0.11f, pb * 0.40f, txt);
            } else {
                const f32 ax = pbx + pb * 0.38f, ay0 = pby + pb * 0.28f, ay1 = pby + pb * 0.72f, tip = pbx + pb * 0.72f;
                ui.triangle(ax, ay0, ax, ay1, tip, (ay0 + ay1) * 0.5f, txt);
            }
            if (phv && lmb_press) pose_toggle_play();

            auto easing_color = [&](gameplay::PoseEasing e) -> Vec4 {
                switch (e) {
                case gameplay::PoseEasing::Stepped:   return theme.danger;
                case gameplay::PoseEasing::Linear:    return theme.accent;
                case gameplay::PoseEasing::EaseIn:
                case gameplay::PoseEasing::EaseOut:   return theme.positive;
                case gameplay::PoseEasing::Overshoot: return Vec4{0.84f, 0.44f, 0.98f, 1.0f};
                case gameplay::PoseEasing::Smooth:
                default:                              return theme.warning;
                }
            };

            const f32 kbw = 56.0f * sc, kbh = 26.0f * sc, ebw = 74.0f * sc;
            const f32 kx1 = tl_x + tl_w - 10.0f * sc - kbw;
            const f32 kx0 = kx1 - 5.0f * sc - kbw;
            const f32 ex0 = kx0 - 5.0f * sc - ebw;
            const gameplay::PoseEasing cur_ease = an.pose_edit_key_easing();
            if (btn(ex0, cy - kbh * 0.5f, ebw, kbh, gameplay::to_string(cur_ease), true, easing_color(cur_ease))) {
                const int cnt = static_cast<int>(gameplay::PoseEasing::Count);
                const int next_i = (static_cast<int>(cur_ease) + (shift ? cnt - 1 : 1)) % cnt;
                const auto ne = static_cast<gameplay::PoseEasing>(next_i);
                (void)an.pose_edit_set_key_easing(ne);
                pose_mark_dirty();
                toast(std::string("Keyframe Easing: ") + gameplay::to_string(ne));
            }
            if (btn(kx0, cy - kbh * 0.5f, kbw, kbh, "Key", false, theme.positive) && an.pose_edit_commit()) pose_mark_dirty();
            if (btn(kx1, cy - kbh * 0.5f, kbw, kbh, "Del key", false, theme.danger) && an.pose_edit_delete_key()) {
                an.pose_edit_set_phase(pose_ui_.phase);
                pose_mark_dirty();
            }
            char tbuf[48];
            std::snprintf(tbuf, sizeof(tbuf), "%.2f / %.2f s", static_cast<double>(pose_ui_.phase * dur), static_cast<double>(dur));
            const f32 tfs = 10.5f * sc;
            const f32 tw = ui.measure_text(tbuf, tfs);
            const f32 tx = ex0 - 12.0f * sc - tw;
            ui.text(tx, cy - tfs * 0.5f - 0.5f * sc, tbuf, tfs, dim_txt);
            const f32 trx = pbx + pb + 16.0f * sc, trw = std::max(40.0f * sc, tx - 16.0f * sc - trx);
            const f32 try_ = cy - 2.0f * sc, trh = 4.0f * sc;
            const bool thv = hitb(trx - 6.0f * sc, cy - 14.0f * sc, trw + 12.0f * sc, 28.0f * sc);
            ui.rect_rounded(trx, try_, trw, trh, trh * 0.5f, Vec4{1.0f, 1.0f, 1.0f, thv ? 0.16f : 0.10f});
            {
                const f32 d = pose_ui_.phase - pose_ui_.head_vis;
                if (pose_ui_.playing || pose_ui_.active_slider == 9901 || pose_ui_.active_slider == 9902 || std::abs(d) > 0.5f) {
                    pose_ui_.head_vis = pose_ui_.phase;
                } else {
                    pose_ui_.head_vis += d * ease_k;
                }
            }
            ui.rect_rounded(trx, try_, std::max(trh, trw * pose_ui_.head_vis), trh, trh * 0.5f, renderer::ui_alpha(theme.accent, 0.55f));
            i32 hit_key = -1;
            std::vector<f32> kph;
            std::vector<gameplay::PoseEasing> kease;
            if (clip >= 0) {
                auto it = an.pose_corrections().find(an.clips()[static_cast<usize>(clip)].name);
                if (it != an.pose_corrections().end()) {
                    for (const auto& k : it->second.keys) {
                        kph.push_back(k.phase);
                        kease.push_back(k.easing);
                    }
                }
            }
            for (usize i = 0; i < kph.size(); ++i) {
                const f32 kx = trx + kph[i] * trw;
                const bool on = std::abs(kph[i] - pose_ui_.phase) < 0.02f || (pose_ui_.active_slider == 9902 && pose_ui_.drag_tl_key_idx == static_cast<i32>(i));
                const bool khv = std::hypot(mx - kx, my - cy) < 8.0f * sc;
                if (khv && lmb_press) hit_key = static_cast<i32>(i);
                const f32 r = (on || khv ? 6.0f : 4.8f) * sc;
                const Vec4 ec = easing_color(kease[i]);
                const Vec4 c = on ? ec : Vec4{ec.x, ec.y, ec.z, 0.78f};
                ui.triangle(kx, cy - r, kx + r, cy, kx, cy + r, c);
                ui.triangle(kx, cy - r, kx, cy + r, kx - r, cy, c);
            }
            const f32 hx = trx + pose_ui_.head_vis * trw;
            ui.circle_filled(hx, cy, 6.0f * sc, txt, 16);
            ui.circle_outline(hx, cy, 6.0f * sc, 1.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.40f}, 16);
            auto goto_phase = [&](f32 ph) {
                ph = std::clamp(ph, 0.0f, 0.999f);
                if (std::abs(ph - pose_ui_.phase) < 1e-5f) return;
                if (pose_ui_.auto_key && pose_ui_.dirty_since_phase) (void)an.pose_edit_commit();
                pose_ui_.dirty_since_phase = false;
                pose_ui_.phase = ph;
                an.pose_edit_set_phase(ph);
                std::fill(&pose_ui_.curl[0][0], &pose_ui_.curl[0][0] + 10, 0.0f);
            };
            if (!lmb_down && pose_ui_.active_slider == 9902) {
                pose_ui_.active_slider = -1;
                pose_ui_.drag_tl_key_idx = -1;
                pose_ui_.drag_tl_key_moved = false;
            }
            if (hit_key >= 0) {
                pose_ui_.playing = false;
                goto_phase(kph[static_cast<usize>(hit_key)]);
                pose_ui_.active_slider = 9902;
                pose_ui_.drag_tl_key_idx = hit_key;
                pose_ui_.drag_tl_key_mx0 = mx;
                pose_ui_.drag_tl_key_moved = false;
            } else if (pose_ui_.active_slider == 9902 && lmb_down && pose_ui_.drag_tl_key_idx >= 0) {
                if (std::abs(mx - pose_ui_.drag_tl_key_mx0) > 4.0f * sc) {
                    pose_ui_.drag_tl_key_moved = true;
                }
                if (pose_ui_.drag_tl_key_moved) {
                    const f32 nph = std::clamp((mx - trx) / std::max(trw, 1.0f), 0.0f, 0.999f);
                    usize new_idx = static_cast<usize>(pose_ui_.drag_tl_key_idx);
                    if (an.pose_edit_move_key(static_cast<usize>(pose_ui_.drag_tl_key_idx), nph, &new_idx)) {
                        pose_ui_.drag_tl_key_idx = static_cast<i32>(new_idx);
                        pose_ui_.phase = nph;
                        pose_mark_dirty();
                    }
                }
            } else {
                if (thv && lmb_press) { pose_ui_.active_slider = 9901; pose_ui_.playing = false; }
                if (pose_ui_.active_slider == 9901 && lmb_down) goto_phase((mx - trx) / std::max(trw, 1.0f));
            }
        }
        // ---------------- "..." MENU ----------------
        approach(pose_ui_.menu_t, pose_ui_.menu_open, 0.12f);
        if (pose_ui_.menu_t > 0.01f) {
            const f32 me = smooth01(pose_ui_.menu_t);
            set_alpha(me * enter_e);
            btn_lock = false;
            const f32 my0 = tb_y + tb_h + 6.0f * sc - (1.0f - me) * 6.0f * sc;
            ui.rect_shadow(menu_x, my0, menu_w, menu_h, 10.0f * sc, 14.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.35f * me});
            ui.rect_rounded(menu_x, my0, menu_w, menu_h, 10.0f * sc, glass, hair, 1.0f * sc);
            f32 iy = my0 + 5.0f * sc;
            const f32 ih = 24.0f * sc, ix = menu_x + 5.0f * sc, iw = menu_w - 10.0f * sc;
            auto item = [&](std::string_view lbl, bool check, bool danger) {
                const bool hv = hitb(ix, iy, iw, ih);
                if (hv) ui.rect_rounded(ix, iy, iw, ih, 6.0f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.08f * me});
                if (check) draw_check(ix + 12.0f * sc, iy + ih * 0.5f, 7.0f * sc, renderer::ui_alpha(theme.accent, me));
                ui.text(ix + 24.0f * sc, iy + (ih - 10.5f * sc) * 0.5f - 0.5f * sc, lbl, 10.5f * sc, danger ? renderer::ui_alpha(theme.danger, me) : txt);
                iy += ih;
                const bool clicked = hv && lmb_press && pose_ui_.menu_open;
                if (clicked) pose_ui_.menu_open = false;
                return clicked;
            };
            if (item("Auto Key", pose_ui_.auto_key, false)) pose_ui_.auto_key = !pose_ui_.auto_key;
            if (item("Onion skin (Prev/Next)", pose_ui_.onion_skin, false)) pose_ui_.onion_skin = !pose_ui_.onion_skin;
            if (item("3D Motion Arc Trail (M)", pose_ui_.motion_trail, false)) pose_ui_.motion_trail = !pose_ui_.motion_trail;
            if (item("Pose Library (L)", pose_ui_.lib_open, false)) pose_ui_.lib_open = !pose_ui_.lib_open;
            if (item("Pin Both Feet (P)", an.pose_edit_is_pinned(gameplay::IkPinSlot::LeftFoot) && an.pose_edit_is_pinned(gameplay::IkPinSlot::RightFoot), false)) toggle_pin_feet();
            if (item("Clear All IK Pins", false, false)) { an.pose_edit_clear_pins(); toast("Cleared all IK Pins"); }
            if (item("Head & Chest Look-At", an.look_at_enabled, false)) {
                an.look_at_enabled = !an.look_at_enabled;
                toast(an.look_at_enabled ? "Procedural Head/Chest Look-At: ON" : "Procedural Look-At: OFF");
            }
            if (item("Bake Pose -> Standalone Clip", false, false)) {
                if (clip >= 0) {
                    if (pose_ui_.auto_key && pose_ui_.dirty_since_phase) (void)an.pose_edit_commit();
                    const auto slot_e = static_cast<gameplay::AnimSlot>(pose_ui_.slot);
                    const std::string cname = an.clips()[static_cast<usize>(clip)].name + "_Baked";
                    const i32 bi = an.bake_clip_with_corrections(clip, cname, 30u, 0.0f, 1.0f, 1.0f, slot_e);
                    if (bi >= 0) {
                        an.pose_edit_begin(bi, 0.0f);
                        pose_ui_.phase = 0.0f;
                        scene_dirty = true;
                        toast("Baked standalone clip '" + cname + "' (30 fps) & bound to slot!");
                    }
                }
            }
            if (item("Export Clip (.nova.anim.json)", false, false)) {
                if (clip >= 0) {
                    if (pose_ui_.auto_key && pose_ui_.dirty_since_phase) (void)an.pose_edit_commit();
                    const std::string src_n = an.clips()[static_cast<usize>(clip)].name;
                    const i32 bi = an.bake_clip_with_corrections(clip, src_n + "_Baked", 30u);
                    const i32 exp_i = (bi >= 0) ? bi : clip;
                    std::string safe_n = src_n;
                    for (char& ch : safe_n) {
                        if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')) ch = '_';
                    }
                    const std::filesystem::path out_p = std::filesystem::path("assets/animations") / (safe_n + ".nova.anim.json");
                    if (an.export_clip_json(exp_i, out_p)) {
                        toast("Exported Clip -> " + out_p.generic_string());
                    } else {
                        toast("Failed exporting clip to " + out_p.generic_string());
                    }
                }
            }
            if (item("Finger rings", pose_ui_.show_fingers, false)) pose_ui_.show_fingers = !pose_ui_.show_fingers;
            if (item("IK badges", pose_ui_.show_badges, false)) pose_ui_.show_badges = !pose_ui_.show_badges;
            if (item("Copy pose (Ctrl+C)", false, false)) do_pose_copy();
            if (item("Paste pose (Ctrl+V)", false, false)) do_pose_paste(false);
            if (item("Paste flipped (Ctrl+Shift+V)", false, false)) do_pose_paste(true);
            if (item("Mirror left to right", false, false)) { pose_push_undo(); an.pose_edit_mirror(true); pose_after_edit(); }
            if (item("Mirror right to left", false, false)) { pose_push_undo(); an.pose_edit_mirror(false); pose_after_edit(); }
            if (item("Reset pose", false, false)) { pose_push_undo(); an.pose_edit_reset_all(); pose_after_edit(); }
            if (item("Save now", false, false)) pose_save_now();
            if (item("Reload from disk", false, false)) {
                std::string err;
                if (pawn_sys_.load_pose_file(&err)) { pose_ui_.dirty = false; pose_ui_.save_error.clear(); an.pose_edit_set_phase(pose_ui_.phase); toast("Poses reloaded"); }
                else toast("Reload failed: " + err);
            }
            if (item("Clear this clip", false, true)) reset_current_clip_to_default();
            if (item("Reset ALL clips (Default)", false, true)) reset_all_animations_to_default();
            if (lmb_press && !hitb(menu_x, my0, menu_w, menu_h) && !hitb(tb_x + tb_w - 96.0f * sc, tb_y, 38.0f * sc, tb_h)) pose_ui_.menu_open = false;
        }
    }

    // Restore the currently previewed/edited animation clip to its original unedited default motion!
    void reset_current_clip_to_default() {
        auto& an = pawn_sys_.animator;
        if (!an.has_character()) return;
        const i32 clip = an.pose_editing() ? an.pose_edit_clip() : an.preview_clip_index();
        if (clip >= 0 && static_cast<usize>(clip) < an.clips().size()) {
            const std::string cname = an.clips()[static_cast<usize>(clip)].name;
            an.pose_corrections().erase(cname);
            if (an.pose_editing()) {
                an.pose_edit_clear_clip();
                an.pose_edit_reset_all();
                an.pose_edit_set_phase(pose_ui_.phase);
            }
            pose_ui_.dirty_since_phase = false;
            pose_ui_.undo.clear();
            pose_ui_.redo.clear();
            std::fill(&pose_ui_.curl[0][0], &pose_ui_.curl[0][0] + 10, 0.0f);
            std::string err;
            if (pawn_sys_.save_pose_file(&err)) {
                pose_ui_.dirty = false;
                pose_ui_.save_error.clear();
                pose_ui_.saved_time = ui_time_sec_;
            }
            toast("Restored clip '" + cname + "' to natural default animation!");
        }
    }

    // Restore EVERY animation clip & weapon grip back to clean original factory-default motion!
    void reset_all_animations_to_default() {
        auto& an = pawn_sys_.animator;
        if (!an.has_character()) return;
        an.pose_corrections().clear();
        an.weapon_grip() = gameplay::WeaponGripProfile{};
        if (an.pose_editing()) {
            an.pose_edit_reset_all();
            an.pose_edit_set_phase(pose_ui_.phase);
        }
        pose_ui_.dirty_since_phase = false;
        pose_ui_.undo.clear();
        pose_ui_.redo.clear();
        std::fill(&pose_ui_.curl[0][0], &pose_ui_.curl[0][0] + 10, 0.0f);
        std::string err;
        if (pawn_sys_.save_pose_file(&err)) {
            pose_ui_.dirty = false;
            pose_ui_.save_error.clear();
            pose_ui_.saved_time = ui_time_sec_;
        }
        toast("Restored ALL animations & weapon grip to natural default!");
    }

private:
    void pose_mark_dirty() {
        pose_ui_.dirty = true;
        pose_ui_.dirty_since_phase = true;
        pose_ui_.dirty_time = ui_time_sec_;
    }
    void pose_save_now() {
        auto& an = pawn_sys_.animator;
        if (pose_ui_.auto_key && an.pose_editing() && pose_ui_.dirty_since_phase) (void)an.pose_edit_commit();
        std::string err;
        if (pawn_sys_.save_pose_file(&err)) {
            pose_ui_.dirty = false;
            pose_ui_.save_error.clear();
            pose_ui_.saved_time = ui_time_sec_;
        } else {
            pose_ui_.save_error = err.empty() ? std::string("could not write the pose file") : err;
        }
    }
    void pose_toggle_play() {
        auto& an = pawn_sys_.animator;
        if (!pose_ui_.playing && pose_ui_.auto_key && pose_ui_.dirty_since_phase) (void)an.pose_edit_commit();
        pose_ui_.dirty_since_phase = false;
        pose_ui_.playing = !pose_ui_.playing;
    }

public:
