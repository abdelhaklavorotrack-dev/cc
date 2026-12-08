// NOVA Cloth GPU solver — Phase 3 of claude/cloth_system_plan.md. Host contract: include/nova/renderer/cloth_gpu.hpp.
//
// Why this layout (hardware math, RTX 4070 Ti class GPU):
//   compute ~1 kFLOP / node / substep  ->  100 k nodes x 10 substeps = 1 GFLOP = ~0.025 ms   (not the bottleneck)
//   state   ~200 B / node              ->  20 MB, fits in the 48 MB L2                       (keep it there)
//   global barrier per dispatch ~5 us  ->  coloured GS with 8 colours = 140 dispatches = 0.7 ms  (the real cost)
// so constraints INSIDE a 32x32 patch are solved in groupshared memory with group barriers only, and the few
// constraints crossing patches are solved Jacobi-style with averaging. 6 dispatches per substep.
//
// Every kernel writes disjoint data and gathers in a fixed order: bit-reproducible, no float atomics.

static const uint kPatchRecordU4 = 6;
static const uint kPatchNodes = 1024;
static const uint kPatchMaxCons = 6144;
static const uint kGroup = 256;

struct ClothSim {          // std140, 96 bytes (mirrors ClothSimUniform)
    float4 step;           // x h, y 1/h, z h^2, w keep
    float4 gravity;        // xyz g, w ground y
    float4 wind;           // xyz wind (m/s), w aero k
    float4 contact;        // x margin, y skin radius, z friction, w max substep displacement
    uint4 counts;          // x nodes, y patches, z border constraints, w colliders
    uint4 counts2;         // x triangles, y patch iterations, z substeps
    float4 carry0;         // rows of the old-local -> new-local delta (3x4)
    float4 carry1;
    float4 carry2;
};
struct ClothPush { uint kernel_arg; uint substep; uint pad0; uint pad1; };

[[vk::binding(0, 0)]]  ConstantBuffer<ClothSim> sim;
[[vk::binding(1, 0)]]  RWStructuredBuffer<float4> Pos;          // xyz, w inv_mass (0 = pinned)
[[vk::binding(2, 0)]]  RWStructuredBuffer<float4> Prev;         // Verlet previous position
[[vk::binding(3, 0)]]  RWStructuredBuffer<float4> Start;        // position at substep start (swept tests)
[[vk::binding(4, 0)]]  StructuredBuffer<float4> Anchor;         // pin targets
[[vk::binding(5, 0)]]  StructuredBuffer<uint4> Cons;            // a, b, asfloat(rest), asfloat(compliance)
[[vk::binding(6, 0)]]  StructuredBuffer<uint4> Patch;           // kPatchRecordU4 per patch
[[vk::binding(7, 0)]]  StructuredBuffer<uint4> Border;          // like Cons
[[vk::binding(8, 0)]]  RWStructuredBuffer<float4> BorderDelta;  // [2k] for a, [2k+1] for b
[[vk::binding(9, 0)]]  StructuredBuffer<uint> NodeCsr;
[[vk::binding(10, 0)]] StructuredBuffer<uint> NodeRefs;
[[vk::binding(11, 0)]] StructuredBuffer<float4> Colliders;      // 4 float4 per collider
[[vk::binding(12, 0)]] RWStructuredBuffer<float4> Normal;
[[vk::binding(13, 0)]] StructuredBuffer<uint4> Tris;
[[vk::binding(14, 0)]] StructuredBuffer<uint> NodeTriCsr;
[[vk::binding(15, 0)]] StructuredBuffer<uint> NodeTris;
[[vk::binding(16, 0)]] RWStructuredBuffer<float> Verts;          // the mesh's dynamic vertex buffer, 16 floats per Vertex
[[vk::binding(17, 0)]] StructuredBuffer<uint> Order;             // gpu node -> vertex index
[[vk::binding(18, 0)]] RWStructuredBuffer<float4> Vel;           // previous substep displacement (anti-chatter)
[[vk::push_constant]] ConstantBuffer<ClothPush> pc;

// ---------------------------------------------------------------------------------------------------- Predict
// Verlet prediction with frame-rate independent damping, gravity and normal-direction air drag; pins are pulled
// toward their anchors (25 % per substep, same as the CPU) and never move freely.
[shader("compute")]
[numthreads(256, 1, 1)]
void clPredictCS(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= sim.counts.x) return;
    const float4 p = Pos[i];
    if (p.w <= 0.0) {
        const float3 np = p.xyz + (Anchor[i].xyz - p.xyz) * 0.25;
        Pos[i] = float4(np, 0.0);
        Prev[i] = float4(np, 0.0);
        Start[i] = float4(np, 0.0);
        return;
    }
    const float h = sim.step.x;
    const float3 v = (p.xyz - Prev[i].xyz) * sim.step.w;            // displacement per substep
    float3 acc = sim.gravity.xyz;
    if (sim.wind.w > 0.0) {
        const float3 n = Normal[i].xyz;
        const float3 vrel = sim.wind.xyz - v * sim.step.y;
        const float vn = dot(vrel, n);
        acc += n * (sim.wind.w * vn * abs(vn));
    }
    float3 disp = v + acc * sim.step.z;
    const float dl = length(disp);
    if (dl > sim.contact.w) disp *= sim.contact.w / dl;                // CFL guard (same as CPU)
    Prev[i] = float4(p.xyz, 0.0);
    Start[i] = float4(p.xyz, 0.0);
    Pos[i] = float4(p.xyz + disp, p.w);
}

// ------------------------------------------------------------------------------------------------- PatchSolve
// One workgroup per patch. Nodes + per-constraint lambdas live in groupshared memory (16 KB + 24 KB).
// Coloured Gauss-Seidel: constraints of one colour share no node, so a colour is solved fully in parallel and
// only a GROUP barrier separates colours. XPBD: dl = (-C - a~ l) / (w_a + w_b + a~), a~ = compliance / h^2.
groupshared float4 gs_x[kPatchNodes];
groupshared float gs_l[kPatchMaxCons];   // lambdas; reused as per-node velocity (3 floats) by the damping sweep
// 16 KB + 24 KB = 40 KB of groupshared: inside the 48 KB every Vulkan GPU guarantees.
float3 gv_get(uint i) { return float3(gs_l[3 * i], gs_l[3 * i + 1], gs_l[3 * i + 2]); }
void gv_set(uint i, float3 v) { gs_l[3 * i] = v.x; gs_l[3 * i + 1] = v.y; gs_l[3 * i + 2] = v.z; }

uint patch_color_end(uint base, uint c) {
    const uint4 q = Patch[base + 2 + (c >> 2)];
    const uint k = c & 3u;
    return k == 0 ? q.x : (k == 1 ? q.y : (k == 2 ? q.z : q.w));
}

[shader("compute")]
[numthreads(256, 1, 1)]
void clPatchSolveCS(uint3 gid : SV_GroupID, uint3 tid3 : SV_GroupThreadID) {
    const uint tid = tid3.x;
    const uint base = gid.x * kPatchRecordU4;
    const uint4 rec = Patch[base];
    const uint first = rec.x, count = min(rec.y, kPatchNodes), cfirst = rec.z, ccount = min(rec.w, kPatchMaxCons);
    const uint colors = Patch[base + 1].x;
    for (uint i = tid; i < count; i += kGroup) gs_x[i] = Pos[first + i];
    for (uint k = tid; k < ccount; k += kGroup) gs_l[k] = 0.0;
    GroupMemoryBarrierWithGroupSync();

    const float inv_h2 = 1.0 / max(sim.step.z, 1e-12);
    const uint iters = max(sim.counts2.y, 1u);
    for (uint it = 0; it < iters; ++it) {
        uint begin = 0;
        for (uint c = 0; c < colors; ++c) {
            const uint end = min(patch_color_end(base, c), ccount);
            for (uint k = begin + tid; k < end; k += kGroup) {
                const uint4 cs = Cons[cfirst + k];
                const uint a = cs.x - first, b = cs.y - first;
                float4 xa = gs_x[a], xb = gs_x[b];
                const float wsum = xa.w + xb.w;
                if (wsum <= 0.0) continue;
                const float3 d = xa.xyz - xb.xyz;
                const float len = length(d);
                if (len < 1e-9) continue;
                const float C = len - asfloat(cs.z);
                const float at = asfloat(cs.w) * inv_h2;
                const float dl = (-C - at * gs_l[k]) / (wsum + at);
                gs_l[k] += dl;
                const float3 g = d * (dl / len);
                xa.xyz += g * xa.w;
                xb.xyz -= g * xb.w;
                gs_x[a] = xa;
                gs_x[b] = xb;
            }
            GroupMemoryBarrierWithGroupSync();
            begin = end;
        }
    }
    // Rayleigh stretch damping: remove a fraction of the relative velocity ALONG each constraint (the CPU solver's
    // stretch_damping). Kills the high-frequency "jelly" oscillation between neighbours without slowing free fall
    // or wind motion (common-mode velocity is untouched). Same colouring -> race free.
    const float kd = saturate(asfloat(sim.counts2.w));
    if (kd > 0.0) {
        GroupMemoryBarrierWithGroupSync(); // lambdas are dead now: reuse gs_l for velocities
        for (uint i = tid; i < count; i += kGroup) gv_set(i, gs_x[i].xyz - Prev[first + i].xyz);
        GroupMemoryBarrierWithGroupSync();
        uint begin2 = 0;
        for (uint c = 0; c < colors; ++c) {
            const uint end = min(patch_color_end(base, c), ccount);
            for (uint k = begin2 + tid; k < end; k += kGroup) {
                const uint4 cs = Cons[cfirst + k];
                const uint a = cs.x - first, b = cs.y - first;
                const float wa = gs_x[a].w, wb = gs_x[b].w;
                const float wsum = wa + wb;
                if (wsum <= 0.0) continue;
                const float3 d = gs_x[a].xyz - gs_x[b].xyz;
                const float len = length(d);
                if (len < 1e-9) continue;
                const float3 n = d / len;
                const float3 va = gv_get(a), vb = gv_get(b);
                const float rel = dot(va - vb, n);
                const float imp = -kd * rel / wsum;
                gv_set(a, va + n * (imp * wa));
                gv_set(b, vb - n * (imp * wb));
            }
            GroupMemoryBarrierWithGroupSync();
            begin2 = end;
        }
        for (uint i = tid; i < count; i += kGroup) Prev[first + i] = float4(gs_x[i].xyz - gv_get(i), 0.0);
    }
    for (uint i = tid; i < count; i += kGroup) Pos[first + i] = gs_x[i];
}

// ------------------------------------------------------------------------------------- Border (Jacobi + averaging)
[shader("compute")]
[numthreads(256, 1, 1)]
void clBorderCorrectCS(uint3 id : SV_DispatchThreadID) {
    const uint k = id.x;
    if (k >= sim.counts.z) return;
    const uint4 cs = Border[k];
    const float4 xa = Pos[cs.x], xb = Pos[cs.y];
    float3 ca = float3(0.0, 0.0, 0.0), cb = float3(0.0, 0.0, 0.0);
    const float wsum = xa.w + xb.w;
    const float3 d = xa.xyz - xb.xyz;
    const float len = length(d);
    if (wsum > 0.0 && len > 1e-9) {
        const float at = asfloat(cs.w) / max(sim.step.z, 1e-12);
        const float dl = (-(len - asfloat(cs.z))) / (wsum + at);
        const float3 g = d * (dl / len);
        ca = g * xa.w;
        cb = -g * xb.w;
    }
    BorderDelta[2 * k] = float4(ca, 1.0);
    BorderDelta[2 * k + 1] = float4(cb, 1.0);
}

[shader("compute")]
[numthreads(256, 1, 1)]
void clBorderApplyCS(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= sim.counts.x) return;
    const uint s = NodeCsr[i], e = NodeCsr[i + 1];
    if (e <= s) return;
    float3 sum = float3(0.0, 0.0, 0.0);
    for (uint r = s; r < e; ++r) sum += BorderDelta[NodeRefs[r]].xyz; // fixed order -> deterministic
    float4 p = Pos[i];
    p.xyz += sum / float(e - s);                                      // Jacobi averaging (Vellum "smoothing")
    Pos[i] = p;
}

// --------------------------------------------------------------------------------------------------- Collide
// Rounded SDF contacts (skin = margin + half a cell, covers triangle chord sag) with a swept anti-tunnelling test
// from the substep start position: a vertex that would pass THROUGH a collider stops on the face it entered.
void contact_out(inout float3 p, inout float3 n_out, inout bool hit, float3 q, float3 n) {
    p = q; n_out = n; hit = true;
}

void collide_sphere(float3 c, float r, float3 p0, inout float3 p, inout float3 n_out, inout bool hit) {
    const float rr = r + sim.contact.y;
    const float3 seg = p - p0;
    const float s2 = dot(seg, seg);
    if (s2 > 1e-12) { // swept: closest point of the segment to the centre
        const float t = saturate(dot(c - p0, seg) / s2);
        const float3 q = p0 + seg * t;
        const float3 o = q - c;
        const float d2 = dot(o, o);
        if (d2 < rr * rr) {
            const float dd = sqrt(d2);
            const float3 n = dd > 1e-6 ? o / dd : float3(0.0, 1.0, 0.0);
            contact_out(p, n_out, hit, c + n * rr, n);
            return;
        }
    }
    const float3 o = p - c;
    const float dd = length(o);
    if (dd >= rr) return;
    const float3 n = dd > 1e-6 ? o / dd : float3(0.0, 1.0, 0.0);
    contact_out(p, n_out, hit, c + n * rr, n);
}

void collide_box(float3 c, float3 h, float3 ax, float3 ay, float3 p0, inout float3 p, inout float3 n_out, inout bool hit) {
    const float3 az = cross(ax, ay);
    const float rad = sim.contact.y;
    const float3 e = h + rad;
    const float3 a0 = float3(dot(p0 - c, ax), dot(p0 - c, ay), dot(p0 - c, az));
    const float3 a1 = float3(dot(p - c, ax), dot(p - c, ay), dot(p - c, az));
    // swept slab clip against the skin-expanded box
    if (any(abs(a0) >= e)) {
        float tmin = 0.0, tmax = 1.0;
        int axis = -1;
        float sgn = 1.0;
        bool ok = true;
        [unroll]
        for (int k = 0; k < 3; ++k) {
            const float dk = a1[k] - a0[k];
            if (abs(dk) < 1e-9) { if (abs(a0[k]) >= e[k]) ok = false; continue; }
            float t0 = (-e[k] - a0[k]) / dk, t1 = (e[k] - a0[k]) / dk;
            float s = -1.0;
            if (t0 > t1) { const float tt = t0; t0 = t1; t1 = tt; s = 1.0; }
            if (t0 > tmin) { tmin = t0; axis = k; sgn = s; }
            tmax = min(tmax, t1);
            if (tmin > tmax) ok = false;
        }
        if (ok && axis >= 0 && tmin <= 1.0) {
            float3 ql = a0 + (a1 - a0) * tmin;
            float3 nl = float3(0.0, 0.0, 0.0);
            ql[axis] = sgn * e[axis];
            nl[axis] = sgn;
            contact_out(p, n_out, hit, c + ax * ql.x + ay * ql.y + az * ql.z, ax * nl.x + ay * nl.y + az * nl.z);
            return;
        }
    }
    if (any(abs(a1) >= e)) return;
    const float3 qc = clamp(a1, -h, h);
    const float3 off = a1 - qc;
    const float od = length(off);
    float3 ql, nl;
    if (od > 1e-6) {
        if (od >= rad) return;
        nl = off / od;
        ql = qc + nl * rad;
    } else { // inside the core: leave through the face the vertex came from
        const float3 o0 = abs(a0) - h;
        int axis = 1;
        if (any(o0 > 0.0)) { axis = (o0.x > o0.y && o0.x > o0.z) ? 0 : (o0.z > o0.y ? 2 : 1); }
        else { const float3 pen = h - abs(a1); axis = (pen.y <= pen.x && pen.y <= pen.z) ? 1 : (pen.x <= pen.z ? 0 : 2); }
        const float s = a0[axis] >= 0.0 ? 1.0 : -1.0;
        ql = a1; ql[axis] = s * (h[axis] + rad);
        nl = float3(0.0, 0.0, 0.0); nl[axis] = s;
    }
    contact_out(p, n_out, hit, c + ax * ql.x + ay * ql.y + az * ql.z, ax * nl.x + ay * nl.y + az * nl.z);
}

bool in_cyl_core(float3 q, float3 c, float3 A, float R, float hh) {
    const float3 d = q - c;
    const float hq = dot(d, A);
    const float3 rv = d - A * hq;
    return abs(hq) < hh && dot(rv, rv) < R * R;
}

void collide_cylinder(float3 c, float3 A, float R, float hh, float3 p0, inout float3 p, inout float3 n_out, inout bool hit) {
    const float rad = sim.contact.y;
    float3 pe = p;
    if (!in_cyl_core(p, c, A, R, hh)) { // swept: first of 8 segment samples inside the core
        [unroll]
        for (int k = 1; k < 8; ++k) {
            const float3 s = p0 + (p - p0) * (float(k) / 8.0);
            if (in_cyl_core(s, c, A, R, hh)) { pe = s; break; }
        }
    }
    const float3 d = pe - c;
    const float hq = dot(d, A);
    const float3 rv = d - A * hq;
    const float rl = length(rv);
    float3 rdir = rl > 1e-6 ? rv / rl : normalize(cross(A, abs(A.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0)));
    const float dr = rl - R, dh = abs(hq) - hh;
    if (dr > 0.0 || dh > 0.0) {
        const float3 core = c + A * clamp(hq, -hh, hh) + rdir * min(rl, R);
        const float3 off = pe - core;
        const float od = length(off);
        if (od >= rad || od < 1e-7) return;
        const float3 n = off / od;
        contact_out(p, n_out, hit, core + n * rad, n);
        return;
    }
    const float3 pd = p0 - c;
    const float ph = dot(pd, A);
    const float pr = length(pd - A * ph);
    const bool from_cap = (abs(ph) - hh) > (pr - R) && abs(ph) > hh * 0.5;
    if (from_cap || ((-dh) < (-dr) && !(pr > R))) {
        const float sg = (from_cap ? ph : hq) >= 0.0 ? 1.0 : -1.0;
        contact_out(p, n_out, hit, pe - A * hq + A * (sg * (hh + rad)), A * sg);
    } else {
        contact_out(p, n_out, hit, c + A * hq + rdir * (R + rad), rdir);
    }
}

[shader("compute")]
[numthreads(256, 1, 1)]
void clCollideCS(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= sim.counts.x) return;
    const float4 p4 = Pos[i];
    if (p4.w <= 0.0) return;
    float3 p = p4.xyz;
    const float3 p0 = Start[i].xyz;
    float3 n = float3(0.0, 1.0, 0.0);
    bool hit = false;
    if (p.y < sim.gravity.w + sim.contact.x) { p.y = sim.gravity.w + sim.contact.x; hit = true; n = float3(0, 1, 0); }
    const uint nc = min(sim.counts.w, 64u);
    for (uint k = 0; k < nc; ++k) {
        const float4 a = Colliders[4 * k], b = Colliders[4 * k + 1], c = Colliders[4 * k + 2], d = Colliders[4 * k + 3];
        const uint type = asuint(a.w);
        if (type == 1u) collide_sphere(a.xyz, b.x, p0, p, n, hit);
        else if (type == 2u) collide_box(a.xyz, b.xyz, normalize(c.xyz), normalize(d.xyz), p0, p, n, hit);
        else if (type == 3u) collide_cylinder(a.xyz, normalize(c.xyz), b.x, b.y, p0, p, n, hit);
    }
    if (hit) {
        // Coulomb-like friction on the Verlet velocity: no bounce into the surface, tangential loss.
        const float3 prev = Prev[i].xyz;
        float3 v = p - prev;
        const float vn = dot(v, n);
        float3 vt = v - n * vn;
        v = vt * (1.0 - sim.contact.z) + n * max(vn, 0.0);
        Prev[i] = float4(p - v, 0.0);
    }
    Pos[i] = float4(p, p4.w);
}

// -------------------------------------------------------------------------------------------------- Finalize
// Safety net: a non-finite node (should never happen) is restored to its substep start, so one bad value can
// never spread through the constraints into the whole cloth.
[shader("compute")]
[numthreads(256, 1, 1)]
void clFinalizeCS(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= sim.counts.x) return;
    const float4 p = Pos[i];
    if (any(isnan(p.xyz)) || any(isinf(p.xyz))) {
        const float3 s = Start[i].xyz;
        Pos[i] = float4(s, p.w);
        Prev[i] = float4(s, 0.0);
        Vel[i] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    if (p.w <= 0.0) { Vel[i] = float4(0.0, 0.0, 0.0, 0.0); return; }
    // Anti-chatter (same rules as the CPU solver): a node whose motion reverses direction from one substep to the
    // next is damped (that is solver ping-pong, not physics), and sub-millimetre-per-second drift is zeroed so a
    // resting cloth is perfectly still instead of shimmering.
    float3 v = p.xyz - Prev[i].xyz;
    const float3 pv = Vel[i].xyz;
    const float vdot = dot(v, pv);
    if (vdot < 0.0) v *= 0.6;
    const float dead = 0.003 * sim.step.x; // 3 mm/s
    if (dot(v, v) <= dead * dead && vdot <= 0.0) v = float3(0.0, 0.0, 0.0);
    Prev[i] = float4(p.xyz - v, 0.0);
    Vel[i] = float4(v, 0.0);
}

// --------------------------------------------------------------------------------------------------- Normals
[shader("compute")]
[numthreads(256, 1, 1)]
void clNormalsCS(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= sim.counts.x) return;
    float3 acc = float3(0.0, 0.0, 0.0);
    const uint s = NodeTriCsr[i], e = NodeTriCsr[i + 1];
    for (uint r = s; r < e; ++r) {
        const uint4 t = Tris[NodeTris[r]];
        const float3 a = Pos[t.x].xyz, b = Pos[t.y].xyz, c = Pos[t.z].xyz;
        acc += cross(b - a, c - a); // area weighted
    }
    const float l = length(acc);
    Normal[i] = float4(l > 1e-12 ? acc / l : float3(0.0, 1.0, 0.0), 0.0);
}

// ----------------------------------------------------------------------------------------------------- Carry
// The cloth's frame moved (entity dragged): keep FREE nodes fixed in the world so only the pins move and the cloth
// is pulled physically (and collides) instead of teleporting with the frame.
float3 carry_point(float3 x) {
    const float4 h = float4(x, 1.0);
    return float3(dot(sim.carry0, h), dot(sim.carry1, h), dot(sim.carry2, h));
}

[shader("compute")]
[numthreads(256, 1, 1)]
void clCarryCS(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= sim.counts.x) return;
    const float4 p = Pos[i];
    if (p.w <= 0.0) return;
    Pos[i] = float4(carry_point(p.xyz), p.w);
    Prev[i] = float4(carry_point(Prev[i].xyz), 0.0);
}

// ------------------------------------------------------------------------------------------------ WriteVerts
// Position + normal straight into the render vertex buffer (Vertex: position @0, normal @3; colour / uv / tangent
// keep the values the mesh was created with). No CPU round trip.
[shader("compute")]
[numthreads(256, 1, 1)]
void clWriteVertsCS(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= sim.counts.x) return;
    const uint b = Order[i] * 16u;
    const float3 p = Pos[i].xyz;
    const float3 n = Normal[i].xyz;
    Verts[b + 0] = p.x; Verts[b + 1] = p.y; Verts[b + 2] = p.z;
    Verts[b + 3] = n.x; Verts[b + 4] = n.y; Verts[b + 5] = n.z;
}
