#pragma once

// ============================================================================
// NOVA Gameplay Engine — Ultra-Easy Character Rig, Auto-Retargeter & AnimGraph
// Features:
//   - 1-Click .glb/.gltf Character Import with Automatic Humanoid Bone Detection
//   - External .glb Animation Retargeting (Mixamo / Blender / Unreal / Unity!)
//   - Smart Keyword Auto-Mapping of Clips -> 24 Standard AnimSlots
//   - Visual Animation State Machine with Smooth Crossfades & Upper-Body Mask
//   - Procedural Humanoid Fallback (alive breathing/walk/run/aim even with 0 clips!)
//   - Live Socket Transform Evaluation + Fast CPU Skeletal Skinning Output
// ============================================================================

#include "nova/gameplay/pawn_types.hpp"
#include "nova/physics/pose_limits.hpp"
#include "nova/renderer/animation.hpp"
#include "nova/renderer/model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nova::gameplay {

// Canonical humanoid bone identifiers for cross-skeleton animation retargeting.
enum class HumanoidBone : u8 {
    Unknown = 0,
    Hips,
    Spine,
    Spine1,
    Spine2,
    Neck,
    Head,
    LeftShoulder,
    LeftUpperArm,
    LeftLowerArm,
    LeftHand,
    RightShoulder,
    RightUpperArm,
    RightLowerArm,
    RightHand,
    LeftUpperLeg,
    LeftLowerLeg,
    LeftFoot,
    LeftToe,
    RightUpperLeg,
    RightLowerLeg,
    RightFoot,
    RightToe,
    Count
};

inline constexpr usize kHumanoidBoneCount = static_cast<usize>(HumanoidBone::Count);

[[nodiscard]] constexpr const char* to_string(HumanoidBone b) noexcept {
    switch (b) {
    case HumanoidBone::Hips:          return "Hips";
    case HumanoidBone::Spine:         return "Spine";
    case HumanoidBone::Spine1:        return "Spine1";
    case HumanoidBone::Spine2:        return "Chest";
    case HumanoidBone::Neck:          return "Neck";
    case HumanoidBone::Head:          return "Head";
    case HumanoidBone::LeftShoulder:  return "L_Shoulder";
    case HumanoidBone::LeftUpperArm:  return "L_UpperArm";
    case HumanoidBone::LeftLowerArm:  return "L_ForeArm";
    case HumanoidBone::LeftHand:      return "L_Hand";
    case HumanoidBone::RightShoulder: return "R_Shoulder";
    case HumanoidBone::RightUpperArm: return "R_UpperArm";
    case HumanoidBone::RightLowerArm: return "R_ForeArm";
    case HumanoidBone::RightHand:     return "R_Hand";
    case HumanoidBone::LeftUpperLeg:  return "L_Thigh";
    case HumanoidBone::LeftLowerLeg:  return "L_Shin";
    case HumanoidBone::LeftFoot:      return "L_Foot";
    case HumanoidBone::LeftToe:       return "L_Toe";
    case HumanoidBone::RightUpperLeg: return "R_Thigh";
    case HumanoidBone::RightLowerLeg: return "R_Shin";
    case HumanoidBone::RightFoot:     return "R_Foot";
    case HumanoidBone::RightToe:      return "R_Toe";
    default:                          return "Unknown";
    }
}

// Detected source/target skeleton ecosystem (auto-detected from bone naming & topology).
enum class RigEcosystem : u8 {
    Unknown = 0,
    Mixamo,
    UnrealUE4,
    UnrealUE5,
    MaxBiped,
    MaxCAT,
    MayaHumanIK,
    MayaAdvSkeleton,
    BlenderRigify,
    DazGenesis,
    CharacterCreator,
    VrmUnity,
    CustomSpatial,
    Count
};

[[nodiscard]] constexpr const char* to_string(RigEcosystem e) noexcept {
    switch (e) {
    case RigEcosystem::Mixamo:           return "Mixamo";
    case RigEcosystem::UnrealUE4:        return "Unreal UE4";
    case RigEcosystem::UnrealUE5:        return "Unreal UE5 (Manny/Quinn)";
    case RigEcosystem::MaxBiped:         return "3ds Max Biped";
    case RigEcosystem::MaxCAT:           return "3ds Max CAT";
    case RigEcosystem::MayaHumanIK:      return "Maya HumanIK";
    case RigEcosystem::MayaAdvSkeleton:  return "Maya AdvancedSkeleton";
    case RigEcosystem::BlenderRigify:    return "Blender Rigify";
    case RigEcosystem::DazGenesis:       return "DAZ3D Genesis";
    case RigEcosystem::CharacterCreator: return "Character Creator / iClone";
    case RigEcosystem::VrmUnity:         return "VRM / Unity Humanoid";
    case RigEcosystem::CustomSpatial:    return "Custom (3D Spatial Auto-Map)";
    default:                             return "Generic Humanoid";
    }
}

// Normalizes bone names from Mixamo ("mixamorig:RightHand"), UE4/UE5 ("upperarm_l", "spine_05"),
// 3ds Max Biped/CAT ("Bip01 L UpperArm", "CATRigLArm1"), Maya HumanIK/AdvancedSkeleton
// ("LeftArm", "Shoulder_L"), Blender Rigify ("DEF-upper_arm.L"), DAZ3D ("lShldrBend"),
// CC3/CC4 ("CC_Base_L_Upperarm"), and VRM/Unity ("J_Bip_L_UpperArm").
struct BoneNameNormalizer {
    [[nodiscard]] static std::string normalize_key(std::string_view raw_name);
    [[nodiscard]] static HumanoidBone classify(std::string_view raw_name);
    // Returns true if bone is an IK target, control handle, pole vector, twist/roll helper, or end-nub
    // that must NOT steal a primary humanoid deform bone slot!
    [[nodiscard]] static bool is_helper_or_ik_bone(std::string_view raw_name);
    // Universal cross-ecosystem finger classifier: finger 0=Thumb..4=Pinky, phalanx 0=Proximal..2=Distal.
    // Returns false if not a finger bone (or if it is a tip/nub/helper).
    [[nodiscard]] static bool classify_finger(std::string_view raw_name, bool& out_left, int& out_finger, int& out_phalanx);
    // Auto-detects the skeleton authoring ecosystem from a list of node names.
    [[nodiscard]] static RigEcosystem detect_ecosystem(const std::vector<renderer::NodeData>& nodes);
    [[nodiscard]] static AnimSlot guess_slot_from_clip_name(std::string_view clip_name);
};

// Metadata for a loaded animation clip (either embedded in character GLB or retargeted from external GLB).
struct CharacterAnimClip {
    std::string name;
    std::string source_file;      // empty if embedded in character model, else relative external .glb path
    i32 source_clip_index = 0;    // index within source_file
    f32 duration = 0.0f;
    bool retargeted = false;
    u32 mapped_channels = 0;
    renderer::AnimationData data; // channel node indices already mapped to character's ModelData::nodes!
    bool armed = false;           // belongs to the armed set (re-created from the armed pack, not saved)
};

// Binding of one of the 24 standard AnimSlots to a CharacterAnimClip.
struct AnimSlotBinding {
    i32 clip_index = -1;          // index into CharacterRigAsset::clips (-1 = unbound)
    f32 play_rate = 1.0f;
    f32 blend_in_sec = 0.16f;
    bool loop = true;
    bool lock_root_xz = true;     // strips horizontal root motion so PawnController drives exact position
    f32 authored_speed = 0.0f;    // m/s the clip was captured at; >0 makes cadence match the real speed exactly
};

// Visual State Machine Transition Condition
enum class AnimConditionKind : u8 {
    Always = 0,
    SpeedGreater = 1,
    SpeedLess = 2,
    IsGrounded = 3,
    IsAirborne = 4,
    IsSprinting = 5,
    IsCrouching = 6,
    IsSliding = 7,
    IsAiming = 8,
    StateFinished = 9,
    IsFiring = 10,
    Count
};

[[nodiscard]] constexpr const char* to_string(AnimConditionKind k) noexcept {
    switch (k) {
    case AnimConditionKind::Always:        return "Always";
    case AnimConditionKind::SpeedGreater:  return "Speed >";
    case AnimConditionKind::SpeedLess:     return "Speed <";
    case AnimConditionKind::IsGrounded:    return "Is Grounded";
    case AnimConditionKind::IsAirborne:    return "Is Airborne";
    case AnimConditionKind::IsSprinting:   return "Is Sprinting";
    case AnimConditionKind::IsCrouching:   return "Is Crouching";
    case AnimConditionKind::IsSliding:     return "Is Sliding";
    case AnimConditionKind::IsAiming:      return "Is Aiming";
    case AnimConditionKind::StateFinished: return "Anim Finished";
    case AnimConditionKind::IsFiring:      return "Is Firing";
    default:                               return "Always";
    }
}

struct AnimTransitionRule {
    i32 from_state = -1;          // -1 = Any State
    i32 to_state = 0;
    AnimConditionKind condition = AnimConditionKind::SpeedGreater;
    f32 threshold = 0.25f;
    bool negate = false;
    f32 blend_duration = 0.16f;
    i32 priority = 0;
};

struct AnimStateNode {
    std::string name = "Idle";
    AnimSlot slot = AnimSlot::Idle;
    Vec2 graph_pos{100.0f, 100.0f}; // visual position in Anim State Machine editor!
    f32 speed_scale = 1.0f;
    bool scale_by_velocity = false; // auto-scales walk/run cadence to actual Pawn speed
    f32 reference_speed = 3.6f;     // velocity at which play_rate == 1.0
    bool loop = true;
    bool emit_footsteps = false;
    f32 footstep_phase_a = 0.22f;
    f32 footstep_phase_b = 0.72f;
};

// ---- Clip-Synced Animation Notifies (Sounds, Hitboxes, VFX, Blueprint/Lua Events) ----
enum class AnimNotifyKind : u8 {
    Custom = 0,
    Sound = 1,
    Hitbox = 2,
    Vfx = 3,
    BlueprintEvent = 4,
    Count
};

[[nodiscard]] constexpr const char* to_string(AnimNotifyKind k) noexcept {
    switch (k) {
    case AnimNotifyKind::Custom:         return "Custom";
    case AnimNotifyKind::Sound:          return "Sound";
    case AnimNotifyKind::Hitbox:         return "Hitbox";
    case AnimNotifyKind::Vfx:            return "VFX";
    case AnimNotifyKind::BlueprintEvent: return "Blueprint";
    default:                             return "Custom";
    }
}

struct AnimNotify {
    std::string clip_name;            // matches CharacterAnimClip::name (case-insensitive) or "*" for any clip
    f32 phase = 0.5f;                 // normalized clip time in [0, 1]
    AnimNotifyKind kind = AnimNotifyKind::Custom;
    std::string event_name = "Notify";// event / hitbox / vfx / blueprint command / audio cue name
    std::string param_str{};          // optional custom WAV path or attachment socket name (e.g. "RightHand")
    f32 param_float = 1.0f;           // optional volume / damage / effect scale
    bool enabled = true;
};

struct FiredAnimNotify {
    AnimNotifyKind kind = AnimNotifyKind::Custom;
    std::string event_name{};
    std::string clip_name{};
    std::string param_str{};
    f32 param_float = 1.0f;
    f32 phase = 0.0f;
    Vec3 world_pos{0.0f, 0.0f, 0.0f};
};

// Ground query callback for runtime 2-Bone Foot IK grounding on slopes & stairs.
// Given world (x, z) and reference feet Y, fills out_y (ground elevation) and out_normal (surface normal).
using FootGroundQuery = std::function<bool(f32 x, f32 z, f32 ref_y, f32& out_y, Vec3& out_normal)>;

// Complete Character Model + Skeleton + Retargeted Animation Library + State Machine + Live Skinning!
// ---- Pose Editor data -----------------------------------------------------------------------------------
// Per-keyframe timing curve leaving a PoseCorrectionKey toward the next keyframe.
enum class PoseEasing : u8 {
    Smooth = 0,    // Cubic Hermite ease-in-out (natural AAA default)
    Linear = 1,    // Constant velocity
    Stepped = 2,   // Hold pose until next keyframe (classic Animator Blocking!)
    EaseIn = 3,    // Slow leave -> snappy arrival
    EaseOut = 4,   // Fast punch -> gentle settle
    Overshoot = 5, // Crisp follow-through / anticipation overshoot (Back-Out cubic)
    Count
};

[[nodiscard]] constexpr const char* to_string(PoseEasing e) noexcept {
    switch (e) {
    case PoseEasing::Smooth:    return "Smooth";
    case PoseEasing::Linear:    return "Linear";
    case PoseEasing::Stepped:   return "Stepped";
    case PoseEasing::EaseIn:    return "EaseIn";
    case PoseEasing::EaseOut:   return "EaseOut";
    case PoseEasing::Overshoot: return "Overshoot";
    default:                    return "Smooth";
    }
}

[[nodiscard]] f32 eval_pose_easing(PoseEasing e, f32 t) noexcept;

// A correction layered on one clip: local rotation deltas per node (post-multiplied onto the clip's local
// rotation) + a hips offset (hips-parent units). One key = the fix holds for the whole clip; several keys are
// interpolated by the clip phase (0..1, wrapping for loops) using each key's PoseEasing curve.
struct PoseCorrectionKey {
    f32 phase = 0.0f;
    std::vector<Quat> local_delta; // one per model node, identity = untouched
    Vec3 hips_offset{0.0f, 0.0f, 0.0f};
    PoseEasing easing = PoseEasing::Smooth;
};
struct PoseCorrection {
    std::vector<PoseCorrectionKey> keys; // sorted by phase
    bool enabled = true;
};

// Stage 2 AAA Animator: World-Space IK Pinning slots (feet/hands stay locked while moving Hips/Spine!)
enum class IkPinSlot : u8 {
    LeftFoot = 0,
    RightFoot = 1,
    LeftHand = 2,
    RightHand = 3,
    Count
};

// Stage 2 AAA Animator: Reusable Pose Library entry & body apply mask
enum class PoseApplyMask : u8 {
    FullBody = 0,
    UpperBody = 1,
    HandsOnly = 2,
};

struct PoseLibraryEntry {
    std::string name;
    std::vector<std::pair<std::string, Quat>> bones; // node name -> local delta rotation
    Vec3 hips_offset{0.0f, 0.0f, 0.0f};
};
// How the hands hold the weapon while armed: the support (left) hand pinned to the gun by two-bone IK and the
// finger shapes of both hands. Captured from a pose you like (Pose Editor -> Capture Grip).
struct WeaponGripProfile {
    bool valid = false;
    bool left_hand_ik = true;
    bool fingers = true;
    Vec3 left_pos_gun{0.0f, 0.0f, 0.0f};  // left-hand joint in weapon-socket space
    Quat left_rot_gun{0.0f, 0.0f, 0.0f, 1.0f};
    std::vector<std::pair<std::string, Quat>> finger_local; // absolute local rotations of finger joints
};

// ---- Smart World-Space Animation Retargeter (A-Pose <-> T-Pose + Local-Axis Invariant + IK / No-IK) ----
enum class RetargetIkMode : u8 {
    NoIK = 0,       // Pure World-Space FK (fastest, 100% pure rotation transfer, zero IK pull)
    FeetIK = 1,     // Smart Feet 2-Bone IK (locks stride & ground contact across different leg ratios!)
    FullBodyIK = 2, // UE5 IK-Retargeter style: 2-Bone Feet IK + 2-Bone Hands IK (preserves grips & footing!)
    HandsOnly = 3,  // 2-Bone Hands IK only (preserves weapon/two-hand reach while keeping pure FK legs)
};

[[nodiscard]] constexpr const char* to_string(RetargetIkMode m) noexcept {
    switch (m) {
    case RetargetIkMode::NoIK:       return "No-IK (Pure FK)";
    case RetargetIkMode::FeetIK:     return "Smart Feet IK";
    case RetargetIkMode::FullBodyIK: return "Full-Body IK (Feet + Hands)";
    case RetargetIkMode::HandsOnly:  return "Hands IK Only";
    default:                         return "No-IK (Pure FK)";
    }
}

struct SmartRetargetSettings {
    bool auto_bind_pose_align = true;  // Auto-calibrates A-Pose <-> T-Pose & limb rest directions
    bool auto_facing_align = true;     // Auto-aligns source vs target character facing (+Z / -Z / +X / -X)
    f32 max_limb_align_deg = 75.0f;    // Safety clamp on automatic bind-pose limb alignment
    // Hyper-Smart IK / No-IK Retargeting controls (baked cleanly per keyframe -> 0 runtime overhead!)
    RetargetIkMode ik_mode = RetargetIkMode::FeetIK; // Default: Smart Feet IK (switchable live to No-IK / FullBodyIK!)
    f32 ik_feet_weight = 0.85f;        // 0..1 blend between FK leg and proportion-scaled 2-Bone Foot IK
    f32 ik_hands_weight = 0.75f;       // 0..1 blend between FK arm and proportion-scaled 2-Bone Hand IK
    f32 stride_scale = 1.0f;           // 0.5..1.5 horizontal stride scale (auto-adapts to short/tall rigs)
    bool ground_lock_feet = true;      // Prevents feet from penetrating Y=0 floor on shorter/taller legs
    bool retarget_fingers = true;      // Universal 30-joint finger transfer across Mixamo/UE/Max/Maya/Blender/DAZ/VRM
    // Live post-retarget viewport trims
    f32 arm_drop_trim_deg = 0.0f;      // Live shoulder abduction/drop trim (-45..+45 deg; negative = drop arms)
    f32 spine_pitch_trim_deg = 0.0f;   // Live upper-body lean trim (-25..+25 deg)
    f32 hips_height_trim_m = 0.0f;     // Live ground contact / hips vertical offset (-0.25..+0.25 m)
};

struct SmartRetargetReport {
    bool valid = false;
    u32 mapped_body_bones = 0;
    u32 mapped_fingers = 0;
    u32 mapped_total_nodes = 0;
    u32 skipped_helper_bones = 0;
    u32 clips_retargeted = 0;
    u32 ik_solved_keys = 0;
    f32 src_arm_angle_deg = 0.0f;      // 0 = horizontal T-Pose, negative = downward A-Pose
    f32 dst_arm_angle_deg = 0.0f;
    f32 facing_delta_deg = 0.0f;
    f32 hip_scale = 1.0f;
    RigEcosystem src_ecosystem = RigEcosystem::Unknown;
    RigEcosystem dst_ecosystem = RigEcosystem::Unknown;
    RetargetIkMode used_ik_mode = RetargetIkMode::NoIK;
    std::string src_pose_label = "Unknown";
    std::string dst_pose_label = "Unknown";
    std::string source_label;
};

// Diagnostics from the Hyper-Smart 3-Layer Weapon Socket Auto-Calibrator (Hand Anatomy + Armed Pose Verification)
struct WeaponSocketReport {
    bool valid = false;
    bool armed_pose_corrected = false; // true if Layer 2 live armed-stance verification auto-corrected a flipped/non-standard hand!
    f32 hand_length_m = 0.0f;          // measured wrist -> knuckle distance in meters
    f32 barrel_forward_dot = 0.0f;     // dot(barrel, char_forward) in armed stance (target > 0.85)
    f32 slide_up_dot = 0.0f;           // dot(slide_up, char_up) in armed stance (target > 0.85)
    std::string hand_method = "None";  // "Fingers (Index/Pinky/Middle)", "Fingers (Middle/Thumb)", "Forearm Fallback", "Armed-Pose Auto-Solve"
};

// 3D Geometry PCA + Grip-Cluster + Muzzle Auto-Analyzer for ANY weapon .glb/.gltf/.fbx mesh!
struct WeaponMeshAnalysis {
    bool valid = false;
    bool already_canonical = false;    // true when mesh is already grip@origin, barrel=+Z, top=+Y, meters
    Mat4 align_matrix = Mat4::identity(); // transforms raw mesh space -> canonical gun space (grip=(0,0,0), +Z barrel, +Y top, meters)
    Vec3 muzzle_canonical{0.0f, 0.073f, 0.168f}; // auto-detected barrel muzzle tip in canonical space
    f32 length_m = 0.0f;               // calibrated weapon length in meters
    f32 scale_applied = 1.0f;          // unit normalization factor (e.g. 0.01 for cm exports)
    std::string weapon_class = "Firearm"; // "Pistol", "Rifle / Long Gun", "Melee / Blade"
    std::string method = "None";
};

// Analyzes ANY weapon model's 3D vertices via 3x3 Covariance PCA + Upper/Lower Grip-Slide Asymmetry
// to automatically detect barrel direction (+Z), slide/blade top (+Y), grip pivot (0,0,0), unit scale, and muzzle tip!
[[nodiscard]] WeaponMeshAnalysis analyze_weapon_mesh(const renderer::ModelData& weapon_model);

class CharacterAnimator {
public:
    CharacterAnimator();

    // Loads a rigged (or static) .glb/.gltf character model, auto-detects humanoid bones,
    // auto-creates sockets, auto-binds embedded clips to AnimSlots, and builds default state machine.
    bool load_character_glb(const std::filesystem::path& glb_path, f32 target_height_m = 1.78f,
                            std::string* out_error = nullptr);

    // Loads a character directly from an already-decoded ModelData (useful for tests & procedural rigs).
    bool load_character_model(renderer::ModelData model, std::string display_name, f32 target_height_m = 1.78f);

    // Hot-swaps the character mesh/skeleton (e.g. another Mixamo .glb/.fbx character) while KEEPING and
    // automatically retargeting ALL current animation clips, TPS slot bindings, and armed weapon slots!
    bool swap_character_glb(const std::filesystem::path& glb_path, f32 target_height_m = 1.78f,
                            std::string* out_error = nullptr);
    bool swap_character_model(renderer::ModelData model, std::string display_name, f32 target_height_m = 1.78f);

    // Imports ALL animation clips from an external .glb/.gltf file (e.g. Mixamo Run.glb, Jump.glb)
    // and automatically retargets them onto this character's skeleton by normalized bone name!
    // Returns number of clips imported (0 on failure).
    i32 import_animations_from_glb(const std::filesystem::path& anim_glb_path,
                                   AnimSlot force_slot = AnimSlot::Count,
                                   std::string* out_error = nullptr);

    // Retargets an already-decoded external ModelData's animations onto the loaded character.
    i32 import_animations_from_model(const renderer::ModelData& anim_model,
                                     const std::string& source_label,
                                     AnimSlot force_slot = AnimSlot::Count);

    // ---- Smart World-Space Retargeter Controls & Diagnostics ----
    [[nodiscard]] SmartRetargetSettings& smart_retarget_settings() noexcept { return smart_retarget_; }
    [[nodiscard]] const SmartRetargetSettings& smart_retarget_settings() const noexcept { return smart_retarget_; }
    [[nodiscard]] const SmartRetargetReport& last_retarget_report() const noexcept { return last_retarget_report_; }
    [[nodiscard]] const WeaponSocketReport& last_weapon_socket_report() const noexcept { return weapon_socket_report_; }
    [[nodiscard]] std::string detect_bind_pose_label(f32* out_arm_angle_deg = nullptr) const;
    [[nodiscard]] RigEcosystem detected_rig_ecosystem() const noexcept { return rig_ecosystem_; }
    // Manually overrides a humanoid bone mapping (pass -1 to clear) & rebuilds masks / sockets / limits.
    bool set_humanoid_bone_node(HumanoidBone bone, i32 node_index);
    // Re-runs the Hyper-Smart auto bone detector (ecosystem + skinned priority + 3D spatial fallback).
    void redetect_humanoid_bones();
    // Re-applies Smart Retarget settings (auto A<->T pose align, facing align, max angle) in-memory
    // across all cached retargeted clips in <1ms without re-reading disk!
    i32 reapply_smart_retarget();
    [[nodiscard]] bool can_reapply_smart_retarget() const noexcept { return !retarget_cache_.empty(); }
    // Clears all loaded/retargeted clips & slot bindings while keeping the current character mesh/skeleton.
    void clear_animation_clips();

    // ---- Armed locomotion set (pistol / rifle packs) ----
    // A second set of slot bindings used while a weapon is in hand. set_armed(true) swaps the active slots to it
    // with a cross-fade: armed clips replace their slots; locomotion slots the armed set lacks are left empty so
    // the fallback chain picks the armed clips (Sprint -> armed Run, no unarmed turn-in-place); action slots
    // (Shoot, Reload, Interact, Custom, ...) keep their unarmed clips.
    // Imports one clip (FBX / glTF) into the armed set; returns its clip index or -1.
    i32 import_armed_clip(const std::filesystem::path& path, AnimSlot slot, f32 authored_speed_mps, bool loop,
                          std::string* out_error = nullptr);
    void clear_armed_set();
    [[nodiscard]] bool has_armed_set() const noexcept;
    // Applied at once, or after a running turn-in-place finishes.
    void set_armed(bool armed, f32 blend_sec = 0.25f);
    [[nodiscard]] bool is_armed() const noexcept { return armed_; }
    [[nodiscard]] bool armed_switch_pending() const noexcept { return armed_request_ >= 0; }
    // Drops the decoded texture pixels of the character (GPU copies stay valid). For AI clones that share
    // the player's uploaded materials: saves ~50 MB per pawn.
    void release_cpu_images() noexcept { model_.images.clear(); model_.images.shrink_to_fit(); }
    [[nodiscard]] const std::array<AnimSlotBinding, kAnimSlotCount>& armed_slot_bindings() const noexcept { return armed_slots_; }
    [[nodiscard]] std::array<AnimSlotBinding, kAnimSlotCount>& armed_slot_bindings() noexcept { return armed_slots_; }
    // The unarmed bindings, whatever set is active (save files store these).
    [[nodiscard]] const std::array<AnimSlotBinding, kAnimSlotCount>& unarmed_slot_bindings() const noexcept {
        return armed_ ? unarmed_slots_ : slots_;
    }
    // Re-fits the auto weapon sockets ("WeaponR" pistol grip in the right hand, "HolsterR" on the right thigh)
    // to ANY skeleton using 3D Anatomical Hand-Frame Discovery (fingers / forearm + palm rule) +
    // Live Armed-Pose Self-Verification & Auto-Correction (guarantees barrel forward & slide up on ANY rig!).
    void refresh_weapon_sockets();
    [[nodiscard]] f32 aim_pose_weight() const noexcept { return sec_.aim_pose_w; }

    // Builds the clean default TPS/FPS locomotion State Machine (Idle/Walk/Run/Sprint/Jump/Fall/Crouch/Slide).
    void build_default_state_machine();

    // Manually bind a clip index to a standard AnimSlot.
    void bind_slot(AnimSlot slot, i32 clip_index, f32 play_rate = 1.0f, f32 blend_in = 0.16f);

    // Creates a brand-new blank animation clip from the character's rest pose so artists can
    // author custom animations pose-to-pose directly inside the 3D Control Rig Pose Editor!
    i32 create_blank_clip(std::string name, f32 duration_sec = 1.2f, AnimSlot bind_slot_target = AnimSlot::Count);
    // Stage 3: Bake an existing clip + all authored PoseCorrections/Easing/Hips into a standalone clip
    // (with optional trim [0..1] and playback speed_scale), plus portable .nova.anim.json Export/Import!
    i32 bake_clip_with_corrections(i32 clip_index, std::string new_name = {}, u32 sample_fps = 30u,
                                   f32 trim_start_01 = 0.0f, f32 trim_end_01 = 1.0f, f32 speed_scale = 1.0f,
                                   AnimSlot bind_slot_target = AnimSlot::Count);
    bool export_clip_json(i32 clip_index, const std::filesystem::path& path) const;
    i32 import_clip_json(const std::filesystem::path& path, AnimSlot force_slot = AnimSlot::Count,
                         std::string* out_error = nullptr);

    // Side-effect-free Onion Skinning sampler: evaluates humanoid skeleton segments in draw space
    // at any normalized phase [0..1] (including all authored PoseCorrection keyframes).
    bool sample_humanoid_bones_at_phase(i32 clip_index, f32 phase_01,
                                        std::vector<std::pair<Vec3, Vec3>>& out_draw_segments) const;
    // Stage 2: 3D Motion Arc Trail sampler for any node across the full clip [0..1] (with Easing & PoseCorrections).
    bool sample_node_motion_trail(i32 clip_index, i32 node_index, u32 sample_count,
                                  std::vector<Vec3>& out_draw_points,
                                  std::vector<f32>* out_key_phases = nullptr) const;

    // Force-play a specific slot (called by Blueprint Graph nodes `PlayAnimSlot` or `PlayUpperBodyAction`).
    void trigger_slot_override(AnimSlot slot, f32 blend_in = 0.12f, f32 play_rate = 1.0f);
    void trigger_upper_body_action(AnimSlot slot, f32 blend_in = 0.08f, f32 play_rate = 1.0f);
    void transition_to_state(std::string_view state_name, f32 blend_override = -1.0f);

    // Advances the animation state machine, crossfade layers, upper-body mask, procedural aim/fallback,
    // runtime 2-bone Foot IK grounding (when ground_query is supplied), computes world node matrices
    // + socket transforms, and emits clip-synced footstep & custom AnimNotify events!
    void update(f32 dt, PawnRuntimeState& state, std::vector<PawnAudioEvent>& out_audio,
                const FootGroundQuery& ground_query = nullptr);

    // Evaluates CPU skeletal skinning into `out_prim_vertices[prim_idx]` (normalized to target_height, feet at Y=0).
    // Returns true if vertex buffers were updated.
    bool evaluate_skinning(std::vector<std::vector<renderer::Vertex>>& out_prim_vertices,
                           bool hide_head_for_fps = false) const;

    // Socket helpers
    [[nodiscard]] const PawnSocket* find_socket(std::string_view name) const noexcept;
    [[nodiscard]] PawnSocket* find_socket(std::string_view name) noexcept;
    void add_or_update_socket(const PawnSocket& socket);
    void resolve_sockets();

    // Accessors
    [[nodiscard]] bool has_character() const noexcept { return has_model_; }
    [[nodiscard]] bool is_skinned() const noexcept { return has_model_ && !model_.skins.empty(); }
    [[nodiscard]] const std::string& character_name() const noexcept { return character_name_; }
    [[nodiscard]] const std::string& character_path() const noexcept { return character_path_; }
    [[nodiscard]] const renderer::ModelData& model() const noexcept { return model_; }
    [[nodiscard]] f32 normalization_scale() const noexcept { return norm_scale_; }
    [[nodiscard]] const Vec3& normalization_offset() const noexcept { return norm_offset_; }
    [[nodiscard]] f32 target_height() const noexcept { return target_height_; }
    void set_target_height(f32 h);

    [[nodiscard]] const std::vector<CharacterAnimClip>& clips() const noexcept { return clips_; }
    [[nodiscard]] std::vector<CharacterAnimClip>& clips() noexcept { return clips_; }
    [[nodiscard]] const std::array<AnimSlotBinding, kAnimSlotCount>& slot_bindings() const noexcept { return slots_; }
    [[nodiscard]] std::array<AnimSlotBinding, kAnimSlotCount>& slot_bindings() noexcept { return slots_; }
    [[nodiscard]] const std::vector<AnimStateNode>& states() const noexcept { return states_; }
    [[nodiscard]] std::vector<AnimStateNode>& states() noexcept { return states_; }
    [[nodiscard]] const std::vector<AnimTransitionRule>& transitions() const noexcept { return transitions_; }
    [[nodiscard]] std::vector<AnimTransitionRule>& transitions() noexcept { return transitions_; }
    i32 add_state(AnimStateNode node);
    bool remove_state(i32 index);
    i32 add_transition(AnimTransitionRule rule);
    bool remove_transition(i32 index);
    void auto_layout_state_machine();
    [[nodiscard]] i32 last_transition_index() const noexcept { return last_transition_idx_; }
    [[nodiscard]] f32 last_transition_pulse() const noexcept { return last_transition_pulse_; }
    [[nodiscard]] f32 active_clip_phase() const noexcept { return active_clip_phase_; }
    [[nodiscard]] i32 active_clip_index() const noexcept {
        return base_layers_.empty() ? -1 : base_layers_.back().clip_index;
    }
    void scrub_active_phase(f32 phase_01) noexcept;
    [[nodiscard]] i32 last_fired_notify_index() const noexcept { return last_fired_notify_idx_; }
    [[nodiscard]] f32 last_fired_notify_pulse() const noexcept { return last_fired_notify_pulse_; }
    [[nodiscard]] const std::vector<PawnSocket>& sockets() const noexcept { return sockets_; }
    [[nodiscard]] std::vector<PawnSocket>& sockets() noexcept { return sockets_; }
    [[nodiscard]] i32 active_state_index() const noexcept { return active_state_; }
    [[nodiscard]] i32 humanoid_node(HumanoidBone b) const noexcept { return humanoid_map_[static_cast<usize>(b)]; }
    [[nodiscard]] u32 detected_humanoid_bone_count() const noexcept;
    [[nodiscard]] const std::vector<Mat4>& node_worlds() const noexcept { return world_mats_; }

    bool procedural_fallback = true; // synthesizes natural idle/walk/run/aim if clips are missing
    // Directional locomotion: in Walk / Run states the clip follows the move direction relative to the body
    // (forward / strafe left / strafe right / back). Uses Strafe*, Run* and WalkBack slots when bound; moving
    // backwards with no WalkBack clip plays the forward clip in reverse.
    bool directional_locomotion = true;
    // Sets the speed at which a state's clip plays at 1x (e.g. "Walk" = 1.8 m/s for the walk clip's real pace).
    bool set_state_reference_speed(std::string_view state_name, f32 meters_per_sec);
    [[nodiscard]] bool has_turn_in_place_clips() const noexcept;
    [[nodiscard]] bool is_turning_in_place() const noexcept { return turning_; }
    [[nodiscard]] i32 find_clip(std::string_view name) const noexcept; // case-insensitive, -1 if missing
    bool preview_paused = false;
    f32 preview_scrub_time = 0.0f;

    // "Mocap feel" secondary motion (ported from the tps-engine web prototype, js/anim/secondary.js):
    // spring-driven lean into acceleration, banking in turns, pelvis lag / head lead, clavicle follow-through,
    // breathing and idle weight shift, layered on top of the clips. strength 0 = off.
    bool secondary_motion = true;
    f32 secondary_strength = 1.0f;
    void trigger_recoil_kick(f32 intensity = 1.0f);

    // ---- Adaptive 2-Bone Foot IK Grounding (Any Floor, Slopes, Uneven Meshes & Smart Stairs) ----
    bool foot_ik_enabled = true;
    bool foot_ik_ankle_align = true;   // aligns ankles smoothly to floor/slope surface normal (level on stairs!)
    bool foot_ik_stair_adapt = true;   // multi-point ankle+toe probing + anti-penetration riser lift on stairs
    f32 foot_ik_max_reach = 0.50f;     // max vertical per-foot IK adjustment (meters, auto-clamped to leg length)
    f32 foot_ik_blend_speed = 16.0f;   // smoothing rate (higher = snappier response on stairs)
    f32 foot_ik_lift_fade = 0.22f;     // foot lift above ankle rest height where downward IK smoothly fades out
    f32 foot_ik_max_ankle_deg = 38.0f; // safety clamp on ankle pitch/roll slope alignment
    [[nodiscard]] f32 foot_ik_pelvis_offset() const noexcept { return foot_ik_.pelvis_y; }
    [[nodiscard]] f32 foot_ik_left_offset() const noexcept { return foot_ik_.left_y; }
    [[nodiscard]] f32 foot_ik_right_offset() const noexcept { return foot_ik_.right_y; }
    [[nodiscard]] bool foot_ik_active() const noexcept { return foot_ik_.active; }
    [[nodiscard]] bool foot_ik_on_stairs() const noexcept { return foot_ik_.on_stairs; }
    [[nodiscard]] const Vec3& foot_ik_left_normal() const noexcept { return foot_ik_.left_normal; }
    [[nodiscard]] const Vec3& foot_ik_right_normal() const noexcept { return foot_ik_.right_normal; }

    // ---- Joint Limits: Jolt Swing-Twist range-of-motion clamp on the final animated pose ----
    // Runs after clips / aim / recoil / secondary motion / weapon grip and before Foot IK. Every joint of the
    // 16-part humanoid (same parts as the Active Ragdoll) is clamped with JPH::SwingTwistConstraintPart to human
    // limits: no hyperextended elbows or knees, no arms through the ribs, no owl heads. Angle limits only.
    bool joint_limits_enabled = true;
    f32 joint_limits_strength = 1.0f; // 0 = off .. 1 = hard limits
    [[nodiscard]] u32 joint_limits_clamped() const noexcept { return joint_limits_stats_.clamped_joints; }
    [[nodiscard]] f32 joint_limits_max_violation_deg() const noexcept {
        return joint_limits_stats_.max_violation_rad * 57.2957795f;
    }

    // ---- Arm Spread: opens the shoulders (upper arms away from the body) ----
    // Idle clips often hang the arms against the hips / thighs. This rotates both upper arms outward by
    // arm_spread_deg in the character's frontal plane: full while standing, arm_spread_move (0..1) of it while
    // walking / running, and none while aiming down sights. Runs before Joint Limits.
    f32 arm_spread_deg = 12.0f;   // 0 = clip as authored .. 35
    f32 arm_spread_move = 0.35f;  // share kept while moving
    [[nodiscard]] f32 arm_spread_applied_deg() const noexcept { return arm_spread_w_ * arm_spread_deg; }

    // ---- Stage 3: Procedural Head & Chest Look-At (smooth biomechanical tracking with back-arc fade!) ----
    bool look_at_enabled = true;
    f32 look_at_strength = 1.0f;  // 0..1 global multiplier
    void set_look_at_target(const Vec3& world_pos, f32 weight = 1.0f) noexcept {
        look_at_.target_world = world_pos;
        look_at_.target_weight = std::clamp(weight, 0.0f, 1.0f);
        look_at_.has_target = true;
    }
    void clear_look_at() noexcept {
        look_at_.has_target = false;
        look_at_.target_weight = 0.0f;
    }
    [[nodiscard]] f32 look_at_yaw_deg() const noexcept { return look_at_.cur_yaw * 57.2957795f; }
    [[nodiscard]] f32 look_at_pitch_deg() const noexcept { return look_at_.cur_pitch * 57.2957795f; }
    [[nodiscard]] f32 look_at_active_weight() const noexcept { return look_at_.cur_weight; }

    // ---- Clip-Synced Animation Notifies ----
    [[nodiscard]] const std::vector<AnimNotify>& notifies() const noexcept { return notifies_; }
    [[nodiscard]] std::vector<AnimNotify>& notifies() noexcept { return notifies_; }
    void add_notify(AnimNotify notify) {
        notify.phase = std::clamp(notify.phase, 0.0f, 1.0f);
        notifies_.push_back(std::move(notify));
    }
    void remove_notify(usize index) {
        if (index < notifies_.size()) notifies_.erase(notifies_.begin() + static_cast<std::ptrdiff_t>(index));
    }
    void clear_notifies() { notifies_.clear(); }
    [[nodiscard]] const std::vector<FiredAnimNotify>& fired_notifies() const noexcept { return fired_notifies_; }

    // ---- Pose Editor: corrections, live edit session, IK, grip ----------------------------------------------
    [[nodiscard]] std::unordered_map<std::string, PoseCorrection>& pose_corrections() noexcept { return pose_corr_; }
    [[nodiscard]] const std::unordered_map<std::string, PoseCorrection>& pose_corrections() const noexcept { return pose_corr_; }
    [[nodiscard]] WeaponGripProfile& weapon_grip() noexcept { return grip_; }
    bool save_pose_corrections(const std::filesystem::path& path) const;
    bool load_pose_corrections(const std::filesystem::path& path, std::string* error = nullptr);

    // Edit session on one clip at one phase. While active, that clip shows the edit buffer (which starts as
    // the stored correction at that phase). Every edit op changes the buffer; commit writes it as a key.
    void pose_edit_begin(i32 clip_index, f32 phase);
    void pose_edit_end();
    [[nodiscard]] bool pose_editing() const noexcept { return pe_.active; }
    [[nodiscard]] i32 pose_edit_clip() const noexcept { return pe_.clip; }
    [[nodiscard]] f32 pose_edit_phase() const noexcept { return pe_.phase; }
    void pose_edit_set_phase(f32 phase); // reloads the buffer from the stored keys at that phase
    struct PoseEditSnapshot { std::vector<Quat> delta; Vec3 hips{0.0f, 0.0f, 0.0f}; };
    [[nodiscard]] PoseEditSnapshot pose_edit_snapshot() const { return {pe_.delta, pe_.hips}; }
    void pose_edit_restore(const PoseEditSnapshot& s);
    // FK: rotate `node` about a model(draw)-space axis
    void pose_edit_rotate(i32 node, const Vec3& axis, f32 angle);
    // IK: arm / leg chain ending at `end` (LeftHand, RightHand, LeftFoot, RightFoot) reaches `target` (draw
    // space); `pole` (optional) is where the elbow / knee should point; the hand / foot keeps its orientation.
    bool pose_edit_ik(HumanoidBone end, const Vec3& target, const Vec3* pole);
    void pose_edit_move_hips(const Vec3& draw_delta);
    // Fingers: 0 thumb, 1 index, 2 middle, 3 ring, 4 pinky; positive = curl into the palm
    void pose_edit_curl_finger(bool left, int finger, f32 angle_rad);
    void pose_edit_reset_node(i32 node);
    void pose_edit_reset_all();
    void pose_edit_mirror(bool left_to_right);
    // Full X-axis flipped copy of a pose snapshot (Left <-> Right limbs + mirrored spine/hips) for Paste-Mirrored!
    [[nodiscard]] PoseEditSnapshot pose_edit_flip_snapshot(const PoseEditSnapshot& src) const;
    // Keyframe Easing, Drag-Retiming & Tween Machine (animBot-style Breakdowner: factor in [-0.25 .. +1.25])
    bool pose_edit_set_key_easing(PoseEasing easing);
    [[nodiscard]] PoseEasing pose_edit_key_easing() const noexcept;
    bool pose_edit_move_key(usize key_index, f32 new_phase, usize* out_new_index = nullptr);
    bool pose_edit_apply_tween(f32 factor);
    // Stage 2: World-Space IK Pinning (pin feet/hands in space while moving Hips/Spine!)
    void pose_edit_set_pin(IkPinSlot slot, bool pinned);
    [[nodiscard]] bool pose_edit_is_pinned(IkPinSlot slot) const noexcept;
    [[nodiscard]] Vec3 pose_edit_pin_pos(IkPinSlot slot) const noexcept;
    void pose_edit_clear_pins() noexcept;
    // Stage 2: Pose Library (Save / Apply with 0..100% Blend & Full/Upper/Hands mask / Flipped / JSON persistence)
    [[nodiscard]] const std::vector<PoseLibraryEntry>& pose_library() const noexcept { return pose_lib_; }
    bool pose_lib_save_current(std::string name);
    bool pose_lib_apply(usize index, f32 blend_01 = 1.0f, PoseApplyMask mask = PoseApplyMask::FullBody, bool flipped = false);
    bool pose_lib_remove(usize index);
    bool save_pose_library(const std::filesystem::path& path) const;
    bool load_pose_library(const std::filesystem::path& path);
    bool pose_edit_commit();     // write the buffer as a key at the current phase (replaces a key within 0.02)
    bool pose_edit_delete_key(); // key at the current phase
    void pose_edit_clear_clip(); // every key of the clip
    // Live pose access for the editor overlay (draw space: feet at origin, facing +Z)
    [[nodiscard]] bool node_draw_pos(i32 node, Vec3& out) const;
    [[nodiscard]] bool node_draw_base_pos(i32 node, Vec3& out) const; // clip WITHOUT corrections (ghost)
    [[nodiscard]] bool node_draw_world_rot(i32 node, Quat& out) const; // bone orientation in draw space
    [[nodiscard]] i32 preview_clip_index() const noexcept { return base_layers_.empty() ? -1 : base_layers_.back().clip_index; }
    [[nodiscard]] i32 node_parent(i32 node) const noexcept {
        return (node >= 0 && static_cast<usize>(node) < model_.nodes.size()) ? model_.nodes[static_cast<usize>(node)].parent : -1;
    }
    [[nodiscard]] std::vector<i32> finger_nodes(bool left, int finger) const; // joints 1..3 (+4 tip if present)
    // Grip: capture the current pose's left hand (relative to the gun) + all finger joints
    bool capture_weapon_grip();

    // ---- Muscle Layer: physical hit reactions (phase 1 of the active-ragdoll animation plan) ----
    // A bullet / blow at `point` (draw space: feet at origin, character facing +Z, meters) travelling along
    // `dir` with `strength` (gameplay units: 1 = pistol round, 3 = shotgun / rifle, 6+ = explosion).
    // The impulse becomes torque on the bone it hits and, weakened, up its chain to the hips (r x J). Every
    // joint is a spring-damper "muscle" pulling back to the animation; the hit also drops muscle tone, so
    // the body sags and recovers over ~0.7 s. Head hits snap the neck, arm hits throw the arm (and the gun
    // in it), leg hits buckle the knee, torso hits twist and fold the spine. Runs on top of every clip.
    // Returns the bone that was hit.
    HumanoidBone apply_hit_reaction(const Vec3& point, const Vec3& dir, f32 strength);
    [[nodiscard]] f32 muscle_tone() const noexcept { return hit_.tone; } // 1 = full, drops on hits
    [[nodiscard]] bool hit_reaction_active() const noexcept { return hit_.active; }

    // Bidirectional 16-part Active Ragdoll pose bridge (matches nova::physics::RagdollPart order 0..15)
    static constexpr usize kRagdollParts = 16;
    void extract_ragdoll_rest_positions(std::array<Vec3, kRagdollParts>& out_char_pos) const;
    void extract_ragdoll_world_poses(const Vec3& feet_pos, f32 body_yaw_rad,
                                     std::array<Vec3, kRagdollParts>& out_world_pos,
                                     std::array<Quat, kRagdollParts>& out_world_rot) const;
    void apply_ragdoll_world_poses(const Vec3& feet_pos, f32 body_yaw_rad,
                                   const std::array<Vec3, kRagdollParts>& part_world_pos,
                                   const std::array<Quat, kRagdollParts>& part_world_rot);
    void start_ragdoll_getup_blend(const Vec3& stand_feet, f32 stand_yaw_rad,
                                   const std::array<Vec3, kRagdollParts>& part_world_pos,
                                   const std::array<Quat, kRagdollParts>& part_world_rot,
                                   f32 duration_s = 0.72f);
    [[nodiscard]] bool is_ragdoll_getup_active() const noexcept { return ragdoll_getup_t_ < ragdoll_getup_dur_; }

private:
    struct Spring {
        f32 w = 0.0f, z = 0.5f, x = 0.0f, v = 0.0f, target = 0.0f;
        Spring() = default;
        Spring(f32 hz, f32 zeta) : w(6.2831853f * hz), z(zeta) {}
        void step(f32 dt) {
            const int n = std::max(1, static_cast<int>(std::ceil(dt / 0.004f)));
            const f32 h = dt / static_cast<f32>(n);
            for (int i = 0; i < n; ++i) {
                v += (-w * w * (x - target) - 2.0f * z * w * v) * h;
                x += v * h;
            }
        }
        void kick(f32 peak) {
            const f32 s = std::sqrt(std::max(1e-4f, 1.0f - z * z));
            v += peak * w * std::exp(z * std::atan(s / std::max(z, 1e-4f)) / s);
        }
    };
    struct SecondaryState {
        Spring lean{2.4f, 0.45f}, roll{2.2f, 0.5f}, yaw_lag{3.0f, 0.6f}, head_yaw{4.5f, 0.5f}, head_pitch{3.8f, 0.4f};
        Spring shrug{4.0f, 0.3f}, clav_l{4.5f, 0.35f}, clav_r{4.5f, 0.35f}, stop_kick{3.0f, 0.3f};
        Spring shift_roll{0.9f, 1.0f};
        // Shooter backward-recoil & delayed secondary-motion springs (pistol kickback + elbow fold + follow-through)
        Spring rec_kick_back{11.5f, 0.46f};  // linear -Z barrel kickback (cm) applied to weapon socket + grip IK
        Spring rec_elbow_fold{10.0f, 0.48f}; // biomechanical elbow flexion pulling hands straight back toward chest
        Spring rec_arm_flip{11.5f, 0.44f};   // crisp upward wrist muzzle flip with damped sight-settle overshoot
        Spring rec_shoulder{6.8f, 0.52f};    // clavicle retraction & recoil shock absorption
        Spring rec_spine{5.8f, 0.52f};       // upper-torso backward rock
        Spring rec_twist{6.2f, 0.54f};       // asymmetric right-shoulder recoil twist
        Spring rec_head{7.2f, 0.48f};        // delayed head lag & sight re-acquisition counter-nod
        f32 aim_pose_w = 0.0f;      // smooth 0..1 upper-body pistol aim pose blend
        f32 aim_align_w = 0.0f;     // smooth 0..1 weapon-to-crosshair spine alignment weight (prevents draw backbend!)
        f32 draw_wait_t = 0.0f;     // waits for draw crossfade to lift arms before engaging spine aim solver
        f32 aim_clip_t = 0.0f;      // playback time for AimIdle clip
        f32 fire_hold_t = 0.0f;     // keeps pistol stance briefly after hip-fire shots
        f32 shot_trigger_t = 0.0f;  // brief trigger pulse driving State Machine IsFiring / rapid-fire re-trigger
        u32 shot_counter = 0u;
        f32 prev_fwd = 0.0f, prev_right = 0.0f, acc_fwd = 0.0f, acc_right = 0.0f;
        f32 prev_yaw = 0.0f, yaw_rate = 0.0f, shift_timer = 2.0f, t = 0.0f;
        f32 orient_warp_deg = 0.0f; // smooth lower-body 360-deg diagonal orientation warp
        bool was_moving = false, init = false;
    } sec_;
    void apply_secondary_motion(f32 dt, const PawnRuntimeState& state);

    struct HitMuscles {
        std::array<Vec3, kHumanoidBoneCount> theta{};  // angular offset (axis * angle, draw space)
        std::array<Vec3, kHumanoidBoneCount> omega{};  // angular velocity
        f32 tone = 1.0f;     // global muscle tone 0..1
        bool active = false;
    } hit_;
    void apply_hit_muscles(f32 dt);

    void apply_arm_spread(f32 dt, const PawnRuntimeState& state);
    f32 arm_spread_w_ = 1.0f;     // smoothed idle / move / aim weight

    // Smart World-Space Retargeting state & in-memory source cache for instant re-calibration!
    RigEcosystem rig_ecosystem_ = RigEcosystem::Unknown;
    SmartRetargetSettings smart_retarget_{};
    SmartRetargetReport last_retarget_report_{};
    WeaponSocketReport weapon_socket_report_{};
    struct RetargetSourceClip {
        i32 dst_clip_index = -1;
        std::vector<renderer::NodeData> src_nodes;
        renderer::AnimationData src_anim;
        std::string source_label;
    };
    std::vector<RetargetSourceClip> retarget_cache_;
    bool recording_retarget_cache_ = true;
    void apply_smart_retarget_trims();
    bool retarget_single_clip_world_space(const std::vector<renderer::NodeData>& src_nodes,
                                          const renderer::AnimationData& src_anim,
                                          const std::string& source_label,
                                          renderer::AnimationData& out_anim,
                                          SmartRetargetReport& out_report) const;

    struct LookAtState {
        Vec3 target_world{0.0f, 1.6f, 4.0f};
        f32 target_weight = 0.0f;
        bool has_target = false;
        f32 cur_yaw = 0.0f;       // smoothed radians (+ = left)
        f32 cur_pitch = 0.0f;     // smoothed radians (- = up, + = down)
        f32 cur_weight = 0.0f;    // smoothed active weight 0..1
    } look_at_{};
    void apply_look_at(f32 dt, const PawnRuntimeState& state);

    void apply_joint_limits();
    physics::PoseLimitRig joint_limit_rig_{};
    std::array<Quat, 16> joint_limit_rest_rot_{};
    bool joint_limit_rig_dirty_ = true;
    physics::PoseLimitResult joint_limits_stats_{};

    struct ActiveLayer {
        i32 clip_index = -1;
        AnimSlot slot = AnimSlot::Idle;
        f32 time = 0.0f;
        f32 speed = 1.0f;
        f32 weight = 1.0f;
        f32 fade_rate = 0.0f;
        bool loop = true;
        bool lock_root_xz = true;
        bool reverse = false;     // play backwards (walking backwards with a forward clip)
    };
    // Picks the clip for a locomotion state from the move direction (with hysteresis so it never flickers).
    void resolve_locomotion_slot(AnimSlot base, const PawnRuntimeState& state, AnimSlot& out_slot, bool& out_reverse);
    void update_turn_in_place(f32 dt, PawnRuntimeState& state);
    [[nodiscard]] bool slot_bound(AnimSlot s) const noexcept {
        return slots_[static_cast<usize>(s)].clip_index >= 0;
    }
    int loco_side_ = 0;       // 0 forward, +1 right, -1 left, 2 back
    // World transform of the hips' parent (e.g. a Z-up armature node rotated 90 deg): root-motion locking
    // removes the *ground-plane* movement, whatever axes the skeleton's own space uses.
    Mat4 hips_parent_world_ = Mat4::identity();
    Mat4 hips_parent_world_inv_ = Mat4::identity();
    bool turning_ = false;
    f32 turn_deg_ = 0.0f;     // exact target delta (clamped to clip's +-90 / +-180, positive = right)
    f32 turn_t_ = 0.0f;
    f32 turn_dur_ = 0.0f;
    f32 turn_prev_s_ = 0.0f;  // smooth S-curve progress already applied to state.body_yaw
    f32 turn_cooldown_ = 0.0f;// brief post-turn hysteresis preventing ping-pong re-trigger

    void rebuild_skeleton_maps();
    void auto_create_default_sockets();
    void auto_bind_clip_to_slot(i32 clip_index, AnimSlot force_slot);
    void compute_normalization();
    void push_base_layer(AnimSlot slot, f32 blend_in, f32 speed, bool loop);
    void sample_layer_into(const ActiveLayer& layer, std::vector<renderer::NodeTransform>& dst) const;
    void apply_procedural_fallback(f32 dt, const PawnRuntimeState& state);
    void apply_aim_offset(f32 dt, const PawnRuntimeState& state);
    void align_weapon_to_aim(const PawnRuntimeState& state, f32 weight);
    void build_upper_body_mask();

    bool has_model_ = false;
    std::string character_name_;
    std::string character_path_;
    renderer::ModelData model_;
    f32 target_height_ = 1.78f;
    f32 norm_scale_ = 1.0f;
    Vec3 norm_offset_{0.0f, 0.0f, 0.0f};
    Mat4 norm_matrix_ = Mat4::identity();

    std::vector<renderer::NodeTransform> rest_pose_;
    std::vector<renderer::NodeTransform> pose_;
    std::vector<renderer::NodeTransform> scratch_pose_;
    std::vector<renderer::NodeTransform> upper_pose_;
    std::vector<renderer::NodeTransform> ragdoll_getup_pose_;
    f32 ragdoll_getup_t_ = 1.0f;
    f32 ragdoll_getup_dur_ = 0.0f;
    std::vector<Mat4> world_mats_;
    std::vector<Mat4> rest_world_mats_; // bind / rest pose (weapon socket fitting)

    std::array<i32, kHumanoidBoneCount> humanoid_map_{};
    std::vector<u8> upper_body_mask_; // 1 = node belongs to spine/chest/arms/head
    std::vector<u8> head_mask_;       // 1 = node belongs to head/neck (optionally hidden in FPS)

    std::vector<CharacterAnimClip> clips_;
    std::array<AnimSlotBinding, kAnimSlotCount> slots_{};
    std::array<AnimSlotBinding, kAnimSlotCount> armed_slots_{};
    std::array<AnimSlotBinding, kAnimSlotCount> unarmed_slots_{};
    bool armed_ = false;
    i32 armed_request_ = -1;   // 0 / 1 = switch waiting for the turn-in-place clip to end
    f32 armed_request_blend_ = 0.25f;
    bool suppress_auto_bind_ = false;

    // Pose editor / corrections / grip / pose library
    std::unordered_map<std::string, PoseCorrection> pose_corr_;
    std::vector<PoseLibraryEntry> pose_lib_;
    WeaponGripProfile grip_;
    struct PoseEditState {
        bool active = false;
        i32 clip = -1;
        f32 phase = 0.0f;
        std::vector<Quat> delta;
        Vec3 hips{0.0f, 0.0f, 0.0f};
        PoseEasing easing = PoseEasing::Smooth;
        std::array<bool, 4> pin_active{};
        std::array<Vec3, 4> pin_target_draw{};
        std::array<Quat, 4> pin_rot_draw{Quat{0, 0, 0, 1}, Quat{0, 0, 0, 1}, Quat{0, 0, 0, 1}, Quat{0, 0, 0, 1}};
    } pe_;
    void pose_edit_enforce_pins(i32 skip_slot = -1);
    std::vector<renderer::NodeTransform> pe_base_;  // clip at the edit phase, no corrections
    mutable bool no_corrections_ = false;
    std::vector<Mat4> pe_base_world_;
    void apply_corrections(i32 clip_index, f32 time, std::vector<renderer::NodeTransform>& dst) const;
    void pose_edit_refresh();                       // pose_ = base * delta, world mats
    void pose_edit_store_from_pose();               // delta = inv(base) * pose_
    void apply_weapon_grip(f32 dt);
    f32 armed_time_ = 0.0f; // seconds since the weapon was drawn (auto grip capture)
    bool ik_two_bone(i32 upper, i32 lower, i32 end, const Vec3& target_raw, const Vec3* pole_raw,
                     const Quat* end_world_rot);
    void apply_armed(bool armed, f32 blend_sec);
    std::vector<AnimStateNode> states_;
    std::vector<AnimTransitionRule> transitions_;
    std::vector<PawnSocket> sockets_;

    i32 active_state_ = 0;
    f32 state_time_ = 0.0f;
    f32 prev_norm_phase_ = 0.0f;
    f32 proc_walk_phase_ = 0.0f;
    f32 proc_breath_phase_ = 0.0f;
    i32 last_transition_idx_ = -1;
    f32 last_transition_pulse_ = 0.0f;
    f32 active_clip_phase_ = 0.0f;
    i32 last_fired_notify_idx_ = -1;
    f32 last_fired_notify_pulse_ = 0.0f;

    std::vector<ActiveLayer> base_layers_;
    ActiveLayer upper_layer_{};
    bool upper_layer_active_ = false;
    bool slot_override_active_ = false;
    f32 slot_override_timer_ = 0.0f;

    // Runtime Adaptive 2-Bone Foot IK grounding state (slopes, uneven floors & smart stairs)
    struct FootIkState {
        f32 pelvis_y = 0.0f;
        f32 left_y = 0.0f;
        f32 right_y = 0.0f;
        f32 weight = 0.0f;
        Vec3 left_normal{0.0f, 1.0f, 0.0f};
        Vec3 right_normal{0.0f, 1.0f, 0.0f};
        bool active = false;
        bool on_stairs = false;
    } foot_ik_{};
    void apply_foot_ik(f32 dt, const PawnRuntimeState& state, const FootGroundQuery& ground_query);

    // Clip-synced custom AnimNotifies & per-layer phase trackers
    std::vector<AnimNotify> notifies_;
    std::vector<FiredAnimNotify> fired_notifies_;
    i32 prev_base_notify_clip_ = -1;
    f32 prev_base_notify_phase_ = 0.0f;
    i32 prev_upper_notify_clip_ = -1;
    f32 prev_upper_notify_phase_ = 0.0f;
    void evaluate_layer_notifies(const ActiveLayer& layer, i32& prev_clip, f32& prev_phase,
                                 const PawnRuntimeState& state, std::vector<PawnAudioEvent>& out_audio);

    // Zero-allocation scratch buffer for normalized skinning matrices
    mutable std::vector<Mat4> skin_worlds_scratch_;
};

} // namespace nova::gameplay
