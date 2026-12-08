"""
Bake a physically grounded, AAA two-handed Pistol Fire & Backward Recoil animation
(`Pistol_Fire_Recoil`) directly on top of `pistol idle.fbx` in Blender.

Features:
  - True analytical 2-bone IK on BOTH arms so the elbows bend naturally to pull the
    pistol & hands STRAIGHT BACKWARD (~7.5 cm) + crisp upward muzzle flip (+22 deg).
  - Frame-1 relative LeftHand-to-RightHand grip lock so the two-handed grip NEVER
    separates by even 1 mm across the entire recoil & recovery cycle.
  - Delayed biomechanical secondary motion wave:
      * Clavicle / shoulder retraction & recoil shrug
      * Spine / Spine1 / Spine2 backward rock + asymmetric right-shoulder yaw absorption
      * Neck & Head delayed lag + sight re-acquisition counter-nod
      * Hips micro-brace backward shift & drop
      * Trigger finger squeeze & release
      * Realistic ~12% damped overshoot on recovery back to exact frame-0 ready pose.

Usage:
  blender --background --python tools/bake_pistol_fire_recoil.py -- \
      "assets/Animations/Pistol_Locomotion/raw_fbx/pistol idle.fbx" \
      "assets/Animations/Pistol_Locomotion/clips/pistol_fire_recoil.glb"
"""
import math
import os
import sys
import bpy
import mathutils
from mathutils import Vector, Quaternion, Matrix


def get_args():
    if "--" in sys.argv:
        args = sys.argv[sys.argv.index("--") + 1:]
        if len(args) >= 2:
            return args[0], args[1]
    base = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    return (
        os.path.join(base, "assets", "Animations", "Pistol_Locomotion", "raw_fbx", "pistol idle.fbx"),
        os.path.join(base, "assets", "Animations", "Pistol_Locomotion", "clips", "pistol_fire_recoil.glb"),
    )


def clamp(v, lo, hi):
    return max(lo, min(hi, v))


def recoil_envelope(t, t_peak, t_recover, overshoot=0.14, t_end=0.367):
    """
    Physically shaped impulse-response curve:
      - Ultra-crisp attack [0 .. t_peak] (smooth ease-out snap to 1.0)
      - Muscular recovery [t_peak .. t_recover] passing slightly below 0 (-overshoot)
      - Damped settle [t_recover .. t_end] returning cleanly to 0.0 with zero velocity.
    """
    if t <= 0.0 or t >= t_end:
        return 0.0
    if t < t_peak:
        u = t / t_peak
        # Fast ballistic attack (1 - (1-u)^3)
        return 1.0 - (1.0 - u) ** 3
    if t < t_recover:
        u = (t - t_peak) / max(t_recover - t_peak, 1e-5)
        # Smooth cos-like descent from +1.0 down to -overshoot
        s = 0.5 - 0.5 * math.cos(math.pi * u)
        return 1.0 - (1.0 + overshoot) * s
    u = (t - t_recover) / max(t_end - t_recover, 1e-5)
    # Smooth return from -overshoot back to 0.0
    s = 0.5 - 0.5 * math.cos(math.pi * u)
    return -overshoot * (1.0 - s)


def delayed_secondary_envelope(t, delay, t_peak_rel, t_recover_rel, overshoot=0.18, t_end=0.367):
    """Delayed secondary wave (torso, shoulders, head, hips reacting after the hands)."""
    td = t - delay
    if td <= 0.0 or t >= t_end:
        return 0.0
    rem = max(t_end - delay, 1e-4)
    return recoil_envelope(td, min(t_peak_rel, rem * 0.35), min(t_recover_rel, rem * 0.72), overshoot, rem)


def add_world_rot_to_pose_bone(arm_obj, pb, world_axis, angle_rad):
    """Post-multiplies a world-space axis-angle rotation onto a pose bone's quaternion."""
    if abs(angle_rad) < 1e-6:
        return
    # Transform world_axis into the pose bone's current local frame
    world_mat = arm_obj.matrix_world @ pb.matrix
    rot_w = world_mat.to_3x3().normalized()
    local_axis = (rot_w.inverted() @ world_axis).normalized()
    dq = Quaternion(local_axis, angle_rad)
    pb.rotation_mode = 'QUATERNION'
    pb.rotation_quaternion = (pb.rotation_quaternion @ dq).normalized()


def set_pose_bone_world_rot(arm_obj, pb, target_world_rot_3x3):
    """Sets a pose bone's local quaternion so its world orientation matches target_world_rot_3x3."""
    bpy.context.view_layer.update()
    cur_world = (arm_obj.matrix_world @ pb.matrix).to_3x3().normalized()
    delta_world = target_world_rot_3x3 @ cur_world.inverted()
    # Convert delta_world into local post-rotation: cur_world * local_delta = delta_world * cur_world
    # => local_delta = cur_world^-1 * delta_world * cur_world
    local_delta = cur_world.inverted() @ delta_world @ cur_world
    dq = local_delta.to_quaternion().normalized()
    pb.rotation_mode = 'QUATERNION'
    pb.rotation_quaternion = (pb.rotation_quaternion @ dq).normalized()


def aim_bone_world(arm_obj, pb, target_world_dir):
    """Rotates pose bone `pb` (whose bone axis is local +Y) so its world tail points along target_world_dir."""
    bpy.context.view_layer.update()
    wm = arm_obj.matrix_world @ pb.matrix
    cur_dir = ((arm_obj.matrix_world @ pb.tail) - (arm_obj.matrix_world @ pb.head)).normalized()
    tgt_dir = target_world_dir.normalized()
    rot_diff = cur_dir.rotation_difference(tgt_dir)
    if rot_diff.angle < 1e-6:
        return
    rot_w = wm.to_3x3().normalized()
    axis_local = (rot_w.inverted() @ rot_diff.axis).normalized()
    dq = Quaternion(axis_local, rot_diff.angle)
    pb.rotation_mode = 'QUATERNION'
    pb.rotation_quaternion = (pb.rotation_quaternion @ dq).normalized()


def solve_two_bone_ik(arm_obj, pb_upper, pb_lower, pb_hand, target_hand_world, pole_world, target_hand_rot_world):
    """
    Exact analytical 2-bone IK in Blender world space:
      - Keeps upper/lower bone lengths exact (zero stretching)
      - Places the elbow along the plane defined by (shoulder, target, pole)
      - Sets the hand world orientation cleanly at the end.
    """
    bpy.context.view_layer.update()
    p_sh = (arm_obj.matrix_world @ pb_upper.head).copy()
    p_el = (arm_obj.matrix_world @ pb_lower.head).copy()
    p_ha = (arm_obj.matrix_world @ pb_hand.head).copy()

    l1 = (p_el - p_sh).length
    l2 = (p_ha - p_el).length
    if l1 < 1e-6 or l2 < 1e-6:
        return

    to_tgt = target_hand_world - p_sh
    dist = to_tgt.length
    min_d = abs(l1 - l2) + 1e-4
    max_d = (l1 + l2) * 0.996
    dist_clamped = clamp(dist, min_d, max_d)
    dir_st = to_tgt.normalized() if dist > 1e-6 else Vector((0.0, -1.0, 0.0))

    # Law of cosines: angle at shoulder between (shoulder->target) and (shoulder->elbow)
    cos_a = clamp((l1 * l1 + dist_clamped * dist_clamped - l2 * l2) / (2.0 * l1 * dist_clamped), -1.0, 1.0)
    sin_a = math.sqrt(max(0.0, 1.0 - cos_a * cos_a))

    # Bend direction orthogonal to dir_st pointing toward pole_world
    pole_vec = pole_world - p_sh
    bend = pole_vec - dir_st * pole_vec.dot(dir_st)
    if bend.length < 1e-6:
        bend = Vector((0.0, 0.0, -1.0)) - dir_st * (-dir_st.z)
    bend.normalize()

    desired_elbow = p_sh + dir_st * (l1 * cos_a) + bend * (l1 * sin_a)
    desired_hand = p_sh + dir_st * dist_clamped

    aim_bone_world(arm_obj, pb_upper, desired_elbow - p_sh)
    aim_bone_world(arm_obj, pb_lower, desired_hand - desired_elbow)
    if target_hand_rot_world is not None:
        set_pose_bone_world_rot(arm_obj, pb_hand, target_hand_rot_world)
    bpy.context.view_layer.update()


def main():
    in_fbx, out_glb = get_args()
    os.makedirs(os.path.dirname(os.path.abspath(out_glb)), exist_ok=True)

    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.fps = 60

    bpy.ops.import_scene.fbx(filepath=in_fbx)
    arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
    bpy.context.view_layer.objects.active = arm

    # Measure true character height so recoil cm values scale accurately to this armature!
    sc.frame_set(1)
    bpy.context.view_layer.update()
    pb_hips = arm.pose.bones['mixamorig:Hips']
    pb_head = arm.pose.bones['mixamorig:Head']
    pb_lfoot = arm.pose.bones['mixamorig:LeftFoot']
    pb_rhand = arm.pose.bones['mixamorig:RightHand']
    pb_lhand = arm.pose.bones['mixamorig:LeftHand']
    pb_rarm = arm.pose.bones['mixamorig:RightArm']
    pb_rfore = arm.pose.bones['mixamorig:RightForeArm']
    pb_larm = arm.pose.bones['mixamorig:LeftArm']
    pb_lfore = arm.pose.bones['mixamorig:LeftForeArm']

    head_z = (arm.matrix_world @ pb_head.tail).z
    foot_z = (arm.matrix_world @ pb_lfoot.head).z
    char_h_blender = max(head_z - foot_z, 1e-4)
    # 1 real meter in Blender world units (matches NOVA target_height = 1.78 m)
    meter = char_h_blender / 1.78

    # Character world axes on frame 1 (Blender Z-up):
    # Forward = horizontal direction from Hips toward RightHand
    hips_w0 = (arm.matrix_world @ pb_hips.head).copy()
    rhand_w0 = (arm.matrix_world @ pb_rhand.head).copy()
    lhand_w0 = (arm.matrix_world @ pb_lhand.head).copy()
    up_w = Vector((0.0, 0.0, 1.0))
    fwd_w = Vector((rhand_w0.x - hips_w0.x, rhand_w0.y - hips_w0.y, 0.0)).normalized()
    # Right-handed: left_w = up_w x fwd_w (so rotating around left_w by -angle pitches UP/BACK? Check below!)
    # Let's verify: cross(left_w, fwd_w) = cross(up x fwd, fwd) = -up.
    # So rotating fwd_w around +left_w by -theta moves fwd_w toward +up_w (muzzle flip UP, torso leans BACK)!
    # Let's double check with Quaternion(left_w, -0.5) @ fwd_w:
    left_w = up_w.cross(fwd_w).normalized()
    test_up = (Quaternion(left_w, -0.3) @ fwd_w).z
    pitch_up_sign = -1.0 if test_up > 0.0 else 1.0

    # Capture base pose on frame 1 (every pose bone's local TRS)
    base_trs = {}
    for pb in arm.pose.bones:
        pb.rotation_mode = 'QUATERNION'
        base_trs[pb.name] = (
            pb.location.copy(),
            pb.rotation_quaternion.copy(),
            pb.scale.copy(),
        )

    # Capture frame-1 world hand transforms + elbow pole offsets + LeftHand relative to RightHand!
    rhand_rot0 = (arm.matrix_world @ pb_rhand.matrix).to_3x3().normalized()
    lhand_rot0 = (arm.matrix_world @ pb_lhand.matrix).to_3x3().normalized()
    rel_lhand_pos_in_r = rhand_rot0.inverted() @ (lhand_w0 - rhand_w0)
    rel_lhand_rot_in_r = rhand_rot0.inverted() @ lhand_rot0

    relbow_w0 = (arm.matrix_world @ pb_rfore.head).copy()
    lelbow_w0 = (arm.matrix_world @ pb_lfore.head).copy()
    rsh_w0 = (arm.matrix_world @ pb_rarm.head).copy()
    lsh_w0 = (arm.matrix_world @ pb_larm.head).copy()
    # Pole offsets keep the exact natural Mixamo elbow flare while flexing backward
    relbow_pole_off = (relbow_w0 - rsh_w0) + (-up_w * (0.18 * meter)) + (-left_w * (0.12 * meter))
    lelbow_pole_off = (lelbow_w0 - lsh_w0) + (-up_w * (0.18 * meter)) + (left_w * (0.12 * meter))

    # Build fresh baked Action: 23 frames @ 60 fps (frames 0..22 => 0.3667s)
    num_frames = 22
    fps = 60.0
    t_end = num_frames / fps

    if arm.animation_data is None:
        arm.animation_data_create()
    old_act = arm.animation_data.action
    act = bpy.data.actions.new(name="Pistol_Fire_Recoil")
    act.use_fake_user = True
    arm.animation_data.action = act
    if old_act and old_act != act:
        bpy.data.actions.remove(old_act)

    sc.frame_start = 0
    sc.frame_end = num_frames

    # Bones to keyframe
    all_bones = list(arm.pose.bones)

    peak_back_cm = 0.0
    max_grip_err_mm = 0.0

    for f in range(num_frames + 1):
        t = f / fps
        sc.frame_set(f)

        # 1. Reset to exact frame-1 pistol ready pose
        for pb in all_bones:
            loc, rot, scl = base_trs[pb.name]
            pb.location = loc.copy()
            pb.rotation_quaternion = rot.copy()
            pb.scale = scl.copy()
        bpy.context.view_layer.update()

        # 2. Evaluate biomechanical primary + delayed secondary envelopes
        # Primary ballistic recoil on hands/pistol (crisp peak at 0.033s = frame 2)
        e_back = recoil_envelope(t, t_peak=0.033, t_recover=0.200, overshoot=0.12, t_end=t_end)
        e_flip = recoil_envelope(t, t_peak=0.036, t_recover=0.215, overshoot=0.16, t_end=t_end)
        e_trig = recoil_envelope(t, t_peak=0.020, t_recover=0.100, overshoot=0.0, t_end=0.14)

        # Delayed secondary wave: shoulders -> spine -> hips -> head
        e_sh   = delayed_secondary_envelope(t, delay=0.015, t_peak_rel=0.045, t_recover_rel=0.20, overshoot=0.14, t_end=t_end)
        e_sp   = delayed_secondary_envelope(t, delay=0.022, t_peak_rel=0.055, t_recover_rel=0.22, overshoot=0.16, t_end=t_end)
        e_hd   = delayed_secondary_envelope(t, delay=0.030, t_peak_rel=0.055, t_recover_rel=0.19, overshoot=0.35, t_end=t_end)
        e_hips = delayed_secondary_envelope(t, delay=0.025, t_peak_rel=0.060, t_recover_rel=0.23, overshoot=0.10, t_end=t_end)

        # 3. Apply Hips micro-brace (1.4 cm backward + 0.6 cm subtle knee settle)
        hips_shift_world = (-fwd_w * (0.014 * meter) - up_w * (0.006 * meter)) * e_hips
        hips_parent_mat = arm.matrix_world.to_3x3()
        hips_rest_mat = pb_hips.bone.matrix_local.to_3x3()
        hips_loc_delta = (hips_parent_mat @ hips_rest_mat).inverted() @ hips_shift_world
        pb_hips.location = base_trs['mixamorig:Hips'][0] + hips_loc_delta

        # 4. Apply Spine / Chest backward rock + asymmetric right-shoulder recoil twist
        spine_chain = [
            ('mixamorig:Spine',  1.8, -0.6),
            ('mixamorig:Spine1', 3.0, -1.4),
            ('mixamorig:Spine2', 4.2, -2.0),
        ]
        for bname, pitch_deg, yaw_deg in spine_chain:
            pb = arm.pose.bones.get(bname)
            if pb:
                add_world_rot_to_pose_bone(arm, pb, left_w, math.radians(pitch_deg * e_sp * pitch_up_sign))
                add_world_rot_to_pose_bone(arm, pb, up_w, math.radians(yaw_deg * e_sp))
                bpy.context.view_layer.update()

        # 5. Apply Neck & Head delayed lag + sight re-acquisition counter-nod
        for bname, pitch_deg in [('mixamorig:Neck', 2.0), ('mixamorig:Head', 3.2)]:
            pb = arm.pose.bones.get(bname)
            if pb:
                add_world_rot_to_pose_bone(arm, pb, left_w, math.radians(pitch_deg * e_hd * pitch_up_sign))
                bpy.context.view_layer.update()

        # 6. Apply Clavicle / Shoulder retraction & subtle recoil shrug
        # Right shoulder absorbs slightly more direct impulse along the right arm axis
        pb_rsh = arm.pose.bones.get('mixamorig:RightShoulder')
        pb_lsh = arm.pose.bones.get('mixamorig:LeftShoulder')
        if pb_rsh:
            add_world_rot_to_pose_bone(arm, pb_rsh, up_w, math.radians(-5.5 * e_sh))
            add_world_rot_to_pose_bone(arm, pb_rsh, fwd_w, math.radians(-2.8 * e_sh))
        if pb_lsh:
            add_world_rot_to_pose_bone(arm, pb_lsh, up_w, math.radians(4.0 * e_sh))
            add_world_rot_to_pose_bone(arm, pb_lsh, fwd_w, math.radians(2.0 * e_sh))
        bpy.context.view_layer.update()

        # 7. Solve exact 2-bone IK for BOTH arms pulling pistol BACKWARD (-fwd_w) + UPWARD muzzle flip!
        # Hands recoil straight back toward the shooter by 7.5 cm + rise 4.2 cm along the recoil arc.
        hand_kick_world = (-fwd_w * (0.075 * meter) * e_back) + (up_w * (0.042 * meter) * e_flip)
        target_rhand_pos = rhand_w0 + hand_kick_world

        # Muzzle flip (+22 deg upward around left_w) + subtle torque roll (+3.5 deg around fwd_w)
        q_flip = Quaternion(left_w, math.radians(22.0 * e_flip * pitch_up_sign))
        q_roll = Quaternion(fwd_w, math.radians(3.5 * e_flip))
        target_rhand_rot = (q_roll @ q_flip).to_matrix() @ rhand_rot0

        rsh_now = (arm.matrix_world @ pb_rarm.head).copy()
        lsh_now = (arm.matrix_world @ pb_larm.head).copy()

        # Right arm IK
        solve_two_bone_ik(
            arm, pb_rarm, pb_rfore, pb_rhand,
            target_rhand_pos,
            rsh_now + relbow_pole_off + (-fwd_w * (0.04 * meter) * e_back),
            target_rhand_rot,
        )

        # Left hand locked rigidly to the actual post-IK RightHand transform (zero grip tearing!)
        actual_rhand_pos = (arm.matrix_world @ pb_rhand.head).copy()
        actual_rhand_rot = (arm.matrix_world @ pb_rhand.matrix).to_3x3().normalized()
        target_lhand_pos = actual_rhand_pos + actual_rhand_rot @ rel_lhand_pos_in_r
        target_lhand_rot = actual_rhand_rot @ rel_lhand_rot_in_r

        solve_two_bone_ik(
            arm, pb_larm, pb_lfore, pb_lhand,
            target_lhand_pos,
            lsh_now + lelbow_pole_off + (-fwd_w * (0.04 * meter) * e_back),
            target_lhand_rot,
        )

        # 8. Trigger finger squeeze on ignition
        for idx_bone, deg in [('mixamorig:RightHandIndex1', 14.0),
                              ('mixamorig:RightHandIndex2', 20.0),
                              ('mixamorig:RightHandIndex3', 16.0)]:
            pb_idx = arm.pose.bones.get(idx_bone)
            if pb_idx:
                pb_idx.rotation_quaternion = (
                    pb_idx.rotation_quaternion @ Quaternion((0.0, 0.0, 1.0), math.radians(deg * e_trig))
                ).normalized()

        bpy.context.view_layer.update()

        # Diagnostics
        r_now = (arm.matrix_world @ pb_rhand.head).copy()
        l_now = (arm.matrix_world @ pb_lhand.head).copy()
        back_cm = -((r_now - rhand_w0).dot(fwd_w)) / meter * 100.0
        peak_back_cm = max(peak_back_cm, back_cm)
        grip_err_mm = ((l_now - r_now).length - (lhand_w0 - rhand_w0).length) / meter * 1000.0
        max_grip_err_mm = max(max_grip_err_mm, abs(grip_err_mm))

        # 9. Keyframe all bone rotations + Hips location
        pb_hips.keyframe_insert(data_path="location", frame=f)
        for pb in all_bones:
            pb.keyframe_insert(data_path="rotation_quaternion", frame=f)

    # Keep only the Armature (no stray meshes) and export clean glTF 2.0 binary
    for o in list(bpy.data.objects):
        if o != arm:
            bpy.data.objects.remove(o, do_unlink=True)

    bpy.ops.export_scene.gltf(
        filepath=out_glb,
        export_format='GLB',
        export_animations=True,
        export_animation_mode='ACTIVE_ACTIONS',
        export_bake_animation=True,
        export_force_sampling=True,
        export_frame_range=True,
        export_frame_step=1,
        export_nla_strips=False,
        export_optimize_animation_size=False,
    )

    print(f"BAKED_OK: {out_glb}")
    print(f"STATS: frames={num_frames + 1} dur={t_end:.3f}s peak_backward_kick={peak_back_cm:.2f}cm max_grip_err={max_grip_err_mm:.3f}mm")


if __name__ == "__main__":
    main()
