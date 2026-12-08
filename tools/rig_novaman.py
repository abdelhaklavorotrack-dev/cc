# NOVA-MAN (original PBR, not rigged) -> rigged with the ROBOOT Mixamo skeleton -> 12 TPS clips -> one .glb
#  1. ROBOOTobj.fbx gives the armature + skin weights (its own UVs are an unusable auto-layout).
#  2. NOVA-MAN.glb gives the real mesh, UVs and the 9 PBR textures (3 materials = UDIM tiles 1001/1002/1003).
#  3. NOVA-MAN is aligned onto ROBOOT (same sculpt, 100x scale), weights are transferred from the nearest
#     ROBOOT surface, then the rest pose is switched to the animation skeleton's T-pose (fixes twisted hands),
#     the clips are attached and everything is exported with materials.
import bpy, sys, os, mathutils
from mathutils.bvhtree import BVHTree
a = sys.argv[sys.argv.index("--") + 1:]
raw, nova_glb, out_glb = a[0], a[1], a[2]
CLIPS = [("TPS_Idle", "idle.fbx"), ("TPS_Walk_Fwd", "walking.fbx"), ("TPS_Run_Fwd", "running.fbx"),
         ("TPS_Walk_Left", "left strafe walking.fbx"), ("TPS_Walk_Right", "right strafe walking.fbx"),
         ("TPS_Run_Left", "left strafe.fbx"), ("TPS_Run_Right", "right strafe.fbx"),
         ("TPS_Turn_Left", "left turn.fbx"), ("TPS_Turn_Right", "right turn.fbx"),
         ("TPS_Turn_Left_90", "left turn 90.fbx"), ("TPS_Turn_Right_90", "right turn 90.fbx"),
         ("TPS_Jump", "jump.fbx")]
for o in list(bpy.data.objects): bpy.data.objects.remove(o, do_unlink=True)
bpy.context.scene.render.fps = 60

def imp(f):
    b = set(bpy.data.objects)
    if f.lower().endswith('.glb'): bpy.ops.import_scene.gltf(filepath=f)
    else: bpy.ops.import_scene.fbx(filepath=f)
    return [o for o in bpy.data.objects if o not in b]
def sel_only(objs, active=None):
    bpy.ops.object.select_all(action='DESELECT')
    for o in objs: o.select_set(True)
    bpy.context.view_layer.objects.active = active or objs[0]
def world_bbox(objs):
    vs = [o.matrix_world @ v.co for o in objs for v in o.data.vertices]
    return (mathutils.Vector([min(v[i] for v in vs) for i in range(3)]),
            mathutils.Vector([max(v[i] for v in vs) for i in range(3)]))

# --- 1. rigged source
R = imp(os.path.join(raw, "ROBOOTobj.fbx"))
arm = [o for o in R if o.type == 'ARMATURE'][0]; arm.name = "Armature"
if arm.animation_data: arm.animation_data.action = None
src_meshes = [o for o in R if o.type == 'MESH' and o.parent == arm]
for o in R:
    if o.type == 'MESH' and o not in src_meshes: bpy.data.objects.remove(o, do_unlink=True)
# one evaluated (rest-pose) copy of the source skin, in world space, for weight transfer
sel_only(src_meshes)
bpy.ops.object.duplicate()
dups = list(bpy.context.selected_objects)
for d in dups:
    for m in list(d.modifiers): d.modifiers.remove(m)
    mw = d.matrix_world.copy(); d.parent = None; d.matrix_world = mw
sel_only(dups); bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
if len(dups) > 1: sel_only(dups, dups[0]); bpy.ops.object.join()
src = bpy.context.view_layer.objects.active; src.name = "WEIGHT_SOURCE"

# --- 2. PBR mesh, aligned onto the rig
N = [o for o in imp(nova_glb) if o.type == 'MESH']
for o in N:  # unparent from the glTF RootNode, keep world transform
    mw = o.matrix_world.copy(); o.parent = None; o.matrix_world = mw
for o in list(bpy.data.objects):
    if o.type == 'EMPTY': bpy.data.objects.remove(o, do_unlink=True)
smn, smx = world_bbox([src]); nmn, nmx = world_bbox(N)
k = (smx.z - smn.z) / (nmx.z - nmn.z)
src_c = mathutils.Vector(((smn.x + smx.x) / 2, (smn.y + smx.y) / 2, smn.z))
nov_c = mathutils.Vector(((nmn.x + nmx.x) / 2, (nmn.y + nmx.y) / 2, nmn.z))
T = mathutils.Matrix.Translation(src_c) @ mathutils.Matrix.Scale(k, 4) @ mathutils.Matrix.Translation(-nov_c)
for o in N: o.matrix_world = T @ o.matrix_world
sel_only(N); bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
# how well does it sit on the rigged surface?
dg = bpy.context.evaluated_depsgraph_get()
bvh = BVHTree.FromObject(src, dg)
ds = []
for o in N:
    for v in list(o.data.vertices)[::7]:
        hit = bvh.find_nearest(v.co)
        if hit[0] is not None: ds.append(hit[3])
H = smx.z - smn.z
ds.sort()
print(f"ALIGN scale={k:.6f} height={H:.6f}  median gap={ds[len(ds)//2]/H*100:.3f}% of height, 95%={ds[int(len(ds)*.95)]/H*100:.3f}%, max={ds[-1]/H*100:.3f}%")

# --- 3. transfer skin weights from the nearest rigged surface, bind to the armature
for o in N:
    for vg in src.vertex_groups: o.vertex_groups.new(name=vg.name)
    m = o.modifiers.new("WT", 'DATA_TRANSFER')
    m.object = src; m.use_vert_data = True; m.data_types_verts = {'VGROUP_WEIGHTS'}
    m.vert_mapping = 'POLYINTERP_NEAREST'
    m.layers_vgroup_select_src = 'ALL'; m.layers_vgroup_select_dst = 'NAME'
    sel_only([o]); bpy.ops.object.modifier_apply(modifier="WT")
    # keep the 4 strongest influences, normalized (what the GPU skinning uses)
    bpy.ops.object.vertex_group_limit_total(group_select_mode='ALL', limit=4)
    bpy.ops.object.vertex_group_normalize_all(group_select_mode='ALL', lock_active=False)
    unweighted = sum(1 for v in o.data.vertices if not v.groups)
    print("WEIGHTS", o.name, len(o.data.vertices), "verts, unweighted:", unweighted)
    # parent to armature without moving
    mw = o.matrix_world.copy(); o.parent = arm; o.matrix_parent_inverse = arm.matrix_world.inverted(); o.matrix_world = mw
    am = o.modifiers.new("Armature", 'ARMATURE'); am.object = arm
bpy.data.objects.remove(src, do_unlink=True)
for o in src_meshes: bpy.data.objects.remove(o, do_unlink=True)

# --- 4. switch the rest pose to the animation skeleton (T-pose) -> no twisted arms / hands
S = [o for o in imp(os.path.join(raw, "idle.fbx"))]
src_rest = {b.name: b.matrix_local.copy() for b in [o for o in S if o.type == 'ARMATURE'][0].data.bones}
for o in S: bpy.data.objects.remove(o, do_unlink=True)
sel_only([arm]); bpy.ops.object.mode_set(mode='POSE')
def depth(b): return 0 if b.parent is None else 1 + depth(b.parent)
for pb in sorted(arm.pose.bones, key=lambda b: depth(b.bone)):
    if pb.name not in src_rest: continue
    cur = pb.matrix.copy(); s = cur.to_scale()
    m = src_rest[pb.name].to_3x3().normalized().to_4x4(); m.translation = cur.translation
    pb.matrix = m @ mathutils.Matrix.Diagonal((s.x, s.y, s.z, 1.0))
    bpy.context.view_layer.update()
bpy.ops.object.mode_set(mode='OBJECT')
for o in N:
    sel_only([o]); bpy.ops.object.modifier_apply(modifier="Armature")
    am = o.modifiers.new("Armature", 'ARMATURE'); am.object = arm
sel_only([arm]); bpy.ops.object.mode_set(mode='POSE')
bpy.ops.pose.select_all(action='SELECT'); bpy.ops.pose.armature_apply(selected=False)
bpy.ops.pose.select_all(action='SELECT'); bpy.ops.pose.transforms_clear()
bpy.ops.object.mode_set(mode='OBJECT')
names = ["NOVA_MAN_Body", "NOVA_MAN_Part2", "NOVA_MAN_Part3"]
for o, n in zip(N, names): o.name = n

# --- 5. clips
arm.animation_data_create()
for clip, fname in CLIPS:
    objs = imp(os.path.join(raw, fname))
    aa = [o for o in objs if o.type == 'ARMATURE'][0]
    act = aa.animation_data.action; act.name = clip; act.use_fake_user = True
    for o in objs: bpy.data.objects.remove(o, do_unlink=True)
    arm.animation_data.action = act
    slots = list(getattr(act, "slots", []))
    if slots: arm.animation_data.action_slot = slots[0]
    tr = arm.animation_data.nla_tracks.new(); tr.name = clip
    st = tr.strips.new(clip, int(act.frame_range[0]), act)
    if slots:
        try: st.action_slot = slots[0]
        except Exception: pass
    arm.animation_data.action = None
for o in list(bpy.data.objects):
    if o is not arm and o not in N: bpy.data.objects.remove(o, do_unlink=True)
bpy.ops.export_scene.gltf(filepath=out_glb, export_format='GLB', export_animations=True,
                          export_animation_mode='NLA_TRACKS', export_force_sampling=True,
                          export_yup=True, export_skins=True, export_materials='EXPORT',
                          export_image_format='AUTO')
print("EXPORTED", out_glb, os.path.getsize(out_glb))
