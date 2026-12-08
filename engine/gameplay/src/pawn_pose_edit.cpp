// Pose Editor: per-clip pose corrections, live FK / IK edit session, weapon grip (support-hand IK + finger
// shapes) and their .nova.pose.json files. Part of CharacterAnimator (see pawn_animation.hpp).
#include "nova/gameplay/pawn_animation.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace nova::gameplay {

namespace {

Quat qconj(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }
Quat qmul(const Quat& a, const Quat& b) { return math::normalize(a * b); }
Quat qident() { return {0.0f, 0.0f, 0.0f, 1.0f}; }
bool is_ident(const Quat& q) { return std::abs(q.w) > 0.99999f; }

// Geodesic SO(3) quaternion blend supporting both interpolation [0..1] AND overshoot/anticipation (t < 0 or t > 1)!
Quat qblend_unclamped(const Quat& a, Quat b, f32 t) {
    if (std::abs(t) < 1e-5f) return a;
    if (std::abs(t - 1.0f) < 1e-5f) return b;
    const f32 dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0.0f) b = {-b.x, -b.y, -b.z, -b.w};
    if (t >= 0.0f && t <= 1.0f) {
        return math::nlerp(a, b, t);
    }
    // Extrapolate smoothly along the exact shortest-arc axis from a -> b
    Quat rel = qmul(qconj(a), b);
    if (rel.w < 0.0f) rel = {-rel.x, -rel.y, -rel.z, -rel.w};
    const Vec3 v{rel.x, rel.y, rel.z};
    const f32 vlen = math::length(v);
    if (vlen < 1e-6f) return a;
    const f32 half_angle = std::atan2(vlen, std::clamp(rel.w, -1.0f, 1.0f));
    const f32 full_angle = 2.0f * half_angle;
    return qmul(a, math::axis_angle(v * (1.0f / vlen), full_angle * t));
}

const char* pose_easing_key(PoseEasing e) noexcept {
    switch (e) {
    case PoseEasing::Smooth:    return "smooth";
    case PoseEasing::Linear:    return "linear";
    case PoseEasing::Stepped:   return "stepped";
    case PoseEasing::EaseIn:    return "ease_in";
    case PoseEasing::EaseOut:   return "ease_out";
    case PoseEasing::Overshoot: return "overshoot";
    default:                    return "smooth";
    }
}

PoseEasing parse_pose_easing(std::string_view s) noexcept {
    if (s == "linear")    return PoseEasing::Linear;
    if (s == "stepped")   return PoseEasing::Stepped;
    if (s == "ease_in")   return PoseEasing::EaseIn;
    if (s == "ease_out")  return PoseEasing::EaseOut;
    if (s == "overshoot") return PoseEasing::Overshoot;
    return PoseEasing::Smooth;
}

// Rotation part of an affine matrix as a quaternion (columns normalized)
Quat world_rot(const Mat4& m) {
    Mat4 r = Mat4::identity();
    for (int c = 0; c < 3; ++c) {
        const Vec3 col{m.m[c][0], m.m[c][1], m.m[c][2]};
        const f32 len = math::length(col);
        for (int k = 0; k < 3; ++k) r.m[c][k] = len > 1e-12f ? m.m[c][k] / len : (c == k ? 1.0f : 0.0f);
    }
    return math::normalize(math::to_quat(r));
}
Vec3 world_pos(const Mat4& m) { return {m.m[3][0], m.m[3][1], m.m[3][2]}; }

// Shortest rotation taking direction a onto direction b
Quat rot_between(Vec3 a, Vec3 b) {
    a = math::normalize(a);
    b = math::normalize(b);
    const f32 d = std::clamp(math::dot(a, b), -1.0f, 1.0f);
    if (d > 0.999999f) return qident();
    Vec3 axis = math::cross(a, b);
    if (math::length(axis) < 1e-6f) {
        axis = std::abs(a.x) < 0.9f ? math::cross(a, Vec3{1.0f, 0.0f, 0.0f}) : math::cross(a, Vec3{0.0f, 1.0f, 0.0f});
    }
    return math::axis_angle(math::normalize(axis), std::acos(d));
}

// Rotate vector v by unit quaternion q
Vec3 ik_rot_vec(const Quat& q, const Vec3& v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = math::cross(u, v) * 2.0f;
    return v + t * q.w + math::cross(u, t);
}

// Applies a world-space rotation R to node n of `pose` whose world matrices are `wm`: L' = L * (W^-1 R W)
void rotate_node_world(std::vector<renderer::NodeTransform>& pose, const std::vector<Mat4>& wm, i32 n, const Quat& r) {
    if (n < 0 || static_cast<usize>(n) >= pose.size() || static_cast<usize>(n) >= wm.size()) return;
    const Quat w = world_rot(wm[static_cast<usize>(n)]);
    pose[static_cast<usize>(n)].rotation = qmul(pose[static_cast<usize>(n)].rotation, qmul(qconj(w), qmul(r, w)));
}

std::string lower(std::string_view s) {
    std::string o(s);
    for (char& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

// ---- minimal JSON reader (objects, arrays, strings, numbers, true/false/null) ----
struct JVal {
    enum class T : u8 { Null, Num, Str, Bool, Arr, Obj } t = T::Null;
    f64 num = 0.0;
    bool b = false;
    std::string str;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;
    [[nodiscard]] const JVal* get(std::string_view k) const {
        for (const auto& [kk, v] : obj) if (kk == k) return &v;
        return nullptr;
    }
    [[nodiscard]] f32 f(f32 def = 0.0f) const { return t == T::Num ? static_cast<f32>(num) : def; }
};
struct JParser {
    std::string_view s;
    usize i = 0;
    void ws() { while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i; }
    bool parse(JVal& v, int depth = 0) {
        if (depth > 64) return false;
        ws();
        if (i >= s.size()) return false;
        const char c = s[i];
        if (c == '{') {
            v.t = JVal::T::Obj;
            ++i;
            ws();
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            while (i < s.size()) {
                ws();
                JVal key;
                if (!parse(key, depth + 1) || key.t != JVal::T::Str) return false;
                ws();
                if (i >= s.size() || s[i] != ':') return false;
                ++i;
                JVal val;
                if (!parse(val, depth + 1)) return false;
                v.obj.emplace_back(std::move(key.str), std::move(val));
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            v.t = JVal::T::Arr;
            ++i;
            ws();
            if (i < s.size() && s[i] == ']') { ++i; return true; }
            while (i < s.size()) {
                JVal val;
                if (!parse(val, depth + 1)) return false;
                v.arr.push_back(std::move(val));
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == ']') { ++i; return true; }
                return false;
            }
            return false;
        }
        if (c == '"') {
            v.t = JVal::T::Str;
            ++i;
            while (i < s.size() && s[i] != '"') {
                if (s[i] == '\\' && i + 1 < s.size()) { ++i; }
                v.str.push_back(s[i++]);
            }
            if (i >= s.size()) return false;
            ++i;
            return true;
        }
        if (s.compare(i, 4, "true") == 0) { v.t = JVal::T::Bool; v.b = true; i += 4; return true; }
        if (s.compare(i, 5, "false") == 0) { v.t = JVal::T::Bool; v.b = false; i += 5; return true; }
        if (s.compare(i, 4, "null") == 0) { v.t = JVal::T::Null; i += 4; return true; }
        const usize st = i;
        while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '-' || s[i] == '+' ||
                                s[i] == '.' || s[i] == 'e' || s[i] == 'E')) ++i;
        if (st == i) return false;
        v.t = JVal::T::Num;
        v.num = std::strtod(std::string(s.substr(st, i - st)).c_str(), nullptr);
        return true;
    }
};
std::string jesc(std::string_view s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') o.push_back('\\');
        o.push_back(c);
    }
    return o;
}

} // namespace

// ============================================================================ easing & corrections at sample time

f32 eval_pose_easing(PoseEasing e, f32 t) noexcept {
    const f32 u = std::clamp(t, 0.0f, 1.0f);
    switch (e) {
    case PoseEasing::Linear:
        return u;
    case PoseEasing::Stepped:
        return (u >= 0.9999f) ? 1.0f : 0.0f;
    case PoseEasing::EaseIn:
        return u * u * u;
    case PoseEasing::EaseOut: {
        const f32 inv = 1.0f - u;
        return 1.0f - inv * inv * inv;
    }
    case PoseEasing::Overshoot: {
        constexpr f32 c1 = 1.70158f;
        constexpr f32 c3 = c1 + 1.0f;
        const f32 x = u - 1.0f;
        return 1.0f + c3 * x * x * x + c1 * x * x;
    }
    case PoseEasing::Smooth:
    default:
        return u * u * (3.0f - 2.0f * u);
    }
}

void CharacterAnimator::apply_corrections(i32 clip_index, f32 time, std::vector<renderer::NodeTransform>& dst) const {
    if (no_corrections_) return;
    if (clip_index < 0 || static_cast<usize>(clip_index) >= clips_.size()) return;
    const std::vector<Quat>* d0 = nullptr;
    const std::vector<Quat>* d1 = nullptr;
    f32 w = 0.0f;
    Vec3 hips{0.0f, 0.0f, 0.0f};
    if (pe_.active && clip_index == pe_.clip) {
        d0 = &pe_.delta;
        hips = pe_.hips;
    } else {
        auto it = pose_corr_.find(clips_[static_cast<usize>(clip_index)].name);
        if (it == pose_corr_.end() || !it->second.enabled || it->second.keys.empty()) return;
        const auto& keys = it->second.keys;
        const f32 dur = std::max(clips_[static_cast<usize>(clip_index)].duration, 1e-3f);
        f32 ph = std::fmod(std::max(time, 0.0f), dur) / dur;
        if (keys.size() == 1) {
            d0 = &keys[0].local_delta;
            hips = keys[0].hips_offset;
        } else {
            // find the keys around ph (wrapping)
            usize hi = 0;
            while (hi < keys.size() && keys[hi].phase < ph) ++hi;
            const usize a = (hi == 0) ? keys.size() - 1 : hi - 1;
            const usize b = (hi == keys.size()) ? 0 : hi;
            f32 pa = keys[a].phase, pb = keys[b].phase;
            if (pb <= pa) pb += 1.0f;
            if (ph < pa) ph += 1.0f;
            const f32 u = std::clamp((ph - pa) / std::max(pb - pa, 1e-4f), 0.0f, 1.0f);
            w = eval_pose_easing(keys[a].easing, u);
            d0 = &keys[a].local_delta;
            d1 = &keys[b].local_delta;
            hips = keys[a].hips_offset + (keys[b].hips_offset - keys[a].hips_offset) * w;
        }
    }
    const usize n = std::min(dst.size(), d0->size());
    for (usize i = 0; i < n; ++i) {
        Quat q = (*d0)[i];
        if (d1 && i < d1->size()) q = qblend_unclamped(q, (*d1)[i], w);
        if (!is_ident(q)) dst[i].rotation = qmul(dst[i].rotation, q);
    }
    const i32 hip = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
    if (hip >= 0 && static_cast<usize>(hip) < dst.size()) dst[static_cast<usize>(hip)].translation = dst[static_cast<usize>(hip)].translation + hips;
}

// ============================================================================ edit session

void CharacterAnimator::pose_edit_begin(i32 clip_index, f32 phase) {
    pe_.active = true;
    pe_.clip = clip_index;
    pose_edit_set_phase(phase);
}

void CharacterAnimator::pose_edit_end() {
    pe_ = PoseEditState{};
    pe_base_.clear();
    pe_base_world_.clear();
}

void CharacterAnimator::pose_edit_set_phase(f32 phase) {
    pe_.phase = std::clamp(phase, 0.0f, 0.9999f);
    pe_.delta.assign(model_.nodes.size(), qident());
    pe_.hips = {0.0f, 0.0f, 0.0f};
    if (pe_.clip < 0 || static_cast<usize>(pe_.clip) >= clips_.size()) return;
    const f32 t = pe_.phase * clips_[static_cast<usize>(pe_.clip)].duration;
    // stored correction at this phase becomes the starting buffer
    std::vector<renderer::NodeTransform> base;
    ActiveLayer l;
    l.clip_index = pe_.clip;
    l.time = t;
    l.lock_root_xz = true;
    const bool was = pe_.active;
    pe_.active = false;
    no_corrections_ = true;
    sample_layer_into(l, base); // clip + root lock, no corrections
    no_corrections_ = false;
    pe_base_ = base;
    std::vector<renderer::NodeTransform> corrected;
    sample_layer_into(l, corrected); // clip + stored corrections at this phase
    pe_.active = was;
    for (usize i = 0; i < corrected.size() && i < pe_.delta.size(); ++i) {
        pe_.delta[i] = qmul(qconj(base[i].rotation), corrected[i].rotation);
    }
    const i32 hip = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
    if (hip >= 0) pe_.hips = corrected[static_cast<usize>(hip)].translation - base[static_cast<usize>(hip)].translation;
    pe_.easing = pose_edit_key_easing();
    renderer::node_world_matrices(model_, pe_base_, pe_base_world_);
    pose_edit_refresh();
}

void CharacterAnimator::pose_edit_restore(const PoseEditSnapshot& s) {
    if (s.delta.size() == pe_.delta.size()) pe_.delta = s.delta;
    pe_.hips = s.hips;
    pose_edit_refresh();
}

void CharacterAnimator::pose_edit_refresh() {
    if (pe_base_.empty()) return;
    pose_ = pe_base_;
    for (usize i = 0; i < pose_.size() && i < pe_.delta.size(); ++i) pose_[i].rotation = qmul(pose_[i].rotation, pe_.delta[i]);
    const i32 hip = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
    if (hip >= 0) pose_[static_cast<usize>(hip)].translation = pose_[static_cast<usize>(hip)].translation + pe_.hips;
    renderer::node_world_matrices(model_, pose_, world_mats_);
    resolve_sockets();
}

void CharacterAnimator::pose_edit_store_from_pose() {
    for (usize i = 0; i < pose_.size() && i < pe_base_.size() && i < pe_.delta.size(); ++i) {
        pe_.delta[i] = qmul(qconj(pe_base_[i].rotation), pose_[i].rotation);
    }
    pose_edit_refresh();
}

void CharacterAnimator::pose_edit_rotate(i32 node, const Vec3& axis, f32 angle) {
    if (!pe_.active || node < 0 || static_cast<usize>(node) >= pose_.size()) return;
    pose_edit_refresh();
    rotate_node_world(pose_, world_mats_, node, math::axis_angle(math::normalize(axis), angle));
    pose_edit_store_from_pose();
    // Keep any pinned limb locked in world space unless the user is directly rotating a bone of that same limb!
    auto is_pin_limb_bone = [&](IkPinSlot slot) -> bool {
        HumanoidBone up = HumanoidBone::Unknown, lo = HumanoidBone::Unknown, end = HumanoidBone::Unknown;
        switch (slot) {
        case IkPinSlot::LeftFoot:  up = HumanoidBone::LeftUpperLeg;  lo = HumanoidBone::LeftLowerLeg;  end = HumanoidBone::LeftFoot;  break;
        case IkPinSlot::RightFoot: up = HumanoidBone::RightUpperLeg; lo = HumanoidBone::RightLowerLeg; end = HumanoidBone::RightFoot; break;
        case IkPinSlot::LeftHand:  up = HumanoidBone::LeftUpperArm;  lo = HumanoidBone::LeftLowerArm;  end = HumanoidBone::LeftHand;  break;
        case IkPinSlot::RightHand: up = HumanoidBone::RightUpperArm; lo = HumanoidBone::RightLowerArm; end = HumanoidBone::RightHand; break;
        default: return false;
        }
        return node == humanoid_map_[static_cast<usize>(up)] ||
               node == humanoid_map_[static_cast<usize>(lo)] ||
               node == humanoid_map_[static_cast<usize>(end)];
    };
    i32 skip = -1;
    for (int s = 0; s < 4; ++s) {
        if (is_pin_limb_bone(static_cast<IkPinSlot>(s))) { skip = s; break; }
    }
    pose_edit_enforce_pins(skip);
}

bool CharacterAnimator::ik_two_bone(i32 upper, i32 lower, i32 end, const Vec3& target, const Vec3* pole,
                                    const Quat* end_world_rot) {
    if (upper < 0 || lower < 0 || end < 0) return false;
    renderer::node_world_matrices(model_, pose_, world_mats_);
    const Vec3 a = world_pos(world_mats_[static_cast<usize>(upper)]);
    const Vec3 b = world_pos(world_mats_[static_cast<usize>(lower)]);
    const Vec3 c = world_pos(world_mats_[static_cast<usize>(end)]);
    const f32 l1 = math::length(b - a), l2 = math::length(c - b);
    if (l1 < 1e-6f || l2 < 1e-6f) return false;
    const Quat keep_end = end_world_rot ? *end_world_rot : world_rot(world_mats_[static_cast<usize>(end)]);
    Vec3 d = target - a;
    f32 dist = math::length(d);
    if (dist < 1e-6f) return false;
    const Vec3 dh = d * (1.0f / dist);
    dist = std::clamp(dist, std::abs(l1 - l2) + 1e-4f, l1 + l2 - 1e-4f);
    // Twist-free plane-preserving solve:
    //  A) bend the knee/elbow INSIDE its current plane to the new reach (pure hinge rotations),
    //  B) rigidly swing the whole chain so (reach dir, bend dir) match the target and pole.
    // Shortest-arc rotations of the upper bone alone would inject twist into the thigh/upper arm
    // and make the knee bend around a non-hinge axis (crossed legs, bulging skin).
    const Vec3 ac = c - a;
    const f32 ac_len = math::length(ac);
    Vec3 dh_cur = ac_len > 1e-6f ? ac * (1.0f / ac_len) : dh;
    Vec3 bend_cur = (b - a) - dh_cur * math::dot(b - a, dh_cur);
    const Vec3 pdir = pole ? (*pole - a) : (b - a);
    Vec3 bend = pdir - dh * math::dot(pdir, dh);
    if (math::length(bend) < 1e-6f) {
        bend = math::cross(dh, Vec3{0.0f, 1.0f, 0.0f});
        if (math::length(bend) < 1e-6f) bend = {1.0f, 0.0f, 0.0f};
    }
    bend = math::normalize(bend);
    if (math::length(bend_cur) < 1e-5f) {
        // straight chain: borrow the wanted bend direction, carried back into the current frame
        const Quat back = rot_between(dh, dh_cur);
        bend_cur = ik_rot_vec(back, bend);
        bend_cur = bend_cur - dh_cur * math::dot(bend_cur, dh_cur);
        if (math::length(bend_cur) < 1e-6f) bend_cur = math::cross(dh_cur, Vec3{1.0f, 0.0f, 0.0f});
    }
    bend_cur = math::normalize(bend_cur);
    const f32 ca = std::clamp((l1 * l1 + dist * dist - l2 * l2) / (2.0f * l1 * dist), -1.0f, 1.0f);
    const f32 sa = std::sqrt(std::max(0.0f, 1.0f - ca * ca));
    // A) in-plane bend
    const Vec3 nb_a = a + dh_cur * (l1 * ca) + bend_cur * (l1 * sa);
    rotate_node_world(pose_, world_mats_, upper, rot_between(b - a, nb_a - a));
    renderer::node_world_matrices(model_, pose_, world_mats_);
    {
        const Vec3 b2 = world_pos(world_mats_[static_cast<usize>(lower)]);
        const Vec3 c2 = world_pos(world_mats_[static_cast<usize>(end)]);
        const Vec3 t_a = a + dh_cur * dist;
        rotate_node_world(pose_, world_mats_, lower, rot_between(c2 - b2, t_a - b2));
        renderer::node_world_matrices(model_, pose_, world_mats_);
    }
    // B) rigid swing of the solved triangle onto the target / pole frame
    const Quat q1 = rot_between(dh_cur, dh);
    Vec3 bend_rot = ik_rot_vec(q1, bend_cur);
    bend_rot = bend_rot - dh * math::dot(bend_rot, dh);
    Quat q2 = qident();
    if (math::length(bend_rot) > 1e-6f) {
        bend_rot = math::normalize(bend_rot);
        const f32 cd = std::clamp(math::dot(bend_rot, bend), -1.0f, 1.0f);
        const f32 sd = math::dot(math::cross(bend_rot, bend), dh);
        q2 = math::axis_angle(dh, std::atan2(sd, cd));
    }
    rotate_node_world(pose_, world_mats_, upper, qmul(q2, q1));
    renderer::node_world_matrices(model_, pose_, world_mats_);
    const Quat cur = world_rot(world_mats_[static_cast<usize>(end)]);
    rotate_node_world(pose_, world_mats_, end, qmul(keep_end, qconj(cur)));
    renderer::node_world_matrices(model_, pose_, world_mats_);
    return true;
}

bool CharacterAnimator::pose_edit_ik(HumanoidBone end, const Vec3& target_draw, const Vec3* pole_draw) {
    if (!pe_.active) return false;
    HumanoidBone up = HumanoidBone::Unknown, lo = HumanoidBone::Unknown;
    switch (end) {
    case HumanoidBone::LeftHand:  up = HumanoidBone::LeftUpperArm;  lo = HumanoidBone::LeftLowerArm;  break;
    case HumanoidBone::RightHand: up = HumanoidBone::RightUpperArm; lo = HumanoidBone::RightLowerArm; break;
    case HumanoidBone::LeftFoot:  up = HumanoidBone::LeftUpperLeg;  lo = HumanoidBone::LeftLowerLeg;  break;
    case HumanoidBone::RightFoot: up = HumanoidBone::RightUpperLeg; lo = HumanoidBone::RightLowerLeg; break;
    default: return false;
    }
    pose_edit_refresh();
    const Mat4 inv = math::inverse_affine(norm_matrix_);
    const Vec3 t = math::transform_point(inv, target_draw);
    Vec3 pole{};
    if (pole_draw) pole = math::transform_point(inv, *pole_draw);
    const bool ok = ik_two_bone(humanoid_map_[static_cast<usize>(up)], humanoid_map_[static_cast<usize>(lo)],
                                humanoid_map_[static_cast<usize>(end)], t, pole_draw ? &pole : nullptr, nullptr);
    if (ok) {
        pose_edit_store_from_pose();
        // If this limb is pinned, update its pin anchor to the newly dragged target so it stays pinned there!
        int pslot = -1;
        if (end == HumanoidBone::LeftFoot) pslot = 0;
        else if (end == HumanoidBone::RightFoot) pslot = 1;
        else if (end == HumanoidBone::LeftHand) pslot = 2;
        else if (end == HumanoidBone::RightHand) pslot = 3;
        if (pslot >= 0 && pe_.pin_active[static_cast<usize>(pslot)]) {
            const i32 en = humanoid_map_[static_cast<usize>(end)];
            Vec3 np{};
            Quat nr{};
            if (node_draw_pos(en, np)) pe_.pin_target_draw[static_cast<usize>(pslot)] = np;
            if (node_draw_world_rot(en, nr)) pe_.pin_rot_draw[static_cast<usize>(pslot)] = nr;
        }
    }
    return ok;
}

void CharacterAnimator::pose_edit_move_hips(const Vec3& draw_delta) {
    if (!pe_.active) return;
    // draw -> hips-parent local units
    const Vec3 raw = draw_delta * (1.0f / std::max(norm_scale_, 1e-9f));
    const Vec3 o = math::transform_point(hips_parent_world_inv_, {0.0f, 0.0f, 0.0f});
    pe_.hips = pe_.hips + (math::transform_point(hips_parent_world_inv_, raw) - o);
    pose_edit_refresh();
    // Enforce all World-Space IK Pins (feet stay planted on the ground when lowering hips for a squat!)
    pose_edit_enforce_pins(-1);
}

std::vector<i32> CharacterAnimator::finger_nodes(bool left, int finger) const {
    static constexpr const char* kNames[] = {"thumb", "index", "middle", "ring", "pinky"};
    std::vector<i32> out;
    if (finger < 0 || finger > 4) return out;
    const std::string side = left ? "lefthand" : "righthand";
    for (int j = 1; j <= 3; ++j) {
        const std::string want = side + kNames[finger] + std::to_string(j);
        for (usize i = 0; i < model_.nodes.size(); ++i) {
            std::string n = lower(model_.nodes[i].name);
            const usize colon = n.rfind(':');
            if (colon != std::string::npos) n = n.substr(colon + 1);
            n.erase(std::remove(n.begin(), n.end(), '_'), n.end());
            if (n == want) { out.push_back(static_cast<i32>(i)); break; }
        }
    }
    return out;
}

void CharacterAnimator::pose_edit_curl_finger(bool left, int finger, f32 angle) {
    if (!pe_.active) return;
    pose_edit_refresh();
    // Mixamo-style finger joints curl about their local +X; the thumb about a tilted axis (measured on
    // gripping clips): right (-0.20,-0.62,0.76), left (-0.80,0.60,0.08).
    Vec3 axis{1.0f, 0.0f, 0.0f};
    if (finger == 0) axis = left ? math::normalize(Vec3{-0.80f, 0.60f, 0.08f}) : math::normalize(Vec3{-0.20f, -0.62f, 0.76f});
    const auto nodes = finger_nodes(left, finger);
    for (usize k = 0; k < nodes.size(); ++k) {
        const f32 share = finger == 0 ? 0.33f : (k == 0 ? 0.30f : 0.35f);
        auto& r = pose_[static_cast<usize>(nodes[k])].rotation;
        r = qmul(r, math::axis_angle(axis, angle * share * 3.0f / static_cast<f32>(std::max<usize>(nodes.size(), 1))));
    }
    pose_edit_store_from_pose();
}

void CharacterAnimator::pose_edit_reset_node(i32 node) {
    if (!pe_.active || node < 0 || static_cast<usize>(node) >= pe_.delta.size()) return;
    pe_.delta[static_cast<usize>(node)] = qident();
    if (node == humanoid_map_[static_cast<usize>(HumanoidBone::Hips)]) pe_.hips = {0.0f, 0.0f, 0.0f};
    pose_edit_refresh();
}

void CharacterAnimator::pose_edit_reset_all() {
    if (!pe_.active) return;
    pe_.delta.assign(model_.nodes.size(), qident());
    pe_.hips = {0.0f, 0.0f, 0.0f};
    pose_edit_refresh();
}

void CharacterAnimator::pose_edit_mirror(bool left_to_right) {
    if (!pe_.active) return;
    // Mixamo-style rigs: mirrored bones share the local frame convention, a delta (x,y,z,w) mirrors to (x,-y,-z,w)
    const std::string from = left_to_right ? "left" : "right";
    const std::string to = left_to_right ? "right" : "left";
    for (usize i = 0; i < model_.nodes.size(); ++i) {
        const std::string n = lower(model_.nodes[i].name);
        const usize p = n.find(from);
        if (p == std::string::npos) continue;
        const std::string target = n.substr(0, p) + to + n.substr(p + from.size());
        for (usize j = 0; j < model_.nodes.size(); ++j) {
            if (lower(model_.nodes[j].name) != target) continue;
            const Quat q = pe_.delta[i];
            pe_.delta[j] = math::normalize(Quat{q.x, -q.y, -q.z, q.w});
            break;
        }
    }
    pose_edit_refresh();
}

CharacterAnimator::PoseEditSnapshot CharacterAnimator::pose_edit_flip_snapshot(const PoseEditSnapshot& src) const {
    PoseEditSnapshot dst = src;
    dst.hips = {-src.hips.x, src.hips.y, src.hips.z};
    if (src.delta.size() != model_.nodes.size()) return dst;
    std::vector<u8> visited(model_.nodes.size(), 0u);
    auto mirror_q = [](const Quat& q) { return math::normalize(Quat{q.x, -q.y, -q.z, q.w}); };
    for (usize i = 0; i < model_.nodes.size(); ++i) {
        if (visited[i]) continue;
        const std::string n = lower(model_.nodes[i].name);
        usize p = n.find("left");
        std::string target;
        if (p != std::string::npos) {
            target = n.substr(0, p) + "right" + n.substr(p + 4);
        } else if ((p = n.find("right")) != std::string::npos) {
            target = n.substr(0, p) + "left" + n.substr(p + 5);
        } else if (n.ends_with("_l") || n.ends_with(".l")) {
            target = n.substr(0, n.size() - 1) + "r";
        } else if (n.ends_with("_r") || n.ends_with(".r")) {
            target = n.substr(0, n.size() - 1) + "l";
        }
        if (!target.empty()) {
            for (usize j = 0; j < model_.nodes.size(); ++j) {
                if (j == i || lower(model_.nodes[j].name) != target) continue;
                dst.delta[i] = mirror_q(src.delta[j]);
                dst.delta[j] = mirror_q(src.delta[i]);
                visited[i] = visited[j] = 1u;
                break;
            }
        }
        if (!visited[i]) {
            // Center-line bone (Hips, Spine, Neck, Head): mirror yaw/roll while keeping pitch intact
            dst.delta[i] = mirror_q(src.delta[i]);
            visited[i] = 1u;
        }
    }
    return dst;
}

bool CharacterAnimator::pose_edit_set_key_easing(PoseEasing easing) {
    pe_.easing = easing;
    if (!pe_.active || pe_.clip < 0 || static_cast<usize>(pe_.clip) >= clips_.size()) return false;
    auto it = pose_corr_.find(clips_[static_cast<usize>(pe_.clip)].name);
    if (it == pose_corr_.end() || it->second.keys.empty()) return false;
    for (auto& k : it->second.keys) {
        if (std::abs(k.phase - pe_.phase) < 0.02f) {
            k.easing = easing;
            return true;
        }
    }
    return false;
}

PoseEasing CharacterAnimator::pose_edit_key_easing() const noexcept {
    if (pe_.clip < 0 || static_cast<usize>(pe_.clip) >= clips_.size()) return pe_.easing;
    auto it = pose_corr_.find(clips_[static_cast<usize>(pe_.clip)].name);
    if (it == pose_corr_.end() || it->second.keys.empty()) return pe_.easing;
    const auto& keys = it->second.keys;
    for (const auto& k : keys) {
        if (std::abs(k.phase - pe_.phase) < 0.02f) return k.easing;
    }
    // Otherwise return the easing of the preceding keyframe governing this span
    usize hi = 0;
    while (hi < keys.size() && keys[hi].phase < pe_.phase) ++hi;
    const usize a = (hi == 0) ? keys.size() - 1 : hi - 1;
    return keys[a].easing;
}

bool CharacterAnimator::pose_edit_move_key(usize key_index, f32 new_phase, usize* out_new_index) {
    if (pe_.clip < 0 || static_cast<usize>(pe_.clip) >= clips_.size()) return false;
    auto it = pose_corr_.find(clips_[static_cast<usize>(pe_.clip)].name);
    if (it == pose_corr_.end() || key_index >= it->second.keys.size()) return false;
    auto& keys = it->second.keys;
    const f32 clamped = std::clamp(new_phase, 0.0f, 0.999f);
    PoseCorrectionKey moved = std::move(keys[key_index]);
    moved.phase = clamped;
    keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(key_index));
    usize ins = 0;
    while (ins < keys.size() && keys[ins].phase < clamped) ++ins;
    keys.insert(keys.begin() + static_cast<std::ptrdiff_t>(ins), std::move(moved));
    if (out_new_index) *out_new_index = ins;
    if (pe_.active) {
        pe_.phase = clamped;
        pose_edit_set_phase(clamped);
    }
    return true;
}

bool CharacterAnimator::pose_edit_apply_tween(f32 factor) {
    if (!pe_.active || pe_.clip < 0 || static_cast<usize>(pe_.clip) >= clips_.size()) return false;
    auto it = pose_corr_.find(clips_[static_cast<usize>(pe_.clip)].name);
    if (it == pose_corr_.end() || it->second.keys.size() < 2u) return false;
    const auto& keys = it->second.keys;
    const usize n = keys.size();
    usize prev_i = 0, next_i = 0;
    i32 exact = -1;
    for (usize i = 0; i < n; ++i) {
        if (std::abs(keys[i].phase - pe_.phase) < 0.02f) {
            exact = static_cast<i32>(i);
            break;
        }
    }
    if (exact >= 0) {
        // Standing on an existing key: blend between its previous and next neighbor keys!
        const usize ei = static_cast<usize>(exact);
        prev_i = (ei + n - 1u) % n;
        next_i = (ei + 1u) % n;
    } else {
        usize hi = 0;
        while (hi < n && keys[hi].phase < pe_.phase) ++hi;
        prev_i = (hi == 0) ? (n - 1u) : (hi - 1u);
        next_i = (hi == n) ? 0u : hi;
    }
    const auto& ka = keys[prev_i];
    const auto& kb = keys[next_i];
    const f32 f = std::clamp(factor, -0.35f, 1.35f);
    const usize cnt = std::min({pe_.delta.size(), ka.local_delta.size(), kb.local_delta.size()});
    for (usize i = 0; i < cnt; ++i) {
        pe_.delta[i] = qblend_unclamped(ka.local_delta[i], kb.local_delta[i], f);
    }
    pe_.hips = ka.hips_offset + (kb.hips_offset - ka.hips_offset) * f;
    pose_edit_refresh();
    return true;
}

// ============================================================================ Stage 2: World-Space IK Pinning

void CharacterAnimator::pose_edit_set_pin(IkPinSlot slot, bool pinned) {
    const usize si = static_cast<usize>(slot);
    if (si >= 4u) return;
    if (!pinned || !pe_.active) {
        pe_.pin_active[si] = false;
        return;
    }
    HumanoidBone end_b = HumanoidBone::LeftFoot;
    if (slot == IkPinSlot::RightFoot) end_b = HumanoidBone::RightFoot;
    else if (slot == IkPinSlot::LeftHand) end_b = HumanoidBone::LeftHand;
    else if (slot == IkPinSlot::RightHand) end_b = HumanoidBone::RightHand;
    const i32 end_n = humanoid_map_[static_cast<usize>(end_b)];
    Vec3 p{};
    Quat r{};
    if (end_n < 0 || !node_draw_pos(end_n, p) || !node_draw_world_rot(end_n, r)) {
        pe_.pin_active[si] = false;
        return;
    }
    pe_.pin_target_draw[si] = p;
    pe_.pin_rot_draw[si] = r;
    pe_.pin_active[si] = true;
}

bool CharacterAnimator::pose_edit_is_pinned(IkPinSlot slot) const noexcept {
    const usize si = static_cast<usize>(slot);
    return si < 4u && pe_.pin_active[si];
}

Vec3 CharacterAnimator::pose_edit_pin_pos(IkPinSlot slot) const noexcept {
    const usize si = static_cast<usize>(slot);
    return si < 4u ? pe_.pin_target_draw[si] : Vec3{0.0f, 0.0f, 0.0f};
}

void CharacterAnimator::pose_edit_clear_pins() noexcept {
    pe_.pin_active.fill(false);
}

void CharacterAnimator::pose_edit_enforce_pins(i32 skip_slot) {
    if (!pe_.active) return;
    bool any = false;
    for (int s = 0; s < 4; ++s) {
        if (s != skip_slot && pe_.pin_active[static_cast<usize>(s)]) { any = true; break; }
    }
    if (!any) return;
    const Mat4 inv = math::inverse_affine(norm_matrix_);
    const Quat inv_rot = world_rot(inv);
    bool solved_any = false;
    static constexpr HumanoidBone kChains[4][3] = {
        {HumanoidBone::LeftUpperLeg,  HumanoidBone::LeftLowerLeg,  HumanoidBone::LeftFoot},
        {HumanoidBone::RightUpperLeg, HumanoidBone::RightLowerLeg, HumanoidBone::RightFoot},
        {HumanoidBone::LeftUpperArm,  HumanoidBone::LeftLowerArm,  HumanoidBone::LeftHand},
        {HumanoidBone::RightUpperArm, HumanoidBone::RightLowerArm, HumanoidBone::RightHand},
    };
    for (int s = 0; s < 4; ++s) {
        if (s == skip_slot || !pe_.pin_active[static_cast<usize>(s)]) continue;
        const Vec3 tgt_raw = math::transform_point(inv, pe_.pin_target_draw[static_cast<usize>(s)]);
        const Quat rot_raw = qmul(inv_rot, pe_.pin_rot_draw[static_cast<usize>(s)]);
        const i32 u = humanoid_map_[static_cast<usize>(kChains[s][0])];
        const i32 l = humanoid_map_[static_cast<usize>(kChains[s][1])];
        const i32 e = humanoid_map_[static_cast<usize>(kChains[s][2])];
        if (ik_two_bone(u, l, e, tgt_raw, nullptr, &rot_raw)) {
            solved_any = true;
        }
    }
    if (solved_any) {
        pose_edit_store_from_pose();
    }
}

// ============================================================================ Stage 2: Pose Library

bool CharacterAnimator::pose_lib_save_current(std::string name) {
    if (!pe_.active || model_.nodes.empty()) return false;
    if (name.empty()) name = "Pose_" + std::to_string(pose_lib_.size() + 1u);
    PoseLibraryEntry entry{};
    entry.name = name;
    entry.hips_offset = pe_.hips;
    for (usize i = 0; i < pe_.delta.size() && i < model_.nodes.size(); ++i) {
        if (!is_ident(pe_.delta[i])) {
            entry.bones.emplace_back(model_.nodes[i].name, pe_.delta[i]);
        }
    }
    for (auto& existing : pose_lib_) {
        if (existing.name == name) {
            existing = std::move(entry);
            return true;
        }
    }
    pose_lib_.push_back(std::move(entry));
    return true;
}

bool CharacterAnimator::pose_lib_apply(usize index, f32 blend_01, PoseApplyMask mask, bool flipped) {
    if (!pe_.active || index >= pose_lib_.size() || model_.nodes.empty()) return false;
    const auto& entry = pose_lib_[index];
    PoseEditSnapshot tgt{};
    tgt.delta.assign(model_.nodes.size(), qident());
    tgt.hips = entry.hips_offset;
    for (const auto& [bname, q] : entry.bones) {
        const i32 ni = model_.find_node(bname);
        if (ni >= 0 && static_cast<usize>(ni) < tgt.delta.size()) {
            tgt.delta[static_cast<usize>(ni)] = q;
        }
    }
    if (flipped) {
        tgt = pose_edit_flip_snapshot(tgt);
    }
    const f32 w = std::clamp(blend_01, 0.0f, 1.0f);
    auto is_hand_node = [&](usize ni) -> bool {
        const std::string n = lower(model_.nodes[ni].name);
        return n.find("hand") != std::string::npos || n.find("thumb") != std::string::npos ||
               n.find("index") != std::string::npos || n.find("middle") != std::string::npos ||
               n.find("ring") != std::string::npos || n.find("pinky") != std::string::npos ||
               n.find("finger") != std::string::npos;
    };
    for (usize i = 0; i < pe_.delta.size() && i < tgt.delta.size(); ++i) {
        bool allow = true;
        if (mask == PoseApplyMask::UpperBody) {
            allow = (i < upper_body_mask_.size() && upper_body_mask_[i] != 0u);
        } else if (mask == PoseApplyMask::HandsOnly) {
            allow = is_hand_node(i);
        }
        if (allow) {
            pe_.delta[i] = qblend_unclamped(pe_.delta[i], tgt.delta[i], w);
        }
    }
    if (mask == PoseApplyMask::FullBody) {
        pe_.hips = pe_.hips + (tgt.hips - pe_.hips) * w;
    }
    pose_edit_refresh();
    return true;
}

bool CharacterAnimator::pose_lib_remove(usize index) {
    if (index >= pose_lib_.size()) return false;
    pose_lib_.erase(pose_lib_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

bool CharacterAnimator::save_pose_library(const std::filesystem::path& path) const {
    std::ostringstream o;
    o << "{\n  \"format\": \"nova_poselib_v1\",\n  \"poses\": [";
    for (usize i = 0; i < pose_lib_.size(); ++i) {
        const auto& e = pose_lib_[i];
        o << (i ? ",\n" : "\n") << "    {\"name\": \"" << jesc(e.name) << "\", \"hips\": ["
          << e.hips_offset.x << ", " << e.hips_offset.y << ", " << e.hips_offset.z << "], \"bones\": [";
        for (usize j = 0; j < e.bones.size(); ++j) {
            const auto& [bn, q] = e.bones[j];
            o << (j ? ", " : "") << "{\"name\": \"" << jesc(bn) << "\", \"q\": ["
              << q.x << ", " << q.y << ", " << q.z << ", " << q.w << "]}";
        }
        o << "]}";
    }
    o << "\n  ]\n}\n";
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    const std::string s = o.str();
    f.write(s.data(), static_cast<std::streamsize>(s.size()));
    return f.good();
}

bool CharacterAnimator::load_pose_library(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string text = ss.str();
    JParser p{text};
    JVal root;
    if (!p.parse(root) || root.t != JVal::T::Obj) return false;
    auto quat_of = [](const JVal* a) {
        if (!a || a->t != JVal::T::Arr || a->arr.size() != 4) return Quat{0.0f, 0.0f, 0.0f, 1.0f};
        return math::normalize(Quat{a->arr[0].f(), a->arr[1].f(), a->arr[2].f(), a->arr[3].f(1.0f)});
    };
    auto vec_of = [](const JVal* a) {
        if (!a || a->t != JVal::T::Arr || a->arr.size() != 3) return Vec3{0.0f, 0.0f, 0.0f};
        return Vec3{a->arr[0].f(), a->arr[1].f(), a->arr[2].f()};
    };
    pose_lib_.clear();
    if (const JVal* ps = root.get("poses"); ps && ps->t == JVal::T::Arr) {
        for (const JVal& jp : ps->arr) {
            const JVal* nm = jp.get("name");
            if (!nm || nm->t != JVal::T::Str) continue;
            PoseLibraryEntry e{};
            e.name = nm->str;
            e.hips_offset = vec_of(jp.get("hips"));
            if (const JVal* bs = jp.get("bones"); bs && bs->t == JVal::T::Arr) {
                for (const JVal& jb : bs->arr) {
                    const JVal* bnm = jb.get("name");
                    if (bnm && bnm->t == JVal::T::Str) {
                        e.bones.emplace_back(bnm->str, quat_of(jb.get("q")));
                    }
                }
            }
            pose_lib_.push_back(std::move(e));
        }
    }
    return true;
}

bool CharacterAnimator::pose_edit_commit() {
    if (!pe_.active || pe_.clip < 0 || static_cast<usize>(pe_.clip) >= clips_.size()) return false;
    PoseCorrection& pc = pose_corr_[clips_[static_cast<usize>(pe_.clip)].name];
    PoseCorrectionKey k;
    k.phase = pe_.phase;
    k.local_delta = pe_.delta;
    k.hips_offset = pe_.hips;
    k.easing = pe_.easing;
    for (auto& e : pc.keys) {
        if (std::abs(e.phase - k.phase) < 0.02f) {
            e = std::move(k);
            return true;
        }
    }
    pc.keys.push_back(std::move(k));
    std::sort(pc.keys.begin(), pc.keys.end(), [](const auto& x, const auto& y) { return x.phase < y.phase; });
    return true;
}

bool CharacterAnimator::pose_edit_delete_key() {
    if (!pe_.active || pe_.clip < 0) return false;
    auto it = pose_corr_.find(clips_[static_cast<usize>(pe_.clip)].name);
    if (it == pose_corr_.end()) return false;
    auto& keys = it->second.keys;
    const auto before = keys.size();
    std::erase_if(keys, [&](const PoseCorrectionKey& k) { return std::abs(k.phase - pe_.phase) < 0.02f; });
    if (keys.empty()) pose_corr_.erase(it);
    pose_edit_set_phase(pe_.phase);
    return keys.size() != before;
}

void CharacterAnimator::pose_edit_clear_clip() {
    if (pe_.clip < 0 || static_cast<usize>(pe_.clip) >= clips_.size()) return;
    pose_corr_.erase(clips_[static_cast<usize>(pe_.clip)].name);
    if (pe_.active) pose_edit_set_phase(pe_.phase);
}

bool CharacterAnimator::node_draw_pos(i32 node, Vec3& out) const {
    if (node < 0 || static_cast<usize>(node) >= world_mats_.size()) return false;
    out = world_pos(norm_matrix_ * world_mats_[static_cast<usize>(node)]);
    return true;
}

bool CharacterAnimator::node_draw_base_pos(i32 node, Vec3& out) const {
    if (node < 0 || static_cast<usize>(node) >= pe_base_world_.size()) return false;
    out = world_pos(norm_matrix_ * pe_base_world_[static_cast<usize>(node)]);
    return true;
}

bool CharacterAnimator::node_draw_world_rot(i32 node, Quat& out) const {
    if (node < 0 || static_cast<usize>(node) >= world_mats_.size()) return false;
    out = world_rot(norm_matrix_ * world_mats_[static_cast<usize>(node)]);
    return true;
}

i32 CharacterAnimator::create_blank_clip(std::string name, f32 duration_sec, AnimSlot bind_slot_target) {
    if (!has_model_ || model_.nodes.empty()) return -1;
    const f32 dur = std::clamp(duration_sec, 0.2f, 30.0f);
    CharacterAnimClip clip{};
    clip.name = name.empty() ? ("Custom_Clip_" + std::to_string(clips_.size())) : std::move(name);
    clip.duration = dur;
    clip.retargeted = false;
    clip.data.name = clip.name;
    clip.data.duration = dur;
    // Seed 2 rest-pose rotation keyframes per mapped humanoid bone so playback & Pose Editor work immediately.
    for (usize hb = 1; hb < kHumanoidBoneCount; ++hb) {
        const i32 ni = humanoid_map_[hb];
        if (ni < 0 || static_cast<usize>(ni) >= model_.nodes.size()) continue;
        renderer::AnimChannel ch{};
        ch.node = ni;
        ch.path = renderer::AnimPath::Rotation;
        const Quat r = model_.nodes[static_cast<usize>(ni)].rotation;
        ch.times = {0.0f, dur};
        ch.values = {Vec4{r.x, r.y, r.z, r.w}, Vec4{r.x, r.y, r.z, r.w}};
        clip.data.channels.push_back(std::move(ch));
        ++clip.mapped_channels;
    }
    const i32 idx = static_cast<i32>(clips_.size());
    clips_.push_back(std::move(clip));
    if (bind_slot_target != AnimSlot::Count) {
        bind_slot(bind_slot_target, idx, 1.0f, 0.14f);
    }
    return idx;
}

bool CharacterAnimator::sample_humanoid_bones_at_phase(i32 clip_index, f32 phase_01,
                                                       std::vector<std::pair<Vec3, Vec3>>& out_draw_segments) const {
    out_draw_segments.clear();
    if (!has_model_ || clip_index < 0 || static_cast<usize>(clip_index) >= clips_.size()) return false;
    const CharacterAnimClip& c = clips_[static_cast<usize>(clip_index)];
    const f32 t = std::clamp(phase_01, 0.0f, 1.0f) * std::max(c.duration, 0.0f);

    std::vector<renderer::NodeTransform> pose;
    ActiveLayer l{};
    l.clip_index = clip_index;
    l.time = t;
    l.lock_root_xz = true;
    sample_layer_into(l, pose);

    std::vector<Mat4> wm;
    renderer::node_world_matrices(model_, pose, wm);
    if (wm.size() != model_.nodes.size()) return false;

    static constexpr std::pair<HumanoidBone, HumanoidBone> kEdges[] = {
        {HumanoidBone::Hips, HumanoidBone::Spine},
        {HumanoidBone::Spine, HumanoidBone::Spine1},
        {HumanoidBone::Spine1, HumanoidBone::Spine2},
        {HumanoidBone::Spine2, HumanoidBone::Neck},
        {HumanoidBone::Neck, HumanoidBone::Head},
        {HumanoidBone::Spine2, HumanoidBone::LeftUpperArm},
        {HumanoidBone::LeftUpperArm, HumanoidBone::LeftLowerArm},
        {HumanoidBone::LeftLowerArm, HumanoidBone::LeftHand},
        {HumanoidBone::Spine2, HumanoidBone::RightUpperArm},
        {HumanoidBone::RightUpperArm, HumanoidBone::RightLowerArm},
        {HumanoidBone::RightLowerArm, HumanoidBone::RightHand},
        {HumanoidBone::Hips, HumanoidBone::LeftUpperLeg},
        {HumanoidBone::LeftUpperLeg, HumanoidBone::LeftLowerLeg},
        {HumanoidBone::LeftLowerLeg, HumanoidBone::LeftFoot},
        {HumanoidBone::Hips, HumanoidBone::RightUpperLeg},
        {HumanoidBone::RightUpperLeg, HumanoidBone::RightLowerLeg},
        {HumanoidBone::RightLowerLeg, HumanoidBone::RightFoot},
    };
    out_draw_segments.reserve(17);
    for (const auto& [ba, bb] : kEdges) {
        const i32 na = humanoid_map_[static_cast<usize>(ba)];
        const i32 nb = humanoid_map_[static_cast<usize>(bb)];
        if (na < 0 || nb < 0) continue;
        const Vec3 pa = world_pos(norm_matrix_ * wm[static_cast<usize>(na)]);
        const Vec3 pb = world_pos(norm_matrix_ * wm[static_cast<usize>(nb)]);
        out_draw_segments.emplace_back(pa, pb);
    }
    return !out_draw_segments.empty();
}

bool CharacterAnimator::sample_node_motion_trail(i32 clip_index, i32 node_index, u32 sample_count,
                                                 std::vector<Vec3>& out_draw_points,
                                                 std::vector<f32>* out_key_phases) const {
    out_draw_points.clear();
    if (out_key_phases) out_key_phases->clear();
    if (!has_model_ || clip_index < 0 || static_cast<usize>(clip_index) >= clips_.size()) return false;
    if (node_index < 0 || static_cast<usize>(node_index) >= model_.nodes.size()) return false;
    const CharacterAnimClip& c = clips_[static_cast<usize>(clip_index)];
    const f32 dur = std::max(c.duration, 1e-4f);
    const u32 count = std::clamp(sample_count, 4u, 128u);
    out_draw_points.reserve(count);

    // Temporarily evaluate stored clip + PoseCorrections across all phases (without locking onto pe_.delta)
    const bool saved_active = pe_.active;
    const_cast<PoseEditState&>(pe_).active = false;
    std::vector<renderer::NodeTransform> pose;
    std::vector<Mat4> wm;
    ActiveLayer l{};
    l.clip_index = clip_index;
    l.lock_root_xz = true;
    for (u32 i = 0; i < count; ++i) {
        const f32 ph = static_cast<f32>(i) / static_cast<f32>(count - 1u);
        l.time = ph * dur;
        sample_layer_into(l, pose);
        renderer::node_world_matrices(model_, pose, wm);
        if (static_cast<usize>(node_index) < wm.size()) {
            out_draw_points.push_back(world_pos(norm_matrix_ * wm[static_cast<usize>(node_index)]));
        }
    }
    const_cast<PoseEditState&>(pe_).active = saved_active;

    if (out_key_phases) {
        if (auto it = pose_corr_.find(c.name); it != pose_corr_.end()) {
            out_key_phases->reserve(it->second.keys.size());
            for (const auto& k : it->second.keys) out_key_phases->push_back(k.phase);
        }
    }
    return out_draw_points.size() >= 2u;
}

// ============================================================================ Stage 3: Bake Clip & Export/Import .nova.anim.json

i32 CharacterAnimator::bake_clip_with_corrections(i32 clip_index, std::string new_name, u32 sample_fps,
                                                  f32 trim_start_01, f32 trim_end_01, f32 speed_scale,
                                                  AnimSlot bind_slot_target) {
    if (!has_model_ || model_.nodes.empty() || clip_index < 0 || static_cast<usize>(clip_index) >= clips_.size()) {
        return -1;
    }
    const std::string src_name = clips_[static_cast<usize>(clip_index)].name;
    const f32 src_dur = std::max(clips_[static_cast<usize>(clip_index)].duration, 0.05f);
    const f32 s0 = std::clamp(trim_start_01, 0.0f, 0.98f);
    const f32 s1 = std::clamp(trim_end_01, s0 + 0.02f, 1.0f);
    const f32 spd = std::clamp(speed_scale, 0.1f, 8.0f);
    const f32 seg_dur = std::max(0.04f, (s1 - s0) * src_dur);
    const f32 out_dur = std::max(0.04f, seg_dur / spd);
    const u32 fps = std::clamp(sample_fps, 12u, 120u);
    const u32 frame_count = std::clamp(static_cast<u32>(std::ceil(out_dur * static_cast<f32>(fps))) + 1u, 2u, 1800u);

    // Evaluate all frames with stored PoseCorrections & Easing active (without locking to pe_.delta)
    const bool saved_active = pe_.active;
    pe_.active = false;
    std::vector<std::vector<renderer::NodeTransform>> frames(frame_count);
    std::vector<f32> times(frame_count, 0.0f);
    ActiveLayer l{};
    l.clip_index = clip_index;
    l.lock_root_xz = false; // preserve authored root translation inside the baked clip
    for (u32 fi = 0; fi < frame_count; ++fi) {
        const f32 u = static_cast<f32>(fi) / static_cast<f32>(frame_count - 1u);
        times[fi] = u * out_dur;
        l.time = (s0 + u * (s1 - s0)) * src_dur;
        sample_layer_into(l, frames[fi]);
    }
    pe_.active = saved_active;

    CharacterAnimClip baked{};
    baked.name = new_name.empty() ? (src_name + "_Baked") : std::move(new_name);
    baked.duration = out_dur;
    baked.retargeted = false;
    baked.data.name = baked.name;
    baked.data.duration = out_dur;

    const usize n_nodes = model_.nodes.size();
    const i32 hip_node = humanoid_map_[static_cast<usize>(HumanoidBone::Hips)];
    for (usize ni = 0; ni < n_nodes; ++ni) {
        const Quat rest_r = (ni < rest_pose_.size()) ? rest_pose_[ni].rotation : model_.nodes[ni].rotation;
        const Vec3 rest_t = (ni < rest_pose_.size()) ? rest_pose_[ni].translation : model_.nodes[ni].translation;
        bool rot_changed = false;
        bool trans_changed = (static_cast<i32>(ni) == hip_node);
        for (u32 fi = 0; fi < frame_count; ++fi) {
            if (ni >= frames[fi].size()) continue;
            const Quat& qr = frames[fi][ni].rotation;
            const f32 d = std::abs(qr.x * rest_r.x + qr.y * rest_r.y + qr.z * rest_r.z + qr.w * rest_r.w);
            if (d < 0.99995f) rot_changed = true;
            if (math::length(frames[fi][ni].translation - rest_t) > 1e-4f) trans_changed = true;
        }
        if (rot_changed) {
            renderer::AnimChannel ch{};
            ch.node = static_cast<i32>(ni);
            ch.path = renderer::AnimPath::Rotation;
            ch.times = times;
            ch.values.reserve(frame_count);
            for (u32 fi = 0; fi < frame_count; ++fi) {
                const Quat qr = (ni < frames[fi].size()) ? frames[fi][ni].rotation : rest_r;
                ch.values.push_back(Vec4{qr.x, qr.y, qr.z, qr.w});
            }
            baked.data.channels.push_back(std::move(ch));
            ++baked.mapped_channels;
        }
        if (trans_changed) {
            renderer::AnimChannel ch{};
            ch.node = static_cast<i32>(ni);
            ch.path = renderer::AnimPath::Translation;
            ch.times = times;
            ch.values.reserve(frame_count);
            for (u32 fi = 0; fi < frame_count; ++fi) {
                const Vec3 tr = (ni < frames[fi].size()) ? frames[fi][ni].translation : rest_t;
                ch.values.push_back(Vec4{tr.x, tr.y, tr.z, 0.0f});
            }
            baked.data.channels.push_back(std::move(ch));
            ++baked.mapped_channels;
        }
    }

    const i32 new_idx = static_cast<i32>(clips_.size());
    clips_.push_back(std::move(baked));
    if (bind_slot_target != AnimSlot::Count) {
        bind_slot(bind_slot_target, new_idx, 1.0f, 0.14f);
    }
    return new_idx;
}

bool CharacterAnimator::export_clip_json(i32 clip_index, const std::filesystem::path& path) const {
    if (!has_model_ || clip_index < 0 || static_cast<usize>(clip_index) >= clips_.size()) return false;
    const CharacterAnimClip& c = clips_[static_cast<usize>(clip_index)];
    std::ostringstream o;
    o.precision(5);
    o << "{\n  \"format\": \"nova_anim_v1\",\n  \"name\": \"" << jesc(c.name) << "\",\n"
      << "  \"duration\": " << c.duration << ",\n  \"channels\": [";
    bool first_ch = true;
    for (const auto& ch : c.data.channels) {
        if (ch.node < 0 || static_cast<usize>(ch.node) >= model_.nodes.size() || ch.times.empty()) continue;
        const char* pstr = (ch.path == renderer::AnimPath::Translation) ? "translation"
                         : ((ch.path == renderer::AnimPath::Scale) ? "scale" : "rotation");
        const int comps = (ch.path == renderer::AnimPath::Rotation) ? 4 : 3;
        o << (first_ch ? "\n" : ",\n") << "    {\"bone\": \"" << jesc(model_.nodes[static_cast<usize>(ch.node)].name)
          << "\", \"path\": \"" << pstr << "\", \"times\": [";
        for (usize i = 0; i < ch.times.size(); ++i) o << (i ? "," : "") << ch.times[i];
        o << "], \"values\": [";
        for (usize i = 0; i < ch.values.size(); ++i) {
            const Vec4& v = ch.values[i];
            if (comps == 4) o << (i ? "," : "") << v.x << "," << v.y << "," << v.z << "," << v.w;
            else            o << (i ? "," : "") << v.x << "," << v.y << "," << v.z;
        }
        o << "]}";
        first_ch = false;
    }
    o << "\n  ]\n}\n";
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    const std::string s = o.str();
    f.write(s.data(), static_cast<std::streamsize>(s.size()));
    return f.good();
}

i32 CharacterAnimator::import_clip_json(const std::filesystem::path& path, AnimSlot force_slot, std::string* out_error) {
    if (!has_model_ || model_.nodes.empty()) {
        if (out_error) *out_error = "No character loaded";
        return -1;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (out_error) *out_error = "Cannot open " + path.generic_string();
        return -1;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string text = ss.str();
    JParser p{text};
    JVal root;
    if (!p.parse(root) || root.t != JVal::T::Obj) {
        if (out_error) *out_error = "Invalid .nova.anim.json";
        return -1;
    }
    CharacterAnimClip clip{};
    if (const JVal* nm = root.get("name"); nm && nm->t == JVal::T::Str && !nm->str.empty()) clip.name = nm->str;
    else clip.name = path.stem().string();
    clip.source_file = path.generic_string();
    clip.duration = std::max(0.04f, root.get("duration") ? root.get("duration")->f(1.0f) : 1.0f);
    clip.data.name = clip.name;
    clip.data.duration = clip.duration;

    if (const JVal* chs = root.get("channels"); chs && chs->t == JVal::T::Arr) {
        for (const JVal& jc : chs->arr) {
            const JVal* bn = jc.get("bone");
            const JVal* pt = jc.get("path");
            const JVal* ts = jc.get("times");
            const JVal* vs = jc.get("values");
            if (!bn || bn->t != JVal::T::Str || !ts || ts->t != JVal::T::Arr || !vs || vs->t != JVal::T::Arr) continue;
            i32 node_idx = model_.find_node(bn->str);
            if (node_idx < 0) {
                const HumanoidBone hb = BoneNameNormalizer::classify(bn->str);
                if (hb != HumanoidBone::Unknown) {
                    node_idx = humanoid_map_[static_cast<usize>(hb)];
                    clip.retargeted = true;
                }
            }
            if (node_idx < 0) continue;
            renderer::AnimChannel ch{};
            ch.node = node_idx;
            const std::string pstr = (pt && pt->t == JVal::T::Str) ? pt->str : std::string("rotation");
            if (pstr == "translation") ch.path = renderer::AnimPath::Translation;
            else if (pstr == "scale") ch.path = renderer::AnimPath::Scale;
            else ch.path = renderer::AnimPath::Rotation;
            const usize comps = (ch.path == renderer::AnimPath::Rotation) ? 4u : 3u;
            const usize count = std::min(ts->arr.size(), vs->arr.size() / comps);
            if (count == 0u) continue;
            ch.times.reserve(count);
            ch.values.reserve(count);
            for (usize i = 0; i < count; ++i) {
                ch.times.push_back(ts->arr[i].f());
                const usize base = i * comps;
                if (comps == 4u) {
                    ch.values.push_back(Vec4{vs->arr[base].f(), vs->arr[base + 1].f(), vs->arr[base + 2].f(), vs->arr[base + 3].f(1.0f)});
                } else {
                    ch.values.push_back(Vec4{vs->arr[base].f(), vs->arr[base + 1].f(), vs->arr[base + 2].f(), 0.0f});
                }
            }
            clip.data.channels.push_back(std::move(ch));
            ++clip.mapped_channels;
        }
    }
    if (clip.data.channels.empty()) {
        if (out_error) *out_error = "No matching bone channels in " + path.filename().string();
        return -1;
    }
    const i32 idx = static_cast<i32>(clips_.size());
    clips_.push_back(std::move(clip));
    if (force_slot != AnimSlot::Count) {
        bind_slot(force_slot, idx, 1.0f, 0.14f);
    } else {
        auto_bind_clip_to_slot(idx, AnimSlot::Count);
    }
    return idx;
}

// ============================================================================ weapon grip

bool CharacterAnimator::capture_weapon_grip() {
    const PawnSocket* s = find_socket("WeaponR");
    const i32 lh = humanoid_map_[static_cast<usize>(HumanoidBone::LeftHand)];
    if (!s || s->resolved_node < 0 || lh < 0 || world_mats_.size() != model_.nodes.size()) return false;
    resolve_sockets(); // socket transform of THIS pose (draw space) -> raw model space
    const Mat4 inv_norm = math::inverse_affine(norm_matrix_);
    const Mat4 gun_raw = inv_norm * s->world_transform;
    const Mat4 gun_inv = math::inverse_affine(gun_raw);
    grip_.left_pos_gun = math::transform_point(gun_inv, world_pos(world_mats_[static_cast<usize>(lh)]));
    grip_.left_rot_gun = qmul(qconj(world_rot(gun_raw)), world_rot(world_mats_[static_cast<usize>(lh)]));
    grip_.finger_local.clear();
    for (int side = 0; side < 2; ++side) {
        for (int f = 0; f < 5; ++f) {
            for (i32 n : finger_nodes(side == 0, f)) {
                grip_.finger_local.emplace_back(model_.nodes[static_cast<usize>(n)].name, pose_[static_cast<usize>(n)].rotation);
            }
        }
    }
    grip_.valid = true;
    return true;
}

void CharacterAnimator::apply_weapon_grip(f32 dt) {
    armed_time_ = armed_ ? armed_time_ + dt : 0.0f;
    if (!armed_ || pe_.active) return;
    // No grip saved yet: learn it from the armed idle clip once it has settled (left hand where the clip holds
    // it on the gun). From then on recoil, hits and aim pitch can no longer pull the hands apart.
    if (!grip_.valid) {
        const bool idle = !base_layers_.empty() && base_layers_.back().slot == AnimSlot::Idle &&
                          base_layers_.back().weight >= 0.999f;
        if (idle && armed_time_ > 0.5f && !hit_.active && !upper_layer_active_ && capture_weapon_grip()) {
            grip_.fingers = false; // auto grip pins the hand only; finger shapes stay the clip's until you edit them
        }
        return;
    }
    if (grip_.fingers && !grip_.finger_local.empty()) {
        for (const auto& [name, q] : grip_.finger_local) {
            const i32 n = model_.find_node(name);
            if (n >= 0 && static_cast<usize>(n) < pose_.size()) pose_[static_cast<usize>(n)].rotation = q;
        }
    }
    const bool upper_owns_left_hand = upper_layer_active_ && upper_layer_.slot != AnimSlot::Shoot;
    // Wait until the draw crossfade lifts the pistol up from the thigh before snapping LeftHand IK onto WeaponR!
    if (!grip_.left_hand_ik || upper_owns_left_hand || armed_time_ < 0.18f) return;
    const PawnSocket* s = find_socket("WeaponR");
    if (!s || s->resolved_node < 0) return;
    renderer::node_world_matrices(model_, pose_, world_mats_);
    resolve_sockets(); // gun from the CURRENT pose (aim alignment + hit muscles already applied)
    const Mat4 gun_raw = math::inverse_affine(norm_matrix_) * s->world_transform;
    const Vec3 tgt = math::transform_point(gun_raw, grip_.left_pos_gun);
    const Quat rot = qmul(world_rot(gun_raw), grip_.left_rot_gun);
    const i32 lo = humanoid_map_[static_cast<usize>(HumanoidBone::LeftLowerArm)];
    (void)ik_two_bone(humanoid_map_[static_cast<usize>(HumanoidBone::LeftUpperArm)], lo,
                      humanoid_map_[static_cast<usize>(HumanoidBone::LeftHand)], tgt, nullptr, &rot);
}

// ============================================================================ files

bool CharacterAnimator::save_pose_corrections(const std::filesystem::path& path) const {
    std::ostringstream o;
    o << "{\n  \"format\": \"nova_pose_v1\",\n  \"corrections\": [";
    bool first_c = true;
    for (const auto& [clip, pc] : pose_corr_) {
        if (pc.keys.empty()) continue;
        o << (first_c ? "\n" : ",\n") << "    {\"clip\": \"" << jesc(clip) << "\", \"enabled\": " << (pc.enabled ? "true" : "false")
          << ", \"keys\": [";
        first_c = false;
        for (usize ki = 0; ki < pc.keys.size(); ++ki) {
            const auto& k = pc.keys[ki];
            o << (ki ? "," : "") << "\n      {\"phase\": " << k.phase
              << ", \"easing\": \"" << pose_easing_key(k.easing) << "\""
              << ", \"hips\": [" << k.hips_offset.x << ", "
              << k.hips_offset.y << ", " << k.hips_offset.z << "], \"bones\": [";
            bool first_b = true;
            for (usize n = 0; n < k.local_delta.size() && n < model_.nodes.size(); ++n) {
                const Quat& q = k.local_delta[n];
                if (is_ident(q)) continue;
                o << (first_b ? "" : ", ") << "{\"name\": \"" << jesc(model_.nodes[n].name) << "\", \"q\": [" << q.x << ", "
                  << q.y << ", " << q.z << ", " << q.w << "]}";
                first_b = false;
            }
            o << "]}";
        }
        o << "\n    ]}";
    }
    o << "\n  ],\n  \"grip\": {\"valid\": " << (grip_.valid ? "true" : "false") << ", \"left_hand_ik\": "
      << (grip_.left_hand_ik ? "true" : "false") << ", \"fingers\": " << (grip_.fingers ? "true" : "false")
      << ", \"left_pos\": [" << grip_.left_pos_gun.x << ", " << grip_.left_pos_gun.y << ", " << grip_.left_pos_gun.z
      << "], \"left_rot\": [" << grip_.left_rot_gun.x << ", " << grip_.left_rot_gun.y << ", " << grip_.left_rot_gun.z
      << ", " << grip_.left_rot_gun.w << "], \"finger_local\": [";
    for (usize i = 0; i < grip_.finger_local.size(); ++i) {
        const auto& [n, q] = grip_.finger_local[i];
        o << (i ? ", " : "") << "{\"name\": \"" << jesc(n) << "\", \"q\": [" << q.x << ", " << q.y << ", " << q.z << ", " << q.w << "]}";
    }
    o << "]}\n}\n";
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    const std::string s = o.str();
    f.write(s.data(), static_cast<std::streamsize>(s.size()));
    return f.good();
}

bool CharacterAnimator::load_pose_corrections(const std::filesystem::path& path, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "cannot open " + path.generic_string();
        return false;
    }
    std::ostringstream b;
    b << f.rdbuf();
    const std::string text = b.str();
    JParser p{text};
    JVal root;
    if (!p.parse(root) || root.t != JVal::T::Obj) {
        if (error) *error = "bad JSON in " + path.generic_string();
        return false;
    }
    auto quat_of = [](const JVal* a) {
        if (!a || a->t != JVal::T::Arr || a->arr.size() != 4) return Quat{0.0f, 0.0f, 0.0f, 1.0f};
        return math::normalize(Quat{a->arr[0].f(), a->arr[1].f(), a->arr[2].f(), a->arr[3].f(1.0f)});
    };
    auto vec_of = [](const JVal* a) {
        if (!a || a->t != JVal::T::Arr || a->arr.size() != 3) return Vec3{0.0f, 0.0f, 0.0f};
        return Vec3{a->arr[0].f(), a->arr[1].f(), a->arr[2].f()};
    };
    pose_corr_.clear();
    if (const JVal* cs = root.get("corrections"); cs && cs->t == JVal::T::Arr) {
        for (const JVal& c : cs->arr) {
            const JVal* clip = c.get("clip");
            if (!clip || clip->t != JVal::T::Str) continue;
            PoseCorrection pc;
            if (const JVal* en = c.get("enabled"); en && en->t == JVal::T::Bool) pc.enabled = en->b;
            if (const JVal* ks = c.get("keys"); ks && ks->t == JVal::T::Arr) {
                for (const JVal& k : ks->arr) {
                    PoseCorrectionKey key;
                    if (const JVal* ph = k.get("phase")) key.phase = std::clamp(ph->f(), 0.0f, 0.9999f);
                    if (const JVal* es = k.get("easing"); es && es->t == JVal::T::Str) {
                        key.easing = parse_pose_easing(es->str);
                    } else {
                        key.easing = PoseEasing::Linear; // Legacy v1 pose files without "easing" preserve linear behavior
                    }
                    key.hips_offset = vec_of(k.get("hips"));
                    key.local_delta.assign(model_.nodes.size(), qident());
                    if (const JVal* bs = k.get("bones"); bs && bs->t == JVal::T::Arr) {
                        for (const JVal& bone : bs->arr) {
                            const JVal* nm = bone.get("name");
                            if (!nm || nm->t != JVal::T::Str) continue;
                            const i32 n = model_.find_node(nm->str);
                            if (n >= 0) key.local_delta[static_cast<usize>(n)] = quat_of(bone.get("q"));
                        }
                    }
                    pc.keys.push_back(std::move(key));
                }
            }
            std::sort(pc.keys.begin(), pc.keys.end(), [](const auto& x, const auto& y) { return x.phase < y.phase; });
            if (!pc.keys.empty()) pose_corr_[clip->str] = std::move(pc);
        }
    }
    grip_ = WeaponGripProfile{};
    if (const JVal* g = root.get("grip"); g && g->t == JVal::T::Obj) {
        if (const JVal* v = g->get("valid"); v && v->t == JVal::T::Bool) grip_.valid = v->b;
        if (const JVal* v = g->get("left_hand_ik"); v && v->t == JVal::T::Bool) grip_.left_hand_ik = v->b;
        if (const JVal* v = g->get("fingers"); v && v->t == JVal::T::Bool) grip_.fingers = v->b;
        grip_.left_pos_gun = vec_of(g->get("left_pos"));
        grip_.left_rot_gun = quat_of(g->get("left_rot"));
        if (const JVal* fl = g->get("finger_local"); fl && fl->t == JVal::T::Arr) {
            for (const JVal& e : fl->arr) {
                const JVal* nm = e.get("name");
                if (nm && nm->t == JVal::T::Str) grip_.finger_local.emplace_back(nm->str, quat_of(e.get("q")));
            }
        }
    }
    if (pe_.active) pose_edit_set_phase(pe_.phase);
    return true;
}

} // namespace nova::gameplay
