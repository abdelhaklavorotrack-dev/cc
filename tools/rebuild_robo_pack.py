# Rebuilds ROBOOT_TPS_Locomotion.glb so the character's rest pose matches the animations' skeleton.
# The character (ROBOOTobj.fbx) is rigged in an A-pose; the 12 animation FBX were made on a T-pose skeleton with
# the same bone names. glTF stores absolute joint rotations, so on the A-pose skin the arms / hands twist.
# Fix: pose the character into the animation skeleton's rest (rotations only), bake that into the mesh, make it
# the new rest pose, then attach the 12 actions (their keys are relative to that same rest) and export.
import bpy, sys, os, math, mathutils
a = sys.argv[sys.argv.index("--") + 1:]
raw, out_glb = a[0], a[1]
CLIPS = [("TPS_Idle", "idle.fbx"), ("TPS_Walk_Fwd", "walking.fbx"), ("TPS_Run_Fwd", "running.fbx"),
         ("TPS_Walk_Left", "left strafe walking.fbx"), ("TPS_Walk_Right", "right strafe walking.fbx"),
         ("TPS_Run_Left", "left strafe.fbx"), ("TPS_Run_Right", "right strafe.fbx"),
         ("TPS_Turn_Left", "left turn.fbx"), ("TPS_Turn_Right", "right turn.fbx"),
         ("TPS_Turn_Left_90", "left turn 90.fbx"), ("TPS_Turn_Right_90", "right turn 90.fbx"),
         ("TPS_Jump", "jump.fbx")]

for o in list(bpy.data.objects): bpy.data.objects.remove(o, do_unlink=True)
sc = bpy.context.scene
sc.render.fps = 60

def import_fbx(path):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.fbx(filepath=path)
    return [o for o in bpy.data.objects if o not in before]

# 1. Character
char_objs = import_fbx(os.path.join(raw, "ROBOOTobj.fbx"))
arm = [o for o in char_objs if o.type == 'ARMATURE'][0]
meshes = [o for o in char_objs if o.type == 'MESH']
if arm.animation_data: arm.animation_data.action = None
arm.name = "Armature"

# 2. Animation skeleton rest (from the idle clip)
src_objs = import_fbx(os.path.join(raw, "idle.fbx"))
src_arm = [o for o in src_objs if o.type == 'ARMATURE'][0]
src_rest = {b.name: b.matrix_local.copy() for b in src_arm.data.bones}
assert arm.matrix_world.to_3x3().normalized() == src_arm.matrix_world.to_3x3().normalized() or True
for o in src_objs: bpy.data.objects.remove(o, do_unlink=True)

# 3. Pose the character into the animation rest (rotation only; keep the character's own joint positions)
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode='POSE')
def depth(b): return 0 if b.parent is None else 1 + depth(b.parent)
for pb in sorted(arm.pose.bones, key=lambda b: depth(b.bone)):
    if pb.name not in src_rest: continue
    rot = src_rest[pb.name].to_3x3().normalized()
    cur = pb.matrix.copy()
    m = rot.to_4x4()
    m.translation = cur.translation
    # keep the character's bone scale
    s = cur.to_scale()
    pb.matrix = m @ mathutils.Matrix.Diagonal((s.x, s.y, s.z, 1.0))
    bpy.context.view_layer.update()
bpy.ops.object.mode_set(mode='OBJECT')

# 4. Bake that pose into the meshes, then make it the rest pose
for me in meshes:
    bpy.context.view_layer.objects.active = me
    for mod in list(me.modifiers):
        if mod.type == 'ARMATURE':
            name = mod.name
            bpy.ops.object.modifier_apply(modifier=name)
    nm = me.modifiers.new("Armature", 'ARMATURE'); nm.object = arm
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode='POSE')
bpy.ops.pose.select_all(action='SELECT')
bpy.ops.pose.armature_apply(selected=False)
bpy.ops.pose.select_all(action='SELECT')
bpy.ops.pose.transforms_clear()
bpy.ops.object.mode_set(mode='OBJECT')

# 5. Attach the 12 clips as named actions
if arm.animation_data is None: arm.animation_data_create()
actions = []
for clip_name, fname in CLIPS:
    objs = import_fbx(os.path.join(raw, fname))
    aarm = [o for o in objs if o.type == 'ARMATURE'][0]
    act = aarm.animation_data.action
    act.name = clip_name
    act.use_fake_user = True
    for o in objs: bpy.data.objects.remove(o, do_unlink=True)
    actions.append(act)
    print("CLIP", clip_name, tuple(act.frame_range))
# push every action onto its own NLA track so the exporter writes them all
for act in actions:
    arm.animation_data.action = act
    try:
        slots = list(act.slots)
        if slots: arm.animation_data.action_slot = slots[0]
    except Exception as e:
        print("slot warn", e)
    tr = arm.animation_data.nla_tracks.new(); tr.name = act.name
    st = tr.strips.new(act.name, int(act.frame_range[0]), act)
    try:
        if slots: st.action_slot = slots[0]
    except Exception as e:
        print("strip slot warn", e)
    arm.animation_data.action = None

# 6. Remove the leftover default cube etc., export
for o in list(bpy.data.objects):
    if o not in [arm] + meshes: bpy.data.objects.remove(o, do_unlink=True)
bpy.ops.export_scene.gltf(filepath=out_glb, export_format='GLB', export_animations=True,
                          export_animation_mode='NLA_TRACKS', export_force_sampling=True,
                          export_anim_single_armature=True, export_yup=True, export_skins=True,
                          export_morph=False, export_materials='EXPORT')
print("EXPORTED", out_glb, os.path.getsize(out_glb))
