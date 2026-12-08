#include "nova/gameplay/pawn_animation.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace nova::gameplay {

namespace {

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool contains_any(std::string_view hay, std::initializer_list<std::string_view> needles) {
    for (std::string_view n : needles) {
        if (!n.empty() && hay.find(n) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

Quat euler_deg_to_quat(const Vec3& deg) noexcept {
    const Quat qy = math::axis_angle({0.0f, 1.0f, 0.0f}, math::radians(deg.y));
    const Quat qx = math::axis_angle({1.0f, 0.0f, 0.0f}, math::radians(deg.x));
    const Quat qz = math::axis_angle({0.0f, 0.0f, 1.0f}, math::radians(deg.z));
    return math::normalize(qy * qx * qz);
}

// Euler degrees for euler_deg_to_quat (R = Ry * Rx * Rz) from a pure rotation matrix.
Vec3 rotation_to_euler_deg(const Mat4& r) noexcept {
    auto at = [&](int row, int col) { return r.m[col][row]; };
    const f32 sx = std::clamp(-at(1, 2), -1.0f, 1.0f);
    const f32 x = std::asin(sx);
    f32 y = 0.0f, z = 0.0f;
    if (std::abs(sx) < 0.9999f) {
        y = std::atan2(at(0, 2), at(2, 2));
        z = std::atan2(at(1, 0), at(1, 1));
    } else {
        y = std::atan2(-at(2, 0), at(0, 0));
    }
    return {math::degrees(x), math::degrees(y), math::degrees(z)};
}

// Rotation part of an affine matrix with unit-length columns, and the mean column length (uniform scale).
Mat4 rotation_part(const Mat4& m, f32& out_scale) noexcept {
    Mat4 r = Mat4::identity();
    f32 sum = 0.0f;
    for (int c = 0; c < 3; ++c) {
        const Vec3 col{m.m[c][0], m.m[c][1], m.m[c][2]};
        const f32 len = math::length(col);
        sum += len;
        const Vec3 n = len > 1e-12f ? col * (1.0f / len) : Vec3{c == 0 ? 1.0f : 0.0f, c == 1 ? 1.0f : 0.0f, c == 2 ? 1.0f : 0.0f};
        r.m[c][0] = n.x;
        r.m[c][1] = n.y;
        r.m[c][2] = n.z;
    }
    out_scale = sum / 3.0f;
    return r;
}

Mat4 transpose3(const Mat4& m) noexcept {
    Mat4 t = Mat4::identity();
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) t.m[c][r] = m.m[r][c];
    }
    return t;
}

[[nodiscard]] Quat rt_quat_conj(const Quat& q) noexcept { return {-q.x, -q.y, -q.z, q.w}; }

[[nodiscard]] Vec3 rt_rot_vec(const Quat& q, const Vec3& v) noexcept {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = math::cross(u, v) * 2.0f;
    return v + t * q.w + math::cross(u, t);
}

[[nodiscard]] Quat rt_mat4_rot_quat(const Mat4& M) noexcept {
    f32 scale_unused = 1.0f;
    const Mat4 R = rotation_part(M, scale_unused);
    const f32 r00 = R.m[0][0], r01 = R.m[1][0], r02 = R.m[2][0];
    const f32 r10 = R.m[0][1], r11 = R.m[1][1], r12 = R.m[2][1];
    const f32 r20 = R.m[0][2], r21 = R.m[1][2], r22 = R.m[2][2];
    const f32 tr = r00 + r11 + r22;
    Quat q{};
    if (tr > 0.0f) {
        const f32 s = std::sqrt(tr + 1.0f) * 2.0f;
        q = {(r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25f * s};
    } else if (r00 > r11 && r00 > r22) {
        const f32 s = std::sqrt(1.0f + r00 - r11 - r22) * 2.0f;
        q = {0.25f * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s};
    } else if (r11 > r22) {
        const f32 s = std::sqrt(1.0f + r11 - r00 - r22) * 2.0f;
        q = {(r01 + r10) / s, 0.25f * s, (r12 + r21) / s, (r02 - r20) / s};
    } else {
        const f32 s = std::sqrt(1.0f + r22 - r00 - r11) * 2.0f;
        q = {(r02 + r20) / s, (r12 + r21) / s, 0.25f * s, (r10 - r01) / s};
    }
    return math::normalize(q);
}

[[nodiscard]] f32 rt_quat_angle_deg(const Quat& q_in) noexcept {
    const Quat q = math::normalize(q_in);
    const f32 w = std::clamp(std::abs(q.w), 0.0f, 1.0f);
    return math::degrees(2.0f * std::acos(w));
}

[[nodiscard]] Quat rt_from_to_quat(const Vec3& from_in, const Vec3& to_in) noexcept {
    const f32 lf = math::length(from_in);
    const f32 lt = math::length(to_in);
    if (lf < 1e-6f || lt < 1e-6f) return {0.0f, 0.0f, 0.0f, 1.0f};
    const Vec3 a = from_in * (1.0f / lf);
    const Vec3 b = to_in * (1.0f / lt);
    const f32 d = std::clamp(math::dot(a, b), -1.0f, 1.0f);
    if (d > 0.99995f) return {0.0f, 0.0f, 0.0f, 1.0f};
    if (d < -0.99995f) {
        Vec3 ortho = math::cross({0.0f, 0.0f, 1.0f}, a);
        if (math::length(ortho) < 1e-4f) ortho = math::cross({1.0f, 0.0f, 0.0f}, a);
        return math::axis_angle(math::normalize(ortho), 3.14159265f);
    }
    const Vec3 c = math::cross(a, b);
    return math::normalize(Quat{c.x, c.y, c.z, 1.0f + d});
}

[[nodiscard]] Quat rt_clamp_quat_angle(const Quat& q_in, f32 max_deg) noexcept {
    Quat q = math::normalize(q_in);
    if (q.w < 0.0f) q = {-q.x, -q.y, -q.z, -q.w};
    const f32 ang = 2.0f * std::acos(std::clamp(q.w, -1.0f, 1.0f));
    const f32 max_rad = math::radians(std::clamp(max_deg, 0.0f, 180.0f));
    if (ang <= max_rad || ang < 1e-5f) return q;
    const Vec3 v{q.x, q.y, q.z};
    const f32 vl = math::length(v);
    if (vl < 1e-6f) return {0.0f, 0.0f, 0.0f, 1.0f};
    return math::axis_angle(v * (1.0f / vl), max_rad);
}

[[nodiscard]] Vec3 rt_mat_pos(const Mat4& m) noexcept { return {m.m[3][0], m.m[3][1], m.m[3][2]}; }

// Detects the canonical character orientation frame (Left=+X, Up=+Y, Forward=+Z) from rest-pose joints.
[[nodiscard]] bool rt_detect_char_frame(const std::vector<Mat4>& world_mats,
                                        const std::array<i32, kHumanoidBoneCount>& hmap,
                                        Quat& out_char_rot, Vec3& out_up) noexcept {
    auto valid = [&](HumanoidBone b) {
        const i32 ni = hmap[static_cast<usize>(b)];
        return ni >= 0 && static_cast<usize>(ni) < world_mats.size();
    };
    auto pos = [&](HumanoidBone b) { return rt_mat_pos(world_mats[static_cast<usize>(hmap[static_cast<usize>(b)])]); };

    Vec3 up{0.0f, 1.0f, 0.0f};
    if (valid(HumanoidBone::Hips)) {
        const Vec3 p_hips = pos(HumanoidBone::Hips);
        Vec3 p_top = p_hips + Vec3{0.0f, 1.0f, 0.0f};
        if (valid(HumanoidBone::Head))        p_top = pos(HumanoidBone::Head);
        else if (valid(HumanoidBone::Neck))   p_top = pos(HumanoidBone::Neck);
        else if (valid(HumanoidBone::Spine2)) p_top = pos(HumanoidBone::Spine2);
        else if (valid(HumanoidBone::Spine))  p_top = pos(HumanoidBone::Spine);
        const Vec3 u = p_top - p_hips;
        if (math::length(u) > 1e-5f) up = math::normalize(u);
    }
    // Keep upright characters cleanly Y-up so slight thoracic slouch doesn't tilt the whole rig
    if (up.y > 0.85f) up = {0.0f, 1.0f, 0.0f};
    else if (up.y < -0.85f) up = {0.0f, -1.0f, 0.0f};
    out_up = up;

    Vec3 left_raw{0.0f, 0.0f, 0.0f};
    if (valid(HumanoidBone::LeftUpperArm) && valid(HumanoidBone::RightUpperArm)) {
        left_raw = pos(HumanoidBone::LeftUpperArm) - pos(HumanoidBone::RightUpperArm);
    } else if (valid(HumanoidBone::LeftUpperLeg) && valid(HumanoidBone::RightUpperLeg)) {
        left_raw = pos(HumanoidBone::LeftUpperLeg) - pos(HumanoidBone::RightUpperLeg);
    } else {
        return false;
    }
    Vec3 left = left_raw - up * math::dot(left_raw, up);
    if (math::length(left) < 1e-5f) return false;
    left = math::normalize(left);
    Vec3 fwd = math::cross(left, up);
    if (math::length(fwd) < 1e-5f) return false;
    fwd = math::normalize(fwd);
    left = math::normalize(math::cross(up, fwd));

    Mat4 basis = Mat4::identity();
    basis.m[0][0] = left.x; basis.m[0][1] = left.y; basis.m[0][2] = left.z;
    basis.m[1][0] = up.x;   basis.m[1][1] = up.y;   basis.m[1][2] = up.z;
    basis.m[2][0] = fwd.x;  basis.m[2][1] = fwd.y;  basis.m[2][2] = fwd.z;
    out_char_rot = rt_mat4_rot_quat(basis);
    return true;
}

// Measures average upper-arm elevation relative to horizontal (0 deg = pure T-Pose, -45 deg = A-Pose).
[[nodiscard]] bool rt_measure_arm_angle_deg(const std::vector<Mat4>& world_mats,
                                            const std::array<i32, kHumanoidBoneCount>& hmap,
                                            const Vec3& up, f32& out_deg) noexcept {
    f32 sum = 0.0f;
    int count = 0;
    auto sample = [&](HumanoidBone upper, HumanoidBone lower) {
        const i32 u = hmap[static_cast<usize>(upper)];
        const i32 l = hmap[static_cast<usize>(lower)];
        if (u < 0 || l < 0) return;
        if (static_cast<usize>(u) >= world_mats.size() || static_cast<usize>(l) >= world_mats.size()) return;
        const Vec3 d = rt_mat_pos(world_mats[static_cast<usize>(l)]) - rt_mat_pos(world_mats[static_cast<usize>(u)]);
        const f32 len = math::length(d);
        if (len < 1e-5f) return;
        const f32 s = std::clamp(math::dot(d * (1.0f / len), up), -1.0f, 1.0f);
        sum += math::degrees(std::asin(s));
        ++count;
    };
    sample(HumanoidBone::LeftUpperArm, HumanoidBone::LeftLowerArm);
    sample(HumanoidBone::RightUpperArm, HumanoidBone::RightLowerArm);
    if (count == 0) return false;
    out_deg = sum / static_cast<f32>(count);
    return true;
}

[[nodiscard]] std::string rt_pose_label_from_arm_deg(f32 arm_deg) {
    if (std::abs(arm_deg) <= 18.0f) return "T-Pose";
    if (arm_deg < -18.0f) return "A-Pose";
    return "Arms-Up";
}

[[nodiscard]] std::vector<i32> rt_topological_order(const std::vector<renderer::NodeData>& nodes) {
    const usize n = nodes.size();
    std::vector<std::vector<i32>> children(n);
    std::vector<i32> order;
    order.reserve(n);
    std::vector<u8> visited(n, 0u);
    for (usize i = 0; i < n; ++i) {
        const i32 p = nodes[i].parent;
        if (p >= 0 && static_cast<usize>(p) < n) {
            children[static_cast<usize>(p)].push_back(static_cast<i32>(i));
        }
    }
    auto bfs_from = [&](i32 root) {
        usize head = order.size();
        order.push_back(root);
        visited[static_cast<usize>(root)] = 1u;
        while (head < order.size()) {
            const i32 cur = order[head++];
            for (i32 ch : children[static_cast<usize>(cur)]) {
                if (!visited[static_cast<usize>(ch)]) {
                    visited[static_cast<usize>(ch)] = 1u;
                    order.push_back(ch);
                }
            }
        }
    };
    for (usize i = 0; i < n; ++i) {
        const i32 p = nodes[i].parent;
        if ((p < 0 || static_cast<usize>(p) >= n) && !visited[i]) {
            bfs_from(static_cast<i32>(i));
        }
    }
    for (usize i = 0; i < n; ++i) {
        if (!visited[i]) bfs_from(static_cast<i32>(i));
    }
    return order;
}

// Locomotion slots an armed set owns: when the armed set has no clip for one, it is left empty (fallback chain).
bool armed_owns_slot(AnimSlot s) noexcept {
    switch (s) {
    case AnimSlot::Idle: case AnimSlot::Walk: case AnimSlot::WalkBack: case AnimSlot::StrafeLeft:
    case AnimSlot::StrafeRight: case AnimSlot::Run: case AnimSlot::Sprint: case AnimSlot::JumpStart:
    case AnimSlot::JumpLoop: case AnimSlot::Fall: case AnimSlot::Land: case AnimSlot::CrouchIdle:
    case AnimSlot::CrouchWalk: case AnimSlot::RunLeft: case AnimSlot::RunRight: case AnimSlot::TurnLeft90:
    case AnimSlot::TurnRight90: case AnimSlot::TurnLeft180: case AnimSlot::TurnRight180: case AnimSlot::RunBack:
        return true;
    default:
        return false;
    }
}

} // namespace

// ============================================================================
// BoneNameNormalizer — Hyper-Smart Universal Rig Mapper
// Supports: Mixamo, Unreal UE4/UE5 (Manny/Quinn), 3ds Max Biped & CAT,
//           Maya HumanIK & AdvancedSkeleton, Blender Rigify, DAZ3D Genesis,
//           Character Creator (CC3/CC4/iClone), VRM, Unity Humanoid, Valve/Source
// ============================================================================

namespace {

bool ends_with_ci(std::string_view s, std::string_view suf) noexcept {
    return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
}

bool starts_with_ci(std::string_view s, std::string_view pre) noexcept {
    return s.size() >= pre.size() && s.compare(0, pre.size(), pre) == 0;
}

void detect_side_flags(std::string_view k, bool& is_left, bool& is_right) noexcept {
    is_left = contains_any(k, {"left", "_l_"}) || ends_with_ci(k, "_l") || starts_with_ci(k, "l_");
    is_right = contains_any(k, {"right", "_r_"}) || ends_with_ci(k, "_r") || starts_with_ci(k, "r_");
    if (!is_left && !is_right) {
        // DAZ3D / 3ds Max CAT camelCase prefixes ("lShldrBend", "rForearmBend", "lArm1", "rLeg2", "lCollar", "lThigh")
        static constexpr std::string_view kLeftStems[] = {
            "lshldr", "lcollar", "lshoulder", "lforearm", "lupperarm", "lhand", "larm",
            "lthigh", "lshin", "lcalf", "lfoot", "ltoe", "lleg",
            "lthumb", "lindex", "lmid", "lring", "lpinky", "llittle"
        };
        static constexpr std::string_view kRightStems[] = {
            "rshldr", "rcollar", "rshoulder", "rforearm", "rupperarm", "rhand", "rarm",
            "rthigh", "rshin", "rcalf", "rfoot", "rtoe", "rleg",
            "rthumb", "rindex", "rmid", "rring", "rpinky", "rlittle"
        };
        for (std::string_view st : kLeftStems) {
            if (starts_with_ci(k, st)) { is_left = true; break; }
        }
        if (!is_left) {
            for (std::string_view st : kRightStems) {
                if (starts_with_ci(k, st)) { is_right = true; break; }
            }
        }
    }
}

HumanoidBone classify_with_ecosystem(std::string_view raw_name, RigEcosystem eco) {
    if (BoneNameNormalizer::is_helper_or_ik_bone(raw_name)) return HumanoidBone::Unknown;

    const std::string raw_l = to_lower_ascii(raw_name);

    // Blender Rigify numbered spine chain ("DEF-spine", "DEF-spine.001" .. "DEF-spine.006")
    // MUST be checked before normalize_key strips ".001"!
    if (eco == RigEcosystem::BlenderRigify || starts_with_ci(raw_l, "def-spine") || starts_with_ci(raw_l, "def_spine")) {
        if (raw_l == "def-spine" || raw_l == "def_spine") return HumanoidBone::Hips;
        if (ends_with_ci(raw_l, "spine.001") || ends_with_ci(raw_l, "spine_001")) return HumanoidBone::Spine;
        if (ends_with_ci(raw_l, "spine.002") || ends_with_ci(raw_l, "spine_002")) return HumanoidBone::Spine1;
        if (ends_with_ci(raw_l, "spine.003") || ends_with_ci(raw_l, "spine_003")) return HumanoidBone::Spine2;
        if (ends_with_ci(raw_l, "spine.004") || ends_with_ci(raw_l, "spine_004")) return HumanoidBone::Neck;
        if (ends_with_ci(raw_l, "spine.005") || ends_with_ci(raw_l, "spine_005") ||
            ends_with_ci(raw_l, "spine.006") || ends_with_ci(raw_l, "spine_006")) return HumanoidBone::Head;
    }

    const std::string k = BoneNameNormalizer::normalize_key(raw_name);
    if (k.empty()) return HumanoidBone::Unknown;

    bool is_left = false, is_right = false;
    detect_side_flags(k, is_left, is_right);

    // Exclude finger bones from matching hand/arm/leg rules
    if (contains_any(k, {"thumb", "index", "middle", "mid1", "mid2", "mid3", "ring", "pinky", "little", "finger", "metacarpal", "carpal", "digit"})) {
        return HumanoidBone::Unknown;
    }

    // ---- 3ds Max CAT specific chains (CATRigLArm1/2/Palm/Collarbone, CATRigLLeg1/2/Ankle) ----
    if (eco == RigEcosystem::MaxCAT || contains_any(raw_l, {"catrig", "catparent"})) {
        if (contains_any(k, {"pelvis", "hub001", "hub1"}) && !is_left && !is_right) return HumanoidBone::Hips;
        if (contains_any(k, {"collarbone", "collar"})) {
            if (is_left) return HumanoidBone::LeftShoulder;
            if (is_right) return HumanoidBone::RightShoulder;
        }
        if (contains_any(k, {"armpalm", "palm"})) {
            if (is_left) return HumanoidBone::LeftHand;
            if (is_right) return HumanoidBone::RightHand;
        }
        if (contains_any(k, {"arm2", "arm_2", "forearm"})) {
            if (is_left) return HumanoidBone::LeftLowerArm;
            if (is_right) return HumanoidBone::RightLowerArm;
        }
        if (contains_any(k, {"arm1", "arm_1", "upperarm"})) {
            if (is_left) return HumanoidBone::LeftUpperArm;
            if (is_right) return HumanoidBone::RightUpperArm;
        }
        if (contains_any(k, {"legankle", "ankle", "foot", "platform"})) {
            if (is_left) return HumanoidBone::LeftFoot;
            if (is_right) return HumanoidBone::RightFoot;
        }
        if (contains_any(k, {"leg2", "leg_2", "calf", "shin"})) {
            if (is_left) return HumanoidBone::LeftLowerLeg;
            if (is_right) return HumanoidBone::RightLowerLeg;
        }
        if (contains_any(k, {"leg1", "leg_1", "thigh"})) {
            if (is_left) return HumanoidBone::LeftUpperLeg;
            if (is_right) return HumanoidBone::RightUpperLeg;
        }
    }

    // ---- Maya AdvancedSkeleton (Root_M, Scapula_L, Shoulder_L=UpperArm, Elbow_L, Wrist_L, Hip_L=Thigh, Knee_L, Ankle_L) ----
    if (eco == RigEcosystem::MayaAdvSkeleton) {
        if (k == "root_m" || k == "root") return HumanoidBone::Hips;
        if (contains_any(k, {"scapula"})) {
            if (is_left) return HumanoidBone::LeftShoulder;
            if (is_right) return HumanoidBone::RightShoulder;
        }
        if (contains_any(k, {"shoulder"})) {
            if (is_left) return HumanoidBone::LeftUpperArm;
            if (is_right) return HumanoidBone::RightUpperArm;
        }
    }

    // ---- DAZ3D Genesis (lCollar, lShldrBend, lForearmBend, lThighBend, abdomenLower/Upper, chestLower/Upper) ----
    if (contains_any(k, {"shldrbend", "shldr"})) {
        if (is_left) return HumanoidBone::LeftUpperArm;
        if (is_right) return HumanoidBone::RightUpperArm;
    }
    if (contains_any(k, {"abdomenlower"})) return HumanoidBone::Spine;
    if (contains_any(k, {"abdomenupper", "chestlower"})) return HumanoidBone::Spine1;
    if (contains_any(k, {"chestupper"})) return HumanoidBone::Spine2;
    if (contains_any(k, {"necklower", "necktwist01", "neck_01", "neck1"})) return HumanoidBone::Neck;

    // ---- Core Trunk (Hips / Spine / Spine1 / Spine2 / Neck / Head) ----
    // Note: "hip_l" / "hip_r" with a side token is UpperLeg (Maya AdvancedSkeleton), NEVER Hips!
    if ((is_left || is_right) && (k == "hip_l" || k == "hip_r" || k == "l_hip" || k == "r_hip" ||
                                  k == "lefthip" || k == "righthip" || k == "left_hip" || k == "right_hip")) {
        return is_left ? HumanoidBone::LeftUpperLeg : HumanoidBone::RightUpperLeg;
    }
    if (!is_left && !is_right &&
        (k == "hip" || k == "hips" || contains_any(k, {"pelvis", "root_hips", "cog", "bip_c_hips"}))) {
        return HumanoidBone::Hips;
    }
    if (contains_any(k, {"head"}) && !contains_any(k, {"top", "end", "nub", "tip", "headset"})) return HumanoidBone::Head;
    if (contains_any(k, {"neck"}) && !contains_any(k, {"neck_02", "neck2", "neckupper"})) return HumanoidBone::Neck;

    // UE5 5-spine ("spine_01".."spine_05") vs UE4 3-spine ("spine_01".."spine_03") vs Mixamo ("spine", "spine1", "spine2")
    if (eco == RigEcosystem::UnrealUE5) {
        if (k == "spine_05" || k == "spine05" || k == "spine5") return HumanoidBone::Spine2;
        if (k == "spine_04" || k == "spine04" || k == "spine4") return HumanoidBone::Spine2; // fallback if 05 absent
        if (k == "spine_03" || k == "spine03" || k == "spine3" || k == "spine_02" || k == "spine02") return HumanoidBone::Spine1;
        if (k == "spine_01" || k == "spine01" || k == "spine1") return HumanoidBone::Spine;
    } else if (eco == RigEcosystem::UnrealUE4) {
        if (k == "spine_03" || k == "spine03" || k == "spine3") return HumanoidBone::Spine2;
        if (k == "spine_02" || k == "spine02" || k == "spine2") return HumanoidBone::Spine1;
        if (k == "spine_01" || k == "spine01" || k == "spine1") return HumanoidBone::Spine;
    }

    if (contains_any(k, {"upperchest", "upper_chest", "chest", "spine05", "spine_05", "spine04", "spine_04",
                         "spine03", "spine_03", "spine2", "spine_02", "spine_2", "spine02"})) {
        return HumanoidBone::Spine2;
    }
    if (contains_any(k, {"spine1", "spine_01", "spine_1", "spine01", "abdomen", "waist"})) return HumanoidBone::Spine1;
    if (contains_any(k, {"spine", "torso"})) return HumanoidBone::Spine;

    // ---- Arms ----
    if (contains_any(k, {"clavicle", "shoulder", "collar", "scapula"})) {
        if (is_left) return HumanoidBone::LeftShoulder;
        if (is_right) return HumanoidBone::RightShoulder;
    }
    if (contains_any(k, {"forearm", "lowerarm", "lower_arm", "elbow"})) {
        if (is_left) return HumanoidBone::LeftLowerArm;
        if (is_right) return HumanoidBone::RightLowerArm;
    }
    if (contains_any(k, {"upperarm", "upper_arm", "arm", "bicep", "humerus"}) && !contains_any(k, {"fore", "lower"})) {
        if (is_left) return HumanoidBone::LeftUpperArm;
        if (is_right) return HumanoidBone::RightUpperArm;
    }
    if (contains_any(k, {"hand", "wrist", "palm"})) {
        if (is_left) return HumanoidBone::LeftHand;
        if (is_right) return HumanoidBone::RightHand;
    }

    // ---- Legs ----
    if (contains_any(k, {"thigh", "upleg", "up_leg", "upperleg", "upper_leg", "femur"})) {
        if (is_left) return HumanoidBone::LeftUpperLeg;
        if (is_right) return HumanoidBone::RightUpperLeg;
    }
    if (contains_any(k, {"calf", "shin", "lowerleg", "lower_leg", "knee", "tibia", "leg"}) &&
        !contains_any(k, {"up", "upper", "thigh"})) {
        if (is_left) return HumanoidBone::LeftLowerLeg;
        if (is_right) return HumanoidBone::RightLowerLeg;
    }
    if (contains_any(k, {"toe", "ball"})) {
        if (is_left) return HumanoidBone::LeftToe;
        if (is_right) return HumanoidBone::RightToe;
    }
    if (contains_any(k, {"foot", "ankle"})) {
        if (is_left) return HumanoidBone::LeftFoot;
        if (is_right) return HumanoidBone::RightFoot;
    }

    return HumanoidBone::Unknown;
}

} // namespace

bool BoneNameNormalizer::is_helper_or_ik_bone(std::string_view raw_name) {
    const std::string s = to_lower_ascii(raw_name);
    if (s.empty()) return true;

    // IK targets, FK controls, Rigify mechanism/org/widget bones, pole vectors, sockets, props
    if (contains_any(s, {
            "ik_", "_ik", ".ik", "ikfoot", "ikhand", "ikgun", "ikroot", "iktarget",
            "fk_", "_fk", "ctrl", "_ctl", "ctl_", "con_", "_con", "pole", "effector",
            "mch-", "mch_", "org-", "org_", "wgt-", "wgt_", "cs_", "vis_", "gizmo", "driver",
            "corrective", "helper", "adj_", "_adj", "volume", "bulge", "footsteps",
            "weapon", "gun", "holster", "socket", "attach", "prop_", "camera",
            "clavicle_out", "clavicle_pec", "clavicle_scap", "thigh_out", "thigh_in",
            "thigh_fwd", "thigh_bck", "calf_knee", "upperarm_out", "upperarm_in",
            "upperarm_bicep", "upperarm_tricep", "lowerarm_in", "lowerarm_out",
            "breast", "boob", "pec_", "lat_", "deltoid", "glute", "butt",
            "skirt", "cape", "cloth", "hair", "ponytail", "ribbon", "wing", "tail",
            "jaw", "tongue", "teeth", "_eye", "eye_", "eyelid", "eyeball", "lefteye", "righteye",
            "brow", "cheek", "_lip", "lip_", "upperlip", "lowerlip", "nose", "_ear", "ear_", "leftear", "rightear",
            "armroll", "legroll", "_roll", "roll_", "end_site"
        })) {
        return true;
    }

    // Twist bones (CRITICAL EXCEPTION: Character Creator names its real neck "CC_Base_NeckTwist01"!)
    if (s.find("twist") != std::string::npos && s.find("necktwist01") == std::string::npos) {
        return true;
    }

    // End / Nub / Tip / Leaf dummy terminal bones (never reject DAZ "Bend"!)
    if (ends_with_ci(s, "_end") || ends_with_ci(s, ".end") || ends_with_ci(s, "nub") ||
        ends_with_ci(s, "_tip") || ends_with_ci(s, ".tip") || ends_with_ci(s, "_leaf") ||
        ends_with_ci(s, "headtop_end") || ends_with_ci(s, "toe_end")) {
        return true;
    }

    // Blender Rigify secondary limb twist splits: "DEF-upper_arm.L.001", "DEF-forearm.R.001", "DEF-thigh.L.001"
    if (contains_any(s, {".l.001", ".r.001", ".l.002", ".r.002", "_l_001", "_r_001"})) {
        return true;
    }

    return false;
}

RigEcosystem BoneNameNormalizer::detect_ecosystem(const std::vector<renderer::NodeData>& nodes) {
    bool has_mixamo = false;
    bool has_ue_limb = false, has_ue4_spine = false, has_ue5_spine = false;
    bool has_bip = false, has_cat = false;
    bool has_rigify = false;
    bool has_adv_skel = false;
    bool has_daz = false;
    bool has_cc = false;
    bool has_vrm = false;
    bool has_hik = false;
    int adv_hits = 0, hik_hits = 0;

    for (const renderer::NodeData& n : nodes) {
        const std::string s = to_lower_ascii(n.name);
        if (s.find("mixamorig") != std::string::npos) has_mixamo = true;
        if (s.find("cc_base_") != std::string::npos) has_cc = true;
        if (s.find("j_bip_") != std::string::npos) has_vrm = true;
        if (s.find("bip01") != std::string::npos || s.find("bip001") != std::string::npos) has_bip = true;
        if (s.find("catrig") != std::string::npos || s.find("catparent") != std::string::npos ||
            s.find("larm1") != std::string::npos) has_cat = true;
        if (s.find("def-spine") != std::string::npos || s.find("def-upper_arm") != std::string::npos ||
            s.find("mch-") != std::string::npos) has_rigify = true;
        if (s.find("lshldrbend") != std::string::npos || s.find("lforearmbend") != std::string::npos ||
            s.find("lthighbend") != std::string::npos || s.find("abdomenlower") != std::string::npos) has_daz = true;

        if (s == "upperarm_l" || s == "lowerarm_l" || s == "thigh_l" || s == "calf_l" || s == "clavicle_l") has_ue_limb = true;
        if (s == "spine_01" || s == "spine_02" || s == "spine_03") has_ue4_spine = true;
        if (s == "spine_04" || s == "spine_05") has_ue5_spine = true;

        if (s == "scapula_l" || s == "elbow_l" || s == "wrist_l" || s == "root_m" || s == "chest_m" || s == "hip_l") ++adv_hits;
        if (s == "leftarm" || s == "leftforearm" || s == "leftupleg" || s == "hips") ++hik_hits;
    }

    if (has_mixamo) return RigEcosystem::Mixamo;
    if (has_cc) return RigEcosystem::CharacterCreator;
    if (has_vrm) return RigEcosystem::VrmUnity;
    if (has_daz) return RigEcosystem::DazGenesis;
    if (has_rigify) return RigEcosystem::BlenderRigify;
    if (has_cat) return RigEcosystem::MaxCAT;
    if (has_bip) return RigEcosystem::MaxBiped;
    if (has_ue_limb && has_ue5_spine) return RigEcosystem::UnrealUE5;
    if (has_ue_limb && has_ue4_spine) return RigEcosystem::UnrealUE4;
    if (adv_hits >= 3) { has_adv_skel = true; return RigEcosystem::MayaAdvSkeleton; }
    if (hik_hits >= 3) { has_hik = true; return RigEcosystem::MayaHumanIK; }
    (void)has_adv_skel;
    (void)has_hik;
    return RigEcosystem::Unknown;
}

bool BoneNameNormalizer::classify_finger(std::string_view raw_name, bool& out_left, int& out_finger, int& out_phalanx) {
    if (is_helper_or_ik_bone(raw_name)) return false;
    const std::string raw_l = to_lower_ascii(raw_name);
    if (contains_any(raw_l, {"metacarpal", "carpal", "carp"})) return false;

    const std::string k = normalize_key(raw_name);
    if (k.empty()) return false;

    bool is_l = false, is_r = false;
    detect_side_flags(k, is_l, is_r);
    if (is_l == is_r) return false;
    out_left = is_l;

    // 1. 3ds Max Biped numbered fingers: "Finger0" (thumb), "Finger01", "Finger02"; "Finger1" (index), "Finger11", "Finger12"...
    const usize fpos = k.find("finger");
    if (fpos != std::string::npos && fpos + 6 < k.size()) {
        std::string tail = k.substr(fpos + 6);
        while (!tail.empty() && tail.front() == '_') tail.erase(tail.begin());
        if (tail.size() == 1 && tail[0] >= '0' && tail[0] <= '4') {
            out_finger = tail[0] - '0';
            out_phalanx = 0;
            return true;
        }
        if (tail.size() == 2 && tail[0] >= '0' && tail[0] <= '4' && (tail[1] == '1' || tail[1] == '2')) {
            out_finger = tail[0] - '0';
            out_phalanx = (tail[1] == '1') ? 1 : 2;
            return true;
        }
    }

    // 2. Named fingers across Mixamo / UE4 / UE5 / Maya / Blender Rigify / DAZ / CC / VRM / Unity
    int fin = -1;
    if (contains_any(k, {"thumb"})) fin = 0;
    else if (contains_any(k, {"index"})) fin = 1;
    else if (contains_any(k, {"middle", "lmid", "rmid", "_mid"})) fin = 2;
    else if (contains_any(k, {"ring"})) fin = 3;
    else if (contains_any(k, {"pinky", "little"})) fin = 4;
    if (fin < 0) return false;

    // Extract phalanx index 0..2 from digits (01/02/03 or 1/2/3) or anatomical terms (proximal/intermediate/distal)
    int ph = -1;
    if (contains_any(raw_l, {"proximal", "01", ".01"}) || contains_any(k, {"_1", "1_l", "1_r"}) || ends_with_ci(k, "1")) ph = 0;
    else if (contains_any(raw_l, {"intermediate", "medial", "02", ".02"}) || contains_any(k, {"_2", "2_l", "2_r"}) || ends_with_ci(k, "2")) ph = 1;
    else if (contains_any(raw_l, {"distal", "03", ".03"}) || contains_any(k, {"_3", "3_l", "3_r"}) || ends_with_ci(k, "3")) ph = 2;
    // Reject 4th tip joints (Mixamo Thumb4 / Index4 / etc.)
    if (contains_any(raw_l, {"04", ".04"}) || ends_with_ci(k, "4")) return false;
    if (ph < 0) return false;

    out_finger = fin;
    out_phalanx = ph;
    return true;
}

std::string BoneNameNormalizer::normalize_key(std::string_view raw_name) {
    std::string s = to_lower_ascii(raw_name);
    // Strip namespaces ("mixamorig:Hips", "Armature|Spine", "character/LeftArm")
    const usize colon = s.rfind(':');
    if (colon != std::string::npos && colon + 1 < s.size()) {
        s = s.substr(colon + 1);
    }
    const usize pipe = s.rfind('|');
    if (pipe != std::string::npos && pipe + 1 < s.size()) {
        s = s.substr(pipe + 1);
    }
    const usize slash = s.rfind('/');
    if (slash != std::string::npos && slash + 1 < s.size()) {
        s = s.substr(slash + 1);
    }
    // Strip common rig prefixes (Mixamo, 3ds Max Biped/CAT, Blender Rigify, CC3/CC4, Valve/Source, VRM, Maya)
    static constexpr std::string_view kPrefixes[] = {
        "mixamorig_", "mixamorig", "bip01_", "bip001_", "bip01 ", "bip001 ", "catrig",
        "def-", "def_", "org-", "org_", "mch-", "mch_", "sk_", "jnt_", "joint_",
        "bone_", "cc_base_", "valvebiped_", "j_bip_c_", "j_bip_", "biped_", "rig_", "char_"
    };
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (std::string_view p : kPrefixes) {
            if (s.size() > p.size() && s.rfind(p, 0) == 0) {
                s = s.substr(p.size());
                stripped = true;
                break;
            }
        }
    }
    // Strip Blender duplicate suffixes like ".001" (for non-spine general matching)
    const usize dot = s.rfind('.');
    if (dot != std::string::npos && dot + 1 < s.size()) {
        bool all_digits = true;
        for (usize i = dot + 1; i < s.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(s[i]))) {
                all_digits = false;
                break;
            }
        }
        if (all_digits) {
            s.resize(dot);
        }
    }
    // Compact separators into clean alphanumeric token
    std::string clean;
    clean.reserve(s.size());
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            clean.push_back(c);
        } else if (c == '.' || c == '_' || c == '-' || c == ' ') {
            if (!clean.empty() && clean.back() != '_') {
                clean.push_back('_');
            }
        }
    }
    while (!clean.empty() && clean.back() == '_') {
        clean.pop_back();
    }
    return clean;
}

HumanoidBone BoneNameNormalizer::classify(std::string_view raw_name) {
    return classify_with_ecosystem(raw_name, RigEcosystem::Unknown);
}

AnimSlot BoneNameNormalizer::guess_slot_from_clip_name(std::string_view clip_name) {
    const std::string k = to_lower_ascii(clip_name);
    // Turn-in-place & directional TPS locomotion ("TPS_Turn_Left_90", "TPS_Run_Left", "TPS_Walk_Right", ...)
    const bool is_left = contains_any(k, {"left", "_l"});
    const bool is_right = contains_any(k, {"right", "_r"});
    if (contains_any(k, {"turn"}) && (is_left || is_right)) {
        const bool ninety = contains_any(k, {"90"});
        if (is_left) return ninety ? AnimSlot::TurnLeft90 : AnimSlot::TurnLeft180;
        return ninety ? AnimSlot::TurnRight90 : AnimSlot::TurnRight180;
    }
    if (contains_any(k, {"run", "jog"}) && !contains_any(k, {"sprint"}) && contains_any(k, {"left"})) return AnimSlot::RunLeft;
    if (contains_any(k, {"run", "jog"}) && !contains_any(k, {"sprint"}) && contains_any(k, {"right"})) return AnimSlot::RunRight;
    if (contains_any(k, {"walk", "strafe"}) && contains_any(k, {"left"})) return AnimSlot::StrafeLeft;
    if (contains_any(k, {"walk", "strafe"}) && contains_any(k, {"right"})) return AnimSlot::StrafeRight;
    if (contains_any(k, {"slide", "sliding"})) return AnimSlot::Slide;
    if (contains_any(k, {"crouch", "sneak"}) && contains_any(k, {"walk", "move", "forward"})) return AnimSlot::CrouchWalk;
    if (contains_any(k, {"crouch", "sneak", "duck"})) return AnimSlot::CrouchIdle;
    if (contains_any(k, {"reload"})) return AnimSlot::Reload;
    if (contains_any(k, {"shoot", "fire", "firing", "gunshot", "recoil"})) return AnimSlot::Shoot;
    if (contains_any(k, {"melee", "punch", "slash", "kick", "attack", "swing"})) return AnimSlot::Melee;
    if (contains_any(k, {"interact", "pickup", "open", "use", "wave"})) return AnimSlot::Interact;
    if (contains_any(k, {"aim", "ads"}) && contains_any(k, {"walk", "move", "run"})) return AnimSlot::AimWalk;
    if (contains_any(k, {"aim", "ads"})) return AnimSlot::AimIdle;
    if (contains_any(k, {"land", "landing"})) return AnimSlot::Land;
    if (contains_any(k, {"fall", "falling", "air"})) return AnimSlot::Fall;
    if (contains_any(k, {"jump", "leap"})) {
        if (contains_any(k, {"loop", "mid", "air"})) return AnimSlot::JumpLoop;
        return AnimSlot::JumpStart;
    }
    if (contains_any(k, {"sprint", "fast_run", "fastrun", "dash"})) return AnimSlot::Sprint;
    if (contains_any(k, {"strafe", "side"}) && contains_any(k, {"left", "_l"})) return AnimSlot::StrafeLeft;
    if (contains_any(k, {"strafe", "side"}) && contains_any(k, {"right", "_r"})) return AnimSlot::StrafeRight;
    if (contains_any(k, {"back", "backward", "reverse"})) return AnimSlot::WalkBack;
    if (contains_any(k, {"run", "jog", "running"})) return AnimSlot::Run;
    if (contains_any(k, {"walk", "walking", "march"})) return AnimSlot::Walk;
    if (contains_any(k, {"idle", "stand", "breath", "rest", "tpose"})) return AnimSlot::Idle;
    return AnimSlot::Custom0;
}

// ============================================================================
// CharacterAnimator — Implementation
// ============================================================================

CharacterAnimator::CharacterAnimator() {
    humanoid_map_.fill(-1);
    for (usize i = 0; i < kAnimSlotCount; ++i) {
        slots_[i].loop = anim_slot_loops_by_default(static_cast<AnimSlot>(i));
    }
    build_default_state_machine();
}

bool CharacterAnimator::load_character_glb(const std::filesystem::path& glb_path, f32 target_height_m,
                                           std::string* out_error) {
    std::string err;
    auto loaded = renderer::load_model(glb_path, &err, 2048); // .glb .gltf .fbx .obj
    if (!loaded) {
        if (out_error) *out_error = err.empty() ? "Failed to load GLB character" : err;
        return false;
    }
    character_path_ = glb_path.generic_string();
    return load_character_model(std::move(*loaded), glb_path.stem().string(), target_height_m);
}

bool CharacterAnimator::swap_character_glb(const std::filesystem::path& glb_path, f32 target_height_m,
                                           std::string* out_error) {
    std::string err;
    auto loaded = renderer::load_model(glb_path, &err, 2048); // .glb .gltf .fbx .obj
    if (!loaded) {
        if (out_error) *out_error = err.empty() ? "Failed to load GLB character" : err;
        return false;
    }
    character_path_ = glb_path.generic_string();
    return swap_character_model(std::move(*loaded), glb_path.stem().string(), target_height_m);
}

bool CharacterAnimator::swap_character_model(renderer::ModelData model, std::string display_name,
                                             f32 target_height_m) {
    if (!has_model_ || clips_.empty()) {
        return load_character_model(std::move(model), std::move(display_name), target_height_m);
    }

    // Snapshot lightweight old skeleton (nodes only, zero mesh/texture copies) + all clip & slot bindings!
    renderer::ModelData old_skel;
    old_skel.nodes = model_.nodes;
    const auto old_clips = clips_;
    const bool old_armed = armed_;
    const auto old_unarmed_slots = old_armed ? unarmed_slots_ : slots_;
    const auto old_armed_slots = armed_slots_;

    if (!load_character_model(std::move(model), std::move(display_name), target_height_m)) {
        return false;
    }

    // Retarget every previous clip from the old Mixamo/humanoid skeleton onto the newly loaded skeleton.
    clips_.clear();
    for (usize i = 0; i < kAnimSlotCount; ++i) {
        slots_[i] = AnimSlotBinding{};
        slots_[i].loop = anim_slot_loops_by_default(static_cast<AnimSlot>(i));
        unarmed_slots_[i] = slots_[i];
        armed_slots_[i] = AnimSlotBinding{};
        armed_slots_[i].loop = slots_[i].loop;
    }

    std::vector<i32> old_to_new(old_clips.size(), -1);
    suppress_auto_bind_ = true;
    for (usize oi = 0; oi < old_clips.size(); ++oi) {
        old_skel.animations.clear();
        old_skel.animations.push_back(old_clips[oi].data);
        const usize before = clips_.size();
        const std::string src_lbl = old_clips[oi].source_file.empty() ? old_clips[oi].name : old_clips[oi].source_file;
        const i32 added = import_animations_from_model(old_skel, src_lbl, AnimSlot::Count);
        if (added > 0 && clips_.size() > before) {
            clips_[before].name = old_clips[oi].name;
            clips_[before].source_file = old_clips[oi].source_file;
            clips_[before].source_clip_index = old_clips[oi].source_clip_index;
            clips_[before].data.name = old_clips[oi].name;
            old_to_new[oi] = static_cast<i32>(before);
        }
    }
    suppress_auto_bind_ = false;
    if (!clips_.empty()) {
        last_retarget_report_.clips_retargeted = static_cast<u32>(clips_.size());
    }

    auto remap_slots = [&](const std::array<AnimSlotBinding, kAnimSlotCount>& src) {
        std::array<AnimSlotBinding, kAnimSlotCount> dst{};
        for (usize i = 0; i < kAnimSlotCount; ++i) {
            dst[i] = src[i];
            if (src[i].clip_index >= 0 && static_cast<usize>(src[i].clip_index) < old_to_new.size()) {
                dst[i].clip_index = old_to_new[static_cast<usize>(src[i].clip_index)];
            } else {
                dst[i].clip_index = -1;
            }
        }
        return dst;
    };

    slots_ = remap_slots(old_unarmed_slots);
    unarmed_slots_ = slots_;
    armed_slots_ = remap_slots(old_armed_slots);

    // Fallback: if nothing mapped at all, import any embedded clips from the new model so it isn't empty.
    if (clips_.empty() && !model_.animations.empty()) {
        for (usize ci = 0; ci < model_.animations.size(); ++ci) {
            CharacterAnimClip clip;
            clip.name = model_.animations[ci].name.empty() ? ("Clip_" + std::to_string(ci)) : model_.animations[ci].name;
            clip.source_clip_index = static_cast<i32>(ci);
            clip.duration = model_.animations[ci].duration;
            clip.mapped_channels = static_cast<u32>(model_.animations[ci].channels.size());
            clip.data = model_.animations[ci];
            const i32 idx = static_cast<i32>(clips_.size());
            clips_.push_back(std::move(clip));
            auto_bind_clip_to_slot(idx, AnimSlot::Count);
        }
    }

    if (old_armed && has_armed_set()) {
        set_armed(true);
    }
    refresh_weapon_sockets();
    build_default_state_machine();
    resolve_sockets();
    return has_model_;
}

bool CharacterAnimator::load_character_model(renderer::ModelData model, std::string display_name,
                                             f32 target_height_m) {
    model_ = std::move(model);
    character_name_ = std::move(display_name);
    target_height_ = std::clamp(target_height_m, 0.4f, 4.0f);
    has_model_ = !model_.primitives.empty();

    rest_pose_ = renderer::rest_pose(model_);
    pose_ = rest_pose_;
    scratch_pose_ = rest_pose_;
    upper_pose_ = rest_pose_;
    renderer::node_world_matrices(model_, pose_, world_mats_);
    rest_world_mats_ = world_mats_;

    compute_normalization();
    rebuild_skeleton_maps();
    build_upper_body_mask();
    auto_create_default_sockets();

    // Reset clip library & auto-import all embedded animations from the character GLB
    clips_.clear();
    retarget_cache_.clear();
    last_retarget_report_ = SmartRetargetReport{};
    for (usize i = 0; i < kAnimSlotCount; ++i) {
        slots_[i] = AnimSlotBinding{};
        slots_[i].loop = anim_slot_loops_by_default(static_cast<AnimSlot>(i));
    }
    pose_edit_end();
    pose_corr_.clear(); // corrections / grip belong to a character: the pack reloads its .nova.pose.json
    grip_ = WeaponGripProfile{};
    armed_ = false; // before clear_armed_set: a previous character's unarmed set must not come back
    armed_request_ = -1;
    clear_armed_set();

    for (usize ci = 0; ci < model_.animations.size(); ++ci) {
        CharacterAnimClip clip;
        clip.name = model_.animations[ci].name.empty() ? ("Clip_" + std::to_string(ci)) : model_.animations[ci].name;
        clip.source_file.clear();
        clip.source_clip_index = static_cast<i32>(ci);
        clip.duration = model_.animations[ci].duration;
        clip.retargeted = false;
        clip.mapped_channels = static_cast<u32>(model_.animations[ci].channels.size());
        clip.data = model_.animations[ci];
        const i32 idx = static_cast<i32>(clips_.size());
        clips_.push_back(std::move(clip));
        auto_bind_clip_to_slot(idx, AnimSlot::Count);
    }

    // If the character has clips but Idle wasn't explicitly named "idle", bind clip 0 to Idle so it's alive!
    if (!clips_.empty() && slots_[static_cast<usize>(AnimSlot::Idle)].clip_index < 0) {
        slots_[static_cast<usize>(AnimSlot::Idle)].clip_index = 0;
    }

    base_layers_.clear();
    upper_layer_active_ = false;
    slot_override_active_ = false;
    active_state_ = 0;
    state_time_ = 0.0f;
    foot_ik_ = FootIkState{};
    prev_base_notify_clip_ = -1;
    prev_base_notify_phase_ = 0.0f;
    prev_upper_notify_clip_ = -1;
    prev_upper_notify_phase_ = 0.0f;
    fired_notifies_.clear();
    build_default_state_machine();
    resolve_sockets();
    return has_model_;
}

i32 CharacterAnimator::import_animations_from_glb(const std::filesystem::path& anim_glb_path,
                                                  AnimSlot force_slot, std::string* out_error) {
    if (!has_model_) {
        if (out_error) *out_error = "Load a character .glb model first before importing animation clips.";
        return 0;
    }
    std::string err;
    // Skip texture heavy decode by capping texture dim tiny (only skeleton & animations matter!)
    auto anim_model = renderer::load_model(anim_glb_path, &err, 16); // .glb .gltf .fbx (Mixamo FBX clips)
    if (!anim_model) {
        if (out_error) *out_error = err.empty() ? "Failed to load animation .glb" : err;
        return 0;
    }
    return import_animations_from_model(*anim_model, anim_glb_path.generic_string(), force_slot);
}

std::string CharacterAnimator::detect_bind_pose_label(f32* out_arm_angle_deg) const {
    if (!has_model_ || rest_world_mats_.size() != model_.nodes.size()) {
        if (out_arm_angle_deg) *out_arm_angle_deg = 0.0f;
        return "Unknown";
    }
    Quat char_rot{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    (void)rt_detect_char_frame(rest_world_mats_, humanoid_map_, char_rot, up);
    f32 arm_deg = 0.0f;
    if (!rt_measure_arm_angle_deg(rest_world_mats_, humanoid_map_, up, arm_deg)) {
        if (out_arm_angle_deg) *out_arm_angle_deg = 0.0f;
        return "Unknown";
    }
    if (out_arm_angle_deg) *out_arm_angle_deg = arm_deg;
    return rt_pose_label_from_arm_deg(arm_deg);
}

bool CharacterAnimator::set_humanoid_bone_node(HumanoidBone bone, i32 node_index) {
    const usize bi = static_cast<usize>(bone);
    if (bone == HumanoidBone::Unknown || bi >= kHumanoidBoneCount) return false;
    if (node_index < -1 || (node_index >= 0 && static_cast<usize>(node_index) >= model_.nodes.size())) return false;
    humanoid_map_[bi] = node_index;
    joint_limit_rig_dirty_ = true;
    hips_parent_world_ = Mat4::identity();
    const i32 hips = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
    if (hips >= 0 && static_cast<usize>(hips) < model_.nodes.size()) {
        const i32 parent = model_.nodes[static_cast<usize>(hips)].parent;
        if (parent >= 0 && static_cast<usize>(parent) < rest_world_mats_.size()) {
            hips_parent_world_ = rest_world_mats_[static_cast<usize>(parent)];
        }
    }
    hips_parent_world_inv_ = math::inverse_affine(hips_parent_world_);
    build_upper_body_mask();
    refresh_weapon_sockets();
    resolve_sockets();
    return true;
}

namespace {

[[nodiscard]] bool rt_is_descendant(const std::vector<renderer::NodeData>& nodes, i32 child, i32 ancestor) noexcept {
    if (child < 0 || ancestor < 0 || child == ancestor) return false;
    i32 cur = child;
    for (int hop = 0; hop < 64 && cur >= 0 && static_cast<usize>(cur) < nodes.size(); ++hop) {
        const i32 p = nodes[static_cast<usize>(cur)].parent;
        if (p == ancestor) return true;
        cur = p;
    }
    return false;
}

// Hyper-Smart Universal Humanoid Mapper (shared by BOTH Target and Source skeletons!):
//   1. Auto-detects ecosystem (Mixamo / UE4 / UE5 / 3ds Max Biped & CAT / Maya HumanIK & AdvSkel /
//      Blender Rigify / DAZ3D / CC3-4 / VRM / Unity / Custom Spatial)
//   2. Rejects IK targets, FK controls, twist/roll/corrective helpers, and end-nubs
//   3. Prioritizes real skinned deform joints (skins[*].joints) and DEF- layers over unskinned helpers
//   4. Verifies anatomical parent-child hierarchy (hand must descend from lowerarm, foot from lowerleg!)
//   5. Fills ANY remaining missing slots via 3D Spatial / Topology auto-discovery!
void rt_build_humanoid_map(const std::vector<renderer::NodeData>& nodes,
                           const std::vector<renderer::SkinData>& skins,
                           const std::vector<Mat4>& rest_world_mats,
                           std::array<i32, kHumanoidBoneCount>& out_map,
                           RigEcosystem& out_eco,
                           u32* out_skipped_helpers = nullptr) {
    out_map.fill(-1);
    out_eco = BoneNameNormalizer::detect_ecosystem(nodes);
    u32 skipped = 0u;
    const usize n = nodes.size();
    if (n == 0) {
        if (out_skipped_helpers) *out_skipped_helpers = 0u;
        return;
    }

    // Mark real skinned deform joints across all skins
    std::vector<u8> is_skinned(n, 0u);
    bool any_skin = false;
    for (const renderer::SkinData& sk : skins) {
        for (i32 j : sk.joints) {
            if (j >= 0 && static_cast<usize>(j) < n) {
                is_skinned[static_cast<usize>(j)] = 1u;
                any_skin = true;
            }
        }
    }

    // Collect scored candidates for every HumanoidBone
    struct Cand { i32 node; int score; };
    std::array<std::vector<Cand>, kHumanoidBoneCount> cands{};
    for (usize i = 0; i < n; ++i) {
        const std::string& raw = nodes[i].name;
        if (BoneNameNormalizer::is_helper_or_ik_bone(raw)) {
            ++skipped;
            continue;
        }
        const HumanoidBone hb = classify_with_ecosystem(raw, out_eco);
        if (hb == HumanoidBone::Unknown) continue;

        int sc = 10;
        if (is_skinned[i]) sc += 100;
        const std::string raw_l = to_lower_ascii(raw);
        if (starts_with_ci(raw_l, "def-") || starts_with_ci(raw_l, "def_")) sc += 40;
        // Prefer highest chest vertebra on UE5 (spine_05 > spine_04) & UE4 (spine_03 > spine_02)
        if (hb == HumanoidBone::Spine2) {
            if (contains_any(raw_l, {"spine_05", "spine05", "upperchest", "chestupper"})) sc += 30;
            else if (contains_any(raw_l, {"spine_04", "spine04", "spine_03", "spine03", "chest"})) sc += 20;
        }
        if (hb == HumanoidBone::Spine1 && contains_any(raw_l, {"spine_03", "spine03", "spine_02", "spine02", "spine1"})) sc += 15;
        if (hb == HumanoidBone::Head && (raw_l == "head" || ends_with_ci(raw_l, ":head") || ends_with_ci(raw_l, "_head"))) sc += 20;
        cands[static_cast<usize>(hb)].push_back({static_cast<i32>(i), sc});
    }

    auto pick_best = [&](HumanoidBone hb, i32 preferred_ancestor) -> i32 {
        auto& list = cands[static_cast<usize>(hb)];
        if (list.empty()) return -1;
        i32 best_n = -1;
        int best_s = -100000;
        for (const Cand& c : list) {
            int s = c.score;
            if (preferred_ancestor >= 0 && rt_is_descendant(nodes, c.node, preferred_ancestor)) {
                s += 80; // strongly prefer anatomically connected bone over orphan/IK copy!
            }
            if (s > best_s) {
                best_s = s;
                best_n = c.node;
            }
        }
        return best_n;
    };

    // Pick top-down in anatomical hierarchy order so descendants always beat orphan duplicates!
    out_map[static_cast<usize>(HumanoidBone::Hips)]          = pick_best(HumanoidBone::Hips, -1);
    const i32 hips = out_map[static_cast<usize>(HumanoidBone::Hips)];
    out_map[static_cast<usize>(HumanoidBone::Spine)]         = pick_best(HumanoidBone::Spine, hips);
    const i32 sp = out_map[static_cast<usize>(HumanoidBone::Spine)] >= 0 ? out_map[static_cast<usize>(HumanoidBone::Spine)] : hips;
    out_map[static_cast<usize>(HumanoidBone::Spine1)]        = pick_best(HumanoidBone::Spine1, sp);
    const i32 sp1 = out_map[static_cast<usize>(HumanoidBone::Spine1)] >= 0 ? out_map[static_cast<usize>(HumanoidBone::Spine1)] : sp;
    out_map[static_cast<usize>(HumanoidBone::Spine2)]        = pick_best(HumanoidBone::Spine2, sp1);
    const i32 chest = out_map[static_cast<usize>(HumanoidBone::Spine2)] >= 0 ? out_map[static_cast<usize>(HumanoidBone::Spine2)] : sp1;
    out_map[static_cast<usize>(HumanoidBone::Neck)]          = pick_best(HumanoidBone::Neck, chest);
    const i32 neck = out_map[static_cast<usize>(HumanoidBone::Neck)] >= 0 ? out_map[static_cast<usize>(HumanoidBone::Neck)] : chest;
    out_map[static_cast<usize>(HumanoidBone::Head)]          = pick_best(HumanoidBone::Head, neck);

    out_map[static_cast<usize>(HumanoidBone::LeftShoulder)]  = pick_best(HumanoidBone::LeftShoulder, chest);
    const i32 lsh = out_map[static_cast<usize>(HumanoidBone::LeftShoulder)] >= 0 ? out_map[static_cast<usize>(HumanoidBone::LeftShoulder)] : chest;
    out_map[static_cast<usize>(HumanoidBone::LeftUpperArm)]  = pick_best(HumanoidBone::LeftUpperArm, lsh);
    out_map[static_cast<usize>(HumanoidBone::LeftLowerArm)]  = pick_best(HumanoidBone::LeftLowerArm, out_map[static_cast<usize>(HumanoidBone::LeftUpperArm)]);
    out_map[static_cast<usize>(HumanoidBone::LeftHand)]      = pick_best(HumanoidBone::LeftHand, out_map[static_cast<usize>(HumanoidBone::LeftLowerArm)]);

    out_map[static_cast<usize>(HumanoidBone::RightShoulder)] = pick_best(HumanoidBone::RightShoulder, chest);
    const i32 rsh = out_map[static_cast<usize>(HumanoidBone::RightShoulder)] >= 0 ? out_map[static_cast<usize>(HumanoidBone::RightShoulder)] : chest;
    out_map[static_cast<usize>(HumanoidBone::RightUpperArm)] = pick_best(HumanoidBone::RightUpperArm, rsh);
    out_map[static_cast<usize>(HumanoidBone::RightLowerArm)] = pick_best(HumanoidBone::RightLowerArm, out_map[static_cast<usize>(HumanoidBone::RightUpperArm)]);
    out_map[static_cast<usize>(HumanoidBone::RightHand)]     = pick_best(HumanoidBone::RightHand, out_map[static_cast<usize>(HumanoidBone::RightLowerArm)]);

    out_map[static_cast<usize>(HumanoidBone::LeftUpperLeg)]  = pick_best(HumanoidBone::LeftUpperLeg, hips);
    out_map[static_cast<usize>(HumanoidBone::LeftLowerLeg)]  = pick_best(HumanoidBone::LeftLowerLeg, out_map[static_cast<usize>(HumanoidBone::LeftUpperLeg)]);
    out_map[static_cast<usize>(HumanoidBone::LeftFoot)]      = pick_best(HumanoidBone::LeftFoot, out_map[static_cast<usize>(HumanoidBone::LeftLowerLeg)]);
    out_map[static_cast<usize>(HumanoidBone::LeftToe)]       = pick_best(HumanoidBone::LeftToe, out_map[static_cast<usize>(HumanoidBone::LeftFoot)]);

    out_map[static_cast<usize>(HumanoidBone::RightUpperLeg)] = pick_best(HumanoidBone::RightUpperLeg, hips);
    out_map[static_cast<usize>(HumanoidBone::RightLowerLeg)] = pick_best(HumanoidBone::RightLowerLeg, out_map[static_cast<usize>(HumanoidBone::RightUpperLeg)]);
    out_map[static_cast<usize>(HumanoidBone::RightFoot)]     = pick_best(HumanoidBone::RightFoot, out_map[static_cast<usize>(HumanoidBone::RightLowerLeg)]);
    out_map[static_cast<usize>(HumanoidBone::RightToe)]      = pick_best(HumanoidBone::RightToe, out_map[static_cast<usize>(HumanoidBone::RightFoot)]);

    // Prevent two different humanoid slots from pointing to the exact same node
    std::vector<u8> used(n, 0u);
    u32 named_count = 0u;
    for (usize bi = 1; bi < kHumanoidBoneCount; ++bi) {
        const i32 ni = out_map[bi];
        if (ni >= 0 && static_cast<usize>(ni) < n) {
            if (used[static_cast<usize>(ni)]) {
                out_map[bi] = -1;
            } else {
                used[static_cast<usize>(ni)] = 1u;
                ++named_count;
            }
        }
    }

    // 3D Spatial / Topology Auto-Discovery: runs whenever a rig has unmapped core bones
    // (either custom generic bone names like "Bone_001" OR partial rigs missing a few slots!).
    if (named_count < 16u && n >= 10u && rest_world_mats.size() == n) {
        std::vector<u8> is_joint(n, 0u);
        if (any_skin) {
            is_joint = is_skinned;
        } else {
            for (usize i = 0; i < n; ++i) {
                if (!BoneNameNormalizer::is_helper_or_ik_bone(nodes[i].name)) is_joint[i] = 1u;
            }
        }
        std::vector<std::vector<i32>> kids(n);
        for (usize i = 0; i < n; ++i) {
            const i32 p = nodes[i].parent;
            if (p >= 0 && static_cast<usize>(p) < n) kids[static_cast<usize>(p)].push_back(static_cast<i32>(i));
        }

        // Detect dominant up axis (supports both Y-up and raw Z-up FBX skeletons!)
        Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
        std::vector<Vec3> pos(n);
        for (usize i = 0; i < n; ++i) {
            pos[i] = rt_mat_pos(rest_world_mats[i]);
            if (is_joint[i]) {
                mn = {std::min(mn.x, pos[i].x), std::min(mn.y, pos[i].y), std::min(mn.z, pos[i].z)};
                mx = {std::max(mx.x, pos[i].x), std::max(mx.y, pos[i].y), std::max(mx.z, pos[i].z)};
            }
        }
        const f32 span_y = mx.y - mn.y;
        const f32 span_z = mx.z - mn.z;
        const bool z_up = (span_z > span_y * 1.35f && span_z > 1e-4f);
        auto get_up = [&](const Vec3& p) { return z_up ? p.z : p.y; };
        const f32 min_u = z_up ? mn.z : mn.y;
        const f32 h = std::max(z_up ? span_z : span_y, 1e-4f);

        auto set_if_empty = [&](HumanoidBone b, i32 idx) {
            if (idx >= 0 && static_cast<usize>(idx) < n &&
                out_map[static_cast<usize>(b)] < 0 && !used[static_cast<usize>(idx)]) {
                out_map[static_cast<usize>(b)] = idx;
                used[static_cast<usize>(idx)] = 1u;
            }
        };
        auto subtree_joints = [&](auto&& self, i32 u) -> int {
            int c = is_joint[static_cast<usize>(u)] ? 1 : 0;
            for (i32 v : kids[static_cast<usize>(u)]) c += self(self, v);
            return c;
        };

        i32 hips_idx = out_map[static_cast<usize>(HumanoidBone::Hips)];
        if (hips_idx < 0) {
            int best_score = -1;
            for (usize i = 0; i < n; ++i) {
                if (!is_joint[i] || kids[i].size() < 2) continue;
                const f32 rel_u = (get_up(pos[i]) - min_u) / h;
                if (rel_u < 0.28f || rel_u > 0.72f) continue;
                const int sc = subtree_joints(subtree_joints, static_cast<i32>(i)) * 4 + static_cast<int>(kids[i].size()) * 3;
                if (sc > best_score) {
                    best_score = sc;
                    hips_idx = static_cast<i32>(i);
                }
            }
            set_if_empty(HumanoidBone::Hips, hips_idx);
        }

        if (hips_idx >= 0) {
            const Vec3 hp = pos[static_cast<usize>(hips_idx)];
            auto trace_chain = [&](i32 start, int max_len) {
                std::vector<i32> chain;
                i32 cur = start;
                while (cur >= 0 && static_cast<int>(chain.size()) < max_len) {
                    chain.push_back(cur);
                    i32 best_next = -1;
                    int best_cnt = -1;
                    for (i32 ch : kids[static_cast<usize>(cur)]) {
                        if (!is_joint[static_cast<usize>(ch)]) continue;
                        const int cnt = subtree_joints(subtree_joints, ch);
                        if (cnt > best_cnt) { best_cnt = cnt; best_next = ch; }
                    }
                    cur = best_next;
                }
                return chain;
            };

            i32 spine_root = -1;
            std::vector<i32> leg_roots;
            for (i32 ch : kids[static_cast<usize>(hips_idx)]) {
                if (!is_joint[static_cast<usize>(ch)]) continue;
                if (get_up(pos[static_cast<usize>(ch)]) >= get_up(hp) - 0.02f * h &&
                    std::abs(pos[static_cast<usize>(ch)].x - hp.x) < 0.08f * h) {
                    if (spine_root < 0 || get_up(pos[static_cast<usize>(ch)]) > get_up(pos[static_cast<usize>(spine_root)])) {
                        spine_root = ch;
                    }
                } else {
                    leg_roots.push_back(ch);
                }
            }

            for (i32 lr : leg_roots) {
                const bool is_left = (pos[static_cast<usize>(lr)].x >= hp.x);
                const auto ch = trace_chain(lr, 4);
                if (ch.size() >= 1) set_if_empty(is_left ? HumanoidBone::LeftUpperLeg : HumanoidBone::RightUpperLeg, ch[0]);
                if (ch.size() >= 2) set_if_empty(is_left ? HumanoidBone::LeftLowerLeg : HumanoidBone::RightLowerLeg, ch[1]);
                if (ch.size() >= 3) set_if_empty(is_left ? HumanoidBone::LeftFoot     : HumanoidBone::RightFoot,     ch[2]);
                if (ch.size() >= 4) set_if_empty(is_left ? HumanoidBone::LeftToe      : HumanoidBone::RightToe,      ch[3]);
            }

            i32 cur = spine_root;
            std::vector<i32> spine_nodes;
            i32 chest_fork = -1;
            while (cur >= 0 && spine_nodes.size() < 7) {
                spine_nodes.push_back(cur);
                int jkids = 0;
                for (i32 ch : kids[static_cast<usize>(cur)]) {
                    if (is_joint[static_cast<usize>(ch)]) ++jkids;
                }
                if (jkids >= 3 || (jkids >= 2 && get_up(pos[static_cast<usize>(cur)]) > get_up(hp) + 0.18f * h)) {
                    chest_fork = cur;
                    break;
                }
                i32 next_up = -1;
                for (i32 ch : kids[static_cast<usize>(cur)]) {
                    if (is_joint[static_cast<usize>(ch)] &&
                        (next_up < 0 || get_up(pos[static_cast<usize>(ch)]) > get_up(pos[static_cast<usize>(next_up)]))) {
                        next_up = ch;
                    }
                }
                cur = next_up;
            }
            if (!spine_nodes.empty()) set_if_empty(HumanoidBone::Spine, spine_nodes.front());
            if (spine_nodes.size() >= 3) set_if_empty(HumanoidBone::Spine1, spine_nodes[spine_nodes.size() / 2]);
            if (spine_nodes.size() >= 2) set_if_empty(HumanoidBone::Spine2, spine_nodes.back());

            if (chest_fork >= 0) {
                for (i32 ch : kids[static_cast<usize>(chest_fork)]) {
                    if (!is_joint[static_cast<usize>(ch)]) continue;
                    const f32 dx = pos[static_cast<usize>(ch)].x - hp.x;
                    if (std::abs(dx) < 0.04f * h && get_up(pos[static_cast<usize>(ch)]) >= get_up(pos[static_cast<usize>(chest_fork)])) {
                        const auto nc = trace_chain(ch, 2);
                        if (nc.size() >= 2) {
                            set_if_empty(HumanoidBone::Neck, nc[0]);
                            set_if_empty(HumanoidBone::Head, nc[1]);
                        } else if (nc.size() == 1) {
                            set_if_empty(HumanoidBone::Head, nc[0]);
                        }
                    } else {
                        const bool is_left = (dx >= 0.0f);
                        const auto ac = trace_chain(ch, 4);
                        if (ac.size() >= 4) {
                            set_if_empty(is_left ? HumanoidBone::LeftShoulder : HumanoidBone::RightShoulder, ac[0]);
                            set_if_empty(is_left ? HumanoidBone::LeftUpperArm : HumanoidBone::RightUpperArm, ac[1]);
                            set_if_empty(is_left ? HumanoidBone::LeftLowerArm : HumanoidBone::RightLowerArm, ac[2]);
                            set_if_empty(is_left ? HumanoidBone::LeftHand     : HumanoidBone::RightHand,     ac[3]);
                        } else if (ac.size() >= 3) {
                            set_if_empty(is_left ? HumanoidBone::LeftUpperArm : HumanoidBone::RightUpperArm, ac[0]);
                            set_if_empty(is_left ? HumanoidBone::LeftLowerArm : HumanoidBone::RightLowerArm, ac[1]);
                            set_if_empty(is_left ? HumanoidBone::LeftHand     : HumanoidBone::RightHand,     ac[2]);
                        }
                    }
                }
            }
        }
        if (out_eco == RigEcosystem::Unknown && named_count < 10u) {
            out_eco = RigEcosystem::CustomSpatial;
        }
    }

    if (out_skipped_helpers) *out_skipped_helpers = skipped;
}

// Analytic World-Space 2-Bone Limb IK (100% local-axis, scale, and twist-bone invariant!)
// Preserves the FK bend plane (pole) and exact FK end-effector world orientation.
bool rt_solve_two_bone_ik_baked(const renderer::ModelData& model,
                                std::vector<renderer::NodeTransform>& pose,
                                i32 upper, i32 lower, i32 end,
                                const Vec3& target_world,
                                const Vec3& pole_fallback_dir,
                                f32 weight) {
    if (weight <= 0.005f || upper < 0 || lower < 0 || end < 0) return false;
    const usize n = model.nodes.size();
    if (static_cast<usize>(upper) >= n || static_cast<usize>(lower) >= n || static_cast<usize>(end) >= n) return false;

    std::vector<Mat4> wm;
    renderer::node_world_matrices(model, pose, wm);
    const Vec3 A = rt_mat_pos(wm[static_cast<usize>(upper)]);
    const Vec3 B = rt_mat_pos(wm[static_cast<usize>(lower)]);
    const Vec3 C = rt_mat_pos(wm[static_cast<usize>(end)]);
    const Quat R_end_fk = rt_mat4_rot_quat(wm[static_cast<usize>(end)]);

    const f32 L1 = math::length(B - A);
    const f32 L2 = math::length(C - B);
    if (L1 < 1e-5f || L2 < 1e-5f) return false;

    // Blend smoothly from FK end C toward target_world by weight, then clamp into reachable shell
    Vec3 Tw = C + (target_world - C) * std::clamp(weight, 0.0f, 1.0f);
    Vec3 to_t = Tw - A;
    f32 dist = math::length(to_t);
    const f32 min_d = std::abs(L1 - L2) + 1e-4f * (L1 + L2);
    const f32 max_d = (L1 + L2) * 0.9985f;
    if (dist < 1e-6f) return false;
    const Vec3 d_tgt = to_t * (1.0f / dist);
    dist = std::clamp(dist, min_d, max_d);
    Tw = A + d_tgt * dist;

    // Compute bend pole perpendicular to d_tgt from FK bend plane (with anatomical fallback if straight)
    const Vec3 ac = C - A;
    const f32 ac_len = math::length(ac);
    const Vec3 d_cur = ac_len > 1e-6f ? (ac * (1.0f / ac_len)) : d_tgt;
    Vec3 p_fk = (B - A) - d_cur * math::dot(B - A, d_cur);
    if (math::length(p_fk) < 1e-4f * L1) {
        p_fk = pole_fallback_dir;
    }
    const Quat q_sw = rt_from_to_quat(d_cur, d_tgt);
    Vec3 pole = rt_rot_vec(q_sw, p_fk);
    pole = pole - d_tgt * math::dot(pole, d_tgt);
    const f32 pl = math::length(pole);
    if (pl < 1e-6f) {
        pole = pole_fallback_dir - d_tgt * math::dot(pole_fallback_dir, d_tgt);
        const f32 pl2 = math::length(pole);
        if (pl2 < 1e-6f) return false;
        pole = pole * (1.0f / pl2);
    } else {
        pole = pole * (1.0f / pl);
    }

    // Exact Law of Cosines new elbow/knee world position B_new
    const f32 cos_a = std::clamp((L1 * L1 + dist * dist - L2 * L2) / (2.0f * L1 * dist), -1.0f, 1.0f);
    const f32 sin_a = std::sqrt(std::max(0.0f, 1.0f - cos_a * cos_a));
    const Vec3 B_new = A + d_tgt * (L1 * cos_a) + pole * (L1 * sin_a);

    // 1) Upper joint minimal world swing (B - A) -> (B_new - A)
    {
        const Quat dq_u = rt_from_to_quat(B - A, B_new - A);
        const Quat R_u_new = math::normalize(dq_u * rt_mat4_rot_quat(wm[static_cast<usize>(upper)]));
        const i32 up = model.nodes[static_cast<usize>(upper)].parent;
        const Quat R_up = (up >= 0 && static_cast<usize>(up) < wm.size())
                              ? rt_mat4_rot_quat(wm[static_cast<usize>(up)])
                              : Quat{0.0f, 0.0f, 0.0f, 1.0f};
        pose[static_cast<usize>(upper)].rotation = math::normalize(rt_quat_conj(R_up) * R_u_new);
    }

    // 2) Lower joint minimal world swing (C_mid - B_mid) -> (Tw - B_mid)
    renderer::node_world_matrices(model, pose, wm);
    {
        const Vec3 B_mid = rt_mat_pos(wm[static_cast<usize>(lower)]);
        const Vec3 C_mid = rt_mat_pos(wm[static_cast<usize>(end)]);
        const Quat dq_l = rt_from_to_quat(C_mid - B_mid, Tw - B_mid);
        const Quat R_l_new = math::normalize(dq_l * rt_mat4_rot_quat(wm[static_cast<usize>(lower)]));
        const i32 lp = model.nodes[static_cast<usize>(lower)].parent;
        const Quat R_lp = (lp >= 0 && static_cast<usize>(lp) < wm.size())
                              ? rt_mat4_rot_quat(wm[static_cast<usize>(lp)])
                              : Quat{0.0f, 0.0f, 0.0f, 1.0f};
        pose[static_cast<usize>(lower)].rotation = math::normalize(rt_quat_conj(R_lp) * R_l_new);
    }

    // 3) Preserve exact FK world orientation of the End effector (ankle / wrist stays aligned!)
    renderer::node_world_matrices(model, pose, wm);
    {
        const i32 ep = model.nodes[static_cast<usize>(end)].parent;
        const Quat R_ep = (ep >= 0 && static_cast<usize>(ep) < wm.size())
                              ? rt_mat4_rot_quat(wm[static_cast<usize>(ep)])
                              : Quat{0.0f, 0.0f, 0.0f, 1.0f};
        pose[static_cast<usize>(end)].rotation = math::normalize(rt_quat_conj(R_ep) * R_end_fk);
    }
    return true;
}

} // namespace

void CharacterAnimator::redetect_humanoid_bones() {
    if (!has_model_) return;
    rebuild_skeleton_maps();
    build_upper_body_mask();
    refresh_weapon_sockets();
    resolve_sockets();
}

bool CharacterAnimator::retarget_single_clip_world_space(const std::vector<renderer::NodeData>& src_nodes,
                                                         const renderer::AnimationData& src_anim,
                                                         const std::string& source_label,
                                                         renderer::AnimationData& out_anim,
                                                         SmartRetargetReport& out_report) const {
    if (!has_model_ || model_.nodes.empty() || src_nodes.empty() || src_anim.channels.empty()) {
        return false;
    }

    // 1. Evaluate rest world matrices & orthonormal world rotations for Source and Target first
    //    (needed by the Hyper-Smart 3D Spatial + Ecosystem mapper!)
    renderer::ModelData src_stub;
    src_stub.nodes = src_nodes;
    const auto src_rest = renderer::rest_pose(src_stub);
    std::vector<Mat4> src_rest_world;
    renderer::node_world_matrices(src_stub, src_rest, src_rest_world);

    std::vector<Mat4> dst_rest_world_local;
    const std::vector<Mat4>* dst_rest_world_ptr = &rest_world_mats_;
    if (rest_world_mats_.size() != model_.nodes.size()) {
        renderer::node_world_matrices(model_, rest_pose_, dst_rest_world_local);
        dst_rest_world_ptr = &dst_rest_world_local;
    }
    const std::vector<Mat4>& dst_rest_world = *dst_rest_world_ptr;

    // 2. Hyper-Smart Ecosystem + Hierarchy + Spatial Humanoid Map on Source
    std::array<i32, kHumanoidBoneCount> src_hmap{};
    RigEcosystem src_eco = RigEcosystem::Unknown;
    u32 skipped_helpers = 0u;
    rt_build_humanoid_map(src_nodes, {}, src_rest_world, src_hmap, src_eco, &skipped_helpers);

    // Build target normalized-name lookup & canonical 30-joint finger lookup (skipping IK/helper bones!)
    std::unordered_map<std::string, i32> target_by_norm;
    target_by_norm.reserve(model_.nodes.size() * 2);
    std::array<i32, 30> dst_fingers{};
    dst_fingers.fill(-1);
    for (usize i = 0; i < model_.nodes.size(); ++i) {
        if (BoneNameNormalizer::is_helper_or_ik_bone(model_.nodes[i].name)) continue;
        const std::string nk = BoneNameNormalizer::normalize_key(model_.nodes[i].name);
        if (!nk.empty() && target_by_norm.find(nk) == target_by_norm.end()) {
            target_by_norm.emplace(nk, static_cast<i32>(i));
        }
        bool fl = false; int ff = 0, fp = 0;
        if (BoneNameNormalizer::classify_finger(model_.nodes[i].name, fl, ff, fp)) {
            const usize fslot = static_cast<usize>((fl ? 0 : 15) + ff * 3 + fp);
            if (fslot < 30 && dst_fingers[fslot] < 0) dst_fingers[fslot] = static_cast<i32>(i);
        }
    }

    // 3. Map source node -> target node:
    //    Pass A: 22 core humanoid bones (honors user manual overrides + ecosystem + 3D spatial!)
    //    Pass B: 30 universal cross-ecosystem fingers (Mixamo <-> UE4/5 <-> Max Biped <-> Maya <-> Rigify <-> DAZ <-> VRM!)
    //    Pass C: exact normalized name match for any extra bones (never helper/IK bones, never double-bind!)
    std::vector<i32> src_to_dst(src_nodes.size(), -1);
    std::vector<u8> dst_claimed(model_.nodes.size(), 0u);

    for (usize bi = 1; bi < kHumanoidBoneCount; ++bi) {
        const i32 si = src_hmap[bi];
        const i32 di = humanoid_map_[bi];
        if (si >= 0 && di >= 0 && static_cast<usize>(si) < src_to_dst.size() &&
            static_cast<usize>(di) < dst_claimed.size() && !dst_claimed[static_cast<usize>(di)]) {
            src_to_dst[static_cast<usize>(si)] = di;
            dst_claimed[static_cast<usize>(di)] = 1u;
        }
    }

    u32 mapped_fingers = 0u;
    if (smart_retarget_.retarget_fingers) {
        for (usize si = 0; si < src_nodes.size(); ++si) {
            if (src_to_dst[si] >= 0) continue;
            bool fl = false; int ff = 0, fp = 0;
            if (!BoneNameNormalizer::classify_finger(src_nodes[si].name, fl, ff, fp)) continue;
            const usize fslot = static_cast<usize>((fl ? 0 : 15) + ff * 3 + fp);
            const i32 di = (fslot < 30) ? dst_fingers[fslot] : -1;
            if (di >= 0 && static_cast<usize>(di) < dst_claimed.size() && !dst_claimed[static_cast<usize>(di)]) {
                src_to_dst[si] = di;
                dst_claimed[static_cast<usize>(di)] = 1u;
                ++mapped_fingers;
            }
        }
    }

    for (usize si = 0; si < src_nodes.size(); ++si) {
        if (src_to_dst[si] >= 0) continue;
        if (BoneNameNormalizer::is_helper_or_ik_bone(src_nodes[si].name)) continue;
        const std::string nk = BoneNameNormalizer::normalize_key(src_nodes[si].name);
        if (nk.empty()) continue;
        if (auto it = target_by_norm.find(nk); it != target_by_norm.end()) {
            const i32 dst = it->second;
            if (dst >= 0 && static_cast<usize>(dst) < dst_claimed.size() && !dst_claimed[static_cast<usize>(dst)]) {
                src_to_dst[si] = dst;
                dst_claimed[static_cast<usize>(dst)] = 1u;
            }
        }
    }

    u32 mapped_body = 0u, mapped_total = 0u;
    for (usize bi = 1; bi < kHumanoidBoneCount; ++bi) {
        if (src_hmap[bi] >= 0 && humanoid_map_[bi] >= 0) ++mapped_body;
    }
    for (i32 d : src_to_dst) {
        if (d >= 0) ++mapped_total;
    }

    std::vector<Quat> R_src(src_nodes.size(), Quat{0.0f, 0.0f, 0.0f, 1.0f});
    for (usize i = 0; i < src_nodes.size() && i < src_rest_world.size(); ++i) {
        R_src[i] = rt_mat4_rot_quat(src_rest_world[i]);
    }
    std::vector<Quat> R_dst(model_.nodes.size(), Quat{0.0f, 0.0f, 0.0f, 1.0f});
    for (usize i = 0; i < model_.nodes.size() && i < dst_rest_world.size(); ++i) {
        R_dst[i] = rt_mat4_rot_quat(dst_rest_world[i]);
    }

    // 4. Auto-detect Source & Target canonical facing frames -> Q_align (Source world -> Target world)
    Quat Q_src_char{0.0f, 0.0f, 0.0f, 1.0f};
    Quat Q_dst_char{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 src_up{0.0f, 1.0f, 0.0f}, dst_up{0.0f, 1.0f, 0.0f};
    const bool has_src_frame = rt_detect_char_frame(src_rest_world, src_hmap, Q_src_char, src_up);
    const bool has_dst_frame = rt_detect_char_frame(dst_rest_world, humanoid_map_, Q_dst_char, dst_up);
    Quat Q_align{0.0f, 0.0f, 0.0f, 1.0f};
    f32 facing_delta_deg = 0.0f;
    if (smart_retarget_.auto_facing_align && has_src_frame && has_dst_frame) {
        Q_align = math::normalize(Q_dst_char * rt_quat_conj(Q_src_char));
        facing_delta_deg = rt_quat_angle_deg(Q_align);
        if (facing_delta_deg < 3.0f) {
            Q_align = {0.0f, 0.0f, 0.0f, 1.0f};
            facing_delta_deg = 0.0f;
        }
    }
    const Quat Q_align_inv = rt_quat_conj(Q_align);

    // Measure diagnostic bind-pose arm angles (T-Pose vs A-Pose)
    f32 src_arm_deg = 0.0f, dst_arm_deg = 0.0f;
    const bool has_src_arm = rt_measure_arm_angle_deg(src_rest_world, src_hmap, src_up, src_arm_deg);
    const bool has_dst_arm = rt_measure_arm_angle_deg(dst_rest_world, humanoid_map_, dst_up, dst_arm_deg);

    // 5. Auto Bind-Pose Limb Calibration (A-Pose <-> T-Pose!) in topological parent-before-child order.
    struct LimbPair { HumanoidBone parent; HumanoidBone child; };
    static constexpr LimbPair kCalibLimbs[] = {
        {HumanoidBone::LeftUpperArm,  HumanoidBone::LeftLowerArm},
        {HumanoidBone::LeftLowerArm,  HumanoidBone::LeftHand},
        {HumanoidBone::RightUpperArm, HumanoidBone::RightLowerArm},
        {HumanoidBone::RightLowerArm, HumanoidBone::RightHand},
        {HumanoidBone::LeftUpperLeg,  HumanoidBone::LeftLowerLeg},
        {HumanoidBone::LeftLowerLeg,  HumanoidBone::LeftFoot},
        {HumanoidBone::RightUpperLeg, HumanoidBone::RightLowerLeg},
        {HumanoidBone::RightLowerLeg, HumanoidBone::RightFoot},
    };
    std::vector<i32> dst_limb_child_bone(model_.nodes.size(), -1);
    std::vector<i32> dst_limb_hb(model_.nodes.size(), 0);
    for (const LimbPair& lp : kCalibLimbs) {
        const i32 dp = humanoid_map_[static_cast<usize>(lp.parent)];
        const i32 dc = humanoid_map_[static_cast<usize>(lp.child)];
        if (dp >= 0 && dc >= 0 && static_cast<usize>(dp) < model_.nodes.size() &&
            static_cast<usize>(dc) < model_.nodes.size()) {
            dst_limb_child_bone[static_cast<usize>(dp)] = dc;
            dst_limb_hb[static_cast<usize>(dp)] = static_cast<i32>(lp.parent);
        }
    }

    const std::vector<i32> dst_topo = rt_topological_order(model_.nodes);
    std::vector<Quat> A_cum(model_.nodes.size(), Quat{0.0f, 0.0f, 0.0f, 1.0f});
    std::vector<Quat> A_delta(model_.nodes.size(), Quat{0.0f, 0.0f, 0.0f, 1.0f});

    for (i32 d : dst_topo) {
        const usize du = static_cast<usize>(d);
        const i32 dp = model_.nodes[du].parent;
        const Quat A_par = (dp >= 0 && static_cast<usize>(dp) < A_cum.size())
                               ? A_cum[static_cast<usize>(dp)]
                               : Quat{0.0f, 0.0f, 0.0f, 1.0f};
        A_cum[du] = A_par;

        if (!smart_retarget_.auto_bind_pose_align) continue;
        const i32 dc = dst_limb_child_bone[du];
        const HumanoidBone hb = static_cast<HumanoidBone>(dst_limb_hb[du]);
        if (dc < 0 || hb == HumanoidBone::Unknown) continue;

        HumanoidBone child_hb = HumanoidBone::Unknown;
        for (const LimbPair& lp : kCalibLimbs) {
            if (lp.parent == hb) { child_hb = lp.child; break; }
        }
        if (child_hb == HumanoidBone::Unknown) continue;
        const i32 sp_node = src_hmap[static_cast<usize>(hb)];
        const i32 sc_node = src_hmap[static_cast<usize>(child_hb)];
        if (sp_node < 0 || sc_node < 0) continue;
        if (static_cast<usize>(sp_node) >= src_rest_world.size() ||
            static_cast<usize>(sc_node) >= src_rest_world.size()) continue;

        const Vec3 v_s_raw = rt_mat_pos(src_rest_world[static_cast<usize>(sc_node)]) -
                             rt_mat_pos(src_rest_world[static_cast<usize>(sp_node)]);
        const Vec3 v_d_raw = rt_mat_pos(dst_rest_world[static_cast<usize>(dc)]) -
                             rt_mat_pos(dst_rest_world[du]);
        if (math::length(v_s_raw) < 1e-5f || math::length(v_d_raw) < 1e-5f) continue;

        const Vec3 v_s = rt_rot_vec(Q_align, math::normalize(v_s_raw));
        const Vec3 v_d = rt_rot_vec(A_par, math::normalize(v_d_raw));
        Quat q_del = rt_from_to_quat(v_d, v_s);
        if (rt_quat_angle_deg(q_del) < 0.75f) {
            q_del = {0.0f, 0.0f, 0.0f, 1.0f};
        } else {
            q_del = rt_clamp_quat_angle(q_del, smart_retarget_.max_limb_align_deg);
        }
        A_delta[du] = q_del;
        A_cum[du] = math::normalize(q_del * A_par);
    }

    std::vector<Quat> R_dst_aligned(model_.nodes.size(), Quat{0.0f, 0.0f, 0.0f, 1.0f});
    for (usize d = 0; d < model_.nodes.size(); ++d) {
        R_dst_aligned[d] = math::normalize(A_cum[d] * R_dst[d]);
    }

    // 6. Hips translation calibration (leg-length proportional + stride_scale on ground plane!)
    const i32 dst_hips = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
    const i32 src_hips = src_hmap[static_cast<usize>(HumanoidBone::Hips)];
    Mat4 hips_src_parent = Mat4::identity();
    Mat4 hips_dst_parent_inv = Mat4::identity();
    Vec3 src_hips_rest_w{0.0f, 0.0f, 0.0f};
    Vec3 dst_hips_rest_w{0.0f, 0.0f, 0.0f};
    f32 hip_scale = 1.0f;
    bool hips_conv = false;
    if (dst_hips >= 0 && src_hips >= 0 &&
        static_cast<usize>(dst_hips) < dst_rest_world.size() &&
        static_cast<usize>(src_hips) < src_rest_world.size()) {
        const i32 sp = src_nodes[static_cast<usize>(src_hips)].parent;
        const i32 dp = model_.nodes[static_cast<usize>(dst_hips)].parent;
        if (sp >= 0 && static_cast<usize>(sp) < src_rest_world.size()) {
            hips_src_parent = src_rest_world[static_cast<usize>(sp)];
        }
        Mat4 dst_parent = Mat4::identity();
        if (dp >= 0 && static_cast<usize>(dp) < dst_rest_world.size()) {
            dst_parent = dst_rest_world[static_cast<usize>(dp)];
        }
        hips_dst_parent_inv = math::inverse_affine(dst_parent);
        src_hips_rest_w = rt_mat_pos(src_rest_world[static_cast<usize>(src_hips)]);
        dst_hips_rest_w = rt_mat_pos(dst_rest_world[static_cast<usize>(dst_hips)]);

        auto measure_leg_h = [](const std::vector<Mat4>& wm, const std::array<i32, kHumanoidBoneCount>& hm,
                                const Vec3& up_axis) -> f32 {
            const i32 h = hm[static_cast<usize>(HumanoidBone::Hips)];
            if (h < 0 || static_cast<usize>(h) >= wm.size()) return 0.0f;
            const f32 hy = math::dot(rt_mat_pos(wm[static_cast<usize>(h)]), up_axis);
            const i32 lf = hm[static_cast<usize>(HumanoidBone::LeftFoot)];
            const i32 rf = hm[static_cast<usize>(HumanoidBone::RightFoot)];
            f32 foot_y = 0.0f;
            int fc = 0;
            if (lf >= 0 && static_cast<usize>(lf) < wm.size()) { foot_y += math::dot(rt_mat_pos(wm[static_cast<usize>(lf)]), up_axis); ++fc; }
            if (rf >= 0 && static_cast<usize>(rf) < wm.size()) { foot_y += math::dot(rt_mat_pos(wm[static_cast<usize>(rf)]), up_axis); ++fc; }
            if (fc > 0) {
                const f32 leg = std::abs(hy - foot_y / static_cast<f32>(fc));
                if (leg > 1e-5f) return leg;
            }
            return std::abs(hy);
        };
        const f32 src_lh = measure_leg_h(src_rest_world, src_hmap, src_up);
        const f32 dst_lh = measure_leg_h(dst_rest_world, humanoid_map_, dst_up);
        if (src_lh > 1e-6f && dst_lh > 1e-6f) {
            hip_scale = std::clamp(dst_lh / src_lh, 1e-4f, 1e4f);
        }
        hips_conv = true;
    }

    // 7. World-Space Conjugate FK Rotation Transfer (exact for all bones + fingers + variable chains!)
    //      q_D(t) = L * q_S(t) * R
    out_anim = {};
    out_anim.name = src_anim.name;
    out_anim.duration = src_anim.duration;
    out_anim.channels.reserve(src_anim.channels.size());
    std::vector<u8> dst_has_rot_channel(model_.nodes.size(), 0u);
    const f32 stride_k = std::clamp(smart_retarget_.stride_scale, 0.5f, 1.5f);

    for (const renderer::AnimChannel& ch : src_anim.channels) {
        if (ch.node < 0 || static_cast<usize>(ch.node) >= src_to_dst.size()) continue;
        const i32 dst_node = src_to_dst[static_cast<usize>(ch.node)];
        if (dst_node < 0 || static_cast<usize>(dst_node) >= model_.nodes.size()) continue;

        if (ch.path == renderer::AnimPath::Translation && dst_node != dst_hips) continue;
        if (ch.path == renderer::AnimPath::Scale) continue;

        renderer::AnimChannel mapped = ch;
        mapped.node = dst_node;

        if (mapped.path == renderer::AnimPath::Translation && hips_conv && dst_node == dst_hips) {
            for (Vec4& v : mapped.values) {
                const Vec3 w_s = math::transform_point(hips_src_parent, Vec3{v.x, v.y, v.z});
                const Vec3 disp_rot = rt_rot_vec(Q_align, w_s - src_hips_rest_w) * hip_scale;
                const f32 v_up = math::dot(disp_rot, dst_up);
                const Vec3 disp_h = (disp_rot - dst_up * v_up) * stride_k;
                const Vec3 w_d = dst_hips_rest_w + disp_h + dst_up * v_up;
                const Vec3 local = math::transform_point(hips_dst_parent_inv, w_d);
                v = {local.x, local.y, local.z, v.w};
            }
        } else if (mapped.path == renderer::AnimPath::Rotation) {
            const usize su = static_cast<usize>(ch.node);
            const usize du = static_cast<usize>(dst_node);
            const i32 sp = src_nodes[su].parent;
            const i32 dp = model_.nodes[du].parent;
            const Quat R_sp = (sp >= 0 && static_cast<usize>(sp) < R_src.size())
                                  ? R_src[static_cast<usize>(sp)]
                                  : Quat{0.0f, 0.0f, 0.0f, 1.0f};
            const Quat R_dp_al = (dp >= 0 && static_cast<usize>(dp) < R_dst_aligned.size())
                                     ? R_dst_aligned[static_cast<usize>(dp)]
                                     : Quat{0.0f, 0.0f, 0.0f, 1.0f};
            const Quat q_s_rest = math::normalize(src_rest[su].rotation);

            const Quat L = math::normalize(rt_quat_conj(R_dp_al) * Q_align * R_sp);
            const Quat R = math::normalize(rt_quat_conj(q_s_rest) * rt_quat_conj(R_sp) * Q_align_inv * R_dst_aligned[du]);

            Quat prev_q{0.0f, 0.0f, 0.0f, 1.0f};
            bool has_prev = false;
            for (Vec4& v : mapped.values) {
                const Quat q_s = math::normalize(Quat{v.x, v.y, v.z, v.w});
                Quat q_d = math::normalize(L * q_s * R);
                if (has_prev && (q_d.x * prev_q.x + q_d.y * prev_q.y + q_d.z * prev_q.z + q_d.w * prev_q.w) < 0.0f) {
                    q_d = {-q_d.x, -q_d.y, -q_d.z, -q_d.w};
                }
                prev_q = q_d;
                has_prev = true;
                v = {q_d.x, q_d.y, q_d.z, q_d.w};
            }
            dst_has_rot_channel[du] = 1u;
        }

        out_anim.channels.push_back(std::move(mapped));
    }

    // 8. Hold calibrated A<->T alignment on any limb bone not explicitly animated by this clip
    if (smart_retarget_.auto_bind_pose_align) {
        for (usize du = 0; du < model_.nodes.size(); ++du) {
            if (dst_has_rot_channel[du]) continue;
            if (rt_quat_angle_deg(A_delta[du]) < 0.75f) continue;
            const i32 dp = model_.nodes[du].parent;
            const Quat R_dp_al = (dp >= 0 && static_cast<usize>(dp) < R_dst_aligned.size())
                                     ? R_dst_aligned[static_cast<usize>(dp)]
                                     : Quat{0.0f, 0.0f, 0.0f, 1.0f};
            const Quat q_al = math::normalize(rt_quat_conj(R_dp_al) * R_dst_aligned[du]);
            renderer::AnimChannel hold;
            hold.node = static_cast<i32>(du);
            hold.path = renderer::AnimPath::Rotation;
            hold.times = {0.0f};
            hold.values = {{q_al.x, q_al.y, q_al.z, q_al.w}};
            out_anim.channels.push_back(std::move(hold));
        }
    }

    if (out_anim.channels.empty()) return false;

    // 9. Hyper-Smart Baked 2-Bone Limb IK Pass (Feet IK / Full-Body IK / Hands IK vs No-IK Pure FK!)
    u32 ik_solved_keys = 0u;
    const bool want_feet_ik = (smart_retarget_.ik_mode == RetargetIkMode::FeetIK ||
                               smart_retarget_.ik_mode == RetargetIkMode::FullBodyIK) &&
                              smart_retarget_.ik_feet_weight > 0.01f;
    const bool want_hands_ik = (smart_retarget_.ik_mode == RetargetIkMode::FullBodyIK ||
                                smart_retarget_.ik_mode == RetargetIkMode::HandsOnly) &&
                               smart_retarget_.ik_hands_weight > 0.01f;

    if ((want_feet_ik || want_hands_ik) && dst_hips >= 0 && src_hips >= 0) {
        auto chain_len = [](const std::vector<Mat4>& wm, i32 a, i32 b, i32 c) -> f32 {
            if (a < 0 || b < 0 || c < 0) return 0.0f;
            const usize sz = wm.size();
            if (static_cast<usize>(a) >= sz || static_cast<usize>(b) >= sz || static_cast<usize>(c) >= sz) return 0.0f;
            return math::length(rt_mat_pos(wm[static_cast<usize>(b)]) - rt_mat_pos(wm[static_cast<usize>(a)])) +
                   math::length(rt_mat_pos(wm[static_cast<usize>(c)]) - rt_mat_pos(wm[static_cast<usize>(b)]));
        };
        struct IkChain {
            i32 su, sl, se;
            i32 du, dl, de;
            i32 s_anchor, d_anchor;
            f32 scale_ratio;
            f32 weight;
            f32 floor_u;
            bool ground_lock;
            Vec3 pole_fallback;
        };

        const Vec3 dst_fwd = rt_rot_vec(Q_dst_char, {0.0f, 0.0f, 1.0f});
        const i32 s_chest = src_hmap[static_cast<usize>(HumanoidBone::Spine2)] >= 0
                                ? src_hmap[static_cast<usize>(HumanoidBone::Spine2)] : src_hips;
        const i32 d_chest = humanoid_map_[static_cast<usize>(HumanoidBone::Spine2)] >= 0
                                ? humanoid_map_[static_cast<usize>(HumanoidBone::Spine2)] : dst_hips;

        std::vector<IkChain> chains;
        auto try_add_chain = [&](HumanoidBone bu, HumanoidBone bl, HumanoidBone be,
                                 i32 s_anc, i32 d_anc, f32 w, bool glock, const Vec3& pole_fb) {
            const i32 su = src_hmap[static_cast<usize>(bu)];
            const i32 sl = src_hmap[static_cast<usize>(bl)];
            const i32 se = src_hmap[static_cast<usize>(be)];
            const i32 du = humanoid_map_[static_cast<usize>(bu)];
            const i32 dl = humanoid_map_[static_cast<usize>(bl)];
            const i32 de = humanoid_map_[static_cast<usize>(be)];
            const f32 ls = chain_len(src_rest_world, su, sl, se);
            const f32 ld = chain_len(dst_rest_world, du, dl, de);
            if (ls < 1e-5f || ld < 1e-5f) return;
            const f32 fl_u = math::dot(rt_mat_pos(dst_rest_world[static_cast<usize>(de)]), dst_up);
            chains.push_back({su, sl, se, du, dl, de, s_anc, d_anc,
                              std::clamp(ld / ls, 1e-4f, 1e4f), w, fl_u, glock, pole_fb});
        };

        if (want_feet_ik) {
            try_add_chain(HumanoidBone::LeftUpperLeg, HumanoidBone::LeftLowerLeg, HumanoidBone::LeftFoot,
                          src_hips, dst_hips, smart_retarget_.ik_feet_weight, smart_retarget_.ground_lock_feet, dst_fwd);
            try_add_chain(HumanoidBone::RightUpperLeg, HumanoidBone::RightLowerLeg, HumanoidBone::RightFoot,
                          src_hips, dst_hips, smart_retarget_.ik_feet_weight, smart_retarget_.ground_lock_feet, dst_fwd);
        }
        if (want_hands_ik) {
            try_add_chain(HumanoidBone::LeftUpperArm, HumanoidBone::LeftLowerArm, HumanoidBone::LeftHand,
                          s_chest, d_chest, smart_retarget_.ik_hands_weight, false, dst_fwd * -1.0f);
            try_add_chain(HumanoidBone::RightUpperArm, HumanoidBone::RightLowerArm, HumanoidBone::RightHand,
                          s_chest, d_chest, smart_retarget_.ik_hands_weight, false, dst_fwd * -1.0f);
        }

        if (!chains.empty()) {
            // Collect unique sorted sample timestamps from the retargeted channels
            std::vector<f32> times;
            for (const auto& ch : out_anim.channels) {
                for (f32 t : ch.times) times.push_back(t);
            }
            std::sort(times.begin(), times.end());
            std::vector<f32> uniq_t;
            uniq_t.reserve(times.size());
            for (f32 t : times) {
                if (uniq_t.empty() || (t - uniq_t.back()) > 1e-4f) uniq_t.push_back(t);
            }
            // Downsample gracefully if a cinematic clip has > 240 raw keys
            if (uniq_t.size() > 240u) {
                std::vector<f32> sampled;
                sampled.reserve(240u);
                for (usize k = 0; k < 240u; ++k) {
                    const usize idx = (k * (uniq_t.size() - 1u)) / 239u;
                    sampled.push_back(uniq_t[idx]);
                }
                uniq_t = std::move(sampled);
            }

            if (!uniq_t.empty()) {
                // Prepare fresh IK rotation channels for all involved limb joints
                std::vector<i32> ik_nodes;
                for (const auto& c : chains) {
                    ik_nodes.push_back(c.du);
                    ik_nodes.push_back(c.dl);
                    ik_nodes.push_back(c.de);
                }
                std::vector<renderer::AnimChannel> ik_chs(ik_nodes.size());
                for (usize i = 0; i < ik_nodes.size(); ++i) {
                    ik_chs[i].node = ik_nodes[i];
                    ik_chs[i].path = renderer::AnimPath::Rotation;
                    ik_chs[i].times = uniq_t;
                    ik_chs[i].values.reserve(uniq_t.size());
                }

                std::vector<renderer::NodeTransform> sp_t, dp_t;
                std::vector<Mat4> sw_t, dw_t;
                std::vector<Quat> prev_q(ik_nodes.size(), Quat{0.0f, 0.0f, 0.0f, 1.0f});

                for (usize ki = 0; ki < uniq_t.size(); ++ki) {
                    const f32 t = uniq_t[ki];
                    sp_t = src_rest;
                    renderer::sample_clip(src_anim, t, sp_t);
                    renderer::node_world_matrices(src_stub, sp_t, sw_t);

                    dp_t = rest_pose_;
                    renderer::sample_clip(out_anim, t, dp_t);
                    renderer::node_world_matrices(model_, dp_t, dw_t);

                    for (const IkChain& c : chains) {
                        const Vec3 s_anc = rt_mat_pos(sw_t[static_cast<usize>(c.s_anchor)]);
                        const Vec3 s_end = rt_mat_pos(sw_t[static_cast<usize>(c.se)]);
                        const Vec3 d_anc = rt_mat_pos(dw_t[static_cast<usize>(c.d_anchor)]);
                        Vec3 delta_d = rt_rot_vec(Q_align, s_end - s_anc) * c.scale_ratio;
                        if (c.ground_lock) {
                            const f32 v_u = math::dot(delta_d, dst_up);
                            const Vec3 h_d = (delta_d - dst_up * v_u) * stride_k;
                            delta_d = h_d + dst_up * v_u;
                        }
                        Vec3 target_w = d_anc + delta_d;
                        if (c.ground_lock) {
                            const f32 tu = math::dot(target_w, dst_up);
                            if (tu < c.floor_u) {
                                target_w = target_w + dst_up * (c.floor_u - tu);
                            }
                        }
                        if (rt_solve_two_bone_ik_baked(model_, dp_t, c.du, c.dl, c.de, target_w, c.pole_fallback, c.weight)) {
                            ++ik_solved_keys;
                        }
                    }

                    for (usize i = 0; i < ik_nodes.size(); ++i) {
                        Quat q = math::normalize(dp_t[static_cast<usize>(ik_nodes[i])].rotation);
                        if (ki > 0 && (q.x * prev_q[i].x + q.y * prev_q[i].y + q.z * prev_q[i].z + q.w * prev_q[i].w) < 0.0f) {
                            q = {-q.x, -q.y, -q.z, -q.w};
                        }
                        prev_q[i] = q;
                        ik_chs[i].values.push_back({q.x, q.y, q.z, q.w});
                    }
                }

                // Replace old FK rotation channels for IK-solved joints with the baked IK channels
                out_anim.channels.erase(
                    std::remove_if(out_anim.channels.begin(), out_anim.channels.end(), [&](const renderer::AnimChannel& ch) {
                        if (ch.path != renderer::AnimPath::Rotation) return false;
                        return std::find(ik_nodes.begin(), ik_nodes.end(), ch.node) != ik_nodes.end();
                    }),
                    out_anim.channels.end());
                for (auto& ch : ik_chs) {
                    out_anim.channels.push_back(std::move(ch));
                }
            }
        }
    }

    out_report.valid = true;
    out_report.mapped_body_bones = mapped_body;
    out_report.mapped_fingers = mapped_fingers;
    out_report.mapped_total_nodes = mapped_total;
    out_report.skipped_helper_bones = skipped_helpers;
    out_report.ik_solved_keys = ik_solved_keys;
    out_report.src_arm_angle_deg = src_arm_deg;
    out_report.dst_arm_angle_deg = dst_arm_deg;
    out_report.facing_delta_deg = facing_delta_deg;
    out_report.hip_scale = hip_scale;
    out_report.src_ecosystem = src_eco;
    out_report.dst_ecosystem = rig_ecosystem_;
    out_report.used_ik_mode = smart_retarget_.ik_mode;
    out_report.src_pose_label = has_src_arm ? rt_pose_label_from_arm_deg(src_arm_deg) : "Unknown";
    out_report.dst_pose_label = has_dst_arm ? rt_pose_label_from_arm_deg(dst_arm_deg) : "Unknown";
    out_report.source_label = source_label;
    return true;
}

i32 CharacterAnimator::import_animations_from_model(const renderer::ModelData& anim_model,
                                                    const std::string& source_label,
                                                    AnimSlot force_slot) {
    if (!has_model_ || anim_model.animations.empty()) {
        return 0;
    }

    const std::string file_stem = std::filesystem::path(source_label).stem().string();
    i32 imported_count = 0;
    SmartRetargetReport batch_report{};

    for (usize ci = 0; ci < anim_model.animations.size(); ++ci) {
        const renderer::AnimationData& src_anim = anim_model.animations[ci];
        CharacterAnimClip clip;
        if (!src_anim.name.empty() && src_anim.name != "mixamo.com" && src_anim.name != "Take 001" &&
            src_anim.name != "ArmatureAction") {
            clip.name = src_anim.name;
        } else {
            clip.name = anim_model.animations.size() == 1 ? file_stem
                                                          : (file_stem + "_" + std::to_string(ci));
        }
        clip.source_file = source_label;
        clip.source_clip_index = static_cast<i32>(ci);
        clip.duration = src_anim.duration;
        clip.retargeted = true;

        SmartRetargetReport rep{};
        if (!retarget_single_clip_world_space(anim_model.nodes, src_anim, source_label, clip.data, rep)) {
            continue;
        }
        clip.data.name = clip.name;
        clip.data.duration = src_anim.duration;
        clip.mapped_channels = static_cast<u32>(clip.data.channels.size());

        const i32 new_idx = static_cast<i32>(clips_.size());
        clips_.push_back(std::move(clip));
        if (recording_retarget_cache_) {
            RetargetSourceClip cache_entry;
            cache_entry.dst_clip_index = new_idx;
            cache_entry.src_nodes = anim_model.nodes;
            cache_entry.src_anim = src_anim;
            cache_entry.source_label = source_label;
            retarget_cache_.push_back(std::move(cache_entry));
        }
        auto_bind_clip_to_slot(new_idx, force_slot);
        batch_report = rep;
        ++imported_count;
    }

    if (imported_count > 0) {
        batch_report.clips_retargeted = static_cast<u32>(imported_count);
        last_retarget_report_ = std::move(batch_report);
    }

    return imported_count;
}

i32 CharacterAnimator::reapply_smart_retarget() {
    if (!has_model_ || retarget_cache_.empty()) return 0;
    i32 updated = 0;
    SmartRetargetReport last_rep{};
    for (const RetargetSourceClip& entry : retarget_cache_) {
        if (entry.dst_clip_index < 0 || static_cast<usize>(entry.dst_clip_index) >= clips_.size()) continue;
        renderer::AnimationData retargeted;
        SmartRetargetReport rep{};
        if (!retarget_single_clip_world_space(entry.src_nodes, entry.src_anim, entry.source_label, retargeted, rep)) {
            continue;
        }
        CharacterAnimClip& dst = clips_[static_cast<usize>(entry.dst_clip_index)];
        retargeted.name = dst.name;
        retargeted.duration = dst.duration;
        dst.data = std::move(retargeted);
        dst.mapped_channels = static_cast<u32>(dst.data.channels.size());
        dst.retargeted = true;
        last_rep = std::move(rep);
        ++updated;
    }
    if (updated > 0) {
        last_rep.clips_retargeted = static_cast<u32>(updated);
        last_retarget_report_ = std::move(last_rep);
        refresh_weapon_sockets();
    }
    return updated;
}

void CharacterAnimator::clear_animation_clips() {
    clips_.clear();
    retarget_cache_.clear();
    last_retarget_report_ = SmartRetargetReport{};
    armed_ = false;
    armed_request_ = -1;
    for (usize i = 0; i < kAnimSlotCount; ++i) {
        slots_[i] = AnimSlotBinding{};
        slots_[i].loop = anim_slot_loops_by_default(static_cast<AnimSlot>(i));
        unarmed_slots_[i] = slots_[i];
        armed_slots_[i] = AnimSlotBinding{};
        armed_slots_[i].loop = slots_[i].loop;
    }
    base_layers_.clear();
    upper_layer_active_ = false;
    slot_override_active_ = false;
    active_state_ = 0;
    state_time_ = 0.0f;
}

void CharacterAnimator::set_target_height(f32 h) {
    target_height_ = std::clamp(h, 0.4f, 4.0f);
    compute_normalization();
    refresh_weapon_sockets();
}

i32 CharacterAnimator::import_armed_clip(const std::filesystem::path& path, AnimSlot slot, f32 authored_speed_mps,
                                         bool loop, std::string* out_error) {
    if (slot == AnimSlot::Count) return -1;
    const usize before = clips_.size();
    suppress_auto_bind_ = true;
    const i32 n = import_animations_from_glb(path, AnimSlot::Count, out_error);
    suppress_auto_bind_ = false;
    if (!clips_.empty()) {
        last_retarget_report_.clips_retargeted = static_cast<u32>(clips_.size());
    }
    if (n <= 0 || clips_.size() <= before) return -1;
    const i32 ci = static_cast<i32>(before);
    AnimSlotBinding& b = armed_slots_[static_cast<usize>(slot)];
    b.clip_index = ci;
    b.loop = loop;
    b.authored_speed = std::max(0.0f, authored_speed_mps);
    b.lock_root_xz = true;
    b.play_rate = 1.0f;
    b.blend_in_sec = (slot == AnimSlot::Shoot) ? 0.025f : 0.18f;
    clips_[static_cast<usize>(ci)].armed = true;
    if (armed_) slots_[static_cast<usize>(slot)] = b; // live while armed
    return ci;
}

void CharacterAnimator::clear_armed_set() {
    if (armed_) apply_armed(false, 0.0f);
    for (usize i = 0; i < kAnimSlotCount; ++i) {
        armed_slots_[i] = AnimSlotBinding{};
        armed_slots_[i].loop = anim_slot_loops_by_default(static_cast<AnimSlot>(i));
    }
}

bool CharacterAnimator::has_armed_set() const noexcept {
    return armed_slots_[static_cast<usize>(AnimSlot::Idle)].clip_index >= 0;
}

void CharacterAnimator::set_armed(bool armed, f32 blend_sec) {
    if (turning_) { // the turn clip owns the body yaw: switch when it ends
        armed_request_ = armed ? 1 : 0;
        armed_request_blend_ = blend_sec;
        return;
    }
    armed_request_ = -1;
    apply_armed(armed, blend_sec);
}

void CharacterAnimator::apply_armed(bool armed, f32 blend_sec) {
    if (armed == armed_) return;
    if (armed && !has_armed_set()) return; // no pistol clips loaded: stay unarmed (slots untouched)
    armed_ = armed;
    sec_.aim_align_w = 0.0f;
    sec_.draw_wait_t = armed ? std::max(blend_sec * 0.85f, 0.18f) : 0.0f;
    if (armed) {
        unarmed_slots_ = slots_;
        for (usize i = 0; i < kAnimSlotCount; ++i) {
            if (armed_slots_[i].clip_index >= 0) {
                slots_[i] = armed_slots_[i];
            } else if (armed_owns_slot(static_cast<AnimSlot>(i))) {
                slots_[i].clip_index = -1;
            }
        }
    } else {
        slots_ = unarmed_slots_;
    }
    // Cross-fade the playing slot to its clip in the new set.
    if (!base_layers_.empty() && !slot_override_active_) {
        const ActiveLayer top = base_layers_.back();
        f32 spd = 1.0f;
        if (active_state_ >= 0 && static_cast<usize>(active_state_) < states_.size()) {
            spd = states_[static_cast<usize>(active_state_)].speed_scale;
        }
        push_base_layer(top.slot, std::max(0.0f, blend_sec), spd, top.loop);
        base_layers_.back().reverse = top.reverse;
        base_layers_.back().time = 0.0f;
    }
}

void CharacterAnimator::compute_normalization() {
    if (!has_model_) {
        norm_scale_ = 1.0f;
        norm_offset_ = {0.0f, 0.0f, 0.0f};
        norm_matrix_ = Mat4::identity();
        return;
    }
    // Measure the character exactly as it is drawn: the skinned rest pose with every node transform applied
    // (armature scale, Z-up -> Y-up rotation, ...). model_.bounds are raw vertex positions and miss those, which
    // left characters exported with a 0.01 armature scale (common for Mixamo FBX -> glTF) about 1 cm tall.
    Vec3 bmin = model_.bounds_min;
    Vec3 bmax = model_.bounds_max;
    if (!world_mats_.empty()) {
        Vec3 mn{1e30f, 1e30f, 1e30f};
        Vec3 mx{-1e30f, -1e30f, -1e30f};
        bool any = false;
        std::vector<renderer::Vertex> skinned;
        for (const renderer::ModelPrimitive& prim : model_.primitives) {
            renderer::skin_primitive(model_, prim, world_mats_, skinned);
            for (const renderer::Vertex& v : skinned) {
                mn = {std::min(mn.x, v.position.x), std::min(mn.y, v.position.y), std::min(mn.z, v.position.z)};
                mx = {std::max(mx.x, v.position.x), std::max(mx.y, v.position.y), std::max(mx.z, v.position.z)};
                any = true;
            }
        }
        if (any && (mx.y - mn.y) > 1e-7f) {
            bmin = mn;
            bmax = mx;
        }
    }
    const f32 h = bmax.y - bmin.y;
    norm_scale_ = (h > 1e-7f) ? (target_height_ / h) : 1.0f;
    const f32 cx = 0.5f * (bmin.x + bmax.x);
    const f32 cz = 0.5f * (bmin.z + bmax.z);
    norm_offset_ = {-cx * norm_scale_, -bmin.y * norm_scale_, -cz * norm_scale_};
    norm_matrix_ = math::translate(norm_offset_) * math::scale({norm_scale_, norm_scale_, norm_scale_});
}

void CharacterAnimator::rebuild_skeleton_maps() {
    joint_limit_rig_dirty_ = true;
    rt_build_humanoid_map(model_.nodes, model_.skins, rest_world_mats_, humanoid_map_, rig_ecosystem_);

    hips_parent_world_ = Mat4::identity();
    const i32 hips = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
    if (hips >= 0 && static_cast<usize>(hips) < model_.nodes.size()) {
        const i32 parent = model_.nodes[static_cast<usize>(hips)].parent;
        if (parent >= 0 && static_cast<usize>(parent) < rest_world_mats_.size()) {
            hips_parent_world_ = rest_world_mats_[static_cast<usize>(parent)];
        }
    }
    hips_parent_world_inv_ = math::inverse_affine(hips_parent_world_);
}

void CharacterAnimator::build_upper_body_mask() {
    upper_body_mask_.assign(model_.nodes.size(), 0u);
    head_mask_.assign(model_.nodes.size(), 0u);
    if (model_.nodes.empty()) return;

    auto mark_subtree = [&](i32 root_node, std::vector<u8>& mask) {
        if (root_node < 0 || static_cast<usize>(root_node) >= model_.nodes.size()) return;
        mask[static_cast<usize>(root_node)] = 1u;
        bool changed = true;
        while (changed) {
            changed = false;
            for (usize i = 0; i < model_.nodes.size(); ++i) {
                if (!mask[i]) {
                    const i32 p = model_.nodes[i].parent;
                    if (p >= 0 && static_cast<usize>(p) < mask.size() && mask[static_cast<usize>(p)]) {
                        mask[i] = 1u;
                        changed = true;
                    }
                }
            }
        }
    };

    const i32 spine = humanoid_map_[static_cast<usize>(HumanoidBone::Spine)];
    const i32 spine1 = humanoid_map_[static_cast<usize>(HumanoidBone::Spine1)];
    const i32 spine2 = humanoid_map_[static_cast<usize>(HumanoidBone::Spine2)];
    // Upper-body aiming starts at Spine1 (or Spine2), leaving lowest Spine with locomotion for natural pelvis/hip sway!
    mark_subtree(spine1 >= 0 ? spine1 : (spine2 >= 0 ? spine2 : spine), upper_body_mask_);

    const i32 head = humanoid_map_[static_cast<usize>(HumanoidBone::Head)];
    const i32 neck = humanoid_map_[static_cast<usize>(HumanoidBone::Neck)];
    mark_subtree(head >= 0 ? head : neck, head_mask_);
}

void CharacterAnimator::auto_create_default_sockets() {
    sockets_.clear();
    auto try_add = [&](const char* sock_name, HumanoidBone hb, Vec3 offset) {
        PawnSocket s;
        s.name = sock_name;
        s.resolved_node = humanoid_map_[static_cast<usize>(hb)];
        s.bone_name = (s.resolved_node >= 0) ? model_.nodes[static_cast<usize>(s.resolved_node)].name
                                             : std::string(to_string(hb));
        s.local_offset = offset;
        sockets_.push_back(std::move(s));
    };
    try_add("Head",        HumanoidBone::Head,      {0.0f, 0.08f, 0.05f});
    try_add("RightHand",   HumanoidBone::RightHand, {0.0f, 0.02f, 0.06f});
    try_add("LeftHand",    HumanoidBone::LeftHand,  {0.0f, 0.02f, 0.06f});
    try_add("BackWeapon",  HumanoidBone::Spine2,    {0.0f, 0.12f, -0.18f});
    try_add("LeftFoot",    HumanoidBone::LeftFoot,  {0.0f, 0.0f, 0.0f});
    try_add("RightFoot",   HumanoidBone::RightFoot, {0.0f, 0.0f, 0.0f});
    refresh_weapon_sockets();
}

void CharacterAnimator::refresh_weapon_sockets() {
    weapon_socket_report_ = WeaponSocketReport{};
    if (!has_model_ || rest_world_mats_.size() != model_.nodes.size()) return;
    const std::vector<Mat4>& rw = rest_world_mats_; // rest pose: sockets must not depend on the playing frame
    const f32 ns = norm_scale_ > 1e-9f ? norm_scale_ : 1.0f;

    // Detect canonical character frame (+X left, +Y up, +Z forward) in raw model space
    Quat q_char{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 char_up{0.0f, 1.0f, 0.0f};
    (void)rt_detect_char_frame(rw, humanoid_map_, q_char, char_up);
    const Vec3 char_left = rt_rot_vec(q_char, {1.0f, 0.0f, 0.0f});
    const Vec3 char_fwd  = rt_rot_vec(q_char, {0.0f, 0.0f, 1.0f});

    // Helper: ensure a 3x3 rotation matrix has det > 0 (guards against mirrored/negative-scale rigs!)
    auto safe_rot_part = [](const Mat4& m, f32& out_scale) {
        Mat4 r = rotation_part(m, out_scale);
        const Vec3 c0{r.m[0][0], r.m[0][1], r.m[0][2]};
        const Vec3 c1{r.m[1][0], r.m[1][1], r.m[1][2]};
        const Vec3 c2{r.m[2][0], r.m[2][1], r.m[2][2]};
        if (math::dot(math::cross(c0, c1), c2) < 0.0f) {
            r.m[2][0] = -c2.x; r.m[2][1] = -c2.y; r.m[2][2] = -c2.z;
        }
        return r;
    };

    // =========================================================================
    // LAYER 1: 3D ANATOMICAL HAND-FRAME AUTO-DISCOVERY (100% Local-Axis Invariant!)
    // Works on Mixamo, UE4/UE5, 3ds Max Biped/CAT, Maya, Blender Rigify, DAZ, CC, VRM & Custom rigs!
    // Derives exact world-space (f_knuckle, u_thumb, p_palm) directly from 3D joint positions.
    // =========================================================================
    const i32 hand = humanoid_map_[static_cast<usize>(HumanoidBone::RightHand)];
    if (hand >= 0 && static_cast<usize>(hand) < rw.size()) {
        const Mat4& W_hand = rw[static_cast<usize>(hand)];
        f32 hs = 1.0f;
        const Mat4 R_hand = safe_rot_part(W_hand, hs);
        const Vec3 p_hand = rt_mat_pos(W_hand);

        // Locate right-hand proximal finger joints across ALL naming ecosystems!
        i32 n_thumb = -1, n_index = -1, n_middle = -1, n_ring = -1, n_pinky = -1;
        for (usize i = 0; i < model_.nodes.size(); ++i) {
            if (BoneNameNormalizer::is_helper_or_ik_bone(model_.nodes[i].name)) continue;
            bool fl = false; int ff = -1, fp = -1;
            if (!BoneNameNormalizer::classify_finger(model_.nodes[i].name, fl, ff, fp)) continue;
            if (fl || fp != 0) continue; // right hand proximal knuckles only
            if (!rt_is_descendant(model_.nodes, static_cast<i32>(i), hand)) continue;
            if (ff == 0 && n_thumb  < 0) n_thumb  = static_cast<i32>(i);
            if (ff == 1 && n_index  < 0) n_index  = static_cast<i32>(i);
            if (ff == 2 && n_middle < 0) n_middle = static_cast<i32>(i);
            if (ff == 3 && n_ring   < 0) n_ring   = static_cast<i32>(i);
            if (ff == 4 && n_pinky  < 0) n_pinky  = static_cast<i32>(i);
        }

        // 1A. Wrist -> Knuckle forward axis (f_knuckle) & world-space hand length
        Vec3 f_knuckle{0.0f, 0.0f, 0.0f};
        f32 hand_len_world = 0.0f;
        std::string method = "Forearm Fallback";
        if (n_middle >= 0) {
            const Vec3 v = rt_mat_pos(rw[static_cast<usize>(n_middle)]) - p_hand;
            hand_len_world = math::length(v);
            if (hand_len_world > 1e-6f) {
                f_knuckle = v * (1.0f / hand_len_world);
                method = "Fingers (Middle)";
            }
        }
        if (hand_len_world < 1e-6f && (n_index >= 0 || n_ring >= 0)) {
            Vec3 avg{0.0f, 0.0f, 0.0f};
            int cnt = 0;
            if (n_index >= 0) { avg = avg + (rt_mat_pos(rw[static_cast<usize>(n_index)]) - p_hand); ++cnt; }
            if (n_ring  >= 0) { avg = avg + (rt_mat_pos(rw[static_cast<usize>(n_ring)])  - p_hand); ++cnt; }
            if (cnt > 0) {
                avg = avg * (1.0f / static_cast<f32>(cnt));
                hand_len_world = math::length(avg);
                if (hand_len_world > 1e-6f) {
                    f_knuckle = avg * (1.0f / hand_len_world);
                    method = "Fingers (Index/Ring)";
                }
            }
        }
        const i32 forearm = humanoid_map_[static_cast<usize>(HumanoidBone::RightLowerArm)];
        if (hand_len_world < 1e-6f && forearm >= 0 && static_cast<usize>(forearm) < rw.size()) {
            const Vec3 fa = p_hand - rt_mat_pos(rw[static_cast<usize>(forearm)]);
            const f32 fa_len = math::length(fa);
            if (fa_len > 1e-6f) {
                f_knuckle = fa * (1.0f / fa_len);
                hand_len_world = fa_len * 0.34f; // human wrist->knuckle ~34% of forearm
            }
        }
        if (hand_len_world < 1e-6f) {
            f_knuckle = char_left * -1.0f;
            hand_len_world = 0.095f / ns;
        }

        // 1B. Thumb / Slide-Top axis (u_thumb) perpendicular to f_knuckle
        Vec3 u_thumb{0.0f, 0.0f, 0.0f};
        bool have_u = false;
        const i32 u_hi = (n_index >= 0) ? n_index : n_middle;
        const i32 u_lo = (n_pinky >= 0) ? n_pinky : n_ring;
        if (u_hi >= 0 && u_lo >= 0 && u_hi != u_lo) {
            Vec3 across = rt_mat_pos(rw[static_cast<usize>(u_hi)]) - rt_mat_pos(rw[static_cast<usize>(u_lo)]);
            across = across - f_knuckle * math::dot(across, f_knuckle);
            if (math::length(across) > 1e-6f) {
                u_thumb = math::normalize(across);
                have_u = true;
                method = "Fingers (Index/Pinky)";
            }
        }
        if (!have_u && n_thumb >= 0) {
            Vec3 vt = rt_mat_pos(rw[static_cast<usize>(n_thumb)]) - p_hand;
            vt = vt - f_knuckle * math::dot(vt, f_knuckle);
            if (math::length(vt) > 1e-6f) {
                u_thumb = math::normalize(vt);
                have_u = true;
                method = "Fingers (Thumb)";
            }
        }
        if (have_u && n_thumb >= 0) {
            // Double-check sign against actual thumb position so mirrored fingers can't invert u_thumb!
            const Vec3 vt = rt_mat_pos(rw[static_cast<usize>(n_thumb)]) - p_hand;
            if (math::dot(u_thumb, vt) < -1e-6f) u_thumb = u_thumb * -1.0f;
        }
        if (!have_u) {
            // Zero-finger anatomical fallback: in T-Pose / A-Pose, thumb side faces character forward (+Z)
            Vec3 vf = char_fwd - f_knuckle * math::dot(char_fwd, f_knuckle);
            if (math::length(vf) < 1e-5f) vf = char_up - f_knuckle * math::dot(char_up, f_knuckle);
            u_thumb = math::length(vf) > 1e-6f ? math::normalize(vf) : Vec3{0.0f, 0.0f, 1.0f};
        }

        // 1C. Right-hand rule: Palm-Outward Normal = u_thumb x f_knuckle!
        Vec3 p_palm = math::cross(u_thumb, f_knuckle);
        if (math::length(p_palm) < 1e-6f) p_palm = char_up * -1.0f;
        else p_palm = math::normalize(p_palm);
        u_thumb = math::normalize(math::cross(f_knuckle, p_palm));

        // 1D. Construct exact canonical Weapon Basis G_world (+X = palm, +Y = slide top, +Z = barrel = knuckles + 5 deg)
        const f32 c5 = std::cos(math::radians(5.0f));
        const f32 s5 = std::sin(math::radians(5.0f));
        const Vec3 w_z = math::normalize(f_knuckle * c5 + u_thumb * s5);
        const Vec3 w_y = math::normalize(u_thumb - w_z * math::dot(u_thumb, w_z));
        const Vec3 w_x = math::normalize(math::cross(w_y, w_z)); // == p_palm

        Mat4 G_world = Mat4::identity();
        G_world.m[0][0] = w_x.x; G_world.m[0][1] = w_x.y; G_world.m[0][2] = w_x.z;
        G_world.m[1][0] = w_y.x; G_world.m[1][1] = w_y.y; G_world.m[1][2] = w_y.z;
        G_world.m[2][0] = w_z.x; G_world.m[2][1] = w_z.y; G_world.m[2][2] = w_z.z;

        const Vec3 p_grip_world = p_hand + f_knuckle * (0.80f * hand_len_world)
                                         + p_palm    * (0.32f * hand_len_world)
                                         - u_thumb   * (0.05f * hand_len_world);

        const Mat4 inv_W_hand = math::inverse_affine(W_hand);
        const Mat4 local_rot = transpose3(R_hand) * G_world;

        PawnSocket s;
        s.name = "WeaponR";
        s.resolved_node = hand;
        s.bone_name = model_.nodes[static_cast<usize>(hand)].name;
        s.local_offset = math::transform_point(inv_W_hand, p_grip_world);
        s.local_rotation_deg = rotation_to_euler_deg(local_rot);
        const f32 inv = 1.0f / (ns * std::max(hs, 1e-6f));
        s.local_scale = {inv, inv, inv};

        weapon_socket_report_.valid = true;
        weapon_socket_report_.hand_length_m = hand_len_world * ns;
        weapon_socket_report_.hand_method = method;

        // =========================================================================
        // LAYER 2: LIVE ARMED-POSE SELF-VERIFICATION & AUTO-CORRECTION
        // Samples frame 0 of the armed Idle clip and verifies the barrel ACTUALLY points forward
        // and the slide top ACTUALLY points upward! If a non-standard/twisted rig still misaligns the
        // gun (sideways, backwards into forearm, or upside-down), solves the exact socket directly
        // from the live armed stance so ANY character holds ANY weapon cleanly!
        // =========================================================================
        const i32 armed_idle_ci = armed_slots_[static_cast<usize>(AnimSlot::Idle)].clip_index;
        if (armed_idle_ci >= 0 && static_cast<usize>(armed_idle_ci) < clips_.size()) {
            auto a_pose = rest_pose_;
            renderer::sample_clip(clips_[static_cast<usize>(armed_idle_ci)].data, 0.0f, a_pose);
            std::vector<Mat4> a_world;
            renderer::node_world_matrices(model_, a_pose, a_world);

            if (static_cast<usize>(hand) < a_world.size()) {
                const Mat4 W_h_draw = norm_matrix_ * a_world[static_cast<usize>(hand)];
                const Mat4 local_m = math::translate(s.local_offset) *
                                     math::to_mat4(euler_deg_to_quat(s.local_rotation_deg)) *
                                     math::scale(s.local_scale);
                const Mat4 W_gun = W_h_draw * local_m;
                f32 gs_unused = 1.0f;
                const Mat4 R_gun = safe_rot_part(W_gun, gs_unused);
                const Vec3 cur_up{R_gun.m[1][0], R_gun.m[1][1], R_gun.m[1][2]};
                const Vec3 cur_barrel{R_gun.m[2][0], R_gun.m[2][1], R_gun.m[2][2]};
                const Vec3 draw_fwd{0.0f, 0.0f, 1.0f};
                const Vec3 draw_up{0.0f, 1.0f, 0.0f};

                weapon_socket_report_.barrel_forward_dot = math::dot(cur_barrel, draw_fwd);
                weapon_socket_report_.slide_up_dot = math::dot(cur_up, draw_up);

                // Trigger Layer 2 Auto-Correction if barrel isn't pointing forward OR slide is flipped/sideways!
                if (weapon_socket_report_.barrel_forward_dot < 0.50f ||
                    weapon_socket_report_.slide_up_dot < 0.45f) {
                    const Vec3 rh_d = rt_mat_pos(W_h_draw);
                    Vec3 aim_dir = draw_fwd;
                    // Blend slightly with forearm->hand direction if it already aims forward
                    if (forearm >= 0 && static_cast<usize>(forearm) < a_world.size()) {
                        const Vec3 fa_d = rh_d - rt_mat_pos(norm_matrix_ * a_world[static_cast<usize>(forearm)]);
                        if (math::length(fa_d) > 1e-4f) {
                            const Vec3 fn = math::normalize(fa_d);
                            if (fn.z > 0.35f) {
                                aim_dir = math::normalize(draw_fwd * 0.72f + Vec3{fn.x * 0.35f, std::clamp(fn.y, -0.15f, 0.15f), fn.z} * 0.28f);
                            }
                        }
                    }
                    const Vec3 target_y = math::normalize(draw_up - aim_dir * math::dot(draw_up, aim_dir));
                    const Vec3 target_x = math::normalize(math::cross(target_y, aim_dir));

                    Mat4 G_draw = Mat4::identity();
                    G_draw.m[0][0] = target_x.x; G_draw.m[0][1] = target_x.y; G_draw.m[0][2] = target_x.z;
                    G_draw.m[1][0] = target_y.x; G_draw.m[1][1] = target_y.y; G_draw.m[1][2] = target_y.z;
                    G_draw.m[2][0] = aim_dir.x;  G_draw.m[2][1] = aim_dir.y;  G_draw.m[2][2] = aim_dir.z;

                    const f32 hl_m = std::clamp(weapon_socket_report_.hand_length_m, 0.07f, 0.14f);
                    Vec3 grip_d = rh_d + aim_dir * (0.62f * hl_m) + target_x * (0.18f * hl_m);
                    // If LeftHand is nearby (two-handed pistol/rifle grip), pull grip gently toward palm midpoint!
                    const i32 lhand = humanoid_map_[static_cast<usize>(HumanoidBone::LeftHand)];
                    if (lhand >= 0 && static_cast<usize>(lhand) < a_world.size()) {
                        const Vec3 lh_d = rt_mat_pos(norm_matrix_ * a_world[static_cast<usize>(lhand)]);
                        const f32 hdist = math::length(lh_d - rh_d);
                        if (hdist > 0.01f && hdist < 0.32f) {
                            const Vec3 mid = (rh_d + lh_d) * 0.5f + aim_dir * (0.45f * hl_m);
                            grip_d = grip_d * 0.55f + mid * 0.45f;
                        }
                    }

                    f32 hds = 1.0f;
                    const Mat4 R_h_draw = safe_rot_part(W_h_draw, hds);
                    const Mat4 local_rot_corr = transpose3(R_h_draw) * G_draw;
                    s.local_offset = math::transform_point(math::inverse_affine(W_h_draw), grip_d);
                    s.local_rotation_deg = rotation_to_euler_deg(local_rot_corr);

                    weapon_socket_report_.armed_pose_corrected = true;
                    weapon_socket_report_.barrel_forward_dot = math::dot(aim_dir, draw_fwd);
                    weapon_socket_report_.slide_up_dot = math::dot(target_y, draw_up);
                    weapon_socket_report_.hand_method = "Armed-Pose Auto-Solve";
                }
            }
        }

        add_or_update_socket(s);
    }

    // Holstered pistol on the outside of the right thigh: barrel down, top of the slide forward, grip back.
    // Uses detected character basis (char_left, char_up, char_fwd) so Z-up / -Z-facing rigs work identically!
    const i32 leg = humanoid_map_[static_cast<usize>(HumanoidBone::RightUpperLeg)];
    if (leg >= 0 && static_cast<usize>(leg) < rw.size()) {
        const Mat4& w = rw[static_cast<usize>(leg)];
        f32 ls = 1.0f;
        const Mat4 rl = safe_rot_part(w, ls);
        // Weapon space: +X = char_left, +Y = char_fwd (slide forward), +Z = -char_up (barrel down)
        Mat4 g = Mat4::identity();
        g.m[0][0] = char_left.x;  g.m[0][1] = char_left.y;  g.m[0][2] = char_left.z;
        g.m[1][0] = char_fwd.x;   g.m[1][1] = char_fwd.y;   g.m[1][2] = char_fwd.z;
        g.m[2][0] = -char_up.x;   g.m[2][1] = -char_up.y;   g.m[2][2] = -char_up.z;
        const Mat4 local_rot = transpose3(rl) * g;
        const Vec3 leg_pos = rt_mat_pos(w);
        const Vec3 want = leg_pos + (char_left * -0.095f + char_up * -0.22f + char_fwd * -0.06f) * (1.0f / ns);
        PawnSocket s;
        s.name = "HolsterR";
        s.resolved_node = leg;
        s.bone_name = model_.nodes[static_cast<usize>(leg)].name;
        s.local_offset = math::transform_point(math::inverse_affine(w), want);
        s.local_rotation_deg = rotation_to_euler_deg(local_rot);
        const f32 inv = 1.0f / (ns * std::max(ls, 1e-6f));
        s.local_scale = {inv, inv, inv};
        add_or_update_socket(s);
    }
}

// ============================================================================
// LAYER 3: UNIVERSAL 3D WEAPON GEOMETRY ANALYZER (PCA + Grip Cluster + Muzzle)
// Auto-aligns ANY custom weapon .glb/.gltf/.fbx (pistol, rifle, SMG, shotgun, sword)
// regardless of export axis (+X/-X/+Y/-Y/+Z/-Z/diagonal), origin offset, or cm/mm scale!
// ============================================================================
WeaponMeshAnalysis analyze_weapon_mesh(const renderer::ModelData& weapon_model) {
    WeaponMeshAnalysis res{};
    if (weapon_model.primitives.empty()) return res;

    // 1. Gather all 3D vertices in root model space
    std::vector<Vec3> pts;
    usize total_v = 0;
    for (const auto& p : weapon_model.primitives) total_v += p.mesh.vertices.size();
    if (total_v < 3) return res;
    pts.reserve(total_v);

    Vec3 bmin{1e30f, 1e30f, 1e30f}, bmax{-1e30f, -1e30f, -1e30f};
    Vec3 sum{0.0f, 0.0f, 0.0f};
    for (const renderer::ModelPrimitive& prim : weapon_model.primitives) {
        for (const renderer::Vertex& v : prim.mesh.vertices) {
            const Vec3 p = math::transform_point(prim.transform, v.position);
            pts.push_back(p);
            bmin = {std::min(bmin.x, p.x), std::min(bmin.y, p.y), std::min(bmin.z, p.z)};
            bmax = {std::max(bmax.x, p.x), std::max(bmax.y, p.y), std::max(bmax.z, p.z)};
            sum = sum + p;
        }
    }
    const Vec3 mu = sum * (1.0f / static_cast<f32>(pts.size()));
    const Vec3 ext = bmax - bmin;
    const f32 raw_max = std::max({ext.x, ext.y, ext.z});
    if (raw_max < 1e-6f) return res;

    // Fast-path check: already canonical NOVA weapon (grip near origin, +Z barrel, +Y top, real meters)?
    const f32 cx = 0.5f * (bmin.x + bmax.x);
    if (ext.z >= ext.y * 0.85f && ext.z >= ext.x * 1.4f && ext.y >= ext.x * 1.15f &&
        raw_max >= 0.12f && raw_max <= 1.65f &&
        bmin.z <= 0.06f && bmax.z >= 0.09f && bmin.y <= 0.06f && bmax.y >= 0.05f &&
        std::abs(cx) <= 0.06f) {
        // Estimate exact front barrel muzzle tip from frontmost upper vertices
        f32 m_y_sum = 0.0f;
        int m_cnt = 0;
        const f32 z_cut = bmax.z - ext.z * 0.12f;
        const f32 y_mid = 0.5f * (bmin.y + bmax.y);
        for (const Vec3& p : pts) {
            if (p.z >= z_cut && p.y >= y_mid) { m_y_sum += p.y; ++m_cnt; }
        }
        const f32 muzzle_y = m_cnt > 0 ? (m_y_sum / static_cast<f32>(m_cnt)) : (bmin.y + ext.y * 0.72f);
        res.valid = true;
        res.already_canonical = true;
        res.align_matrix = Mat4::identity();
        res.muzzle_canonical = {0.0f, muzzle_y, bmax.z};
        res.length_m = ext.z;
        res.scale_applied = 1.0f;
        const f32 ar = ext.z / std::max(ext.y, 1e-4f);
        res.weapon_class = (ar < 2.2f) ? "Pistol" : ((ar < 5.5f) ? "Rifle / Long Gun" : "Melee / Blade");
        res.method = "Canonical (Already Aligned)";
        return res;
    }

    // 2. Compute 3x3 Covariance Matrix -> Symmetric Jacobi Eigenvectors (Principal Axes)
    f32 C[3][3] = {{0,0,0}, {0,0,0}, {0,0,0}};
    const f32 inv_n = 1.0f / static_cast<f32>(pts.size());
    for (const Vec3& p : pts) {
        const f32 d[3] = {p.x - mu.x, p.y - mu.y, p.z - mu.z};
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                C[r][c] += d[r] * d[c] * inv_n;
    }
    f32 V[3][3] = {{1,0,0}, {0,1,0}, {0,0,1}};
    for (int iter = 0; iter < 18; ++iter) {
        int p = 0, q = 1;
        f32 max_off = std::abs(C[0][1]);
        if (std::abs(C[0][2]) > max_off) { max_off = std::abs(C[0][2]); p = 0; q = 2; }
        if (std::abs(C[1][2]) > max_off) { max_off = std::abs(C[1][2]); p = 1; q = 2; }
        if (max_off < 1e-9f) break;
        const f32 tau = (C[q][q] - C[p][p]) / (2.0f * C[p][q]);
        const f32 t = (tau >= 0.0f) ? (1.0f / (tau + std::sqrt(1.0f + tau * tau)))
                                    : (-1.0f / (-tau + std::sqrt(1.0f + tau * tau)));
        const f32 cs = 1.0f / std::sqrt(1.0f + t * t);
        const f32 sn = t * cs;
        const f32 app = C[p][p], aqq = C[q][q], apq = C[p][q];
        C[p][p] = cs * cs * app - 2.0f * sn * cs * apq + sn * sn * aqq;
        C[q][q] = sn * sn * app + 2.0f * sn * cs * apq + cs * cs * aqq;
        C[p][q] = C[q][p] = 0.0f;
        for (int r = 0; r < 3; ++r) {
            if (r == p || r == q) continue;
            const f32 arp = C[r][p], arq = C[r][q];
            C[r][p] = C[p][r] = cs * arp - sn * arq;
            C[r][q] = C[q][r] = sn * arp + cs * arq;
        }
        for (int r = 0; r < 3; ++r) {
            const f32 vrp = V[r][p], vrq = V[r][q];
            V[r][p] = cs * vrp - sn * vrq;
            V[r][q] = sn * vrp + cs * vrq;
        }
    }

    int ord[3] = {0, 1, 2};
    if (C[ord[1]][ord[1]] > C[ord[0]][ord[0]]) std::swap(ord[0], ord[1]);
    if (C[ord[2]][ord[2]] > C[ord[1]][ord[1]]) std::swap(ord[1], ord[2]);
    if (C[ord[1]][ord[1]] > C[ord[0]][ord[0]]) std::swap(ord[0], ord[1]);

    Vec3 e_len = math::normalize(Vec3{V[0][ord[0]], V[1][ord[0]], V[2][ord[0]]});
    Vec3 e_up  = math::normalize(Vec3{V[0][ord[1]], V[1][ord[1]], V[2][ord[1]]});
    Vec3 e_side = math::normalize(math::cross(e_up, e_len));
    std::string method = "3D PCA + Grip Cluster";

    // Compare AABB volume vs PCA OBB volume: for L-shaped axis-aligned pistols/rifles, snapping to
    // exact cardinal axes eliminates the ~12 deg diagonal grip tilt of raw covariance PCA!
    f32 p_mn[3] = {1e30f, 1e30f, 1e30f}, p_mx[3] = {-1e30f, -1e30f, -1e30f};
    for (const Vec3& p : pts) {
        const f32 v0 = math::dot(p, e_len), v1 = math::dot(p, e_up), v2 = math::dot(p, e_side);
        p_mn[0] = std::min(p_mn[0], v0); p_mx[0] = std::max(p_mx[0], v0);
        p_mn[1] = std::min(p_mn[1], v1); p_mx[1] = std::max(p_mx[1], v1);
        p_mn[2] = std::min(p_mn[2], v2); p_mx[2] = std::max(p_mx[2], v2);
    }
    const f32 pca_vol = std::max(1e-12f, (p_mx[0] - p_mn[0]) * (p_mx[1] - p_mn[1]) * (p_mx[2] - p_mn[2]));
    const f32 aabb_vol = std::max(1e-12f, ext.x * ext.y * ext.z);
    if (aabb_vol <= pca_vol * 1.28f) {
        const Vec3 card[3] = {{1,0,0}, {0,1,0}, {0,0,1}};
        const f32 cext[3] = {ext.x, ext.y, ext.z};
        int co[3] = {0, 1, 2};
        if (cext[co[1]] > cext[co[0]]) std::swap(co[0], co[1]);
        if (cext[co[2]] > cext[co[1]]) std::swap(co[1], co[2]);
        if (cext[co[1]] > cext[co[0]]) std::swap(co[0], co[1]);
        e_len = card[co[0]];
        e_up  = card[co[1]];
        e_side = math::cross(e_up, e_len);
        method = "Cardinal + Grip Asymmetry";
    }

    // 3. Disambiguate UP (+e_up = slide/barrel top vs -e_up = grip bottom):
    //    The upper half (slide/barrel) spans MORE length along e_len than the lower half (grip)!
    auto proj_bounds = [&](const Vec3& ax, f32& mn, f32& mx) {
        mn = 1e30f; mx = -1e30f;
        for (const Vec3& p : pts) {
            const f32 v = math::dot(p, ax);
            mn = std::min(mn, v); mx = std::max(mx, v);
        }
    };
    f32 min_L = 0, max_L = 0, min_U = 0, max_U = 0, min_S = 0, max_S = 0;
    proj_bounds(e_len, min_L, max_L);
    proj_bounds(e_up,  min_U, max_U);
    const f32 mid_U = 0.5f * (min_U + max_U);
    f32 hi_mnL = 1e30f, hi_mxL = -1e30f, lo_mnL = 1e30f, lo_mxL = -1e30f;
    for (const Vec3& p : pts) {
        const f32 l = math::dot(p, e_len);
        const f32 u = math::dot(p, e_up);
        if (u >= mid_U) { hi_mnL = std::min(hi_mnL, l); hi_mxL = std::max(hi_mxL, l); }
        else            { lo_mnL = std::min(lo_mnL, l); lo_mxL = std::max(lo_mxL, l); }
    }
    const f32 span_hi = (hi_mxL > hi_mnL) ? (hi_mxL - hi_mnL) : 0.0f;
    const f32 span_lo = (lo_mxL > lo_mnL) ? (lo_mxL - lo_mnL) : 0.0f;
    if (span_lo > span_hi * 1.03f) {
        e_up = e_up * -1.0f;
        proj_bounds(e_up, min_U, max_U);
    }

    // 4. Disambiguate BARREL FORWARD (+e_len = muzzle vs -e_len = rear grip/stock):
    //    The bottom grip cluster sits toward the REAR (-e_len)!
    const f32 L_raw = std::max(max_L - min_L, 1e-6f);
    const f32 U_raw = std::max(max_U - min_U, 1e-6f);
    const f32 grip_u_cut = min_U + U_raw * 0.40f;
    f32 grip_l_sum = 0.0f;
    int grip_l_cnt = 0;
    for (const Vec3& p : pts) {
        if (math::dot(p, e_up) <= grip_u_cut) {
            grip_l_sum += math::dot(p, e_len);
            ++grip_l_cnt;
        }
    }
    const f32 mid_L = 0.5f * (min_L + max_L);
    if (grip_l_cnt > 0 && (grip_l_sum / static_cast<f32>(grip_l_cnt)) > mid_L) {
        e_len = e_len * -1.0f;
        proj_bounds(e_len, min_L, max_L);
    }

    // Enforce right-handed canonical weapon basis (+X = side, +Y = up, +Z = barrel)
    e_side = math::normalize(math::cross(e_up, e_len));
    e_up = math::normalize(math::cross(e_len, e_side));
    proj_bounds(e_side, min_S, max_S);

    // 5. Auto-classify weapon & normalize non-meter export scales (cm / mm / tiny)
    const f32 ar = L_raw / std::max(U_raw, 1e-4f);
    f32 target_m = 0.24f;
    if (ar < 2.2f) {
        res.weapon_class = "Pistol";
        target_m = 0.23f;
    } else if (ar < 5.5f) {
        res.weapon_class = "Rifle / Long Gun";
        target_m = 0.78f;
    } else {
        res.weapon_class = "Melee / Blade";
        target_m = 0.85f;
    }
    f32 sc = 1.0f;
    if (L_raw > 1.85f || L_raw < 0.08f) {
        sc = target_m / L_raw;
    }

    // 6. Locate Grip Pivot (bottom 38% of height, rear 48% of length) & Muzzle Tip (front 10%, upper half)
    const f32 g_u_max = min_U + U_raw * 0.38f;
    const f32 g_l_max = min_L + L_raw * 0.48f;
    f32 gl_sum = 0.0f, gu_sum = 0.0f;
    int g_cnt = 0;
    const f32 m_l_min = max_L - L_raw * 0.12f;
    const f32 m_u_min = min_U + U_raw * 0.50f;
    f32 mu_sum = 0.0f;
    int m_cnt = 0;
    for (const Vec3& p : pts) {
        const f32 l = math::dot(p, e_len);
        const f32 u = math::dot(p, e_up);
        if (u <= g_u_max && l <= g_l_max) { gl_sum += l; gu_sum += u; ++g_cnt; }
        if (l >= m_l_min && u >= m_u_min) { mu_sum += u; ++m_cnt; }
    }
    const f32 grip_s = 0.5f * (min_S + max_S);
    const f32 grip_u = g_cnt > 0 ? (gu_sum / static_cast<f32>(g_cnt)) : (min_U + U_raw * 0.22f);
    const f32 grip_l = g_cnt > 0 ? (gl_sum / static_cast<f32>(g_cnt)) : (min_L + L_raw * 0.20f);
    const f32 muz_u  = m_cnt > 0 ? (mu_sum / static_cast<f32>(m_cnt)) : (min_U + U_raw * 0.78f);

    // Rotation matrix R maps raw space -> canonical (+X=e_side, +Y=e_up, +Z=e_len)
    Mat4 R = Mat4::identity();
    R.m[0][0] = e_side.x; R.m[1][0] = e_side.y; R.m[2][0] = e_side.z;
    R.m[0][1] = e_up.x;   R.m[1][1] = e_up.y;   R.m[2][1] = e_up.z;
    R.m[0][2] = e_len.x;  R.m[1][2] = e_len.y;  R.m[2][2] = e_len.z;

    const Vec3 grip_rot{grip_s, grip_u, grip_l};
    res.align_matrix = math::scale({sc, sc, sc}) * math::translate(grip_rot * -1.0f) * R;
    res.muzzle_canonical = {0.0f, (muz_u - grip_u) * sc, (max_L - grip_l) * sc};
    res.length_m = L_raw * sc;
    res.scale_applied = sc;
    res.valid = true;
    res.already_canonical = false;
    res.method = method;
    return res;
}

void CharacterAnimator::auto_bind_clip_to_slot(i32 clip_index, AnimSlot force_slot) {
    if (suppress_auto_bind_) return;
    if (clip_index < 0 || static_cast<usize>(clip_index) >= clips_.size()) return;
    AnimSlot target = (force_slot != AnimSlot::Count)
                          ? force_slot
                          : BoneNameNormalizer::guess_slot_from_clip_name(clips_[static_cast<usize>(clip_index)].name);
    if (target == AnimSlot::Custom0 && force_slot == AnimSlot::Count) {
        // Put extra unmatched clips into free Custom0..Custom3 slots
        for (u8 c = static_cast<u8>(AnimSlot::Custom0); c <= static_cast<u8>(AnimSlot::Custom3); ++c) {
            if (slots_[c].clip_index < 0) {
                target = static_cast<AnimSlot>(c);
                break;
            }
        }
    }
    AnimSlotBinding& b = slots_[static_cast<usize>(target)];
    if (force_slot != AnimSlot::Count || b.clip_index < 0) {
        b.clip_index = clip_index;
        b.loop = anim_slot_loops_by_default(target);
    }
}

void CharacterAnimator::build_default_state_machine() {
    states_.clear();
    transitions_.clear();

    auto add_st = [&](const char* name, AnimSlot slot, Vec2 pos, f32 ref_spd, bool scale_v, bool loop, bool steps) {
        AnimStateNode s;
        s.name = name;
        s.slot = slot;
        s.graph_pos = pos;
        s.reference_speed = ref_spd;
        s.scale_by_velocity = scale_v;
        s.loop = loop;
        s.emit_footsteps = steps;
        const i32 idx = static_cast<i32>(states_.size());
        states_.push_back(std::move(s));
        return idx;
    };

    // Clean 3-tier orthogonal grid layout (zero spaghetti crossings; Entry -> Idle hub on left-center):
    //   Row 0 (y=40):  Walk -> Run -> Sprint
    //   Row 1 (y=220): Idle -> Pistol_Fire -> Jump -> Fall
    //   Row 2 (y=400): Crouch_Idle -> Crouch_Walk -> Slide -> Land
    const i32 st_idle   = add_st("Idle",        AnimSlot::Idle,       { 80.0f, 220.0f}, 0.0f, false, true,  false);
    const i32 st_walk   = add_st("Walk",        AnimSlot::Walk,       {340.0f,  40.0f}, 3.6f, true,  true,  true);
    const i32 st_run    = add_st("Run",         AnimSlot::Run,        {620.0f,  40.0f}, 5.4f, true,  true,  true);
    const i32 st_sprint = add_st("Sprint",      AnimSlot::Sprint,     {900.0f,  40.0f}, 7.4f, true,  true,  true);
    const i32 st_crouch = add_st("Crouch_Idle", AnimSlot::CrouchIdle, { 80.0f, 400.0f}, 0.0f, false, true,  false);
    const i32 st_cwalk  = add_st("Crouch_Walk", AnimSlot::CrouchWalk, {360.0f, 400.0f}, 2.1f, true,  true,  true);
    const i32 st_slide  = add_st("Slide",       AnimSlot::Slide,      {640.0f, 400.0f}, 8.0f, false, false, false);
    const i32 st_jump   = add_st("Jump",        AnimSlot::JumpStart,  {620.0f, 220.0f}, 0.0f, false, false, false);
    const i32 st_fall   = add_st("Fall",        AnimSlot::Fall,       {900.0f, 220.0f}, 0.0f, false, true,  false);
    const i32 st_land   = add_st("Land",        AnimSlot::Land,       {900.0f, 400.0f}, 0.0f, false, false, false);
    const i32 st_shoot  = add_st("Pistol_Fire", AnimSlot::Shoot,      {360.0f, 220.0f}, 0.0f, false, false, false);

    auto add_tr = [&](i32 from, i32 to, AnimConditionKind cond, f32 thresh, f32 blend, i32 prio = 0, bool neg = false) {
        AnimTransitionRule r;
        r.from_state = from;
        r.to_state = to;
        r.condition = cond;
        r.threshold = thresh;
        r.blend_duration = blend;
        r.priority = prio;
        r.negate = neg;
        transitions_.push_back(r);
    };

    // Locomotion ladder: Idle <-> Walk <-> Run <-> Sprint
    add_tr(st_idle,   st_walk,   AnimConditionKind::SpeedGreater, 0.25f, 0.16f, 2);
    add_tr(st_walk,   st_idle,   AnimConditionKind::SpeedLess,    0.20f, 0.18f, 2);
    add_tr(st_walk,   st_run,    AnimConditionKind::SpeedGreater, 4.30f, 0.16f, 3);
    add_tr(st_run,    st_walk,   AnimConditionKind::SpeedLess,    3.90f, 0.16f, 2);
    add_tr(st_run,    st_sprint, AnimConditionKind::IsSprinting,  0.0f,  0.14f, 4);
    add_tr(st_walk,   st_sprint, AnimConditionKind::IsSprinting,  0.0f,  0.14f, 4);
    add_tr(st_sprint, st_run,    AnimConditionKind::IsSprinting,  0.0f,  0.18f, 2, true);
    add_tr(st_sprint, st_idle,   AnimConditionKind::SpeedLess,    0.25f, 0.20f, 3);

    // Crouch & Slide
    add_tr(st_idle,   st_crouch, AnimConditionKind::IsCrouching,  0.0f,  0.16f, 5);
    add_tr(st_walk,   st_cwalk,  AnimConditionKind::IsCrouching,  0.0f,  0.16f, 5);
    add_tr(st_crouch, st_cwalk,  AnimConditionKind::SpeedGreater, 0.20f, 0.15f, 2);
    add_tr(st_cwalk,  st_crouch, AnimConditionKind::SpeedLess,    0.15f, 0.15f, 2);
    add_tr(st_crouch, st_idle,   AnimConditionKind::IsCrouching,  0.0f,  0.16f, 5, true);
    add_tr(st_cwalk,  st_walk,   AnimConditionKind::IsCrouching,  0.0f,  0.16f, 5, true);
    add_tr(-1,        st_slide,  AnimConditionKind::IsSliding,    0.0f,  0.10f, 8);
    add_tr(st_slide,  st_crouch, AnimConditionKind::IsSliding,    0.0f,  0.18f, 6, true);

    // Airborne / Jump / Fall / Land
    add_tr(st_idle,   st_jump,   AnimConditionKind::IsAirborne,   0.0f,  0.10f, 7);
    add_tr(st_walk,   st_jump,   AnimConditionKind::IsAirborne,   0.0f,  0.10f, 7);
    add_tr(st_run,    st_jump,   AnimConditionKind::IsAirborne,   0.0f,  0.10f, 7);
    add_tr(st_sprint, st_jump,   AnimConditionKind::IsAirborne,   0.0f,  0.10f, 7);
    add_tr(st_jump,   st_fall,   AnimConditionKind::StateFinished,0.0f,  0.15f, 4);
    add_tr(st_jump,   st_land,   AnimConditionKind::IsGrounded,   0.0f,  0.08f, 8);
    add_tr(st_fall,   st_land,   AnimConditionKind::IsGrounded,   0.0f,  0.08f, 8);
    add_tr(st_land,   st_idle,   AnimConditionKind::StateFinished,0.0f,  0.16f, 3);
    add_tr(st_land,   st_walk,   AnimConditionKind::SpeedGreater, 0.60f, 0.14f, 4);

    // Pistol Fire / Recoil state (uses baked Pistol_Fire_Recoil clip when standing; moving shots layer on upper body!)
    add_tr(st_idle,   st_shoot,  AnimConditionKind::IsFiring,      0.0f,  0.025f, 9);
    add_tr(st_shoot,  st_idle,   AnimConditionKind::StateFinished, 0.0f,  0.08f,  3);
    add_tr(st_shoot,  st_walk,   AnimConditionKind::SpeedGreater,  0.25f, 0.08f,  5);
    add_tr(st_shoot,  st_jump,   AnimConditionKind::IsAirborne,    0.0f,  0.08f,  8);
    add_tr(st_shoot,  st_crouch, AnimConditionKind::IsCrouching,   0.0f,  0.10f,  6);
}

void CharacterAnimator::bind_slot(AnimSlot slot, i32 clip_index, f32 play_rate, f32 blend_in) {
    AnimSlotBinding& b = slots_[static_cast<usize>(slot)];
    b.clip_index = (clip_index >= 0 && static_cast<usize>(clip_index) < clips_.size()) ? clip_index : -1;
    b.play_rate = std::clamp(play_rate, 0.1f, 4.0f);
    b.blend_in_sec = std::clamp(blend_in, 0.0f, 1.5f);
}

void CharacterAnimator::push_base_layer(AnimSlot slot, f32 blend_in, f32 speed, bool loop) {
    const AnimSlotBinding& b = slots_[static_cast<usize>(slot)];
    i32 ci = b.clip_index;
    // Smart fallback chain: Sprint -> Run -> Walk -> Idle
    if (ci < 0 && slot == AnimSlot::Sprint) ci = slots_[static_cast<usize>(AnimSlot::Run)].clip_index;
    if (ci < 0 && (slot == AnimSlot::Sprint || slot == AnimSlot::Run)) ci = slots_[static_cast<usize>(AnimSlot::Walk)].clip_index;
    if (ci < 0 && slot == AnimSlot::CrouchWalk) ci = slots_[static_cast<usize>(AnimSlot::Walk)].clip_index;
    if (ci < 0 && slot == AnimSlot::Fall) ci = slots_[static_cast<usize>(AnimSlot::JumpStart)].clip_index;
    if (ci < 0 && slot == AnimSlot::RunLeft) ci = slots_[static_cast<usize>(AnimSlot::StrafeLeft)].clip_index;
    if (ci < 0 && slot == AnimSlot::RunRight) ci = slots_[static_cast<usize>(AnimSlot::StrafeRight)].clip_index;
    if (ci < 0 && slot == AnimSlot::RunBack) ci = slots_[static_cast<usize>(AnimSlot::WalkBack)].clip_index;
    if (ci < 0) ci = slots_[static_cast<usize>(AnimSlot::Idle)].clip_index;

    ActiveLayer layer;
    layer.clip_index = ci;
    layer.slot = slot;
    layer.time = 0.0f;
    layer.speed = std::max(0.05f, speed * b.play_rate);
    layer.loop = loop;
    layer.lock_root_xz = b.lock_root_xz;
    const f32 fade = blend_in >= 0.0f ? blend_in : b.blend_in_sec;
    layer.weight = (fade > 0.005f && !base_layers_.empty()) ? 0.0f : 1.0f;
    layer.fade_rate = fade > 0.005f ? (1.0f / fade) : 0.0f;
    base_layers_.push_back(layer);
    if (base_layers_.size() > 5) {
        base_layers_.erase(base_layers_.begin());
    }
}

void CharacterAnimator::trigger_slot_override(AnimSlot slot, f32 blend_in, f32 play_rate) {
    const AnimSlotBinding& b = slots_[static_cast<usize>(slot)];
    push_base_layer(slot, blend_in, play_rate, b.loop);
    slot_override_active_ = true;
    const i32 ci = base_layers_.empty() ? -1 : base_layers_.back().clip_index;
    slot_override_timer_ = (ci >= 0 && static_cast<usize>(ci) < clips_.size())
                               ? std::max(0.25f, clips_[static_cast<usize>(ci)].duration / std::max(play_rate, 0.1f))
                               : 0.45f;
}

void CharacterAnimator::trigger_upper_body_action(AnimSlot slot, f32 blend_in, f32 play_rate) {
    const AnimSlotBinding& b = slots_[static_cast<usize>(slot)];
    if (b.clip_index < 0 || static_cast<usize>(b.clip_index) >= clips_.size()) {
        return;
    }
    if (slot == AnimSlot::Shoot && !base_layers_.empty() && base_layers_.back().slot == AnimSlot::Shoot) {
        return; // Pistol_Fire base state is already playing the baked Shoot clip
    }
    upper_layer_.clip_index = b.clip_index;
    upper_layer_.slot = slot;
    upper_layer_.time = 0.0f;
    upper_layer_.speed = std::max(0.1f, play_rate * b.play_rate);
    upper_layer_.loop = false;
    upper_layer_.weight = (blend_in > 0.005f) ? 0.0f : 1.0f;
    upper_layer_.fade_rate = (blend_in > 0.005f) ? (1.0f / blend_in) : 12.0f;
    upper_layer_active_ = true;
}

void CharacterAnimator::transition_to_state(std::string_view state_name, f32 blend_override) {
    for (usize i = 0; i < states_.size(); ++i) {
        if (states_[i].name == state_name) {
            active_state_ = static_cast<i32>(i);
            state_time_ = 0.0f;
            prev_norm_phase_ = 0.0f;
            slot_override_active_ = false;
            const AnimStateNode& st = states_[i];
            push_base_layer(st.slot, blend_override, st.speed_scale, st.loop);
            return;
        }
    }
}

i32 CharacterAnimator::add_state(AnimStateNode node) {
    if (node.name.empty()) {
        node.name = "State_" + std::to_string(states_.size());
    }
    const i32 idx = static_cast<i32>(states_.size());
    states_.push_back(std::move(node));
    return idx;
}

bool CharacterAnimator::remove_state(i32 index) {
    if (states_.size() <= 1 || index < 0 || static_cast<usize>(index) >= states_.size()) {
        return false;
    }
    states_.erase(states_.begin() + index);
    std::vector<AnimTransitionRule> kept;
    kept.reserve(transitions_.size());
    for (AnimTransitionRule r : transitions_) {
        if (r.from_state == index || r.to_state == index) continue;
        if (r.from_state > index) --r.from_state;
        if (r.to_state > index) --r.to_state;
        kept.push_back(r);
    }
    transitions_ = std::move(kept);
    if (active_state_ == index) {
        active_state_ = 0;
        state_time_ = 0.0f;
    } else if (active_state_ > index) {
        --active_state_;
    }
    last_transition_idx_ = -1;
    last_transition_pulse_ = 0.0f;
    return true;
}

i32 CharacterAnimator::add_transition(AnimTransitionRule rule) {
    if (rule.to_state < 0 || static_cast<usize>(rule.to_state) >= states_.size()) return -1;
    if (rule.from_state < -1 || static_cast<usize>(std::max(0, rule.from_state)) >= states_.size()) return -1;
    if (rule.from_state == rule.to_state) return -1;
    rule.blend_duration = std::clamp(rule.blend_duration, 0.0f, 2.0f);
    const i32 idx = static_cast<i32>(transitions_.size());
    transitions_.push_back(rule);
    return idx;
}

bool CharacterAnimator::remove_transition(i32 index) {
    if (index < 0 || static_cast<usize>(index) >= transitions_.size()) return false;
    transitions_.erase(transitions_.begin() + index);
    if (last_transition_idx_ == index) {
        last_transition_idx_ = -1;
        last_transition_pulse_ = 0.0f;
    } else if (last_transition_idx_ > index) {
        --last_transition_idx_;
    }
    return true;
}

void CharacterAnimator::auto_layout_state_machine() {
    // Semantic 3-tier orthogonal grid: Locomotion top, Idle + Airborne middle, Crouch/Slide/Land bottom
    usize custom_i = 0;
    for (usize i = 0; i < states_.size(); ++i) {
        auto& s = states_[i];
        switch (s.slot) {
        case AnimSlot::Idle:       s.graph_pos = { 80.0f, 220.0f}; break;
        case AnimSlot::Walk:       s.graph_pos = {340.0f,  40.0f}; break;
        case AnimSlot::Run:        s.graph_pos = {620.0f,  40.0f}; break;
        case AnimSlot::Sprint:     s.graph_pos = {900.0f,  40.0f}; break;
        case AnimSlot::JumpStart:  s.graph_pos = {620.0f, 220.0f}; break;
        case AnimSlot::Fall:       s.graph_pos = {900.0f, 220.0f}; break;
        case AnimSlot::CrouchIdle: s.graph_pos = { 80.0f, 400.0f}; break;
        case AnimSlot::CrouchWalk: s.graph_pos = {360.0f, 400.0f}; break;
        case AnimSlot::Slide:      s.graph_pos = {640.0f, 400.0f}; break;
        case AnimSlot::Land:       s.graph_pos = {900.0f, 400.0f}; break;
        case AnimSlot::Shoot:      s.graph_pos = {360.0f, 220.0f}; break;
        case AnimSlot::AimIdle:    s.graph_pos = {360.0f, 220.0f}; break;
        default: {
            const usize col = custom_i % 4;
            const usize row = custom_i / 4;
            s.graph_pos = {80.0f + static_cast<f32>(col) * 260.0f, 560.0f + static_cast<f32>(row) * 160.0f};
            ++custom_i;
            break;
        }
        }
    }
}

void CharacterAnimator::scrub_active_phase(f32 phase_01) noexcept {
    const f32 p = std::clamp(phase_01, 0.0f, 1.0f);
    active_clip_phase_ = p;
    if (!base_layers_.empty()) {
        ActiveLayer& top = base_layers_.back();
        if (top.clip_index >= 0 && static_cast<usize>(top.clip_index) < clips_.size()) {
            const f32 dur = clips_[static_cast<usize>(top.clip_index)].duration;
            top.time = p * std::max(dur, 0.0f);
            preview_scrub_time = top.time;
        }
    }
}

void CharacterAnimator::sample_layer_into(const ActiveLayer& layer,
                                          std::vector<renderer::NodeTransform>& dst) const {
    dst = rest_pose_;
    if (layer.clip_index < 0 || static_cast<usize>(layer.clip_index) >= clips_.size()) {
        return;
    }
    renderer::sample_clip(clips_[static_cast<usize>(layer.clip_index)].data, layer.time, dst);
    if (layer.lock_root_xz) {
        const i32 hips = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
        if (hips >= 0 && static_cast<usize>(hips) < dst.size()) {
            // Keep only the vertical part of the hips' motion, measured in world space (the hips' parent may be
            // a Z-up armature, where "forward" is local Y and the old local-X/Z lock let runs drift away).
            const Vec3 rest_t = rest_pose_[static_cast<usize>(hips)].translation;
            const Vec3 d = dst[static_cast<usize>(hips)].translation - rest_t;
            const Vec3 o = math::transform_point(hips_parent_world_, {0.0f, 0.0f, 0.0f});
            const Vec3 dw = math::transform_point(hips_parent_world_, d) - o;
            const Vec3 up_only{0.0f, dw.y, 0.0f};
            const Vec3 oi = math::transform_point(hips_parent_world_inv_, {0.0f, 0.0f, 0.0f});
            const Vec3 dl = math::transform_point(hips_parent_world_inv_, up_only) - oi;
            dst[static_cast<usize>(hips)].translation = rest_t + dl;
        }
    }
    // Turn-in-Place root-yaw extraction: strip the Turn clip's baked horizontal Y-yaw delta from Hips
    // so update_turn_in_place() drives state.body_yaw continuously on an S-curve with ZERO snap or double-rotation!
    const bool is_turn_slot = (layer.slot == AnimSlot::TurnLeft90  || layer.slot == AnimSlot::TurnRight90 ||
                               layer.slot == AnimSlot::TurnLeft180 || layer.slot == AnimSlot::TurnRight180);
    if (is_turn_slot) {
        const i32 hips = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
        if (hips >= 0 && static_cast<usize>(hips) < dst.size()) {
            const renderer::AnimationData& cdata = clips_[static_cast<usize>(layer.clip_index)].data;
            Quat q0 = rest_pose_[static_cast<usize>(hips)].rotation;
            for (const renderer::AnimChannel& ch : cdata.channels) {
                if (ch.node == hips && ch.path == renderer::AnimPath::Rotation && !ch.values.empty()) {
                    const Vec4& v0 = ch.values.front();
                    q0 = math::normalize(Quat{v0.x, v0.y, v0.z, v0.w});
                    break;
                }
            }
            const Quat R_hp = rt_mat4_rot_quat(hips_parent_world_);
            const Quat W0 = math::normalize(R_hp * q0);
            const Quat Wt = math::normalize(R_hp * math::normalize(dst[static_cast<usize>(hips)].rotation));
            const Quat dW = math::normalize(Wt * rt_quat_conj(W0));
            const Vec3 fwd_t = rt_rot_vec(dW, {0.0f, 0.0f, 1.0f});
            const f32 yaw_clip = std::atan2(fwd_t.x, fwd_t.z);
            if (std::abs(yaw_clip) > 1e-4f) {
                const Quat Wt_inplace = math::normalize(math::axis_angle({0.0f, 1.0f, 0.0f}, -yaw_clip) * Wt);
                dst[static_cast<usize>(hips)].rotation = math::normalize(rt_quat_conj(R_hp) * Wt_inplace);
            }
        }
    }
    apply_corrections(layer.clip_index, layer.time, dst); // Pose Editor fixes for this clip
}

void CharacterAnimator::apply_procedural_fallback(f32 dt, const PawnRuntimeState& state) {
    if (!procedural_fallback || pose_.empty()) return;
    proc_breath_phase_ += dt * 2.1f;
    const f32 spd = state.horizontal_speed;
    if (state.grounded && spd > 0.15f) {
        proc_walk_phase_ += dt * (4.4f + spd * 1.45f);
    }

    auto mul_bone = [&](HumanoidBone hb, const Vec3& axis, f32 angle_rad) {
        const i32 idx = humanoid_map_[static_cast<usize>(hb)];
        if (idx >= 0 && static_cast<usize>(idx) < pose_.size()) {
            pose_[static_cast<usize>(idx)].rotation =
                math::normalize(pose_[static_cast<usize>(idx)].rotation * math::axis_angle(axis, angle_rad));
        }
    };

    const f32 walk_w = state.grounded ? std::clamp(spd / 4.2f, 0.0f, 1.35f) : 0.0f;
    const f32 swing = std::sin(proc_walk_phase_) * 0.52f * walk_w;
    const f32 breath = std::sin(proc_breath_phase_) * 0.025f;

    // Gentle spine breathing + forward run lean + crouch bend
    const f32 forward_lean = (state.is_sliding ? -0.45f : (state.is_crouching ? 0.30f : walk_w * 0.12f));
    mul_bone(HumanoidBone::Spine,  {1.0f, 0.0f, 0.0f}, breath + forward_lean);
    mul_bone(HumanoidBone::Spine2, {1.0f, 0.0f, 0.0f}, breath * 1.2f);

    if (!state.grounded) {
        // Airborne knee tuck
        mul_bone(HumanoidBone::LeftUpperLeg,  {1.0f, 0.0f, 0.0f}, -0.45f);
        mul_bone(HumanoidBone::RightUpperLeg, {1.0f, 0.0f, 0.0f}, -0.25f);
        mul_bone(HumanoidBone::LeftLowerLeg,  {1.0f, 0.0f, 0.0f},  0.75f);
        mul_bone(HumanoidBone::RightLowerLeg, {1.0f, 0.0f, 0.0f},  0.55f);
    } else if (state.is_crouching || state.is_sliding) {
        mul_bone(HumanoidBone::LeftUpperLeg,  {1.0f, 0.0f, 0.0f}, -0.68f + swing * 0.45f);
        mul_bone(HumanoidBone::RightUpperLeg, {1.0f, 0.0f, 0.0f}, -0.68f - swing * 0.45f);
        mul_bone(HumanoidBone::LeftLowerLeg,  {1.0f, 0.0f, 0.0f},  1.15f);
        mul_bone(HumanoidBone::RightLowerLeg, {1.0f, 0.0f, 0.0f},  1.15f);
    } else if (walk_w > 0.02f) {
        mul_bone(HumanoidBone::LeftUpperLeg,  {1.0f, 0.0f, 0.0f},  swing);
        mul_bone(HumanoidBone::RightUpperLeg, {1.0f, 0.0f, 0.0f}, -swing);
        mul_bone(HumanoidBone::LeftLowerLeg,  {1.0f, 0.0f, 0.0f}, std::max(0.0f, -swing) * 0.95f);
        mul_bone(HumanoidBone::RightLowerLeg, {1.0f, 0.0f, 0.0f}, std::max(0.0f,  swing) * 0.95f);
        mul_bone(HumanoidBone::LeftUpperArm,  {1.0f, 0.0f, 0.0f}, -swing * 0.72f);
        mul_bone(HumanoidBone::RightUpperArm, {1.0f, 0.0f, 0.0f},  swing * 0.72f);
    }
}

// Turns the upper body (Spine1 / Spine2) so the pistol barrel ("WeaponR" socket, +Z) points at
// the crosshair: the point 30 m along the camera ray. Guarded by smooth draw-blend weight, barrel
// sanity check, and real human spine limits so drawing/holstering NEVER bends the back backward!
void CharacterAnimator::align_weapon_to_aim(const PawnRuntimeState& state, f32 weight) {
    if (weight <= 0.005f) return;
    const PawnSocket* sock = find_socket("WeaponR");
    if (!sock || sock->resolved_node < 0 || static_cast<usize>(sock->resolved_node) >= model_.nodes.size()) return;
    const i32 sp1 = humanoid_map_[static_cast<usize>(HumanoidBone::Spine1)];
    const i32 sp2 = humanoid_map_[static_cast<usize>(HumanoidBone::Spine2)];
    if (sp1 < 0 && sp2 < 0) return;
    // World -> draw (model) space: the pawn is drawn at feet_pos rotated by (pi/2 - body_yaw) about +Y.
    const f32 rot = std::atan2(std::cos(state.body_yaw), std::sin(state.body_yaw));
    const f32 c = std::cos(-rot), sn = std::sin(-rot);
    auto to_model_dir = [&](const Vec3& d) { return Vec3{c * d.x + sn * d.z, d.y, -sn * d.x + c * d.z}; };
    const Vec3 cam_m = to_model_dir(state.camera.position - state.feet_pos);
    const Vec3 fwd_m = to_model_dir(math::normalize(state.camera.forward));
    const Vec3 target = cam_m + fwd_m * 30.0f;
    const Mat4 sock_local = math::compose(sock->local_offset, euler_deg_to_quat(sock->local_rotation_deg), sock->local_scale);

    // Barrel sanity gate: if the hand is still down at the thigh (drawing / holstering / falling),
    // smoothly zero out the solver so it can NEVER wrench Spine1+Spine2 backward to lift a hanging hand!
    renderer::node_world_matrices(model_, pose_, world_mats_);
    const Mat4 g0 = norm_matrix_ * world_mats_[static_cast<usize>(sock->resolved_node)] * sock_local;
    const Vec3 b0 = math::normalize(Vec3{g0.m[2][0], g0.m[2][1], g0.m[2][2]});
    const f32 fwd_ready = std::clamp((b0.z - 0.15f) / 0.45f, 0.0f, 1.0f);
    const f32 pitch_ready = std::clamp((b0.y + 0.55f) / 0.35f, 0.0f, 1.0f);
    const f32 eff_w = std::clamp(weight, 0.0f, 1.0f) * fwd_ready * pitch_ready;
    if (eff_w <= 0.005f) return;

    auto rotate_about_model_axis = [&](i32 idx, const Vec3& axis_m, f32 angle) {
        if (idx < 0 || static_cast<usize>(idx) >= pose_.size() || std::abs(angle) < 1e-5f) return;
        const Mat4 inv = math::inverse_affine(world_mats_[static_cast<usize>(idx)]);
        const Vec3 o = math::transform_point(inv, {0.0f, 0.0f, 0.0f});
        Vec3 a = math::transform_point(inv, axis_m) - o;
        const f32 len = math::length(a);
        if (len < 1e-9f) return;
        a = a * (1.0f / len);
        pose_[static_cast<usize>(idx)].rotation =
            math::normalize(pose_[static_cast<usize>(idx)].rotation * math::axis_angle(a, angle));
    };

    // Real human spine limits (total across both passes): +-37 deg yaw, +-31 deg pitch (never a Matrix backbend!)
    constexpr f32 kMaxTotalYaw = 0.65f;
    constexpr f32 kMaxTotalPitch = 0.55f;
    f32 used_yaw = 0.0f;
    f32 used_pitch = 0.0f;

    for (int pass = 0; pass < 2; ++pass) {
        if (pass > 0) renderer::node_world_matrices(model_, pose_, world_mats_);
        const Mat4 g = norm_matrix_ * world_mats_[static_cast<usize>(sock->resolved_node)] * sock_local;
        const Vec3 gp{g.m[3][0], g.m[3][1], g.m[3][2]};
        const Vec3 barrel = math::normalize(Vec3{g.m[2][0], g.m[2][1], g.m[2][2]});
        const Vec3 want = math::normalize(target - gp);
        // yaw about +Y, then pitch about the horizontal axis across the barrel
        const f32 yaw_err = std::atan2(want.x, want.z) - std::atan2(barrel.x, barrel.z);
        const f32 raw_yaw = std::remainder(yaw_err, 6.2831853f) * eff_w;
        const f32 yaw = std::clamp(used_yaw + raw_yaw, -kMaxTotalYaw, kMaxTotalYaw) - used_yaw;
        used_yaw += yaw;

        const f32 pitch_err = std::asin(std::clamp(want.y, -1.0f, 1.0f)) - std::asin(std::clamp(barrel.y, -1.0f, 1.0f));
        const f32 raw_pitch = pitch_err * eff_w;
        const f32 pitch = std::clamp(used_pitch + raw_pitch, -kMaxTotalPitch, kMaxTotalPitch) - used_pitch;
        used_pitch += pitch;

        Vec3 side = math::cross(Vec3{0.0f, 1.0f, 0.0f}, want);
        const f32 sl = math::length(side);
        side = sl > 1e-5f ? side * (1.0f / sl) : Vec3{1.0f, 0.0f, 0.0f};
        // positive pitch (aim up) = rotate the barrel toward +Y about `side` (right-handed: -angle)
        if (sp1 >= 0) rotate_about_model_axis(sp1, {0.0f, 1.0f, 0.0f}, yaw * 0.45f);
        if (sp2 >= 0) rotate_about_model_axis(sp2, {0.0f, 1.0f, 0.0f}, yaw * (sp1 >= 0 ? 0.55f : 1.0f));
        renderer::node_world_matrices(model_, pose_, world_mats_);
        if (sp1 >= 0) rotate_about_model_axis(sp1, side, -pitch * 0.40f);
        if (sp2 >= 0) rotate_about_model_axis(sp2, side, -pitch * (sp1 >= 0 ? 0.60f : 1.0f));
    }
    renderer::node_world_matrices(model_, pose_, world_mats_);
}

void CharacterAnimator::apply_aim_offset(f32 dt, const PawnRuntimeState& state) {
    const f32 safe_dt = std::clamp(dt, 0.0f, 0.05f);
    sec_.draw_wait_t = std::max(0.0f, sec_.draw_wait_t - safe_dt);
    bool crossfading_from_unarmed = false;
    if (armed_ && base_layers_.size() > 1) {
        const i32 bottom_ci = base_layers_.front().clip_index;
        if (bottom_ci >= 0 && static_cast<usize>(bottom_ci) < clips_.size() && !clips_[static_cast<usize>(bottom_ci)].armed) {
            crossfading_from_unarmed = base_layers_.back().weight < 0.85f;
        }
    }
    const bool want_align = armed_ && !state.is_sprinting && !turning_ && has_model_ &&
                            sec_.draw_wait_t <= 0.0f && !crossfading_from_unarmed;
    const f32 target_w = want_align ? 1.0f : 0.0f;
    const f32 rate = want_align ? 12.0f : 16.0f;
    sec_.aim_align_w += (target_w - sec_.aim_align_w) * (safe_dt > 0.0f ? (1.0f - std::exp(-rate * safe_dt)) : 1.0f);

    if (armed_ && has_model_) {
        if (sec_.aim_align_w > 0.005f) {
            align_weapon_to_aim(state, sec_.aim_align_w);
        }
        return;
    }
    if (state.aim_offset_weight <= 0.01f || pose_.empty() || std::abs(state.look_pitch) < 1e-4f) return;
    const f32 w = std::clamp(state.aim_offset_weight, 0.0f, 1.0f);
    const f32 pitch_rad = std::clamp(state.look_pitch, -0.75f, 0.75f) * w;
    renderer::node_world_matrices(model_, pose_, world_mats_);
    const Vec3 model_axis{1.0f, 0.0f, 0.0f};
    auto pitch_bone = [&](HumanoidBone hb, f32 frac) {
        const i32 idx = humanoid_map_[static_cast<usize>(hb)];
        if (idx < 0 || static_cast<usize>(idx) >= pose_.size() || static_cast<usize>(idx) >= world_mats_.size()) return;
        const Mat4 inv = math::inverse_affine(world_mats_[static_cast<usize>(idx)]);
        const Vec3 o = math::transform_point(inv, {0.0f, 0.0f, 0.0f});
        Vec3 a = math::transform_point(inv, model_axis) - o;
        const f32 len = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        if (len < 1e-6f) return;
        a = a * (1.0f / len);
        pose_[static_cast<usize>(idx)].rotation =
            math::normalize(pose_[static_cast<usize>(idx)].rotation * math::axis_angle(a, -pitch_rad * frac));
    };
    if (sec_.aim_pose_w > 0.1f) {
        // When armed / aiming pistol, pitch Spine1+Spine2 so the two-hand grip tracks camera pitch cleanly
        pitch_bone(HumanoidBone::Spine1, 0.30f);
        pitch_bone(HumanoidBone::Spine2, 0.45f);
        pitch_bone(HumanoidBone::Neck,   0.15f);
        pitch_bone(HumanoidBone::Head,   0.10f);
    } else {
        pitch_bone(HumanoidBone::Spine2, 0.35f);
        pitch_bone(HumanoidBone::Neck,   0.25f);
        pitch_bone(HumanoidBone::Head,   0.40f);
    }
}

namespace {
// Chain parent inside the muscle model (anatomical, not the rig's node hierarchy)
HumanoidBone muscle_parent(HumanoidBone b) noexcept {
    switch (b) {
    case HumanoidBone::Spine: return HumanoidBone::Hips;
    case HumanoidBone::Spine1: return HumanoidBone::Spine;
    case HumanoidBone::Spine2: return HumanoidBone::Spine1;
    case HumanoidBone::Neck: return HumanoidBone::Spine2;
    case HumanoidBone::Head: return HumanoidBone::Neck;
    case HumanoidBone::LeftShoulder: case HumanoidBone::RightShoulder: return HumanoidBone::Spine2;
    case HumanoidBone::LeftUpperArm: return HumanoidBone::LeftShoulder;
    case HumanoidBone::LeftLowerArm: return HumanoidBone::LeftUpperArm;
    case HumanoidBone::LeftHand: return HumanoidBone::LeftLowerArm;
    case HumanoidBone::RightUpperArm: return HumanoidBone::RightShoulder;
    case HumanoidBone::RightLowerArm: return HumanoidBone::RightUpperArm;
    case HumanoidBone::RightHand: return HumanoidBone::RightLowerArm;
    case HumanoidBone::LeftUpperLeg: case HumanoidBone::RightUpperLeg: return HumanoidBone::Hips;
    case HumanoidBone::LeftLowerLeg: return HumanoidBone::LeftUpperLeg;
    case HumanoidBone::RightLowerLeg: return HumanoidBone::RightUpperLeg;
    case HumanoidBone::LeftFoot: return HumanoidBone::LeftLowerLeg;
    case HumanoidBone::RightFoot: return HumanoidBone::RightLowerLeg;
    default: return HumanoidBone::Unknown;
    }
}
struct MuscleSpec {
    f32 stiffness; // rad/s^2 per rad at full tone
    f32 damping;   // 1/s
    f32 inertia;   // response scale: light limbs swing more
    f32 max_angle; // rad
};
MuscleSpec muscle_spec(HumanoidBone b) noexcept {
    switch (b) {
    case HumanoidBone::Hips:   return {90.0f, 11.0f, 3.2f, 0.30f};
    case HumanoidBone::Spine:  case HumanoidBone::Spine1: return {110.0f, 12.0f, 2.0f, 0.45f};
    case HumanoidBone::Spine2: return {120.0f, 12.5f, 1.8f, 0.50f};
    case HumanoidBone::Neck:   return {150.0f, 13.0f, 0.9f, 0.55f};
    case HumanoidBone::Head:   return {170.0f, 14.0f, 0.6f, 0.60f};
    case HumanoidBone::LeftShoulder: case HumanoidBone::RightShoulder: return {160.0f, 14.0f, 1.0f, 0.40f};
    case HumanoidBone::LeftUpperArm: case HumanoidBone::RightUpperArm: return {130.0f, 12.0f, 0.8f, 1.10f};
    case HumanoidBone::LeftLowerArm: case HumanoidBone::RightLowerArm: return {150.0f, 12.5f, 0.5f, 1.00f};
    case HumanoidBone::LeftHand:     case HumanoidBone::RightHand:     return {190.0f, 14.0f, 0.25f, 0.80f};
    case HumanoidBone::LeftUpperLeg: case HumanoidBone::RightUpperLeg: return {170.0f, 14.0f, 2.8f, 0.30f};
    case HumanoidBone::LeftLowerLeg: case HumanoidBone::RightLowerLeg: return {150.0f, 13.0f, 1.4f, 0.60f};
    default: return {150.0f, 13.0f, 1.0f, 0.5f};
    }
}
} // namespace

HumanoidBone CharacterAnimator::apply_hit_reaction(const Vec3& point, const Vec3& dir, f32 strength) {
    if (!has_model_ || world_mats_.size() != model_.nodes.size() || strength <= 0.0f) return HumanoidBone::Unknown;
    const Vec3 d = math::normalize(dir);
    // Nearest bone segment (joint -> first muscle child) to the hit point, in draw space
    auto joint_pos = [&](HumanoidBone b, Vec3& out) {
        const i32 idx = humanoid_map_[static_cast<usize>(b)];
        if (idx < 0 || static_cast<usize>(idx) >= world_mats_.size()) return false;
        const Mat4 w = norm_matrix_ * world_mats_[static_cast<usize>(idx)];
        out = {w.m[3][0], w.m[3][1], w.m[3][2]};
        return true;
    };
    HumanoidBone best = HumanoidBone::Unknown;
    f32 best_d2 = 1e30f;
    for (usize bi = 1; bi < kHumanoidBoneCount; ++bi) {
        const HumanoidBone b = static_cast<HumanoidBone>(bi);
        if (b == HumanoidBone::LeftToe || b == HumanoidBone::RightToe) continue;
        Vec3 a;
        if (!joint_pos(b, a)) continue;
        // segment end: any bone whose muscle parent is b (first found), else a short stub
        Vec3 e = a;
        for (usize ci = 1; ci < kHumanoidBoneCount; ++ci) {
            if (muscle_parent(static_cast<HumanoidBone>(ci)) == b && joint_pos(static_cast<HumanoidBone>(ci), e)) break;
        }
        if (b == HumanoidBone::Head) e = a + Vec3{0.0f, 0.18f, 0.0f};
        const Vec3 ab = e - a;
        const f32 len2 = math::dot(ab, ab);
        const f32 t = len2 > 1e-8f ? std::clamp(math::dot(point - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
        const Vec3 q = a + ab * t - point;
        const f32 d2 = math::dot(q, q);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = b;
        }
    }
    if (best == HumanoidBone::Unknown) return best;

    // Torque = r x J on the hit joint, then up the chain with falloff (the body absorbs it towards the hips)
    f32 share = 1.0f;
    for (HumanoidBone b = best; b != HumanoidBone::Unknown; b = muscle_parent(b)) {
        Vec3 j;
        if (joint_pos(b, j)) {
            const Vec3 r = point - j;
            Vec3 axis = math::cross(r, d);
            f32 lever = math::length(axis);
            if (lever < 0.02f) { // hit along the bone: push it sideways anyway
                axis = math::cross(Vec3{0.0f, 1.0f, 0.0f}, d);
                lever = std::max(math::length(axis), 1e-4f) * 0.15f;
            }
            axis = axis * (1.0f / std::max(math::length(axis), 1e-6f));
            const MuscleSpec ms = muscle_spec(b);
            const f32 kick = strength * share * std::min(lever, 0.45f) * 22.0f / ms.inertia;
            hit_.omega[static_cast<usize>(b)] = hit_.omega[static_cast<usize>(b)] + axis * kick;
        }
        share *= (b == HumanoidBone::Hips) ? 0.0f : 0.55f;
        if (share < 0.05f) break;
    }
    // Knee buckle on leg hits (bend forward at the knee regardless of the lever)
    if (best == HumanoidBone::LeftLowerLeg || best == HumanoidBone::RightLowerLeg ||
        best == HumanoidBone::LeftUpperLeg || best == HumanoidBone::RightUpperLeg) {
        const bool left = best == HumanoidBone::LeftLowerLeg || best == HumanoidBone::LeftUpperLeg;
        const HumanoidBone knee = left ? HumanoidBone::LeftLowerLeg : HumanoidBone::RightLowerLeg;
        hit_.omega[static_cast<usize>(knee)] = hit_.omega[static_cast<usize>(knee)] + Vec3{1.0f, 0.0f, 0.0f} * (3.5f * strength); // +X: foot swings back
    }
    hit_.tone = std::max(0.15f, hit_.tone - 0.22f * strength);
    hit_.active = true;
    return best;
}

void CharacterAnimator::apply_hit_muscles(f32 dt) {
    if (!hit_.active || pose_.empty()) return;
    hit_.tone = std::min(1.0f, hit_.tone + dt * 1.4f);
    // integrate every muscle (semi-implicit Euler, sub-stepped for stiff springs)
    bool any = false;
    const int steps = std::max(1, static_cast<int>(std::ceil(dt / 0.005f)));
    const f32 h = dt / static_cast<f32>(steps);
    for (usize bi = 1; bi < kHumanoidBoneCount; ++bi) {
        const MuscleSpec ms = muscle_spec(static_cast<HumanoidBone>(bi));
        Vec3& th = hit_.theta[bi];
        Vec3& om = hit_.omega[bi];
        const f32 k = ms.stiffness * (0.25f + 0.75f * hit_.tone);
        for (int s = 0; s < steps; ++s) {
            om = om + (th * (-k) - om * ms.damping) * h;
            th = th + om * h;
        }
        const f32 ang = math::length(th);
        if (ang > ms.max_angle) th = th * (ms.max_angle / ang);
        if (ang > 1e-4f || math::length(om) > 1e-3f) any = true;
    }
    if (!any && hit_.tone >= 0.999f) {
        hit_.active = false;
        return;
    }
    // Apply parent-first: rotate each bone about its draw-space axis expressed in the bone's local frame
    renderer::node_world_matrices(model_, pose_, world_mats_);
    for (usize bi = 1; bi < kHumanoidBoneCount; ++bi) {
        const Vec3& th = hit_.theta[bi];
        const f32 ang = math::length(th);
        if (ang < 1e-4f) continue;
        const i32 idx = humanoid_map_[bi];
        if (idx < 0 || static_cast<usize>(idx) >= pose_.size()) continue;
        const Mat4 inv = math::inverse_affine(world_mats_[static_cast<usize>(idx)]);
        const Vec3 o = math::transform_point(inv, {0.0f, 0.0f, 0.0f});
        Vec3 a = math::transform_point(inv, th * (1.0f / ang)) - o;
        const f32 len = math::length(a);
        if (len < 1e-9f) continue;
        a = a * (1.0f / len);
        pose_[static_cast<usize>(idx)].rotation =
            math::normalize(pose_[static_cast<usize>(idx)].rotation * math::axis_angle(a, ang));
    }
}

void CharacterAnimator::trigger_recoil_kick(f32 intensity) {
    const f32 k = std::clamp(intensity, 0.1f, 2.5f);
    ++sec_.shot_counter;
    sec_.fire_hold_t = std::max(sec_.fire_hold_t, 0.85f);
    sec_.shot_trigger_t = 0.09f; // drives State Machine IsFiring / rapid-fire restart!
    const f32 jitter = 0.90f + 0.20f * (0.5f + 0.5f * std::sin(static_cast<f32>(sec_.shot_counter) * 12.9898f));
    const f32 twist_dir = (sec_.shot_counter & 1u) ? 1.0f : 0.72f;
    const bool has_baked_shoot = slot_bound(AnimSlot::Shoot);

    // When a baked Pistol_Fire_Recoil clip is playing, layer crisp secondary follow-through & live weapon
    // socket kickback on top; when no baked clip is bound, secondary springs carry the full backward recoil.
    const f32 s_back   = has_baked_shoot ? 2.4f : 5.2f;  // cm backward along -Z barrel
    const f32 s_elbow  = has_baked_shoot ? 4.5f : 13.5f; // deg elbow backward fold
    const f32 s_flip   = has_baked_shoot ? 5.0f : 15.0f; // deg upward wrist muzzle flip
    const f32 s_sh     = has_baked_shoot ? 2.4f : 4.6f;  // deg clavicle retraction
    const f32 s_spine  = has_baked_shoot ? 2.8f : 5.2f;  // deg upper-spine backward rock
    const f32 s_twist  = has_baked_shoot ? 2.4f : 3.8f;  // deg asymmetric right-shoulder twist
    const f32 s_head   = has_baked_shoot ? 2.0f : 3.4f;  // deg head recoil lag

    sec_.rec_kick_back.kick(s_back * k * jitter);
    sec_.rec_elbow_fold.kick(s_elbow * k * jitter);
    sec_.rec_arm_flip.kick(s_flip * k * jitter);
    sec_.rec_shoulder.kick(s_sh * k * jitter);
    sec_.rec_spine.kick(s_spine * k * jitter);
    sec_.rec_twist.kick(s_twist * k * twist_dir);
    sec_.rec_head.kick(s_head * k * jitter);

    // Moving / crouched / airborne shots play the baked Shoot clip on the upper-body mask so legs keep moving!
    // Standing Idle shots transition cleanly into the Pistol_Fire state node inside the Animation State Machine.
    if (has_baked_shoot && active_state_ >= 0 && static_cast<usize>(active_state_) < states_.size()) {
        const AnimSlot cur_slot = states_[static_cast<usize>(active_state_)].slot;
        if (cur_slot != AnimSlot::Idle && cur_slot != AnimSlot::Shoot) {
            trigger_upper_body_action(AnimSlot::Shoot, 0.025f, 1.0f);
        }
    }
}

namespace {

constexpr HumanoidBone kRagdollToHumanoid[CharacterAnimator::kRagdollParts] = {
    HumanoidBone::Hips,
    HumanoidBone::Spine,
    HumanoidBone::Spine2,
    HumanoidBone::Head,
    HumanoidBone::LeftUpperArm,
    HumanoidBone::LeftLowerArm,
    HumanoidBone::LeftHand,
    HumanoidBone::RightUpperArm,
    HumanoidBone::RightLowerArm,
    HumanoidBone::RightHand,
    HumanoidBone::LeftUpperLeg,
    HumanoidBone::LeftLowerLeg,
    HumanoidBone::LeftFoot,
    HumanoidBone::RightUpperLeg,
    HumanoidBone::RightLowerLeg,
    HumanoidBone::RightFoot,
};

[[nodiscard]] Quat quat_conj(const Quat& q) noexcept { return {-q.x, -q.y, -q.z, q.w}; }

[[nodiscard]] Quat mat4_rot_quat(const Mat4& M) noexcept {
    // Normalize basis columns to strip uniform/non-uniform armature scale (e.g. 0.01)
    auto col_norm = [&](int c) -> Vec3 {
        Vec3 v{M.m[c][0], M.m[c][1], M.m[c][2]};
        const f32 l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return l > 1e-6f ? v * (1.0f / l) : Vec3{c == 0 ? 1.0f : 0.0f, c == 1 ? 1.0f : 0.0f, c == 2 ? 1.0f : 0.0f};
    };
    const Vec3 c0 = col_norm(0), c1 = col_norm(1), c2 = col_norm(2);
    const f32 r00 = c0.x, r01 = c1.x, r02 = c2.x;
    const f32 r10 = c0.y, r11 = c1.y, r12 = c2.y;
    const f32 r20 = c0.z, r21 = c1.z, r22 = c2.z;
    const f32 tr = r00 + r11 + r22;
    Quat q{};
    if (tr > 0.0f) {
        const f32 s = std::sqrt(tr + 1.0f) * 2.0f;
        q = {(r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25f * s};
    } else if (r00 > r11 && r00 > r22) {
        const f32 s = std::sqrt(1.0f + r00 - r11 - r22) * 2.0f;
        q = {0.25f * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s};
    } else if (r11 > r22) {
        const f32 s = std::sqrt(1.0f + r11 - r00 - r22) * 2.0f;
        q = {(r01 + r10) / s, 0.25f * s, (r12 + r21) / s, (r02 - r20) / s};
    } else {
        const f32 s = std::sqrt(1.0f + r22 - r00 - r11) * 2.0f;
        q = {(r02 + r20) / s, (r12 + r21) / s, 0.25f * s, (r10 - r01) / s};
    }
    return math::normalize(q);
}

[[nodiscard]] Vec3 rot_vec(const Quat& q, const Vec3& v) noexcept {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = math::cross(u, v) * 2.0f;
    return v + t * q.w + math::cross(u, t);
}

} // namespace

void CharacterAnimator::extract_ragdoll_rest_positions(std::array<Vec3, kRagdollParts>& out_char_pos) const {
    if (!has_model_ || rest_pose_.empty()) return;
    std::vector<Mat4> rest_w;
    renderer::node_world_matrices(model_, rest_pose_, rest_w);
    for (usize i = 0; i < kRagdollParts; ++i) {
        const i32 ni = humanoid_map_[static_cast<usize>(kRagdollToHumanoid[i])];
        if (ni >= 0 && static_cast<usize>(ni) < rest_w.size()) {
            const Mat4 wm = norm_matrix_ * rest_w[static_cast<usize>(ni)];
            out_char_pos[i] = {wm.m[3][0], wm.m[3][1], wm.m[3][2]};
        }
    }
}

void CharacterAnimator::extract_ragdoll_world_poses(const Vec3& feet_pos, f32 body_yaw_rad,
                                                    std::array<Vec3, kRagdollParts>& out_world_pos,
                                                    std::array<Quat, kRagdollParts>& out_world_rot) const {
    const f32 model_rot_y = std::atan2(std::cos(body_yaw_rad), std::sin(body_yaw_rad));
    const Quat q_char = math::axis_angle({0.0f, 1.0f, 0.0f}, model_rot_y);
    if (!has_model_ || world_mats_.empty() || rest_pose_.empty()) {
        for (usize i = 0; i < kRagdollParts; ++i) {
            out_world_pos[i] = feet_pos;
            out_world_rot[i] = q_char;
        }
        return;
    }
    std::vector<Mat4> rest_w;
    renderer::node_world_matrices(model_, rest_pose_, rest_w);
    for (usize i = 0; i < kRagdollParts; ++i) {
        const i32 ni = humanoid_map_[static_cast<usize>(kRagdollToHumanoid[i])];
        if (ni >= 0 && static_cast<usize>(ni) < world_mats_.size() && static_cast<usize>(ni) < rest_w.size()) {
            const Mat4 wm = norm_matrix_ * world_mats_[static_cast<usize>(ni)];
            const Mat4 rm = norm_matrix_ * rest_w[static_cast<usize>(ni)];
            const Vec3 p_char{wm.m[3][0], wm.m[3][1], wm.m[3][2]};
            const Quat q_cur = mat4_rot_quat(wm);
            const Quat q_rest = mat4_rot_quat(rm);
            // Delta rotation from rest in character space -> ragdoll part world rotation
            const Quat q_delta = math::normalize(q_cur * quat_conj(q_rest));
            out_world_pos[i] = feet_pos + rot_vec(q_char, p_char);
            out_world_rot[i] = math::normalize(q_char * q_delta);
        } else {
            out_world_pos[i] = feet_pos;
            out_world_rot[i] = q_char;
        }
    }
}

void CharacterAnimator::apply_ragdoll_world_poses(const Vec3& feet_pos, f32 body_yaw_rad,
                                                  const std::array<Vec3, kRagdollParts>& part_world_pos,
                                                  const std::array<Quat, kRagdollParts>& part_world_rot) {
    if (!has_model_ || pose_.empty() || rest_pose_.empty()) return;
    const f32 model_rot_y = std::atan2(std::cos(body_yaw_rad), std::sin(body_yaw_rad));
    const Quat q_char = math::axis_angle({0.0f, 1.0f, 0.0f}, model_rot_y);
    const Quat q_char_inv = quat_conj(q_char);

    // Start from clean rest pose so non-ragdoll bones (fingers, toes, jaw) stay relaxed & anatomical
    pose_ = rest_pose_;

    std::vector<Mat4> rest_w;
    renderer::node_world_matrices(model_, rest_pose_, rest_w);
    renderer::node_world_matrices(model_, pose_, world_mats_);

    // Write Hips (part 0) translation + rotation, then each child in topological parent-before-child order!
    for (usize i = 0; i < kRagdollParts; ++i) {
        const i32 ni = humanoid_map_[static_cast<usize>(kRagdollToHumanoid[i])];
        if (ni < 0 || static_cast<usize>(ni) >= pose_.size() || static_cast<usize>(ni) >= rest_w.size()) continue;

        const Quat q_rest_char = mat4_rot_quat(norm_matrix_ * rest_w[static_cast<usize>(ni)]);
        const Quat q_delta_char = math::normalize(q_char_inv * part_world_rot[i]);
        const Quat target_char_rot = math::normalize(q_delta_char * q_rest_char);

        const i32 parent_ni = model_.nodes[static_cast<usize>(ni)].parent;
        const Mat4 parent_char_mat = (parent_ni >= 0 && static_cast<usize>(parent_ni) < world_mats_.size())
            ? (norm_matrix_ * world_mats_[static_cast<usize>(parent_ni)])
            : norm_matrix_;

        if (i == 0) {
            // Hips translation: map ragdoll world hips position back into hips' parent node space
            const Vec3 hips_char = rot_vec(q_char_inv, part_world_pos[0] - feet_pos);
            const Mat4 inv_par = math::inverse_affine(parent_char_mat);
            pose_[static_cast<usize>(ni)].translation = math::transform_point(inv_par, hips_char);
        }

        const Quat parent_char_rot = mat4_rot_quat(parent_char_mat);
        pose_[static_cast<usize>(ni)].rotation = math::normalize(quat_conj(parent_char_rot) * target_char_rot);

        // Refresh world_mats_ so children see this bone's updated world orientation
        renderer::node_world_matrices(model_, pose_, world_mats_);
    }
    resolve_sockets();
}

void CharacterAnimator::start_ragdoll_getup_blend(const Vec3& stand_feet, f32 stand_yaw_rad,
                                                  const std::array<Vec3, kRagdollParts>& part_world_pos,
                                                  const std::array<Quat, kRagdollParts>& part_world_rot,
                                                  f32 duration_s) {
    if (!has_model_ || pose_.empty()) return;
    // Express the final ragdoll pose in the exact standing root frame so frame 0 has ZERO pop!
    apply_ragdoll_world_poses(stand_feet, stand_yaw_rad, part_world_pos, part_world_rot);
    ragdoll_getup_pose_ = pose_;
    ragdoll_getup_t_ = 0.0f;
    ragdoll_getup_dur_ = std::clamp(duration_s, 0.2f, 2.0f);
}

// Kinematic joint limits: the animated pose of the 16 ragdoll parts is expressed as rest-relative rotations in
// character space, every joint is clamped by nova::physics (JPH::SwingTwistConstraintPart::ClampSwingTwist), and only
// the bones whose own joint was out of range are written back (children follow through the hierarchy).
void CharacterAnimator::apply_smart_retarget_trims() {
    if (pose_.empty() || !has_model_ || pe_.active) return;
    const f32 arm_deg   = std::clamp(smart_retarget_.arm_drop_trim_deg, -45.0f, 45.0f);
    const f32 spine_deg = std::clamp(smart_retarget_.spine_pitch_trim_deg, -25.0f, 25.0f);
    const f32 hips_y    = std::clamp(smart_retarget_.hips_height_trim_m, -0.25f, 0.25f);
    if (std::abs(arm_deg) < 0.05f && std::abs(spine_deg) < 0.05f && std::abs(hips_y) < 1e-4f) return;

    if (std::abs(hips_y) >= 1e-4f) {
        const i32 hi = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
        if (hi >= 0 && static_cast<usize>(hi) < pose_.size()) {
            const f32 dy_model = hips_y / std::max(norm_scale_, 1e-5f);
            const Vec3 o = math::transform_point(hips_parent_world_inv_, {0.0f, 0.0f, 0.0f});
            const Vec3 dy_local = math::transform_point(hips_parent_world_inv_, {0.0f, dy_model, 0.0f}) - o;
            pose_[static_cast<usize>(hi)].translation = pose_[static_cast<usize>(hi)].translation + dy_local;
        }
    }

    if (std::abs(arm_deg) >= 0.05f || std::abs(spine_deg) >= 0.05f) {
        renderer::node_world_matrices(model_, pose_, world_mats_);
        auto rot_bone_model = [&](HumanoidBone hb, const Vec3& model_axis, f32 deg) {
            if (std::abs(deg) < 0.05f) return;
            const i32 idx = humanoid_map_[static_cast<usize>(hb)];
            if (idx < 0 || static_cast<usize>(idx) >= pose_.size() || static_cast<usize>(idx) >= world_mats_.size()) return;
            const Mat4 inv = math::inverse_affine(world_mats_[static_cast<usize>(idx)]);
            const Vec3 o = math::transform_point(inv, {0.0f, 0.0f, 0.0f});
            Vec3 a = math::transform_point(inv, model_axis) - o;
            const f32 len = math::length(a);
            if (len < 1e-6f) return;
            a = a * (1.0f / len);
            pose_[static_cast<usize>(idx)].rotation =
                math::normalize(pose_[static_cast<usize>(idx)].rotation * math::axis_angle(a, math::radians(deg)));
        };
        if (std::abs(spine_deg) >= 0.05f) {
            rot_bone_model(HumanoidBone::Spine,  {1.0f, 0.0f, 0.0f}, spine_deg * 0.45f);
            rot_bone_model(HumanoidBone::Spine2, {1.0f, 0.0f, 0.0f}, spine_deg * 0.55f);
            renderer::node_world_matrices(model_, pose_, world_mats_);
        }
        if (std::abs(arm_deg) >= 0.05f) {
            rot_bone_model(HumanoidBone::LeftUpperArm,  {0.0f, 0.0f, 1.0f},  arm_deg);
            rot_bone_model(HumanoidBone::RightUpperArm, {0.0f, 0.0f, 1.0f}, -arm_deg);
        }
    }
}

void CharacterAnimator::apply_arm_spread(f32 dt, const PawnRuntimeState& state) {
    if (pose_.empty() || !has_model_) return;
    const f32 deg_max = std::clamp(arm_spread_deg, 0.0f, 35.0f);
    // Weight: 1 standing, arm_spread_move while moving, 0 aiming or armed (holding a weapon);
    // smoothed so starting to walk or drawing a weapon does not pop.
    const f32 t = std::clamp((state.horizontal_speed - 0.1f) / 1.3f, 0.0f, 1.0f);
    const f32 w_move = t * t * (3.0f - 2.0f * t);
    const f32 aim = std::clamp(state.ads_alpha, 0.0f, 1.0f);
    const f32 armed_fade = (armed_ || grip_.valid) ? 1.0f : 0.0f;
    const f32 target = (1.0f + (std::clamp(arm_spread_move, 0.0f, 1.0f) - 1.0f) * w_move) * (1.0f - aim) * (1.0f - armed_fade);
    arm_spread_w_ += (target - arm_spread_w_) * (1.0f - std::exp(-8.0f * std::max(dt, 0.0f)));
    const f32 deg = deg_max * arm_spread_w_;
    if (deg < 0.05f) return;

    renderer::node_world_matrices(model_, pose_, world_mats_);
    // Model space: Y up, the character faces +Z, its left is +X. A hanging left arm (-Y) turns toward +X when
    // rotated about +Z by a positive angle; the right arm mirrors it.
    auto open = [&](HumanoidBone hb, f32 signed_deg) {
        const i32 idx = humanoid_map_[static_cast<usize>(hb)];
        if (idx < 0 || static_cast<usize>(idx) >= pose_.size() || static_cast<usize>(idx) >= world_mats_.size()) return;
        const Mat4 inv = math::inverse_affine(world_mats_[static_cast<usize>(idx)]);
        const Vec3 o = math::transform_point(inv, {0.0f, 0.0f, 0.0f});
        Vec3 a = math::transform_point(inv, Vec3{0.0f, 0.0f, 1.0f}) - o;
        const f32 len = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        if (len < 1e-6f) return;
        a = a * (1.0f / len);
        pose_[static_cast<usize>(idx)].rotation =
            math::normalize(pose_[static_cast<usize>(idx)].rotation * math::axis_angle(a, math::radians(signed_deg)));
    };
    open(HumanoidBone::LeftUpperArm, deg);
    open(HumanoidBone::RightUpperArm, -deg);
}

void CharacterAnimator::apply_look_at(f32 dt, const PawnRuntimeState& state) {
    if (pose_.empty() || !has_model_) return;
    const f32 k = 1.0f - std::exp(-9.5f * std::max(dt, 0.0f));
    const bool allow = look_at_enabled && look_at_strength > 0.01f && look_at_.has_target &&
                       look_at_.target_weight > 0.01f && !pe_.active &&
                       state.ads_alpha < 0.85f && ragdoll_getup_t_ >= ragdoll_getup_dur_;
    f32 want_w = 0.0f;
    f32 want_yaw = 0.0f;
    f32 want_pitch = 0.0f;
    if (allow) {
        renderer::node_world_matrices(model_, pose_, world_mats_);
        const i32 head_i = humanoid_map_[static_cast<usize>(HumanoidBone::Head)];
        Vec3 head_w = state.feet_pos + Vec3{0.0f, target_height_ * 0.90f, 0.0f};
        if (head_i >= 0 && static_cast<usize>(head_i) < world_mats_.size()) {
            const Mat4 hm = norm_matrix_ * world_mats_[static_cast<usize>(head_i)];
            const Vec3 hd{hm.m[3][0], hm.m[3][1], hm.m[3][2]}; // draw space (+Z = forward, +X = left, +Y = up)
            const f32 c = std::cos(state.body_yaw), s = std::sin(state.body_yaw);
            // Map draw-space head offset to world space using body_yaw (forward=(cos,0,sin), left=(sin,0,-cos))
            head_w = state.feet_pos + Vec3{hd.z * c + hd.x * s, hd.y, hd.z * s - hd.x * c};
        }
        const Vec3 to_t = look_at_.target_world - head_w;
        const f32 dist = math::length(to_t);
        if (dist > 0.15f) {
            const f32 c = std::cos(state.body_yaw), s = std::sin(state.body_yaw);
            const f32 local_z = to_t.x * c + to_t.z * s;     // forward
            const f32 local_x = to_t.x * s - to_t.z * c;     // left
            const f32 local_y = to_t.y;                      // up
            const f32 raw_yaw = std::atan2(local_x, local_z);
            const f32 abs_yaw_deg = std::abs(raw_yaw * 57.2957795f);
            // Smoothly fade Look-At out when target moves behind the character's back (95..125 deg)
            const f32 back_fade = 1.0f - std::clamp((abs_yaw_deg - 95.0f) / 30.0f, 0.0f, 1.0f);
            const f32 ads_fade = 1.0f - std::clamp(state.ads_alpha, 0.0f, 1.0f);
            want_w = look_at_.target_weight * std::clamp(look_at_strength, 0.0f, 1.0f) * back_fade * ads_fade;
            want_yaw = std::clamp(raw_yaw, math::radians(-72.0f), math::radians(72.0f));
            const f32 horiz = std::hypot(local_x, local_z);
            want_pitch = std::clamp(-std::atan2(local_y, std::max(horiz, 0.05f)),
                                    math::radians(-38.0f), math::radians(42.0f));
        }
    }
    look_at_.cur_weight += (want_w - look_at_.cur_weight) * k;
    look_at_.cur_yaw += (want_yaw - look_at_.cur_yaw) * k;
    look_at_.cur_pitch += (want_pitch - look_at_.cur_pitch) * k;
    if (look_at_.cur_weight < 0.005f) return;

    const f32 yaw = look_at_.cur_yaw * look_at_.cur_weight;
    const f32 pitch = look_at_.cur_pitch * look_at_.cur_weight;
    if (std::abs(yaw) < 1e-4f && std::abs(pitch) < 1e-4f) return;

    // Distribute natural biomechanical Look-At across Chest (20%), Neck (32%), and Head (48%)!
    auto apply_bone_look = [&](HumanoidBone hb, f32 y_frac, f32 p_frac) {
        const i32 idx = humanoid_map_[static_cast<usize>(hb)];
        if (idx < 0 || static_cast<usize>(idx) >= pose_.size()) return;
        renderer::node_world_matrices(model_, pose_, world_mats_);
        if (static_cast<usize>(idx) >= world_mats_.size()) return;
        const Mat4 draw_w = norm_matrix_ * world_mats_[static_cast<usize>(idx)];
        const Mat4 inv = math::inverse_affine(draw_w);
        const Vec3 o = math::transform_point(inv, {0.0f, 0.0f, 0.0f});
        auto rot_about_draw_axis = [&](const Vec3& draw_ax, f32 rad) {
            if (std::abs(rad) < 1e-5f) return;
            Vec3 la = math::transform_point(inv, draw_ax) - o;
            const f32 len = math::length(la);
            if (len < 1e-6f) return;
            la = la * (1.0f / len);
            pose_[static_cast<usize>(idx)].rotation =
                math::normalize(pose_[static_cast<usize>(idx)].rotation * math::axis_angle(la, rad));
        };
        rot_about_draw_axis({0.0f, 1.0f, 0.0f}, yaw * y_frac);
        rot_about_draw_axis({1.0f, 0.0f, 0.0f}, pitch * p_frac);
    };
    apply_bone_look(HumanoidBone::Spine2, 0.20f, 0.15f);
    apply_bone_look(HumanoidBone::Neck,   0.32f, 0.30f);
    apply_bone_look(HumanoidBone::Head,   0.48f, 0.55f);
}

void CharacterAnimator::apply_joint_limits() {
    static_assert(kRagdollParts == physics::kRagdollPartCount, "animator / ragdoll part count mismatch");
    joint_limits_stats_ = {};
    if (!joint_limits_enabled || joint_limits_strength <= 0.0f || !has_model_ || pose_.empty() ||
        rest_pose_.size() != pose_.size() || model_.nodes.size() != pose_.size()) {
        return;
    }
    if (joint_limit_rig_dirty_) {
        std::array<Vec3, kRagdollParts> rest_pos{};
        extract_ragdoll_rest_positions(rest_pos);
        joint_limit_rig_ = physics::build_pose_limit_rig(rest_pos);
        std::vector<Mat4> rest_w;
        renderer::node_world_matrices(model_, rest_pose_, rest_w);
        for (usize i = 0; i < kRagdollParts; ++i) {
            const i32 ni = humanoid_map_[static_cast<usize>(kRagdollToHumanoid[i])];
            joint_limit_rest_rot_[i] = (ni >= 0 && static_cast<usize>(ni) < rest_w.size())
                                           ? mat4_rot_quat(norm_matrix_ * rest_w[static_cast<usize>(ni)])
                                           : Quat{0.0f, 0.0f, 0.0f, 1.0f};
        }
        joint_limit_rig_dirty_ = false;
    }

    renderer::node_world_matrices(model_, pose_, world_mats_);
    std::array<i32, kRagdollParts> nodes{};
    std::array<Quat, kRagdollParts> delta{};
    u32 valid = 0;
    for (usize i = 0; i < kRagdollParts; ++i) {
        const i32 ni = humanoid_map_[static_cast<usize>(kRagdollToHumanoid[i])];
        nodes[i] = ni;
        delta[i] = Quat{0.0f, 0.0f, 0.0f, 1.0f};
        if (ni < 0 || static_cast<usize>(ni) >= world_mats_.size()) continue;
        const Quat q_cur = mat4_rot_quat(norm_matrix_ * world_mats_[static_cast<usize>(ni)]);
        delta[i] = math::normalize(q_cur * quat_conj(joint_limit_rest_rot_[i]));
        valid |= (1u << i);
    }

    joint_limits_stats_ = physics::clamp_pose_to_limits(joint_limit_rig_, delta, valid, joint_limits_strength);
    if (joint_limits_stats_.changed_mask == 0u) return;

    for (usize i = 0; i < kRagdollParts; ++i) {
        if (!((joint_limits_stats_.changed_mask >> i) & 1u)) continue;
        const i32 ni = nodes[i];
        if (ni < 0 || static_cast<usize>(ni) >= pose_.size()) continue;
        const Quat target_char = math::normalize(delta[i] * joint_limit_rest_rot_[i]);
        const i32 parent_ni = model_.nodes[static_cast<usize>(ni)].parent;
        const Mat4 parent_char_mat = (parent_ni >= 0 && static_cast<usize>(parent_ni) < world_mats_.size())
                                         ? (norm_matrix_ * world_mats_[static_cast<usize>(parent_ni)])
                                         : norm_matrix_;
        pose_[static_cast<usize>(ni)].rotation =
            math::normalize(quat_conj(mat4_rot_quat(parent_char_mat)) * target_char);
        renderer::node_world_matrices(model_, pose_, world_mats_); // children see the corrected parent
    }
}

// Spring-driven "mocap feel" layer (port of tps-engine js/anim/secondary.js). Additive rotations expressed in model
// space (Y up, character faces +Z, its left is +X) and converted into each bone's own frame, so it works on any rig.
void CharacterAnimator::apply_secondary_motion(f32 dt, const PawnRuntimeState& state) {
    if (!secondary_motion || secondary_strength <= 0.001f || pose_.empty() || !(dt > 1e-5f)) return;
    dt = std::min(dt, 0.05f);
    SecondaryState& S = sec_;
    S.t += dt;

    auto sstep = [](f32 a, f32 b, f32 x) {
        const f32 t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    // Velocity in body space (m/s): forward along the facing, right to the character's right.
    const f32 c = std::cos(state.body_yaw), s = std::sin(state.body_yaw);
    const f32 v_fwd = state.velocity.x * c + state.velocity.z * s;
    const f32 v_right = -state.velocity.x * s + state.velocity.z * c;
    if (!S.init) {
        S.prev_fwd = v_fwd; S.prev_right = v_right; S.prev_yaw = state.body_yaw; S.init = true;
    }
    const f32 k = 1.0f - std::exp(-16.0f * dt);
    S.acc_fwd += ((v_fwd - S.prev_fwd) / dt - S.acc_fwd) * k;
    S.acc_right += ((v_right - S.prev_right) / dt - S.acc_right) * k;
    S.prev_fwd = v_fwd; S.prev_right = v_right;
    f32 dyaw = state.body_yaw - S.prev_yaw;
    dyaw = std::atan2(std::sin(dyaw), std::cos(dyaw));
    S.prev_yaw = state.body_yaw;
    // model-space yaw rate (positive = turning toward the character's left)
    S.yaw_rate += ((-dyaw / dt) - S.yaw_rate) * (1.0f - std::exp(-14.0f * dt));

    const f32 speed = state.horizontal_speed;
    const bool moving = speed > 0.2f;
    const f32 w_move = sstep(0.1f, 1.4f, speed), w_run = sstep(1.7f, 3.4f, speed);
    const f32 aim = std::clamp(state.ads_alpha, 0.0f, 1.0f);
    const f32 calm = 1.0f - 0.55f * aim;
    const f32 turn_f = sstep(0.0f, 0.6f, speed) * 0.7f + 0.3f;
    const f32 crouch_w = state.is_crouching ? 1.0f : 0.0f;
    const f32 dur = state.active_clip_duration;
    const f32 phase = dur > 0.1f ? std::fmod(state.active_clip_time / dur, 1.0f) : 0.0f;
    const f32 yr = S.yaw_rate;

    S.lean.target = std::clamp(S.acc_fwd * 0.65f, -7.0f, 7.0f) * calm;
    S.roll.target = (std::clamp(S.acc_right * 0.45f, -5.0f, 5.0f) - std::clamp(yr * 1.3f, -6.0f, 6.0f) * sstep(0.2f, 2.0f, speed)) * calm;
    S.yaw_lag.target = -std::clamp(yr * 2.2f, -9.0f, 9.0f) * turn_f;
    S.head_yaw.target = std::clamp(yr * 3.2f, -12.0f, 12.0f) * turn_f;
    S.head_pitch.target = -S.lean.x * 0.55f + std::clamp(S.acc_fwd * 0.2f, -2.0f, 2.0f);

    if (S.was_moving && !moving) S.stop_kick.v += 22.0f;
    S.was_moving = moving;
    S.stop_kick.target = 0.0f;
    const f32 braking = std::max(0.0f, -S.acc_fwd * (v_fwd > 0.05f ? 1.0f : 0.0f));
    S.shrug.target = std::clamp(braking * 0.3f, 0.0f, 2.0f) + std::cos(phase * 12.566f) * 0.9f * w_move * (0.6f + 0.8f * w_run);
    S.clav_l.target = std::sin(phase * 6.283f) * 1.8f * w_move;
    S.clav_r.target = -S.clav_l.target;

    // Idle weight shift only while standing still.
    const f32 idle = (1.0f - w_move) * (1.0f - 0.7f * crouch_w);
    S.shift_timer -= dt;
    if (S.shift_timer <= 0.0f) {
        S.shift_timer = 3.0f + 3.5f * (0.5f + 0.5f * std::sin(S.t * 7.31f));
        S.shift_roll.target = 2.0f * std::sin(S.t * 3.7f + 1.1f);
    }
    S.lean.step(dt); S.roll.step(dt); S.yaw_lag.step(dt); S.head_yaw.step(dt); S.head_pitch.step(dt);
    S.shrug.step(dt); S.clav_l.step(dt); S.clav_r.step(dt); S.stop_kick.step(dt); S.shift_roll.step(dt);

    // Shooter backward-recoil & delayed secondary motion (driven by trigger_recoil_kick() on every shot):
    // crisp backward elbow fold + -Z weapon kickback + upward muzzle flip + shoulder/spine/twist/head follow-through!
    S.fire_hold_t = std::max(0.0f, S.fire_hold_t - dt);
    S.rec_kick_back.step(dt);
    S.rec_elbow_fold.step(dt);
    S.rec_arm_flip.step(dt);
    S.rec_shoulder.step(dt);
    S.rec_spine.step(dt);
    S.rec_twist.step(dt);
    S.rec_head.step(dt);

    const f32 breath = (std::sin(S.t * 1.7f) * 0.6f + std::sin(S.t * 0.9f + 1.3f) * 0.4f) *
                       (1.0f + 0.6f * w_move) * (1.0f - 0.5f * aim);
    const f32 str = secondary_strength;
    const f32 fire_calm = S.fire_hold_t > 0.0f ? 0.85f : 0.0f;
    const f32 head_lock = armed_ ? std::max({aim, fire_calm, 0.72f}) : aim;
    const f32 yaw = S.yaw_lag.x * (1.0f - 0.6f * aim);
    const f32 roll = S.roll.x + S.shift_roll.x * idle;
    const f32 h_yaw = S.head_yaw.x * (1.0f - head_lock);
    const f32 h_pitch = S.head_pitch.x * (1.0f - head_lock) + breath * (armed_ ? 0.08f : 0.25f);
    const f32 clav_l = S.clav_l.x + S.shrug.x + S.stop_kick.x * 0.5f;
    const f32 clav_r = S.clav_r.x + S.shrug.x + S.stop_kick.x * 0.5f;

    renderer::node_world_matrices(model_, pose_, world_mats_);
    const Vec3 ax_x{1.0f, 0.0f, 0.0f}, ax_y{0.0f, 1.0f, 0.0f}, ax_z{0.0f, 0.0f, 1.0f};
    auto add_rot = [&](HumanoidBone hb, const Vec3& model_axis, f32 deg) {
        const i32 idx = humanoid_map_[static_cast<usize>(hb)];
        if (idx < 0 || static_cast<usize>(idx) >= pose_.size() || static_cast<usize>(idx) >= world_mats_.size()) return;
        deg *= str;
        if (std::abs(deg) < 1e-3f) return;
        const Mat4 inv = math::inverse_affine(world_mats_[static_cast<usize>(idx)]);
        const Vec3 o = math::transform_point(inv, {0.0f, 0.0f, 0.0f});
        Vec3 a = math::transform_point(inv, model_axis) - o;
        const f32 len = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        if (len < 1e-6f) return;
        a = a * (1.0f / len);
        pose_[static_cast<usize>(idx)].rotation =
            math::normalize(pose_[static_cast<usize>(idx)].rotation * math::axis_angle(a, math::radians(deg)));
    };
    // 360-degree lower-body orientation warping (inspired by tps-engine/js/locomotion.js + UE5 Orientation Warping):
    // When moving diagonally (e.g. W+D, W+A, S+D, S+A), rotate Hips smoothly toward the true travel direction
    // and counter-rotate the spine so feet step along the real path while chest/head stay locked to camera aim!
    f32 target_warp_deg = 0.0f;
    if (directional_locomotion && !turning_ && state.grounded && speed > 0.25f &&
        active_state_ >= 0 && static_cast<usize>(active_state_) < states_.size()) {
        const AnimSlot base_slot = states_[static_cast<usize>(active_state_)].slot;
        if (base_slot == AnimSlot::Walk || base_slot == AnimSlot::Run) {
            const f32 ang = math::degrees(std::atan2(v_right, v_fwd)); // 0 fwd, +90 right, -90 left, +-180 back
            f32 clip_ang = 0.0f;
            if (loco_side_ == 1)       clip_ang =  90.0f;
            else if (loco_side_ == -1) clip_ang = -90.0f;
            else if (loco_side_ == 2)  clip_ang = 180.0f;
            f32 delta = ang - clip_ang;
            while (delta >  180.0f) delta -= 360.0f;
            while (delta < -180.0f) delta += 360.0f;
            target_warp_deg = std::clamp(delta, -42.0f, 42.0f) * w_move;
        }
    }
    S.orient_warp_deg += (target_warp_deg - S.orient_warp_deg) * (1.0f - std::exp(-12.0f * dt));
    const f32 warp_y = -S.orient_warp_deg; // model +Y turns +Z toward +X (left), so negate clockwise-right delta

    const f32 sh_back    = std::clamp(S.rec_shoulder.x,   -1.8f, 6.5f);
    const f32 sp_kick    = std::clamp(S.rec_spine.x,      -2.0f, 7.5f);
    const f32 sp_twist   = std::clamp(S.rec_twist.x,      -2.0f, 5.5f);
    const f32 elbow_fold = std::clamp(S.rec_elbow_fold.x, -4.0f, 18.0f);
    const f32 arm_flip   = std::clamp(S.rec_arm_flip.x,   -4.0f, 18.0f);
    const f32 hd_kick    = std::clamp(S.rec_head.x,       -2.0f, 5.0f);

    add_rot(HumanoidBone::Hips,      ax_z, roll * 0.5f);
    add_rot(HumanoidBone::Hips,      ax_y, yaw * 0.5f + warp_y);
    add_rot(HumanoidBone::Spine,     ax_x, S.lean.x * 0.35f - 0.22f * sp_kick);
    add_rot(HumanoidBone::Spine,     ax_y, -yaw * 0.25f - warp_y * 0.35f - 0.20f * sp_twist);
    add_rot(HumanoidBone::Spine1,    ax_x, S.lean.x * 0.35f - (0.45f * sp_kick + 0.28f * sh_back));
    add_rot(HumanoidBone::Spine1,    ax_z, roll * 0.3f);
    add_rot(HumanoidBone::Spine1,    ax_y, -warp_y * 0.35f - 0.35f * sp_twist);
    add_rot(HumanoidBone::Spine2,    ax_x, S.lean.x * 0.30f + breath * 0.6f - (0.72f * sp_kick + 0.42f * sh_back));
    add_rot(HumanoidBone::Spine2,    ax_y, -yaw * 0.25f - warp_y * 0.30f - 0.45f * sp_twist);
    // Vestibulo-ocular head stabilization: counter-rotate head against torso recoil & yaw twist so
    // the shooter keeps eyes steadily locked on the target when firing or switching walk stances!
    const f32 head_counter_pitch = armed_ ? (0.85f * sp_kick + 0.42f * sh_back - hd_kick * 0.20f) : (-hd_kick * 0.45f);
    const f32 head_counter_yaw   = armed_ ? (0.85f * sp_twist) : 0.0f;
    add_rot(HumanoidBone::Head,      ax_y, h_yaw + head_counter_yaw);
    add_rot(HumanoidBone::Head,      ax_x, h_pitch + head_counter_pitch);
    add_rot(HumanoidBone::LeftShoulder,  ax_z,  clav_l);
    add_rot(HumanoidBone::LeftShoulder,  ax_x, -0.55f * sh_back);
    add_rot(HumanoidBone::RightShoulder, ax_z, -clav_r);
    add_rot(HumanoidBone::RightShoulder, ax_x, -0.75f * sh_back);
    add_rot(HumanoidBone::RightShoulder, ax_y, -0.65f * sp_twist);

    // Biomechanical BACKWARD recoil on both arms & hands:
    // UpperArm pitches slightly down/back (+X) while LowerArm flexes back (-X) so the hands & pistol
    // retract STRAIGHT BACKWARD toward the chest, while wrists snap UP (-X) for crisp muzzle flip!
    if (std::abs(elbow_fold) > 0.01f || std::abs(arm_flip) > 0.01f) {
        add_rot(HumanoidBone::RightUpperArm, ax_x,  elbow_fold * 0.45f);
        add_rot(HumanoidBone::LeftUpperArm,  ax_x,  elbow_fold * 0.45f);
        add_rot(HumanoidBone::RightLowerArm, ax_x, -elbow_fold * 1.15f);
        add_rot(HumanoidBone::LeftLowerArm,  ax_x, -elbow_fold * 1.15f);
        add_rot(HumanoidBone::RightHand,     ax_x, -arm_flip * 0.95f);
        add_rot(HumanoidBone::LeftHand,      ax_x, -arm_flip * 0.95f);
    }
}

bool CharacterAnimator::set_state_reference_speed(std::string_view state_name, f32 meters_per_sec) {
    for (AnimStateNode& s : states_) {
        if (s.name == state_name) {
            s.reference_speed = std::max(0.1f, meters_per_sec);
            return true;
        }
    }
    return false;
}

bool CharacterAnimator::has_turn_in_place_clips() const noexcept {
    return slot_bound(AnimSlot::TurnLeft90) && slot_bound(AnimSlot::TurnRight90);
}

i32 CharacterAnimator::find_clip(std::string_view name) const noexcept {
    for (usize i = 0; i < clips_.size(); ++i) {
        const std::string& n = clips_[i].name;
        if (n.size() != name.size()) continue;
        bool eq = true;
        for (usize c = 0; c < n.size() && eq; ++c) {
            eq = std::tolower(static_cast<unsigned char>(n[c])) == std::tolower(static_cast<unsigned char>(name[c]));
        }
        if (eq) return static_cast<i32>(i);
    }
    return -1;
}

void CharacterAnimator::resolve_locomotion_slot(AnimSlot base, const PawnRuntimeState& state, AnimSlot& out_slot,
                                                bool& out_reverse) {
    out_slot = base;
    out_reverse = false;
    if (!directional_locomotion || (base != AnimSlot::Walk && base != AnimSlot::Run)) {
        loco_side_ = 0;
        return;
    }
    if (state.horizontal_speed > 0.2f) {
        // Velocity in body space: forward = (cos yaw, sin yaw), right = (-sin yaw, cos yaw) on XZ.
        const f32 c = std::cos(state.body_yaw);
        const f32 s = std::sin(state.body_yaw);
        const f32 v_fwd = state.velocity.x * c + state.velocity.z * s;
        const f32 v_right = -state.velocity.x * s + state.velocity.z * c;
        const f32 ang = math::degrees(std::atan2(v_right, v_fwd)); // 0 fwd, +90 right, +-180 back
        const f32 a = std::abs(ang);
        const int lr = ang > 0.0f ? 1 : -1;
        switch (loco_side_) {
        case 0:  loco_side_ = a > 125.0f ? 2 : (a >= 60.0f ? lr : 0); break;
        case 2:  loco_side_ = a < 110.0f ? (a < 55.0f ? 0 : lr) : 2; break;
        default: loco_side_ = a < 40.0f ? 0 : (a > 145.0f ? 2 : lr); break;
        }
    }
    const bool run = base == AnimSlot::Run;
    // Of a walk / run pair, the clip whose capture speed is closest to the real speed (backpedalling at 3.7 m/s
    // must play the backwards RUN even though the state machine is still in Walk), else the state's own gait.
    auto pick = [&](AnimSlot walk_s, AnimSlot run_s) -> AnimSlot {
        const bool wb = slot_bound(walk_s), rb = slot_bound(run_s);
        if (!wb && !rb) return AnimSlot::Count;
        if (wb != rb) return wb ? walk_s : run_s;
        const f32 ws = slots_[static_cast<usize>(walk_s)].authored_speed;
        const f32 rs = slots_[static_cast<usize>(run_s)].authored_speed;
        if (ws > 0.1f && rs > 0.1f) {
            return std::abs(state.horizontal_speed - ws) <= std::abs(state.horizontal_speed - rs) ? walk_s : run_s;
        }
        return run ? run_s : walk_s;
    };
    if (loco_side_ == 1 || loco_side_ == -1) {
        const bool right = loco_side_ > 0;
        const AnimSlot cand = pick(right ? AnimSlot::StrafeRight : AnimSlot::StrafeLeft,
                                   right ? AnimSlot::RunRight : AnimSlot::RunLeft);
        if (cand != AnimSlot::Count) out_slot = cand;
    } else if (loco_side_ == 2) {
        const AnimSlot cand = pick(AnimSlot::WalkBack, AnimSlot::RunBack);
        if (cand != AnimSlot::Count) out_slot = cand;
        else out_reverse = true;
    }
}

void CharacterAnimator::update_turn_in_place(f32 dt, PawnRuntimeState& state) {
    state.anim_has_turn_clips = has_turn_in_place_clips();
    turn_cooldown_ = std::max(0.0f, turn_cooldown_ - dt);
    if (turning_) {
        turn_t_ += dt;
        const bool cancel = !state.turn_in_place_allowed; // started moving / aiming / jumped
        const f32 u = turn_dur_ > 1e-3f ? std::clamp(turn_t_ / turn_dur_, 0.0f, 1.0f) : 1.0f;
        // Smooth S-curve over the foot-pivot window [0.10 .. 0.90]:
        //   - Frame 1 (u < 0.10): s == 0 (feet prepare to pivot, body_yaw stays put)
        //   - Mid-turn: body_yaw rotates continuously in lockstep with the in-place step animation
        //   - End/Cancel: body_yaw is ALREADY at the exact visual facing -> smooth 0.14s crossfade, ZERO pop!
        const f32 t_win = std::clamp((u - 0.10f) / 0.80f, 0.0f, 1.0f);
        const f32 s_now = t_win * t_win * (3.0f - 2.0f * t_win);
        const f32 ds = std::max(0.0f, s_now - turn_prev_s_);
        if (ds > 0.0f) {
            state.body_yaw += math::radians(turn_deg_) * ds;
            turn_prev_s_ = s_now;
        }
        if (cancel || turn_t_ >= turn_dur_) {
            if (!cancel && turn_prev_s_ < 1.0f) {
                state.body_yaw += math::radians(turn_deg_) * (1.0f - turn_prev_s_);
            }
            turning_ = false;
            turn_prev_s_ = 0.0f;
            turn_cooldown_ = 0.16f;
            slot_override_active_ = false;
            slot_override_timer_ = 0.0f;
            if (active_state_ >= 0 && static_cast<usize>(active_state_) < states_.size()) {
                const AnimStateNode& cs = states_[static_cast<usize>(active_state_)];
                push_base_layer(cs.slot, 0.14f, cs.speed_scale, cs.loop);
            }
            state_time_ = 0.0f;
        } else {
            slot_override_active_ = true;
            slot_override_timer_ = 1.0f; // we end it ourselves
        }
        state.anim_turning = turning_;
        return;
    }
    state.anim_turning = false;
    if (turn_cooldown_ > 0.0f || !state.turn_in_place_allowed || slot_override_active_ || !state.anim_has_turn_clips) return;
    if (active_state_ < 0 || static_cast<usize>(active_state_) >= states_.size() ||
        states_[static_cast<usize>(active_state_)].slot != AnimSlot::Idle) {
        return;
    }
    f32 diff = math::degrees(state.look_yaw - state.body_yaw);
    diff = std::fmod(diff + 540.0f, 360.0f) - 180.0f; // shortest signed angle, + = camera is to the right
    if (std::abs(diff) < std::max(45.0f, state.turn_in_place_threshold_deg)) return;
    const bool right = diff > 0.0f;
    const bool half_turn = std::abs(diff) > 135.0f &&
                           slot_bound(right ? AnimSlot::TurnRight180 : AnimSlot::TurnLeft180);
    const AnimSlot s = right ? (half_turn ? AnimSlot::TurnRight180 : AnimSlot::TurnRight90)
                             : (half_turn ? AnimSlot::TurnLeft180 : AnimSlot::TurnLeft90);
    const i32 ci = slots_[static_cast<usize>(s)].clip_index;
    if (ci < 0 || static_cast<usize>(ci) >= clips_.size()) return;
    const f32 rate = std::max(0.1f, slots_[static_cast<usize>(s)].play_rate);
    trigger_slot_override(s, 0.14f, rate);
    turning_ = true;
    const f32 max_deg = half_turn ? 180.0f : 90.0f;
    // Turn EXACTLY toward look_yaw (clamped to clip's max angle) -> ZERO overshoot & ZERO ping-pong!
    turn_deg_ = std::clamp(diff, -max_deg, max_deg);
    turn_t_ = 0.0f;
    turn_prev_s_ = 0.0f;
    turn_dur_ = clips_[static_cast<usize>(ci)].duration / rate;
    slot_override_timer_ = 1.0f;
    state.anim_turning = true;
}

void CharacterAnimator::update(f32 dt, PawnRuntimeState& state, std::vector<PawnAudioEvent>& out_audio,
                               const FootGroundQuery& ground_query) {
    fired_notifies_.clear();
    const f32 safe_dt = std::clamp(dt, 0.0f, 0.1f);
    if (!has_model_) {
        state.active_state_name = "No Character";
        return;
    }

    if (preview_paused) {
        if (!base_layers_.empty()) {
            if (base_layers_.size() > 1) {
                base_layers_.erase(base_layers_.begin(), base_layers_.end() - 1);
            }
            ActiveLayer& top = base_layers_.back();
            top.weight = 1.0f;
            top.time = preview_scrub_time;
            sample_layer_into(top, pose_);
            apply_smart_retarget_trims();
            apply_arm_spread(1.0f, state);
            apply_joint_limits();
            renderer::node_world_matrices(model_, pose_, world_mats_);
            resolve_sockets();
            state.active_anim_slot = top.slot;
            state.active_clip_time = top.time;
            if (top.clip_index >= 0 && static_cast<usize>(top.clip_index) < clips_.size()) {
                state.active_clip_duration = clips_[static_cast<usize>(top.clip_index)].duration;
            }
        }
        return;
    }

    // 0. TPS turn-in-place (owns the body yaw while a Turn clip plays)
    update_turn_in_place(safe_dt, state);
    if (armed_request_ >= 0 && !turning_) {
        const bool want = armed_request_ == 1;
        armed_request_ = -1;
        apply_armed(want, armed_request_blend_);
    }
    state.is_armed = armed_;

    // 1. Evaluate State Machine Transitions (unless a one-shot Blueprint slot override is playing)
    if (slot_override_active_) {
        slot_override_timer_ -= safe_dt;
        if (slot_override_timer_ <= 0.0f) {
            slot_override_active_ = false;
        }
    }

    if (!states_.empty() && !slot_override_active_) {
        if (active_state_ < 0 || static_cast<usize>(active_state_) >= states_.size()) {
            active_state_ = 0;
        }
        const AnimStateNode& cur_st = states_[static_cast<usize>(active_state_)];
        const i32 cur_clip = base_layers_.empty() ? -1 : base_layers_.back().clip_index;
        const f32 cur_dur = (cur_clip >= 0 && static_cast<usize>(cur_clip) < clips_.size())
                                ? clips_[static_cast<usize>(cur_clip)].duration
                                : 0.35f;
        const bool st_finished = !cur_st.loop && (state_time_ >= std::max(0.05f, cur_dur - 0.04f));

        const bool want_fire = state.ev_fired || state.is_firing || (sec_.shot_trigger_t > 0.0f);
        auto eval_cond = [&](const AnimTransitionRule& r) -> bool {
            bool res = false;
            switch (r.condition) {
            case AnimConditionKind::Always:        res = true; break;
            case AnimConditionKind::SpeedGreater:  res = state.horizontal_speed > r.threshold; break;
            case AnimConditionKind::SpeedLess:     res = state.horizontal_speed < r.threshold; break;
            case AnimConditionKind::IsGrounded:    res = state.grounded; break;
            case AnimConditionKind::IsAirborne:    res = !state.grounded; break;
            case AnimConditionKind::IsSprinting:   res = state.is_sprinting && state.horizontal_speed > 1.2f; break;
            case AnimConditionKind::IsCrouching:   res = state.is_crouching; break;
            case AnimConditionKind::IsSliding:     res = state.is_sliding; break;
            case AnimConditionKind::IsAiming:      res = state.is_aiming; break;
            case AnimConditionKind::StateFinished: res = st_finished; break;
            case AnimConditionKind::IsFiring:      res = want_fire && slot_bound(AnimSlot::Shoot); break;
            default:                               res = false; break;
            }
            return r.negate ? !res : res;
        };

        last_transition_pulse_ = std::max(0.0f, last_transition_pulse_ - dt * 1.4f);
        last_fired_notify_pulse_ = std::max(0.0f, last_fired_notify_pulse_ - dt * 1.8f);

        const AnimTransitionRule* best = nullptr;
        i32 best_idx = -1;
        for (usize ri = 0; ri < transitions_.size(); ++ri) {
            const AnimTransitionRule& r = transitions_[ri];
            if (r.to_state == active_state_) continue;
            if (r.to_state < 0 || static_cast<usize>(r.to_state) >= states_.size()) continue;
            if (r.from_state != -1 && r.from_state != active_state_) continue;
            if (!eval_cond(r)) continue;
            if (!best || r.priority > best->priority) {
                best = &r;
                best_idx = static_cast<i32>(ri);
            }
        }

        if (best) {
            const AnimSlot prev_slot = cur_st.slot;
            const f32 prev_time = state_time_;
            last_transition_idx_ = best_idx;
            last_transition_pulse_ = 1.0f;
            active_state_ = best->to_state;
            state_time_ = 0.0f;
            prev_norm_phase_ = 0.0f;
            const AnimStateNode& ns = states_[static_cast<usize>(active_state_)];
            if (ns.slot == AnimSlot::Shoot) {
                sec_.shot_trigger_t = 0.0f;
                if (upper_layer_active_ && upper_layer_.slot == AnimSlot::Shoot) {
                    upper_layer_active_ = false;
                    upper_layer_.weight = 0.0f;
                }
            } else if (prev_slot == AnimSlot::Shoot && ns.slot == AnimSlot::Walk &&
                       prev_time < cur_dur * 0.65f && slot_bound(AnimSlot::Shoot)) {
                // Seamless handoff: started moving mid-shot -> keep recoil finishing on upper body!
                trigger_upper_body_action(AnimSlot::Shoot, 0.02f, 1.0f);
                upper_layer_.time = prev_time;
            }
            AnimSlot dslot = ns.slot;
            bool drev = false;
            loco_side_ = 0;
            resolve_locomotion_slot(ns.slot, state, dslot, drev);
            push_base_layer(dslot, best->blend_duration, ns.speed_scale, ns.loop);
            base_layers_.back().reverse = drev;
        } else if (cur_st.slot == AnimSlot::Shoot && want_fire && state_time_ > 0.04f && slot_bound(AnimSlot::Shoot)) {
            // Rapid semi-auto / full-auto shot while already in Pistol_Fire -> crisp re-kick from frame 0!
            sec_.shot_trigger_t = 0.0f;
            state_time_ = 0.0f;
            prev_norm_phase_ = 0.0f;
            push_base_layer(AnimSlot::Shoot, 0.02f, cur_st.speed_scale, false);
        } else if (base_layers_.empty()) {
            const AnimStateNode& cs = states_[static_cast<usize>(active_state_)];
            push_base_layer(cs.slot, 0.0f, cs.speed_scale, cs.loop);
        } else {
            // Same state, new direction (e.g. forward -> strafe left): cross-fade to the matching clip.
            const AnimStateNode& cs = states_[static_cast<usize>(active_state_)];
            AnimSlot dslot = cs.slot;
            bool drev = false;
            resolve_locomotion_slot(cs.slot, state, dslot, drev);
            const ActiveLayer& top = base_layers_.back();
            if (dslot != top.slot || drev != top.reverse) {
                // Phase-matched directional crossfade (from tps-engine/js/locomotion.js): keep left/right foot
                // cycle synchronized when curving between Forward / Diagonal / Strafe / Back!
                f32 sync_phase = 0.0f;
                if (top.clip_index >= 0 && static_cast<usize>(top.clip_index) < clips_.size()) {
                    const f32 prev_dur = clips_[static_cast<usize>(top.clip_index)].duration;
                    if (prev_dur > 1e-4f) {
                        sync_phase = std::fmod(top.time / prev_dur, 1.0f);
                        if (sync_phase < 0.0f) sync_phase += 1.0f;
                    }
                }
                push_base_layer(dslot, 0.20f, cs.speed_scale, cs.loop);
                ActiveLayer& nl = base_layers_.back();
                nl.reverse = drev;
                if (nl.clip_index >= 0 && static_cast<usize>(nl.clip_index) < clips_.size()) {
                    const f32 new_dur = clips_[static_cast<usize>(nl.clip_index)].duration;
                    if (new_dur > 1e-4f) nl.time = sync_phase * new_dur;
                }
            }
        }

        // Dynamic velocity cadence scaling on the active base layer
        const AnimStateNode& st = states_[static_cast<usize>(active_state_)];
        const f32 slot_ref = base_layers_.empty() ? 0.0f
                                                  : slots_[static_cast<usize>(base_layers_.back().slot)].authored_speed;
        const f32 ref_speed = slot_ref > 0.1f ? slot_ref : st.reference_speed;
        if (!base_layers_.empty() && st.scale_by_velocity && ref_speed > 0.1f) {
            // Floor at 0.85 so slowed movement (aiming) never turns the clip into slow motion.
            const f32 vel_ratio = std::clamp(state.horizontal_speed / ref_speed, 0.85f, 1.85f);
            base_layers_.back().speed = vel_ratio * st.speed_scale * state.anim_play_rate;
        } else if (!base_layers_.empty()) {
            base_layers_.back().speed = st.speed_scale * state.anim_play_rate;
        }
    }

    sec_.shot_trigger_t = std::max(0.0f, sec_.shot_trigger_t - safe_dt);
    state_time_ += safe_dt * state.anim_play_rate;

    // 2. Advance Base Crossfade Layers
    bool any_real_clip = false;
    for (ActiveLayer& l : base_layers_) {
        if (l.clip_index >= 0 && static_cast<usize>(l.clip_index) < clips_.size()) {
            any_real_clip = true;
            const f32 dur = clips_[static_cast<usize>(l.clip_index)].duration;
            l.time += safe_dt * l.speed * (l.reverse ? -1.0f : 1.0f);
            if (l.loop && dur > 1e-4f) {
                l.time = std::fmod(l.time, dur);
                if (l.time < 0.0f) l.time += dur;
            } else {
                l.time = std::min(l.time, dur);
            }
        }
        if (l.fade_rate > 0.0f) {
            l.weight = std::min(1.0f, l.weight + l.fade_rate * safe_dt);
        }
    }
    for (usize i = base_layers_.size(); i-- > 1;) {
        if (base_layers_[i].weight >= 1.0f) {
            base_layers_.erase(base_layers_.begin(), base_layers_.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }

    // 3. Evaluate Blended Base Pose (or Procedural Fallback if no clips loaded!)
    // For any active AnimSlot::Shoot base layer, sample its clean t=0 ready pose first so align_weapon_to_aim()
    // tracks every Walk/Strafe/Idle transition smoothly without stale cache snaps, then layer the exact
    // baked Shoot recoil delta additively right after align_weapon_to_aim()!
    pose_ = rest_pose_;
    ActiveLayer deferred_shoot_base{};
    bool has_deferred_shoot_base = false;
    if (any_real_clip && !base_layers_.empty()) {
        for (usize i = 0; i < base_layers_.size(); ++i) {
            ActiveLayer sample_l = base_layers_[i];
            if (sample_l.slot == AnimSlot::Shoot && sample_l.clip_index >= 0) {
                deferred_shoot_base = base_layers_[i];
                has_deferred_shoot_base = true;
                sample_l.time = 0.0f; // clean un-recoiled ready stance for pre-recoil aim alignment
            }
            if (i == 0) {
                sample_layer_into(sample_l, pose_);
            } else {
                sample_layer_into(sample_l, scratch_pose_);
                renderer::blend_pose(pose_, scratch_pose_, sample_l.weight);
            }
        }
    } else {
        apply_procedural_fallback(safe_dt, state);
    }

    // Pistol pose comes from the armed clip set (set_armed / key 1) and is aimed at the crosshair by
    // align_weapon_to_aim(); no extra aim clip is layered over it (that distorted the two-hand grip).
    sec_.aim_pose_w = armed_ ? 1.0f : 0.0f;

    // 4. Advance Upper-Body Override Layer (Shoot applies additively after aim; Reload/Melee overwrite here)
    bool has_deferred_shoot_upper = false;
    if (upper_layer_active_ && upper_layer_.clip_index >= 0 &&
        static_cast<usize>(upper_layer_.clip_index) < clips_.size()) {
        const f32 dur = clips_[static_cast<usize>(upper_layer_.clip_index)].duration;
        upper_layer_.time += safe_dt * upper_layer_.speed;
        const f32 tail_start = std::max(0.0f, dur - 0.14f);
        if (upper_layer_.time >= dur) {
            upper_layer_active_ = false;
            upper_layer_.weight = 0.0f;
        } else if (upper_layer_.time > tail_start && dur > 0.14f) {
            upper_layer_.weight = std::clamp((dur - upper_layer_.time) / 0.14f, 0.0f, 1.0f);
        } else {
            upper_layer_.weight = std::min(1.0f, upper_layer_.weight + upper_layer_.fade_rate * safe_dt);
        }
        if (upper_layer_active_ && upper_layer_.weight > 0.005f) {
            if (upper_layer_.slot == AnimSlot::Shoot) {
                has_deferred_shoot_upper = true;
            } else {
                sample_layer_into(upper_layer_, upper_pose_);
                const f32 uw = upper_layer_.weight;
                for (usize ni = 0; ni < pose_.size() && ni < upper_body_mask_.size(); ++ni) {
                    if (!upper_body_mask_[ni]) continue;
                    pose_[ni].translation = math::lerp(pose_[ni].translation, upper_pose_[ni].translation, uw);
                    pose_[ni].rotation = math::nlerp(pose_[ni].rotation, upper_pose_[ni].rotation, uw);
                    pose_[ni].scale = math::lerp(pose_[ni].scale, upper_pose_[ni].scale, uw);
                }
            }
        }
    }
    state.upper_layer_weight = upper_layer_active_ ? upper_layer_.weight : 0.0f;
    state.active_upper_slot = upper_layer_.slot;

    // 5. Procedural Aim Alignment on clean non-recoiling stance (smooth across Walk/Strafe/Run/Idle!)
    apply_aim_offset(safe_dt, state);

    // 5.1. Additive Baked Shoot Recoil Delta (applied AFTER aim alignment so aim never fights recoil,
    //      and additively relative to t=0 so Walk/Strafe/Run stance transitions have ZERO head/torso snap!)
    auto apply_additive_shoot_delta = [&](const ActiveLayer& sl, f32 overall_w, bool standing) {
        if (sl.clip_index < 0 || static_cast<usize>(sl.clip_index) >= clips_.size() || overall_w <= 0.005f) return;
        ActiveLayer ref_l = sl;
        ref_l.time = 0.0f;
        sample_layer_into(ref_l, scratch_pose_); // t=0 reference pose
        sample_layer_into(sl, upper_pose_);      // current recoil frame
        const i32 n_hips = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
        const i32 n_sp   = humanoid_map_[static_cast<usize>(HumanoidBone::Spine)];
        const i32 n_sp1  = humanoid_map_[static_cast<usize>(HumanoidBone::Spine1)];
        const i32 n_sp2  = humanoid_map_[static_cast<usize>(HumanoidBone::Spine2)];
        const i32 n_neck = humanoid_map_[static_cast<usize>(HumanoidBone::Neck)];
        const i32 n_head = humanoid_map_[static_cast<usize>(HumanoidBone::Head)];
        for (usize ni = 0; ni < pose_.size() && ni < upper_body_mask_.size(); ++ni) {
            const bool is_hips = (static_cast<i32>(ni) == n_hips);
            if (!upper_body_mask_[ni] && !(standing && is_hips)) continue;
            // Never snap Neck/Head with baked recoil delta — keeps eyes calmly stabilized on target!
            if (static_cast<i32>(ni) == n_neck || static_cast<i32>(ni) == n_head ||
                (ni < head_mask_.size() && head_mask_[ni])) {
                continue;
            }
            f32 bw = overall_w;
            if (static_cast<i32>(ni) == n_sp || static_cast<i32>(ni) == n_sp1 || static_cast<i32>(ni) == n_sp2) {
                bw *= standing ? 0.80f : 0.55f;
            }
            const Quat& qr = scratch_pose_[ni].rotation;
            const Quat& qc = upper_pose_[ni].rotation;
            Quat dq = math::normalize(Quat{-qr.x, -qr.y, -qr.z, qr.w} * qc);
            if (dq.w < 0.0f) dq = {-dq.x, -dq.y, -dq.z, -dq.w};
            const Quat bq = math::nlerp(Quat{0.0f, 0.0f, 0.0f, 1.0f}, dq, bw);
            pose_[ni].rotation = math::normalize(pose_[ni].rotation * bq);
            if (standing && is_hips) {
                pose_[ni].translation = pose_[ni].translation +
                    (upper_pose_[ni].translation - scratch_pose_[ni].translation) * overall_w;
            }
        }
    };
    if (has_deferred_shoot_base) {
        apply_additive_shoot_delta(deferred_shoot_base, deferred_shoot_base.weight, true);
    } else if (has_deferred_shoot_upper) {
        apply_additive_shoot_delta(upper_layer_, upper_layer_.weight, false);
    }

    apply_secondary_motion(safe_dt, state);
    apply_hit_muscles(safe_dt);

    // 5.5. Smooth Physical Get-Up Blend from Ragdoll Floor Pose -> Live Standing Locomotion (zero pop!)
    if (ragdoll_getup_t_ < ragdoll_getup_dur_ && ragdoll_getup_pose_.size() == pose_.size()) {
        ragdoll_getup_t_ += safe_dt;
        const f32 u = std::clamp(ragdoll_getup_t_ / std::max(ragdoll_getup_dur_, 1e-4f), 0.0f, 1.0f);
        const f32 w = u * u * (3.0f - 2.0f * u); // Smoothstep S-curve
        for (usize i = 0; i < pose_.size(); ++i) {
            pose_[i].translation = math::lerp(ragdoll_getup_pose_[i].translation, pose_[i].translation, w);
            pose_[i].scale       = math::lerp(ragdoll_getup_pose_[i].scale,       pose_[i].scale,       w);
            const Quat& a = ragdoll_getup_pose_[i].rotation;
            Quat b = pose_[i].rotation;
            if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f) {
                b = {-b.x, -b.y, -b.z, -b.w};
            }
            pose_[i].rotation = math::normalize(Quat{
                a.x + (b.x - a.x) * w,
                a.y + (b.y - a.y) * w,
                a.z + (b.z - a.z) * w,
                a.w + (b.w - a.w) * w
            });
        }
    }

    // 5.54. Smart Retarget Live Trims (arm drop/spread, spine pitch, hips height ground trim)
    apply_smart_retarget_trims();

    // 5.55. Arm Spread: open the shoulders so idle unarmed arms do not hang against the body.
    apply_arm_spread(safe_dt, state);

    // 5.58. Stage 3 Procedural Head & Chest Look-At (before Joint Limits so human ROM limits always protect the neck!)
    apply_look_at(safe_dt, state);

    // 5.6. Joint Limits: Jolt Swing-Twist range-of-motion clamp (no hyperextended elbows / knees, no arms
    //      folding through the chest) on the animated pose, before two-handed Weapon Grip & Foot IK.
    apply_joint_limits();

    // 5.7. Support-hand Weapon Grip IK: pins the off-hand onto the final joint-limited weapon socket.
    apply_weapon_grip(safe_dt);

    // 6. Compute World Node Matrices, 2-Bone Foot IK Grounding & Socket Transforms
    renderer::node_world_matrices(model_, pose_, world_mats_);
    apply_foot_ik(safe_dt, state, ground_query);
    resolve_sockets();

    // 7. Update Runtime Telemetry & Clip-Synced Footstep + Custom AnimNotifies
    if (active_state_ >= 0 && static_cast<usize>(active_state_) < states_.size()) {
        const AnimStateNode& st = states_[static_cast<usize>(active_state_)];
        state.active_state_name = st.name;
        // the clip really playing (e.g. Run Left while the state is Run)
        state.active_anim_slot = base_layers_.empty() ? st.slot : base_layers_.back().slot;
        if (!base_layers_.empty()) {
            const ActiveLayer& top = base_layers_.back();
            state.active_clip_time = top.time;
            if (top.clip_index >= 0 && static_cast<usize>(top.clip_index) < clips_.size()) {
                const f32 dur = clips_[static_cast<usize>(top.clip_index)].duration;
                state.active_clip_duration = dur;
                if (dur > 1e-4f) {
                    f32 ph = std::fmod(top.time / dur, 1.0f);
                    if (ph < 0.0f) ph += 1.0f;
                    active_clip_phase_ = ph;
                } else {
                    active_clip_phase_ = 0.0f;
                }
                if (st.emit_footsteps && dur > 0.1f && state.grounded && state.horizontal_speed > 0.5f) {
                    const f32 phase = std::fmod(top.time / dur, 1.0f);
                    // Direction-aware crossing: a clip played in reverse (walking backwards) moves its phase
                    // DOWN, which the old forward-only test treated as a wrap -> a footstep EVERY frame.
                    const f32 p0 = prev_norm_phase_;
                    const bool rev = top.reverse;
                    auto crossed = [&](f32 mark) {
                        if (!rev) {
                            return p0 <= phase ? (p0 < mark && phase >= mark) : (mark > p0 || mark <= phase);
                        }
                        return p0 >= phase ? (p0 > mark && phase <= mark) : (mark < p0 || mark >= phase);
                    };
                    // Ignore big jumps (state switch / crossfade restart) so they cannot fire spurious steps.
                    const f32 raw = std::abs(phase - p0);
                    const f32 step_d = std::min(raw, 1.0f - raw);
                    if (step_d < 0.35f && (crossed(st.footstep_phase_a) || crossed(st.footstep_phase_b))) {
                        const bool right_foot = crossed(st.footstep_phase_b);
                        PawnAudioEvent ev;
                        ev.cue = right_foot ? PawnAudioCue::FootstepRight : PawnAudioCue::FootstepLeft;
                        ev.surface = state.current_surface;
                        ev.position = state.feet_pos;
                        ev.volume = (state.is_crouching ? 0.42f : (state.is_sprinting ? 1.0f : 0.72f)) * (rev ? 0.55f : 1.0f);
                        ev.pitch = 1.0f;
                        out_audio.push_back(std::move(ev));
                        state.ev_footstep = true;
                    }
                    prev_norm_phase_ = phase;
                }
            }
        }
    }

    // Evaluate custom user/authored AnimNotifies on active base and upper-body clip layers.
    if (!notifies_.empty()) {
        if (!base_layers_.empty()) {
            evaluate_layer_notifies(base_layers_.back(), prev_base_notify_clip_, prev_base_notify_phase_,
                                    state, out_audio);
        } else {
            prev_base_notify_clip_ = -1;
        }
        if (upper_layer_active_ && upper_layer_.weight > 0.1f) {
            evaluate_layer_notifies(upper_layer_, prev_upper_notify_clip_, prev_upper_notify_phase_,
                                    state, out_audio);
        } else {
            prev_upper_notify_clip_ = -1;
        }
    }
}

void CharacterAnimator::apply_foot_ik(f32 dt, const PawnRuntimeState& state, const FootGroundQuery& ground_query) {
    const f32 alpha = (dt > 0.0f) ? (1.0f - std::exp(-dt * std::max(foot_ik_blend_speed, 1.0f))) : 1.0f;
    const f32 norm_alpha = (dt > 0.0f) ? (1.0f - std::exp(-dt * std::max(foot_ik_blend_speed * 0.85f, 1.0f))) : 1.0f;
    const bool allow_ik = foot_ik_enabled && static_cast<bool>(ground_query) && state.grounded &&
                          !state.is_sliding && !is_ragdoll_getup_active() && !pe_.active &&
                          !world_mats_.empty() && !pose_.empty();

    const i32 hips = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
    const i32 l_up = humanoid_map_[static_cast<usize>(HumanoidBone::LeftUpperLeg)];
    const i32 l_lo = humanoid_map_[static_cast<usize>(HumanoidBone::LeftLowerLeg)];
    const i32 l_ft = humanoid_map_[static_cast<usize>(HumanoidBone::LeftFoot)];
    const i32 l_to = humanoid_map_[static_cast<usize>(HumanoidBone::LeftToe)];
    const i32 r_up = humanoid_map_[static_cast<usize>(HumanoidBone::RightUpperLeg)];
    const i32 r_lo = humanoid_map_[static_cast<usize>(HumanoidBone::RightLowerLeg)];
    const i32 r_ft = humanoid_map_[static_cast<usize>(HumanoidBone::RightFoot)];
    const i32 r_to = humanoid_map_[static_cast<usize>(HumanoidBone::RightToe)];
    const bool rig_ready = (hips >= 0 && l_up >= 0 && l_lo >= 0 && l_ft >= 0 &&
                            r_up >= 0 && r_lo >= 0 && r_ft >= 0 &&
                            static_cast<usize>(hips) < pose_.size() &&
                            static_cast<usize>(l_ft) < world_mats_.size() &&
                            static_cast<usize>(r_ft) < world_mats_.size());

    if (!allow_ik || !rig_ready) {
        foot_ik_.pelvis_y = math::lerp(foot_ik_.pelvis_y, 0.0f, alpha);
        foot_ik_.left_y   = math::lerp(foot_ik_.left_y,   0.0f, alpha);
        foot_ik_.right_y  = math::lerp(foot_ik_.right_y,  0.0f, alpha);
        foot_ik_.weight   = math::lerp(foot_ik_.weight,   0.0f, alpha);
        foot_ik_.left_normal  = math::normalize(math::lerp(foot_ik_.left_normal,  Vec3{0.0f, 1.0f, 0.0f}, norm_alpha));
        foot_ik_.right_normal = math::normalize(math::lerp(foot_ik_.right_normal, Vec3{0.0f, 1.0f, 0.0f}, norm_alpha));
        foot_ik_.active   = false;
        foot_ik_.on_stairs = false;
        return;
    }

    auto draw_pos_of = [&](i32 node) -> Vec3 {
        const Mat4 m = norm_matrix_ * world_mats_[static_cast<usize>(node)];
        return {m.m[3][0], m.m[3][1], m.m[3][2]};
    };
    auto rest_draw_y_of = [&](i32 node) -> f32 {
        if (static_cast<usize>(node) >= rest_world_mats_.size()) return 0.08f;
        const Mat4 m = norm_matrix_ * rest_world_mats_[static_cast<usize>(node)];
        return std::clamp(m.m[3][1], 0.0f, 0.25f);
    };

    const Vec3 h_l_draw = draw_pos_of(l_up);
    const Vec3 h_r_draw = draw_pos_of(r_up);
    const Vec3 k_l_draw = draw_pos_of(l_lo);
    const Vec3 k_r_draw = draw_pos_of(r_lo);
    const Vec3 p_l_draw = draw_pos_of(l_ft);
    const Vec3 p_r_draw = draw_pos_of(r_ft);
    const Vec3 t_l_draw = (l_to >= 0 && static_cast<usize>(l_to) < world_mats_.size())
                              ? draw_pos_of(l_to) : (p_l_draw + Vec3{0.0f, 0.0f, 0.14f});
    const Vec3 t_r_draw = (r_to >= 0 && static_cast<usize>(r_to) < world_mats_.size())
                              ? draw_pos_of(r_to) : (p_r_draw + Vec3{0.0f, 0.0f, 0.14f});

    // Dynamic leg-length-aware reach (adapts cleanly to short, standard, and tall characters!)
    const f32 leg_len_l = math::length(k_l_draw - h_l_draw) + math::length(p_l_draw - k_l_draw);
    const f32 leg_len_r = math::length(k_r_draw - h_r_draw) + math::length(p_r_draw - k_r_draw);
    const f32 avg_leg_len = std::max(0.35f, 0.5f * (leg_len_l + leg_len_r));
    const f32 reach = std::min(std::max(0.05f, foot_ik_max_reach), avg_leg_len * 0.58f);

    const f32 model_rot_y = std::atan2(std::cos(state.body_yaw), std::sin(state.body_yaw));
    const Quat q_char = math::axis_angle({0.0f, 1.0f, 0.0f}, model_rot_y);
    const Quat q_char_inv = rt_quat_conj(q_char);

    // Multi-Point Adaptive Foot Probe (Ankle + Toe per foot = 4 surface probes!)
    struct FootProbe {
        bool hit_ank = false, hit_toe = false;
        f32 gy_ank = 0.0f, gy_toe = 0.0f;
        Vec3 gn_ank{0.0f, 1.0f, 0.0f}, gn_toe{0.0f, 1.0f, 0.0f};
        bool on_stair = false;
        f32 gy_final = 0.0f;
        Vec3 gn_final{0.0f, 1.0f, 0.0f};
        bool valid = false;
    };
    auto probe_foot = [&](const Vec3& p_ank_d, const Vec3& p_toe_d) -> FootProbe {
        FootProbe fp{};
        fp.gy_ank = state.feet_pos.y;
        fp.gy_toe = state.feet_pos.y;
        const Vec3 w_a = state.feet_pos + rot_vec(q_char, p_ank_d);
        const Vec3 w_t = state.feet_pos + rot_vec(q_char, p_toe_d);
        fp.hit_ank = ground_query(w_a.x, w_a.z, state.feet_pos.y, fp.gy_ank, fp.gn_ank);
        if (foot_ik_stair_adapt) {
            fp.hit_toe = ground_query(w_t.x, w_t.z, state.feet_pos.y, fp.gy_toe, fp.gn_toe);
        }
        if (fp.hit_ank && math::length(fp.gn_ank) > 1e-4f) fp.gn_ank = math::normalize(fp.gn_ank);
        if (fp.hit_toe && math::length(fp.gn_toe) > 1e-4f) fp.gn_toe = math::normalize(fp.gn_toe);

        if (fp.hit_ank && fp.hit_toe) {
            const f32 dz_step = fp.gy_toe - fp.gy_ank;
            const bool flat_treads = (fp.gn_ank.y > 0.985f && fp.gn_toe.y > 0.985f);
            if (flat_treads && std::abs(dz_step) > 0.045f && std::abs(dz_step) <= reach) {
                // Smart Stair Riser Detected! Keep foot level on tread & prevent toe clipping into upper riser.
                fp.on_stair = true;
                fp.gn_final = {0.0f, 1.0f, 0.0f};
                if (dz_step > 0.045f) {
                    const bool toe_clips = (state.feet_pos.y + p_toe_d.y < fp.gy_toe + 0.025f);
                    fp.gy_final = (state.horizontal_speed > 0.15f || toe_clips) ? fp.gy_toe : fp.gy_ank;
                } else {
                    // Toe hanging over lower step: support heel firmly on the upper tread!
                    fp.gy_final = fp.gy_ank;
                }
            } else {
                // Smooth slope / ramp / uneven floor: continuous height blend + averaged normal
                fp.gy_final = 0.70f * fp.gy_ank + 0.30f * fp.gy_toe;
                fp.gn_final = math::normalize(fp.gn_ank + fp.gn_toe);
            }
            fp.valid = true;
        } else if (fp.hit_ank) {
            fp.gy_final = fp.gy_ank;
            fp.gn_final = fp.gn_ank;
            fp.valid = true;
        } else if (fp.hit_toe) {
            fp.gy_final = fp.gy_toe;
            fp.gn_final = fp.gn_toe;
            fp.valid = true;
        }
        return fp;
    };

    FootProbe fp_l = probe_foot(p_l_draw, t_l_draw);
    FootProbe fp_r = probe_foot(p_r_draw, t_r_draw);

    // Cross-foot Stair Detection: left & right feet resting on two distinct flat treads
    const bool lr_stair = foot_ik_stair_adapt && fp_l.valid && fp_r.valid &&
                          fp_l.gn_ank.y > 0.985f && fp_r.gn_ank.y > 0.985f &&
                          std::abs(fp_l.gy_final - fp_r.gy_final) > 0.06f &&
                          std::abs(fp_l.gy_final - fp_r.gy_final) <= reach;
    foot_ik_.on_stairs = foot_ik_stair_adapt && (fp_l.on_stair || fp_r.on_stair || lr_stair);
    if (foot_ik_.on_stairs) {
        if (fp_l.gn_ank.y > 0.985f) fp_l.gn_final = {0.0f, 1.0f, 0.0f};
        if (fp_r.gn_ank.y > 0.985f) fp_r.gn_final = {0.0f, 1.0f, 0.0f};
    }

    const f32 raw_dl = fp_l.valid ? std::clamp(fp_l.gy_final - state.feet_pos.y, -reach, reach) : 0.0f;
    const f32 raw_dr = fp_r.valid ? std::clamp(fp_r.gy_final - state.feet_pos.y, -reach, reach) : 0.0f;

    const f32 fade_h = std::max(foot_ik_lift_fade, 0.05f);
    const f32 lift_l = std::max(0.0f, p_l_draw.y - rest_draw_y_of(l_ft));
    const f32 lift_r = std::max(0.0f, p_r_draw.y - rest_draw_y_of(r_ft));
    auto smoothstep01 = [](f32 x) -> f32 {
        x = std::clamp(x, 0.0f, 1.0f);
        return x * x * (3.0f - 2.0f * x);
    };
    const f32 plant_l = 1.0f - smoothstep01(lift_l / fade_h);
    const f32 plant_r = 1.0f - smoothstep01(lift_r / fade_h);

    // Gentle attenuation during Turn-in-Place so pivoting feet glide smoothly without fighting the turn clip.
    const f32 turn_damp = turning_ ? 0.35f : 1.0f;

    // Adaptive Anti-Penetration: C1 smooth downward/upward plant blending + smooth upward clearance
    // so swinging feet never slice through solid geometry and never hit a discontinuous step cliff!
    auto adaptive_foot_dy = [&](f32 raw_d, f32 lift, f32 plant) -> f32 {
        const f32 blended = raw_d * plant;
        if (foot_ik_stair_adapt && raw_d > 0.0f) {
            const f32 pen = std::max(0.0f, raw_d - lift);
            const f32 clearance = (pen * pen) / (pen + 0.015f);
            return std::clamp(std::max(blended, clearance), -reach, reach) * turn_damp;
        }
        return blended * turn_damp;
    };

    const f32 target_l = adaptive_foot_dy(raw_dl, lift_l, plant_l);
    const f32 target_r = adaptive_foot_dy(raw_dr, lift_r, plant_r);

    // Adaptive Pelvis Drop: lowers hips when stepping down; while moving on slopes, blends with the
    // steady ground envelope so hips glide smoothly instead of pumping every stride as the rear foot lifts!
    const f32 instant_pelvis = std::min(0.0f, std::min(target_l, target_r));
    const f32 steady_pelvis  = std::min(0.0f, std::min(raw_dl, raw_dr)) * 0.65f * turn_damp;
    const f32 move_w = smoothstep01((state.horizontal_speed - 0.15f) / 0.85f);
    f32 target_pelvis = math::lerp(instant_pelvis, steady_pelvis, 0.55f * move_w);
    if (foot_ik_.on_stairs) {
        const f32 split = std::abs(target_l - target_r);
        if (split > 0.10f) {
            target_pelvis -= 0.025f * std::clamp((split - 0.10f) / 0.22f, 0.0f, 1.0f);
        }
    }
    target_pelvis = std::clamp(target_pelvis, -reach * 0.90f, 0.0f);

    // Smooth target normals (fade to flat {0,1,0} while foot is lifted or pivoting in place!)
    const Vec3 want_nl = (fp_l.valid && foot_ik_ankle_align)
                             ? math::normalize(math::lerp(Vec3{0.0f, 1.0f, 0.0f}, fp_l.gn_final, plant_l * turn_damp))
                             : Vec3{0.0f, 1.0f, 0.0f};
    const Vec3 want_nr = (fp_r.valid && foot_ik_ankle_align)
                             ? math::normalize(math::lerp(Vec3{0.0f, 1.0f, 0.0f}, fp_r.gn_final, plant_r * turn_damp))
                             : Vec3{0.0f, 1.0f, 0.0f};

    const f32 pelvis_alpha = (dt > 0.0f) ? (1.0f - std::exp(-dt * std::clamp(foot_ik_blend_speed * 0.50f, 3.0f, 9.0f))) : 1.0f;
    foot_ik_.pelvis_y = math::lerp(foot_ik_.pelvis_y, target_pelvis, pelvis_alpha);
    foot_ik_.left_y   = math::lerp(foot_ik_.left_y,   target_l,      alpha);
    foot_ik_.right_y  = math::lerp(foot_ik_.right_y,  target_r,      alpha);
    foot_ik_.weight   = math::lerp(foot_ik_.weight,   1.0f,          alpha);
    foot_ik_.left_normal  = math::normalize(math::lerp(foot_ik_.left_normal,  want_nl, norm_alpha));
    foot_ik_.right_normal = math::normalize(math::lerp(foot_ik_.right_normal, want_nr, norm_alpha));

    const bool has_slope_l = foot_ik_ankle_align && foot_ik_.left_normal.y < 0.9995f;
    const bool has_slope_r = foot_ik_ankle_align && foot_ik_.right_normal.y < 0.9995f;
    if (std::abs(foot_ik_.pelvis_y) < 1e-4f &&
        std::abs(foot_ik_.left_y)   < 1e-4f &&
        std::abs(foot_ik_.right_y)  < 1e-4f &&
        !has_slope_l && !has_slope_r) {
        foot_ik_.active = false;
        return;
    }

    // 1. Apply pelvis vertical shift in hips-parent local coordinates
    if (std::abs(foot_ik_.pelvis_y) > 1e-5f) {
        const Vec3 raw_delta = Vec3{0.0f, foot_ik_.pelvis_y, 0.0f} * (1.0f / std::max(norm_scale_, 1e-9f));
        const Vec3 o = math::transform_point(hips_parent_world_inv_, {0.0f, 0.0f, 0.0f});
        pose_[static_cast<usize>(hips)].translation =
            pose_[static_cast<usize>(hips)].translation + (math::transform_point(hips_parent_world_inv_, raw_delta) - o);
        renderer::node_world_matrices(model_, pose_, world_mats_);
    }

    // 2. Solve analytical 2-Bone IK for both legs with flip-proof anatomical knee pole + smooth ankle alignment!
    const Mat4 inv_norm = math::inverse_affine(norm_matrix_);
    auto solve_leg = [&](i32 up, i32 lo, i32 ft,
                         const Vec3& h_draw, const Vec3& p_draw, const Vec3& t_draw,
                         f32 dy, const Vec3& world_normal) {
        if (std::abs(dy - foot_ik_.pelvis_y) > 1e-4f || std::abs(dy) > 1e-4f) {
            const Vec3 target_draw{p_draw.x, p_draw.y + dy, p_draw.z};
            // Knee pole = the ANIMATION's own knee bend plane (live FK pose, after the pelvis shift).
            // The IK then only changes how much the knee bends, never which way it points, so a tiny
            // ground offset can no longer snap/twist the leg into a different plane mid-stride.
            const Vec3 hip_now  = draw_pos_of(up);
            const Vec3 knee_now = draw_pos_of(lo);
            Vec3 axis = target_draw - hip_now;
            const f32 axis_len = math::length(axis);
            axis = axis_len > 1e-5f ? axis * (1.0f / axis_len) : Vec3{0.0f, -1.0f, 0.0f};
            Vec3 bend = (knee_now - hip_now);
            bend = bend - axis * math::dot(bend, axis);
            const f32 bend_len = math::length(bend);
            Vec3 knee_dir;
            if (bend_len > 0.015f) {
                knee_dir = bend * (1.0f / bend_len);
            } else {
                // Nearly straight leg: fall back to the anatomical forward (toe direction blended with +Z).
                Vec3 foot_fwd{0.0f, 0.0f, 1.0f};
                const Vec3 ft_xz{t_draw.x - p_draw.x, 0.0f, t_draw.z - p_draw.z};
                const f32 ft_len = math::length(ft_xz);
                if (ft_len > 0.02f) foot_fwd = ft_xz * (1.0f / ft_len);
                knee_dir = foot_fwd * 0.50f + Vec3{0.0f, 0.0f, 1.0f} * 0.50f;
                knee_dir.y = 0.0f;
                knee_dir = math::normalize(knee_dir);
            }
            (void)h_draw;
            const Vec3 pole_draw  = knee_now + knee_dir * 0.50f;
            const Vec3 target_raw = math::transform_point(inv_norm, target_draw);
            const Vec3 pole_raw   = math::transform_point(inv_norm, pole_draw);
            (void)ik_two_bone(up, lo, ft, target_raw, &pole_raw, nullptr);
        }

        // 3. Adaptive Ankle Surface-Normal Alignment (hugs slopes/ramps, stays level on flat stair treads!)
        if (foot_ik_ankle_align && world_normal.y < 0.9995f) {
            renderer::node_world_matrices(model_, pose_, world_mats_);
            const Vec3 n_draw = math::normalize(rt_rot_vec(q_char_inv, world_normal));
            Quat q_tilt = rt_from_to_quat({0.0f, 1.0f, 0.0f}, n_draw);
            q_tilt = rt_clamp_quat_angle(q_tilt, std::clamp(foot_ik_max_ankle_deg, 0.0f, 55.0f));
            if (rt_quat_angle_deg(q_tilt) > 0.15f) {
                const Quat R_ft = rt_mat4_rot_quat(norm_matrix_ * world_mats_[static_cast<usize>(ft)]);
                const i32 par = model_.nodes[static_cast<usize>(ft)].parent;
                const Quat R_par = (par >= 0 && static_cast<usize>(par) < world_mats_.size())
                                       ? rt_mat4_rot_quat(norm_matrix_ * world_mats_[static_cast<usize>(par)])
                                       : Quat{0.0f, 0.0f, 0.0f, 1.0f};
                pose_[static_cast<usize>(ft)].rotation = math::normalize(rt_quat_conj(R_par) * (q_tilt * R_ft));
            }
        }
    };

    solve_leg(l_up, l_lo, l_ft, h_l_draw, p_l_draw, t_l_draw, foot_ik_.left_y,  foot_ik_.left_normal);
    solve_leg(r_up, r_lo, r_ft, h_r_draw, p_r_draw, t_r_draw, foot_ik_.right_y, foot_ik_.right_normal);
    renderer::node_world_matrices(model_, pose_, world_mats_);
    foot_ik_.active = true;
}

void CharacterAnimator::evaluate_layer_notifies(const ActiveLayer& layer, i32& prev_clip, f32& prev_phase,
                                                const PawnRuntimeState& state,
                                                std::vector<PawnAudioEvent>& out_audio) {
    if (layer.clip_index < 0 || static_cast<usize>(layer.clip_index) >= clips_.size()) {
        prev_clip = -1;
        return;
    }
    const CharacterAnimClip& clip = clips_[static_cast<usize>(layer.clip_index)];
    if (clip.duration <= 1e-4f) return;

    const f32 norm_t = layer.time / clip.duration;
    f32 phase = layer.loop ? std::fmod(norm_t, 1.0f) : std::clamp(norm_t, 0.0f, 1.0f);
    if (phase < 0.0f) phase += 1.0f;

    auto ieq = [](std::string_view a, std::string_view b) -> bool {
        if (a.size() != b.size()) return false;
        for (usize i = 0; i < a.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(a[i])) !=
                std::tolower(static_cast<unsigned char>(b[i]))) {
                return false;
            }
        }
        return true;
    };

    const bool clip_changed = (prev_clip != layer.clip_index);
    const f32 p0 = clip_changed ? (layer.reverse ? 1.0f : 0.0f) : prev_phase;
    const bool rev = layer.reverse;
    const f32 raw_d = std::abs(phase - p0);
    const f32 step_d = layer.loop ? std::min(raw_d, 1.0f - raw_d) : raw_d;

    if (step_d < 0.45f) {
        const f32 model_rot_y = std::atan2(std::cos(state.body_yaw), std::sin(state.body_yaw));
        const Quat q_char = math::axis_angle({0.0f, 1.0f, 0.0f}, model_rot_y);

        for (usize ni = 0; ni < notifies_.size(); ++ni) {
            const AnimNotify& n = notifies_[ni];
            if (!n.enabled) continue;
            if (n.clip_name != "*" && !ieq(n.clip_name, clip.name)) continue;
            const f32 mark = std::clamp(n.phase, 0.0f, 1.0f);

            bool crossed = false;
            if (clip_changed) {
                if (!rev) {
                    crossed = (mark >= 0.0f && mark <= phase);
                } else {
                    crossed = (mark <= 1.0f && mark >= phase);
                }
            } else if (!rev) {
                const bool wrapped = (phase < p0) && layer.loop;
                crossed = wrapped ? (mark > p0 || mark <= phase) : (p0 < mark && phase >= mark);
            } else {
                const bool wrapped = (phase > p0) && layer.loop;
                crossed = wrapped ? (mark < p0 || mark >= phase) : (p0 > mark && phase <= mark);
            }
            if (!crossed) continue;
            last_fired_notify_idx_ = static_cast<i32>(ni);
            last_fired_notify_pulse_ = 1.0f;

            // Resolve world position (optional socket in param_str, else feet_pos)
            Vec3 wpos = state.feet_pos;
            if (!n.param_str.empty()) {
                if (const PawnSocket* sock = find_socket(n.param_str)) {
                    const Vec3 sp{sock->world_transform.m[3][0],
                                  sock->world_transform.m[3][1],
                                  sock->world_transform.m[3][2]};
                    wpos = state.feet_pos + rot_vec(q_char, sp);
                }
            }

            FiredAnimNotify fired;
            fired.kind = n.kind;
            fired.event_name = n.event_name;
            fired.clip_name = clip.name;
            fired.param_str = n.param_str;
            fired.param_float = n.param_float;
            fired.phase = mark;
            fired.world_pos = wpos;
            fired_notifies_.push_back(fired);

            if (n.kind == AnimNotifyKind::Sound) {
                PawnAudioEvent ev;
                ev.cue = PawnAudioCue::Interact;
                if (ieq(n.event_name, "FootstepLeft"))       ev.cue = PawnAudioCue::FootstepLeft;
                else if (ieq(n.event_name, "FootstepRight")) ev.cue = PawnAudioCue::FootstepRight;
                else if (ieq(n.event_name, "Fire"))          ev.cue = PawnAudioCue::Fire;
                else if (ieq(n.event_name, "Reload"))        ev.cue = PawnAudioCue::Reload;
                else if (ieq(n.event_name, "Jump"))          ev.cue = PawnAudioCue::Jump;
                else if (ieq(n.event_name, "Land") || ieq(n.event_name, "LandSoft")) ev.cue = PawnAudioCue::LandSoft;
                else if (ieq(n.event_name, "LandHard"))      ev.cue = PawnAudioCue::LandHard;
                else if (ieq(n.event_name, "Slide"))         ev.cue = PawnAudioCue::Slide;
                ev.surface = state.current_surface;
                ev.position = wpos;
                ev.volume = std::clamp(n.param_float > 0.0f ? n.param_float : 0.85f, 0.05f, 2.0f);
                ev.pitch = 1.0f;
                if (!n.param_str.empty() && find_socket(n.param_str) == nullptr) {
                    ev.custom_wav_path = n.param_str;
                }
                out_audio.push_back(std::move(ev));
            }
        }
    }

    prev_clip = layer.clip_index;
    prev_phase = phase;
}

bool CharacterAnimator::evaluate_skinning(std::vector<std::vector<renderer::Vertex>>& out_prim_vertices,
                                          bool hide_head_for_fps) const {
    if (!has_model_) return false;

    // Fold norm_matrix_ (and optional FPS head hiding) into bone world matrices ONCE per bone
    // using a persistent scratch buffer -> zero per-frame heap alloc & single-pass vertex skinning!
    const usize n_nodes = world_mats_.size();
    skin_worlds_scratch_.resize(n_nodes);
    const Mat4 head_collapse = math::scale({0.0001f, 0.0001f, 0.0001f});
    for (usize i = 0; i < n_nodes; ++i) {
        if (hide_head_for_fps && i < head_mask_.size() && head_mask_[i]) {
            skin_worlds_scratch_[i] = norm_matrix_ * world_mats_[i] * head_collapse;
        } else {
            skin_worlds_scratch_[i] = norm_matrix_ * world_mats_[i];
        }
    }

    out_prim_vertices.resize(model_.primitives.size());
    for (usize pi = 0; pi < model_.primitives.size(); ++pi) {
        const renderer::ModelPrimitive& prim = model_.primitives[pi];
        renderer::skin_primitive(model_, prim, skin_worlds_scratch_, out_prim_vertices[pi]);
        // Only unskinned + unparented static fallback primitives bypass skin_worlds_scratch_.
        const bool used_world_mat =
            (prim.skin >= 0 && static_cast<usize>(prim.skin) < model_.skins.size() &&
             prim.joints.size() == prim.mesh.vertices.size()) ||
            (prim.node >= 0 && static_cast<usize>(prim.node) < n_nodes);
        if (!used_world_mat) {
            for (renderer::Vertex& v : out_prim_vertices[pi]) {
                v.position = v.position * norm_scale_ + norm_offset_;
            }
        }
    }
    return true;
}

void CharacterAnimator::resolve_sockets() {
    for (PawnSocket& s : sockets_) {
        if (s.resolved_node < 0 || static_cast<usize>(s.resolved_node) >= model_.nodes.size()) {
            s.resolved_node = model_.find_node(s.bone_name);
            if (s.resolved_node < 0) {
                const HumanoidBone hb = BoneNameNormalizer::classify(s.bone_name);
                if (hb != HumanoidBone::Unknown) {
                    s.resolved_node = humanoid_map_[static_cast<usize>(hb)];
                }
            }
        }
        const Mat4 local = math::compose(s.local_offset, euler_deg_to_quat(s.local_rotation_deg), s.local_scale);
        if (s.resolved_node >= 0 && static_cast<usize>(s.resolved_node) < world_mats_.size()) {
            Mat4 w = norm_matrix_ * world_mats_[static_cast<usize>(s.resolved_node)] * local;
            // Live physical pistol backward kickback & muzzle flip in WeaponR local gun space
            // (gun space: +Z barrel forward, +Y slide up, +X gun left -> -Z moves gun STRAIGHT BACK!).
            if (armed_ && secondary_motion && !pe_.active && s.name == "WeaponR") {
                const f32 str = secondary_strength;
                const f32 kick_m = std::clamp(sec_.rec_kick_back.x * 0.01f * str, -0.012f, 0.055f);
                const f32 flip_rad = math::radians(std::clamp(sec_.rec_arm_flip.x * 0.35f * str, -3.5f, 10.0f));
                const f32 roll_rad = math::radians(std::clamp(sec_.rec_twist.x * 0.40f * str, -2.5f, 4.0f));
                if (std::abs(kick_m) > 1e-5f || std::abs(flip_rad) > 1e-5f) {
                    const Mat4 recoil_xf = math::translate(Vec3{0.0f, kick_m * 0.22f, -kick_m}) *
                                           math::rotate(Vec3{1.0f, 0.0f, 0.0f}, -flip_rad) *
                                           math::rotate(Vec3{0.0f, 0.0f, 1.0f},  roll_rad);
                    w = w * recoil_xf;
                }
            }
            s.world_transform = w;
        } else {
            s.world_transform = local;
        }
    }
}

const PawnSocket* CharacterAnimator::find_socket(std::string_view name) const noexcept {
    for (const PawnSocket& s : sockets_) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

PawnSocket* CharacterAnimator::find_socket(std::string_view name) noexcept {
    for (PawnSocket& s : sockets_) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

void CharacterAnimator::add_or_update_socket(const PawnSocket& socket) {
    if (PawnSocket* existing = find_socket(socket.name)) {
        *existing = socket;
    } else {
        sockets_.push_back(socket);
    }
    resolve_sockets();
}

u32 CharacterAnimator::detected_humanoid_bone_count() const noexcept {
    u32 count = 0;
    for (usize i = 1; i < kHumanoidBoneCount; ++i) {
        if (humanoid_map_[i] >= 0) ++count;
    }
    return count;
}

} // namespace nova::gameplay
