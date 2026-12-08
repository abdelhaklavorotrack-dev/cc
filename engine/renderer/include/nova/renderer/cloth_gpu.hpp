#pragma once

// NOVA Cloth GPU — host contract for shaders/cloth.slang (Phase 3 of claude/cloth_system_plan.md).
//
// Design (see "Phase 3 hardware math" in the plan): the solver is latency / synchronisation bound, not FLOP
// bound (~1 kFLOP per node per substep; 100 k nodes x 10 substeps = 1 GFLOP = 0.025 ms on a 40 TFLOPS GPU).
// So the layout minimises dispatches and keeps the working set on chip:
//   * the cloth is cut into PATCHES of <= kClothPatchNodes nodes; one workgroup per patch loads its nodes into
//     groupshared memory and runs coloured Gauss-Seidel over the patch's INTERNAL constraints with only
//     GroupMemoryBarrier syncs (no global barrier per colour);
//   * constraints that cross patch borders are solved Jacobi-style with averaging (two deterministic passes:
//     per-constraint corrections, then a per-node CSR gather) - no float atomics, bit-reproducible;
//   * per substep: Predict -> PatchSolve -> BorderCorrect -> BorderApply -> Collide -> Finalize (6 dispatches),
//     then once per frame Normals. 10 substeps = 61 dispatches (~0.3 ms of barriers) instead of ~140.
//
// Numerics mirror nova::physics::ClothSimulation (Verlet prediction, frame-rate independent damping, XPBD
// distance constraints with compliance alpha / h^2, pins pulled to their anchors, rounded-box / sphere /
// cylinder SDF contacts with a swept anti-tunnelling test). Bending v1 uses skip-one distance constraints
// (the CPU uses dihedral angles); dihedral bending is the next GPU step.
//
// C++ owns topology + the dispatch plan; the host (world_renderer) owns buffers, pipelines and barriers.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <array>
#include <cstddef>
#include <vector>

namespace nova::renderer {

inline constexpr u32 kClothPatchSide = 32;                         // patch = 32 x 32 grid nodes
inline constexpr u32 kClothPatchNodes = kClothPatchSide * kClothPatchSide;
inline constexpr u32 kClothPatchMaxConstraints = 6144;             // groupshared lambda budget (24 KB)
inline constexpr u32 kClothMaxColors = 16;
inline constexpr u32 kClothGroupSize = 256;                         // threads per workgroup
inline constexpr u32 kClothMaxColliders = 64;

// ---- descriptor bindings (cloth.slang, set 0, own pipeline layout) ----------------------------------------
inline constexpr u32 kClothBindSim = 0;        // uniform ClothSimUniform
inline constexpr u32 kClothBindPos = 1;        // float4 [n]  xyz position, w inv_mass (0 = pinned)
inline constexpr u32 kClothBindPrev = 2;       // float4 [n]  xyz previous position (Verlet), w unused
inline constexpr u32 kClothBindStart = 3;      // float4 [n]  xyz position at substep start (swept tests)
inline constexpr u32 kClothBindAnchor = 4;     // float4 [n]  pin targets (host upload when pins move)
inline constexpr u32 kClothBindCons = 5;       // uint4  [c]  x node a, y node b, z asfloat(rest), w asfloat(compliance)
inline constexpr u32 kClothBindPatch = 6;      // uint4  [p * kPatchRecordU4]  patch table (see ClothPatchRecord)
inline constexpr u32 kClothBindBorder = 7;     // uint4  [b]  border constraints (same layout as Cons)
inline constexpr u32 kClothBindBorderDelta = 8;// float4 [2b] per border constraint: correction of a, of b
inline constexpr u32 kClothBindNodeCsr = 9;    // uint   [n + 1] CSR offsets into NodeRefs
inline constexpr u32 kClothBindNodeRefs = 10;  // uint   [2b] index into BorderDelta (2*c + side)
inline constexpr u32 kClothBindColliders = 11; // float4 [kClothMaxColliders * 4] (see ClothGpuCollider)
inline constexpr u32 kClothBindNormal = 12;    // float4 [n]  output normals (xyz), w unused
inline constexpr u32 kClothBindTris = 13;      // uint4  [t]  xyz triangle indices (normals)
inline constexpr u32 kClothBindNodeTriCsr = 14;// uint   [n + 1] CSR offsets into NodeTris
inline constexpr u32 kClothBindNodeTris = 15;  // uint   [..] triangle ids around each node
inline constexpr u32 kClothBindVerts = 16;     // float  [vertices * 16] the cloth mesh's dynamic VERTEX buffer (Vertex = 64 B)
inline constexpr u32 kClothBindOrder = 17;     // uint   [n] gpu node -> original row-major vertex index
inline constexpr u32 kClothBindVel = 18;       // float4 [n]  displacement of the previous substep (anti-chatter)
inline constexpr u32 kClothBindingCount = 19;

// ---- uniforms (std140, mirror ClothSim in cloth.slang) -----------------------------------------------------
struct alignas(16) ClothSimUniform {
    f32 step[4];      // x h (substep seconds), y 1/h, z h^2, w keep (velocity factor per substep)
    f32 gravity[4];   // xyz m/s^2, w ground y (local)
    f32 wind[4];      // xyz wind velocity (m/s, local), w aero drag coefficient k (1/m)
    f32 contact[4];   // x margin (m), y skin radius = margin + spacing/2 (m), z friction 0..1, w max substep disp (m)
    u32 counts[4];    // x nodes, y patches, z border constraints, w colliders
    u32 counts2[4];   // x triangles, y iterations per patch solve, z substeps dispatched, w asuint(stretch damping 0..1)
    f32 carry[3][4];  // rows 0..2 of the old-local -> new-local frame delta (clCarryCS), row-major 3x4
};
static_assert(sizeof(ClothSimUniform) == 144);
static_assert(offsetof(ClothSimUniform, gravity) == 16 && offsetof(ClothSimUniform, wind) == 32 &&
              offsetof(ClothSimUniform, contact) == 48 && offsetof(ClothSimUniform, counts) == 64 &&
              offsetof(ClothSimUniform, counts2) == 80);

struct ClothPushConstants { // 16 bytes
    u32 kernel_arg = 0;     // kernel specific (e.g. colour index), currently unused by v1 kernels
    u32 substep = 0;
    u32 pad0 = 0, pad1 = 0;
};
static_assert(sizeof(ClothPushConstants) == 16);

// ---- patch table: kPatchRecordU4 uint4 per patch -----------------------------------------------------------
//   [0] x first node (global), y node count, z first constraint (global Cons index), w constraint count
//   [1] x colour count, yzw unused
//   [2..5] colour END offsets (relative to first constraint), 16 entries packed 4 per uint4
// Nodes of a patch are CONTIGUOUS in the node buffers (the topology builder renumbers them), so the patch
// loads node `first + local` into groupshared slot `local`.
inline constexpr u32 kPatchRecordU4 = 6;

// ---- colliders (4 float4 each, local cloth space) ---------------------------------------------------------
enum class ClothGpuColliderType : u32 { None = 0, Sphere = 1, Box = 2, Cylinder = 3 };
struct alignas(16) ClothGpuCollider {
    f32 a[4]; // xyz centre, w asfloat(type)
    f32 b[4]; // Sphere: x radius | Box: xyz half extents | Cylinder: x radius, y half height
    f32 c[4]; // Box: axis x (xyz) | Cylinder: axis (xyz)
    f32 d[4]; // Box: axis y (xyz); axis z = cross(x, y)
};
static_assert(sizeof(ClothGpuCollider) == 64);

// ---- topology ------------------------------------------------------------------------------------------------
struct ClothGpuGridDesc {
    u32 columns = 0, rows = 0;
    f32 spacing = 0.1f;                       // m
    std::vector<math::Vec3> rest;             // row-major [r * columns + c], local space
    std::vector<u8> pinned;                   // same size, 1 = pinned
    f32 stretch_compliance = 1e-7f;           // m/N  (alpha) structural
    f32 shear_compliance = 4e-6f;             // diagonal springs
    f32 bend_compliance = 2e-4f;              // skip-one springs
};

struct ClothGpuTopology {
    u32 nodes = 0, patches = 0, triangles = 0;
    std::vector<u32> order;                   // order[gpu_index] = original row-major node index
    std::vector<u32> gpu_of;                  // gpu_of[original] = gpu index
    std::vector<std::array<u32, 4>> cons;     // patch-internal constraints, grouped by patch then colour
    std::vector<std::array<u32, 4>> patch;    // patches * kPatchRecordU4
    std::vector<std::array<u32, 4>> border;   // cross-patch constraints
    std::vector<u32> node_csr, node_refs;     // border gather CSR
    std::vector<std::array<u32, 4>> tris;     // gpu-indexed triangles (w unused)
    std::vector<u32> node_tri_csr, node_tris; // normals gather CSR
    u32 max_colors = 0;                       // diagnostics
    bool valid = false;
};

// Builds patches (kClothPatchSide x kClothPatchSide tiles, nodes renumbered contiguously per patch),
// structural + shear + skip-one bend distance constraints, deterministic greedy colouring inside each patch,
// the border constraint set and both CSR tables. Pure function: same input -> identical output.
[[nodiscard]] ClothGpuTopology build_cloth_gpu_topology(const ClothGpuGridDesc& desc);

// ---- dispatch plan -----------------------------------------------------------------------------------------
enum class ClothKernel : u32 { Predict, PatchSolve, BorderCorrect, BorderApply, Collide, Finalize, Normals, Carry, WriteVerts };
inline constexpr u32 kClothKernelCount = 9;
[[nodiscard]] const char* cloth_kernel_entry(ClothKernel k) noexcept;

struct ClothDispatch {
    ClothKernel kernel;
    u32 groups[3];
    ClothPushConstants push;
    bool barrier_after = true;
};

struct ClothFrameParams {
    f32 dt = 1.0f / 60.0f;
    u32 substeps = 10;              // small steps (4..40)
    u32 patch_iterations = 1;       // Gauss-Seidel sweeps inside a patch per substep
    math::Vec3 gravity{0.0f, -9.81f, 0.0f};
    math::Vec3 wind{0.0f, 0.0f, 0.0f};
    f32 aero_k = 0.0f;              // drag per metre of relative wind (simple normal drag)
    f32 damping = 0.015f;           // velocity loss per 1/60 s (same meaning as ClothConfig::damping)
    f32 ground_y = -1.0e5f;
    f32 margin = 0.015f;
    f32 spacing = 0.1f;
    f32 friction = 0.45f;
    f32 stretch_damping = 0.24f;    // Rayleigh damping of relative velocity along constraints (kills jelly bounce)
    u32 colliders = 0;
    // The cloth entity moved (gizmo): keep free nodes where they are in the world (old local -> new local).
    bool carry = false;
    math::Mat4 carry_delta = math::Mat4::identity();
    bool write_vertices = true;     // append clWriteVertsCS (host binds the mesh's dynamic vertex buffer at 16)
};

struct ClothGpuPlan {
    bool valid = false;
    ClothSimUniform sim{};
    std::vector<ClothDispatch> dispatches;
};

[[nodiscard]] ClothGpuPlan build_cloth_frame_plan(const ClothGpuTopology& topo, const ClothFrameParams& p);

// Colliders for binding 11 (cloth local space); upload at most kClothMaxColliders and set ClothFrameParams::colliders.
[[nodiscard]] ClothGpuCollider make_cloth_gpu_sphere(const math::Vec3& c, f32 r) noexcept;
[[nodiscard]] ClothGpuCollider make_cloth_gpu_box(const math::Vec3& c, const math::Vec3& half_extents,
                                                  const math::Vec3& axis_x, const math::Vec3& axis_y) noexcept;
[[nodiscard]] ClothGpuCollider make_cloth_gpu_cylinder(const math::Vec3& c, const math::Vec3& axis, f32 radius,
                                                       f32 half_height) noexcept;

} // namespace nova::renderer
