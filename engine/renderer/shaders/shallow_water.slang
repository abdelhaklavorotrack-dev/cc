// NOVA Shallow Water — GPU port of nova::physics::ShallowWaterSim (physics/src/shallow_water.cpp).
// Standalone compute module; host contract in renderer/include/nova/renderer/shallow_water_gpu.hpp.
//
// Numerics are the CPU reference, kernel for kernel: Audusse hydrostatic reconstruction on
// w = h + (b + p), MUSCL-minmod, HLL, desingularised velocities, per-donor positivity limiter,
// SSP-RK2, Manning (semi-implicit), Kennedy eddy viscosity + hysteresis, sponge, foam, and the same
// adaptive CFL sub-stepping rule. State is f32 everywhere; the CPU keeps an f64 shadow, so results
// agree to f32 round-off (see tests/shallow_water_gpu_equivalence.cpp).
//
// Every kernel is barrier-free: one thread per cell/face, results go to a different buffer than the
// neighbours' inputs (S0 -> S1 -> S2 -> S0), so the host only needs compute->compute buffer barriers
// between consecutive dispatches. No groupshared memory.
//
// Layout: S0/S1/S2 and BB are padded by 2 ghost layers, index (k+2)*(nx+4) + (i+2), i in [-2, nx+2).
// All other per-cell buffers are unpadded row-major [k][i].
//
// Time stepping lives on the GPU: the max wave speed reduction (swMaxSpeedCS -> swControlCS) picks
// each sub-step exactly like the CPU (n = clamp(ceil(remaining / dt_cfl), 1, max(1, left)),
// dt = remaining / n). The host dispatches a FIXED number N of sub-steps (sim.dims.z); sub-steps
// after the frame time is used up run with dt = 0 and are exact no-ops. N is chosen from the
// previous frame's readback (ctrl[0].w) with a margin; if N is too small the last sub-step covers
// the remaining time (CFL exceeded for that frame, positivity is still guaranteed by the donor
// limiter). Inflow boundaries read eta at frame start/end from a host buffer and interpolate in time.
//
// Dispatch order per frame (host): swBoundaryCS(mode 0: BB) swBreakingFoamCS(0) swControlCS(0), then
// N x [swMaxSpeedCS swControlCS(1) swBoundaryCS(S0) swFaceCS(0) swThetaCS(0) swUpdateCS(0)
//      swBoundaryCS(S1) swFaceCS(1) swThetaCS(1) swUpdateCS(1) swDampingCS], then
// swBreakingFoamCS(1) swBreakingFoamCS(2). Barrier between each.

static const float kSqrt2 = 1.4142135623730951;
static const float kBreakDelta2 = 1.44;
static const float kViscCfl = 0.2;
static const float kMinBreakDepth = 0.01;
static const float kSpongeStrength = 3.0;

static const uint kBoundWall = 0;
static const uint kBoundAbsorbing = 1;
static const uint kBoundInflow = 2;

struct SwSimParams {             // std140, 144 bytes (mirrors ShallowWaterUniform)
    float4 grid;                 // x cell size, y 1/cell size, z origin x, w origin z
    float4 phys;                 // x gravity, y sea level, z dry threshold, w unused
    float4 solver;               // x cfl, y manning, z breaking onset, w breaking stop
    float4 foam;                 // x decay 1/s, y injection 1/s, z sponge cells, w wetness decay 1/s
    float4 time;                 // x dt (frame), y time at frame start, z 1/dt, w unused
    float4 bathy;                // x origin x, y origin z, z texel size (m), w unused
    uint4 dims;                  // x nx, y nz, z sub-steps dispatched (N), w unused
    uint4 bounds;                // west, east, south, north: 0 wall, 1 absorbing, 2 inflow
    uint4 bathy_dims;            // x width, y height
};

struct SwPush {                  // 16 bytes
    uint mode;
    uint stage;
    int shift_x;
    int shift_z;
};

[[vk::binding(0, 0)]]  ConstantBuffer<SwSimParams> sim;
[[vk::binding(1, 0)]]  RWStructuredBuffer<float4> S0;        // padded: h, hu, hv, -  (state at sub-step start / final)
[[vk::binding(2, 0)]]  RWStructuredBuffer<float4> S1;        // padded: RK stage 1
[[vk::binding(3, 0)]]  RWStructuredBuffer<float4> S2;        // padded: RK result before damping
[[vk::binding(4, 0)]]  RWStructuredBuffer<float>  BB;        // padded: b + p
[[vk::binding(5, 0)]]  RWStructuredBuffer<float>  bedBuf;    // b
[[vk::binding(6, 0)]]  RWStructuredBuffer<float>  presBuf;   // p (host uploads / swPressureClearCS)
[[vk::binding(7, 0)]]  RWStructuredBuffer<float>  foamBuf;
[[vk::binding(8, 0)]]  RWStructuredBuffer<float4> auxBuf;    // breaking, dEta/dt, eta_prev, is_breaking
[[vk::binding(9, 0)]]  RWStructuredBuffer<float>  nuBuf;     // eddy viscosity
[[vk::binding(10, 0)]] RWStructuredBuffer<float>  wetBuf;    // wetness
[[vk::binding(11, 0)]] RWStructuredBuffer<float>  thetaBuf;  // donor limiter
[[vk::binding(12, 0)]] RWStructuredBuffer<float4> faceX;     // 2 float4 per face: (m, n, t, cl), (cr, 0, 0, 0); (nx+1)*nz faces
[[vk::binding(13, 0)]] RWStructuredBuffer<float4> faceZ;     // nx*(nz+1) faces
[[vk::binding(14, 0)]] RWStructuredBuffer<float>  rowMax;    // per row max wave speed
[[vk::binding(15, 0)]] RWStructuredBuffer<float4> ctrl;      // [0] remaining, elapsed, dt, substeps; [1] smax_all, n, -, -
[[vk::binding(16, 0)]] RWStructuredBuffer<float2> inflowBuf; // eta at frame start / end per ghost cell (see inflow_index)
[[vk::binding(17, 0)]] RWStructuredBuffer<float4> scratch;   // foam advection / recenter scratch
[[vk::binding(18, 0)]] [format("r32f")]    RWTexture2D<float>  bathyTex;   // static bed height grid (host upload)
[[vk::binding(19, 0)]] [format("rgba32f")] RWTexture2D<float4> surfaceTex; // w - sea, u, v, foam
[[vk::binding(20, 0)]] [format("rgba16f")] RWTexture2D<float4> auxTex;     // breaking, wetness, h, -
[[vk::push_constant]] ConstantBuffer<SwPush> pc;

// ------------------------------------------------------------------------------------------------
// helpers
int gnx() { return int(sim.dims.x); }
int gnz() { return int(sim.dims.y); }
uint pidx(int i, int k) { return uint((k + 2) * (gnx() + 4) + i + 2); }
uint ridx(int i, int k) { return uint(k * gnx() + i); }
float gdry() { return sim.phys.z; }

float4 loadS(uint stage, uint idx) {
    if (stage == 0u) return S0[idx];
    if (stage == 1u) return S1[idx];
    return S2[idx];
}
void storeS(uint stage, uint idx, float4 v) {
    if (stage == 0u) S0[idx] = v;
    else if (stage == 1u) S1[idx] = v;
    else S2[idx] = v;
}

// Desingularised velocity (Kurganov & Petrova 2007), (u, v).
float2 velocity(float h, float mx, float mz) {
    const float dry = gdry();
    if (h < dry) return float2(0.0, 0.0);
    const float e = 10.0 * dry;
    const float eps4 = (e * e) * (e * e);
    const float h2 = h * h;
    const float h4 = h2 * h2;
    const float f = kSqrt2 * h / sqrt(h4 + max(h4, eps4));
    return float2(mx * f, mz * f);
}

float minmod(float a, float b) {
    if (!((a > 0.0 && b > 0.0) || (a < 0.0 && b < 0.0))) return 0.0;
    return abs(a) < abs(b) ? a : b;
}

// ---- boundary ghosts ---------------------------------------------------------------------------
// inflow_index: compact per-ghost-cell slot. West/East: [k][j-1], South/North: [i+2][j-1].
uint inflow_index(uint edge, int along, int j) {
    const uint nx = uint(gnx()), nz = uint(gnz());
    uint base = 0u;
    if (edge == 1u) base = nz * 2u;
    else if (edge == 2u) base = nz * 4u;
    else if (edge == 3u) base = nz * 4u + (nx + 4u) * 2u;
    const uint a = (edge < 2u) ? uint(along) : uint(along + 2);
    return base + a * 2u + uint(j - 1);
}
float inflow_eta(uint edge, int along, int j, float alpha) {
    const float2 e = inflowBuf[inflow_index(edge, along, j)];
    return lerp(e.x, e.y, alpha);
}

float4 ghost_rule(uint type, bool xdir, float into, float4 edge, float4 mirror, float bed, float eta) {
    if (type == kBoundWall) {
        return xdir ? float4(mirror.x, -mirror.y, mirror.z, 0.0) : float4(mirror.x, mirror.y, -mirror.z, 0.0);
    }
    if (type == kBoundAbsorbing) return float4(edge.x, edge.y, edge.z, 0.0);
    const float g = sim.phys.x, sea = sim.phys.y, dry = gdry();
    const float hg = max(0.0, eta - bed);
    const float h0 = max(0.0, sea - bed);
    float un = (h0 >= dry && hg >= dry) ? (eta - sea) * sqrt(g / h0) : 0.0;
    un *= into;
    return float4(hg, xdir ? hg * un : 0.0, xdir ? 0.0 : hg * un, 0.0);
}

// State of a cell in a real row k (any column i in [-2, nx+2)): real, or x ghost.
float4 cell_with_x_ghost(uint stage, int i, int k, float alpha) {
    const int nx = gnx();
    if (i >= 0 && i < nx) return loadS(stage, pidx(i, k));
    const float dx = sim.grid.x;
    if (i < 0) {
        const int j = -i;
        const float wz = sim.grid.w + (float(k) + 0.5) * dx;
        const float eta = sim.bounds.x == kBoundInflow ? inflow_eta(0u, k, j, alpha) : 0.0;
        return ghost_rule(sim.bounds.x, true, 1.0, loadS(stage, pidx(0, k)),
                          loadS(stage, pidx(min(j - 1, nx - 1), k)), BB[pidx(i, k)], eta);
    }
    const int j = i - nx + 1;
    const float eta = sim.bounds.y == kBoundInflow ? inflow_eta(1u, k, j, alpha) : 0.0;
    return ghost_rule(sim.bounds.y, true, -1.0, loadS(stage, pidx(nx - 1, k)),
                      loadS(stage, pidx(max(nx - j, 0), k)), BB[pidx(i, k)], eta);
}

float4 ghost_state(uint stage, int i, int k, float alpha) {
    const int nx = gnx(), nz = gnz();
    if (k >= 0 && k < nz) return cell_with_x_ghost(stage, i, k, alpha);
    const float dx = sim.grid.x;
    const float wx = sim.grid.z + (float(i) + 0.5) * dx;
    if (k < 0) {
        const int j = -k;
        const float eta = sim.bounds.z == kBoundInflow ? inflow_eta(2u, i, j, alpha) : 0.0;
        return ghost_rule(sim.bounds.z, false, 1.0, cell_with_x_ghost(stage, i, 0, alpha),
                          cell_with_x_ghost(stage, i, min(j - 1, nz - 1), alpha), BB[pidx(i, k)], eta);
    }
    const int j = k - nz + 1;
    const float eta = sim.bounds.w == kBoundInflow ? inflow_eta(3u, i, j, alpha) : 0.0;
    return ghost_rule(sim.bounds.w, false, -1.0, cell_with_x_ghost(stage, i, nz - 1, alpha),
                      cell_with_x_ghost(stage, i, max(nz - j, 0), alpha), BB[pidx(i, k)], eta);
}

float real_bb(int i, int k) { const uint r = ridx(i, k); return bedBuf[r] + presBuf[r]; }

float bb_with_x_ghost(int i, int k) {
    const int nx = gnx();
    if (i >= 0 && i < nx) return real_bb(i, k);
    if (i < 0) {
        const int j = -i;
        return sim.bounds.x == kBoundWall ? real_bb(min(j - 1, nx - 1), k) : real_bb(0, k);
    }
    const int j = i - nx + 1;
    return sim.bounds.y == kBoundWall ? real_bb(max(nx - j, 0), k) : real_bb(nx - 1, k);
}

float bb_ghost(int i, int k) {
    const int nz = gnz();
    if (k >= 0 && k < nz) return bb_with_x_ghost(i, k);
    if (k < 0) {
        const int j = -k;
        return sim.bounds.z == kBoundWall ? bb_with_x_ghost(i, min(j - 1, nz - 1)) : bb_with_x_ghost(i, 0);
    }
    const int j = k - nz + 1;
    return sim.bounds.w == kBoundWall ? bb_with_x_ghost(i, max(nz - j, 0)) : bb_with_x_ghost(i, nz - 1);
}

// mode 0: fill BB over the padded grid (b + p incl. ghost layers), once per frame after p changes.
// mode 1: fill the ghost layers of state S[stage] at frame time t = elapsed (+ dt for stage 1).
[shader("compute")]
[numthreads(8, 8, 1)]
void swBoundaryCS(uint3 id : SV_DispatchThreadID) {
    const int nx = gnx(), nz = gnz();
    if (id.x >= uint(nx + 4) || id.y >= uint(nz + 4)) return;
    const int i = int(id.x) - 2, k = int(id.y) - 2;
    const bool real = i >= 0 && i < nx && k >= 0 && k < nz;
    if (pc.mode == 0u) {
        BB[pidx(i, k)] = real ? real_bb(i, k) : bb_ghost(i, k);
        return;
    }
    if (real) return;
    const float4 c = ctrl[0];
    const float t = c.y + (pc.stage == 1u ? c.z : 0.0);
    const float alpha = saturate(t * sim.time.z);
    storeS(pc.stage, pidx(i, k), ghost_state(pc.stage, i, k, alpha));
}

// ---- reconstruction / fluxes ---------------------------------------------------------------------
struct Rec { float wl, wh, Bl, Bh, nl, nh, tl, th; };

// MUSCL-minmod reconstruction of (w, B, normal/tangential velocity) in one cell; first order in
// (nearly) dry cells and wherever a face depth would turn negative (keeps lake-at-rest exact).
Rec reconstruct(uint stage, uint cm, uint cc, uint cp, bool xdir) {
    const float4 sc = loadS(stage, cc);
    const float hc = sc.x, Bc = BB[cc], wc = hc + Bc;
    const float2 vc = velocity(hc, sc.y, sc.z);
    const float nc = xdir ? vc.x : vc.y, tc = xdir ? vc.y : vc.x;
    Rec r;
    r.wl = wc; r.wh = wc; r.Bl = Bc; r.Bh = Bc; r.nl = nc; r.nh = nc; r.tl = tc; r.th = tc;
    if (hc < 10.0 * gdry()) return r;
    const float4 sm = loadS(stage, cm), sp = loadS(stage, cp);
    const float Bm = BB[cm], Bp = BB[cp];
    const float swv = minmod(wc - (sm.x + Bm), (sp.x + Bp) - wc);
    const float sB = minmod(Bc - Bm, Bp - Bc);
    const float dh = 0.5 * (swv - sB);
    if (hc - dh < 0.0 || hc + dh < 0.0) return r;
    const float2 vm = velocity(sm.x, sm.y, sm.z), vp = velocity(sp.x, sp.y, sp.z);
    const float nm = xdir ? vm.x : vm.y, npv = xdir ? vp.x : vp.y;
    const float tm = xdir ? vm.y : vm.x, tp = xdir ? vp.y : vp.x;
    const float sn = minmod(nc - nm, npv - nc);
    const float st = minmod(tc - tm, tp - tc);
    r.wl = wc - 0.5 * swv; r.wh = wc + 0.5 * swv;
    r.Bl = Bc - 0.5 * sB;  r.Bh = Bc + 0.5 * sB;
    r.nl = nc - 0.5 * sn;  r.nh = nc + 0.5 * sn;
    r.tl = tc - 0.5 * st;  r.th = tc + 0.5 * st;
    return r;
}

struct FaceFlux { float m, n, t, cl, cr; };

// HLL on hydrostatically reconstructed states; cl / cr are the one-sided pressure corrections.
FaceFlux riemann(Rec L, Rec R) {
    const float g = sim.phys.x;
    const float Bs = max(L.Bh, R.Bl);
    const float hLu = L.wh - L.Bh, hRu = R.wl - R.Bl;
    const float hL = max(0.0, L.wh - Bs), hR = max(0.0, R.wl - Bs);
    FaceFlux f;
    f.m = 0.0; f.n = 0.0; f.t = 0.0;
    f.cl = 0.5 * g * (hLu * hLu - hL * hL);
    f.cr = 0.5 * g * (hRu * hRu - hR * hR);
    const float tiny = 1e-12;
    const bool wetL = hL > tiny, wetR = hR > tiny;
    if (!wetL && !wetR) return f;
    const float uL = wetL ? L.nh : 0.0, uR = wetR ? R.nl : 0.0;
    const float vL = wetL ? L.th : 0.0, vR = wetR ? R.tl : 0.0;
    const float cL = sqrt(g * hL), cR = sqrt(g * hR);
    float sL, sR;
    if (!wetL) {
        sL = uR - 2.0 * cR;
        sR = uR + cR;
    } else if (!wetR) {
        sL = uL - cL;
        sR = uL + 2.0 * cL;
    } else {
        const float us = 0.5 * (uL + uR) + cL - cR;
        const float cs = 0.5 * (cL + cR) + 0.25 * (uL - uR);
        sL = min(uL - cL, us - cs);
        sR = max(uR + cR, us + cs);
    }
    const float qL = hL * uL, qR = hR * uR;
    const float FLm = qL, FLn = qL * uL + 0.5 * g * hL * hL, FLt = qL * vL;
    const float FRm = qR, FRn = qR * uR + 0.5 * g * hR * hR, FRt = qR * vR;
    if (sL >= 0.0) {
        f.m = FLm; f.n = FLn; f.t = FLt;
    } else if (sR <= 0.0) {
        f.m = FRm; f.n = FRn; f.t = FRt;
    } else {
        const float inv = 1.0 / (sR - sL), k = sL * sR;
        f.m = (sR * FLm - sL * FRm + k * (hR - hL)) * inv;
        f.n = (sR * FLn - sL * FRn + k * (qR - qL)) * inv;
        f.t = (sR * FLt - sL * FRt + k * (hR * vR - hL * vL)) * inv;
    }
    return f;
}

bool is_wall(uint t) { return t == kBoundWall; }

// Faces of S[stage = pc.stage] (0: S0, 1: S1). Thread (x, y): x-face (x, y) for x <= nx, y < nz and
// z-face (x, y) for x < nx, y <= nz. Wall faces carry no mass / tangential flux.
[shader("compute")]
[numthreads(8, 8, 1)]
void swFaceCS(uint3 id : SV_DispatchThreadID) {
    const int nx = gnx(), nz = gnz();
    const int i = int(id.x), k = int(id.y);
    const uint stage = pc.stage;
    const uint sxp = uint(nx + 4);
    if (i <= nx && k < nz) {
        const uint cc = pidx(i, k);
        const Rec a = reconstruct(stage, cc - 2u, cc - 1u, cc, true);
        const Rec b = reconstruct(stage, cc - 1u, cc, cc + 1u, true);
        FaceFlux f = riemann(a, b);
        if ((i == 0 && is_wall(sim.bounds.x)) || (i == nx && is_wall(sim.bounds.y))) { f.m = 0.0; f.t = 0.0; }
        const uint fi = uint(k * (nx + 1) + i);
        faceX[2u * fi] = float4(f.m, f.n, f.t, f.cl);
        faceX[2u * fi + 1u] = float4(f.cr, 0.0, 0.0, 0.0);
    }
    if (i < nx && k <= nz) {
        const uint cc = pidx(i, k);
        const Rec a = reconstruct(stage, cc - 2u * sxp, cc - sxp, cc, false);
        const Rec b = reconstruct(stage, cc - sxp, cc, cc + sxp, false);
        FaceFlux f = riemann(a, b);
        if ((k == 0 && is_wall(sim.bounds.z)) || (k == nz && is_wall(sim.bounds.w))) { f.m = 0.0; f.t = 0.0; }
        const uint fi = uint(k * nx + i);
        faceZ[2u * fi] = float4(f.m, f.n, f.t, f.cl);
        faceZ[2u * fi + 1u] = float4(f.cr, 0.0, 0.0, 0.0);
    }
}

// ---- time step control ----------------------------------------------------------------------------
// One thread per row: max(|u| + sqrt(g h)) over the real wet cells of S0 (first pass of the reduction).
[shader("compute")]
[numthreads(64, 1, 1)]
void swMaxSpeedCS(uint3 id : SV_DispatchThreadID) {
    const int nx = gnx(), nz = gnz();
    const int k = int(id.x);
    if (k >= nz) return;
    const float g = sim.phys.x, dry = gdry();
    float m = 0.0;
    for (int i = 0; i < nx; ++i) {
        const float4 s = S0[pidx(i, k)];
        if (s.x < dry) continue;
        const float2 v = velocity(s.x, s.y, s.z);
        m = max(m, sqrt(v.x * v.x + v.y * v.y) + sqrt(g * s.x));
    }
    rowMax[k] = m;
}

// Single thread. mode 0: start of frame. mode 1: finish the previous sub-step, reduce the row maxima
// and plan the next one (same rule as the CPU, with the left-over budget taken from N = dims.z).
[shader("compute")]
[numthreads(1, 1, 1)]
void swControlCS(uint3 id : SV_DispatchThreadID) {
    if (pc.mode == 0u) {
        ctrl[0] = float4(sim.time.x, 0.0, 0.0, 0.0);
        ctrl[1] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    float4 c0 = ctrl[0];
    float4 c1 = ctrl[1];
    float remaining = c0.x, elapsed = c0.y;
    const float nPrev = c1.y;
    if (nPrev > 0.0) {
        elapsed += c0.z;
        remaining = (nPrev <= 1.0) ? 0.0 : remaining - c0.z;
    }
    float smax = 0.0;
    for (int k = 0; k < gnz(); ++k) smax = max(smax, rowMax[k]);
    float dt = 0.0, n = 0.0, steps = c0.w;
    if (remaining > 0.0) {
        const float dtCfl = sim.solver.x * sim.grid.x / max(smax, 1e-9);
        const float left = float(sim.dims.z) - steps;
        n = clamp(ceil(remaining / dtCfl), 1.0, max(1.0, left));
        dt = remaining / n;
        steps += 1.0;
        c1.x = max(c1.x, smax);
    }
    ctrl[0] = float4(remaining, elapsed, dt, steps);
    ctrl[1] = float4(c1.x, n, 0.0, 0.0);
}

// Per-donor positivity factor (pc.stage unused; faces are those of the latest swFaceCS).
[shader("compute")]
[numthreads(8, 8, 1)]
void swThetaCS(uint3 id : SV_DispatchThreadID) {
    const int nx = gnx(), nz = gnz();
    const int i = int(id.x), k = int(id.y);
    if (i >= nx || k >= nz) return;
    const float dt = ctrl[0].z;
    const uint fl = uint(k * (nx + 1) + i), fz = uint(k * nx + i);
    const float out_ = max(0.0, -faceX[2u * fl].x) + max(0.0, faceX[2u * (fl + 1u)].x) +
                       max(0.0, -faceZ[2u * fz].x) + max(0.0, faceZ[2u * (fz + uint(nx))].x);
    const float hc = max(0.0, loadS(pc.stage, pidx(i, k)).x);
    float th = 1.0;
    if (out_ > 0.0 && dt > 0.0) th = min(1.0, hc * sim.grid.x / (dt * out_));
    thetaBuf[ridx(i, k)] = th;
}

// ---- SSP-RK2 stage update --------------------------------------------------------------------------
FaceFlux load_face_x(int i, int k) {
    const int nx = gnx();
    const uint fi = uint(k * (nx + 1) + i);
    const float4 a = faceX[2u * fi], b = faceX[2u * fi + 1u];
    const float tL = i >= 1 ? thetaBuf[ridx(i - 1, k)] : 1.0;
    const float tR = i < nx ? thetaBuf[ridx(i, k)] : 1.0;
    const float s = a.x > 0.0 ? tL : (a.x < 0.0 ? tR : 1.0);
    FaceFlux f;
    f.m = a.x * s; f.n = a.y * s; f.t = a.z * s; f.cl = a.w; f.cr = b.x;
    return f;
}
FaceFlux load_face_z(int i, int k) {
    const int nx = gnx(), nz = gnz();
    const uint fi = uint(k * nx + i);
    const float4 a = faceZ[2u * fi], b = faceZ[2u * fi + 1u];
    const float tL = k >= 1 ? thetaBuf[ridx(i, k - 1)] : 1.0;
    const float tR = k < nz ? thetaBuf[ridx(i, k)] : 1.0;
    const float s = a.x > 0.0 ? tL : (a.x < 0.0 ? tR : 1.0);
    FaceFlux f;
    f.m = a.x * s; f.n = a.y * s; f.t = a.z * s; f.cl = a.w; f.cr = b.x;
    return f;
}

// stage 0: S1 = S0 + dt L(S0).  stage 1: S2 = S0/2 + (S1 + dt L(S1))/2 (round-off clamp, dry zeroing).
[shader("compute")]
[numthreads(8, 8, 1)]
void swUpdateCS(uint3 id : SV_DispatchThreadID) {
    const int nx = gnx(), nz = gnz();
    const int i = int(id.x), k = int(id.y);
    if (i >= nx || k >= nz) return;
    const uint stage = pc.stage;
    const uint p = pidx(i, k);
    const float dt = ctrl[0].z;
    const float dry = gdry();
    if (dt <= 0.0) {
        storeS(stage + 1u, p, S0[p]);
        return;
    }
    const float inv_dx = sim.grid.y, g = sim.phys.x;
    const uint sxp = uint(nx + 4);
    const Rec rx = reconstruct(stage, p - 1u, p, p + 1u, true);
    const Rec rz = reconstruct(stage, p - sxp, p, p + sxp, false);
    const float Sx = -g * 0.5 * ((rx.wl - rx.Bl) + (rx.wh - rx.Bh)) * (rx.Bh - rx.Bl) * inv_dx;
    const float Sz = -g * 0.5 * ((rz.wl - rz.Bl) + (rz.wh - rz.Bh)) * (rz.Bh - rz.Bl) * inv_dx;
    const FaceFlux xl = load_face_x(i, k), xr = load_face_x(i + 1, k);
    const FaceFlux zl = load_face_z(i, k), zh = load_face_z(i, k + 1);
    const float Lh = -((xr.m - xl.m) + (zh.m - zl.m)) * inv_dx;
    const float Lx = Sx - (((xr.n + xr.cl) - (xl.n + xl.cr)) + (zh.t - zl.t)) * inv_dx;
    const float Lz = Sz - (((zh.n + zh.cl) - (zl.n + zl.cr)) + (xr.t - xl.t)) * inv_dx;
    const float4 u0 = S0[p];
    const float4 us = loadS(stage, p);
    if (stage == 0u) {
        float h = u0.x + dt * Lh, mx = u0.y + dt * Lx, mz = u0.z + dt * Lz;
        if (h < dry) { mx = 0.0; mz = 0.0; }
        S1[p] = float4(h, mx, mz, 0.0);
    } else {
        float h = 0.5 * u0.x + 0.5 * (us.x + dt * Lh);
        float mx = 0.5 * u0.y + 0.5 * (us.y + dt * Lx);
        float mz = 0.5 * u0.z + 0.5 * (us.z + dt * Lz);
        if (h < 0.0) h = 0.0;
        if (h < dry) { mx = 0.0; mz = 0.0; }
        S2[p] = float4(h, mx, mz, 0.0);
    }
}

// ---- friction, eddy viscosity, sponge --------------------------------------------------------------
float4 friction(float4 s, float dt) {
    const float dry = gdry();
    if (sim.solver.y <= 0.0 || s.x < dry) return s;
    const float h = s.x;
    const float n2g = sim.solver.y * sim.solver.y * sim.phys.x;
    const float spd = sqrt(s.y * s.y + s.z * s.z) / h;
    const float fac = 1.0 / (1.0 + dt * n2g * spd / (h * pow(h, 1.0 / 3.0)));
    return float4(h, s.y * fac, s.z * fac, 0.0);
}

// S2 -> S0 : Manning friction, Kennedy eddy-viscosity momentum diffusion (face form, conserves
// momentum), sponge relaxation on absorbing edges. Reads S2 neighbours only, writes S0.
[shader("compute")]
[numthreads(8, 8, 1)]
void swDampingCS(uint3 id : SV_DispatchThreadID) {
    const int nx = gnx(), nz = gnz();
    const int i = int(id.x), k = int(id.y);
    if (i >= nx || k >= nz) return;
    const uint p = pidx(i, k);
    const float dt = ctrl[0].z;
    if (dt <= 0.0) { S0[p] = S2[p]; return; }
    const float dry = gdry(), dx = sim.grid.x, g = sim.phys.x;
    const float dx2 = dx * dx;
    const float cap = kViscCfl * dx2 / dt;
    const float4 sc = friction(S2[p], dt);
    float h = sc.x, mx = sc.y, mz = sc.z;
    // viscous exchange with the four real neighbours
    const float nuc = min(nuBuf[ridx(i, k)], cap) * sc.x;
    const float2 vc = velocity(sc.x, sc.y, sc.z);
    for (int d = 0; d < 4; ++d) {
        const int ni = i + (d == 0 ? -1 : (d == 1 ? 1 : 0));
        const int nk = k + (d == 2 ? -1 : (d == 3 ? 1 : 0));
        if (ni < 0 || ni >= nx || nk < 0 || nk >= nz) continue;
        const float4 sn = friction(S2[pidx(ni, nk)], dt);
        if (sc.x < dry || sn.x < dry) continue;
        const float coef = 0.5 * (nuc + min(nuBuf[ridx(ni, nk)], cap) * sn.x);
        if (coef <= 0.0) continue;
        const float2 vn = velocity(sn.x, sn.y, sn.z);
        const float fu = dt * coef * (vn.x - vc.x) / dx2;
        const float fv = dt * coef * (vn.y - vc.y) / dx2;
        // face form: the low side gains coef * (U_hi - U_lo), the high side loses it, so either way
        // self moves towards the neighbour's velocity
        mx += fu;
        mz += fv;
    }
    // sponge
    const int ns = int(sim.foam.z);
    const bool aw = sim.bounds.x == kBoundAbsorbing, ae = sim.bounds.y == kBoundAbsorbing;
    const bool as_ = sim.bounds.z == kBoundAbsorbing, an = sim.bounds.w == kBoundAbsorbing;
    if (ns > 0 && (aw || ae || as_ || an)) {
        float d = 1e30;
        if (aw) d = min(d, float(i));
        if (ae) d = min(d, float(nx - 1 - i));
        if (as_) d = min(d, float(k));
        if (an) d = min(d, float(nz - 1 - k));
        if (d < float(ns)) {
            float ramp = (float(ns) - d) / float(ns);
            ramp *= ramp;
            const float hrest = max(0.0, sim.phys.y - BB[p]);
            const float sigma = kSpongeStrength * ramp * sqrt(g * max(hrest, 0.05)) / (float(ns) * dx);
            const float a = 1.0 - exp(-sigma * dt);
            h = h + a * (hrest - h);
            mx *= 1.0 - a;
            mz *= 1.0 - a;
        }
    }
    S0[p] = float4(h, mx, mz, 0.0);
}

// ---- breaking state, foam, dEta/dt, wetness, render textures -----------------------------------------
// mode 0 (start of frame): hysteresis from last frame's dEta/dt, breaking intensity, eddy viscosity.
// mode 1: foam injection + semi-Lagrangian advection / decay into scratch.x (uses the final S0).
// mode 2: commit foam, dEta/dt, wetness, and write the render textures.
[shader("compute")]
[numthreads(8, 8, 1)]
void swBreakingFoamCS(uint3 id : SV_DispatchThreadID) {
    const int nx = gnx(), nz = gnz();
    const int i = int(id.x), k = int(id.y);
    if (i >= nx || k >= nz) return;
    const uint r = ridx(i, k);
    const uint p = pidx(i, k);
    const float g = sim.phys.x, dry = gdry();
    const float dt_in = sim.time.x;
    const float4 s = S0[p];
    float4 aux = auxBuf[r];
    if (pc.mode == 0u) {
        const float h = s.x;
        float nu = 0.0, level = 0.0, isb = aux.w;
        if (h >= kMinBreakDepth) {
            const float rate = aux.y, ratio = rate / sqrt(g * h);
            if (isb < 0.5 && ratio > sim.solver.z) isb = 1.0;
            else if (isb > 0.5 && ratio < sim.solver.w) isb = 0.0;
            if (isb > 0.5) {
                const float span = max(1e-6, sim.solver.z - sim.solver.w);
                level = clamp((ratio - sim.solver.w) / span, 0.0, 1.0);
                nu = kBreakDelta2 * h * max(0.0, rate) * level;
            }
        } else {
            isb = 0.0;
        }
        auxBuf[r] = float4(level, aux.y, aux.z, isb);
        nuBuf[r] = nu;
    } else if (pc.mode == 1u) {
        // injection happens at constant breaking over the frame: sum of per-sub-step dt equals dt_in
        const float decay = exp(-sim.foam.x * dt_in);
        const float inv = dt_in * sim.grid.y;
        float u = 0.0, v = 0.0;
        if (s.x >= dry) { u = s.y / s.x; v = s.z / s.x; }
        const float fx = float(i) - u * inv, fz = float(k) - v * inv;
        const float cx = clamp(fx, 0.0, float(nx - 1)), cz = clamp(fz, 0.0, float(nz - 1));
        const int i0 = min(int(cx), nx - 1), k0 = min(int(cz), nz - 1);
        const int i1 = min(i0 + 1, nx - 1), k1 = min(k0 + 1, nz - 1);
        const float tx = cx - float(i0), tz = cz - float(k0);
        float samp[4];
        const int si[4] = { i0, i1, i0, i1 };
        const int sk[4] = { k0, k0, k1, k1 };
        for (int q = 0; q < 4; ++q) {
            const uint rr = ridx(si[q], sk[q]);
            const float br = auxBuf[rr].x;
            samp[q] = foamBuf[rr] + (br > 0.0 ? sim.foam.y * br * dt_in : 0.0);
        }
        const float b0 = samp[0] * (1.0 - tx) + samp[1] * tx;
        const float b1 = samp[2] * (1.0 - tx) + samp[3] * tx;
        scratch[r] = float4((b0 * (1.0 - tz) + b1 * tz) * decay, 0.0, 0.0, 0.0);
    } else {
        foamBuf[r] = scratch[r].x;
        const float eta = s.x + bedBuf[r];
        const float deta = (eta - aux.z) * sim.time.z;
        auxBuf[r] = float4(aux.x, deta, eta, aux.w);
        const float wet = max(wetBuf[r] * exp(-sim.foam.w * dt_in), s.x >= dry ? 1.0 : 0.0);
        wetBuf[r] = wet;
        float u = 0.0, v = 0.0;
        if (s.x >= dry) { u = s.y / s.x; v = s.z / s.x; }
        surfaceTex[int2(i, k)] = float4(eta + presBuf[r] - sim.phys.y, u, v, scratch[r].x);
        auxTex[int2(i, k)] = float4(aux.x, wet, s.x, 0.0);
    }
}

// ---- setup kernels ---------------------------------------------------------------------------------
// Lake at rest: h = max(0, sea - b - p), zero momentum / foam / breaking, eta_prev = h + b.
[shader("compute")]
[numthreads(8, 8, 1)]
void swResetCS(uint3 id : SV_DispatchThreadID) {
    const int nx = gnx(), nz = gnz();
    const int i = int(id.x), k = int(id.y);
    if (i >= nx || k >= nz) return;
    const uint r = ridx(i, k);
    const float b = bedBuf[r];
    const float h = max(0.0, sim.phys.y - b - presBuf[r]);
    const float4 s = float4(h, 0.0, 0.0, 0.0);
    S0[pidx(i, k)] = s; S1[pidx(i, k)] = s; S2[pidx(i, k)] = s;
    foamBuf[r] = 0.0;
    auxBuf[r] = float4(0.0, 0.0, h + b, 0.0);
    nuBuf[r] = 0.0;
    wetBuf[r] = h >= gdry() ? 1.0 : 0.0;
    thetaBuf[r] = 1.0;
    scratch[r] = float4(0.0, 0.0, 0.0, 0.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void swPressureClearCS(uint3 id : SV_DispatchThreadID) {
    if (id.x >= uint(gnx()) || id.y >= uint(gnz())) return;
    presBuf[ridx(int(id.x), int(id.y))] = 0.0;
}

// Bed height at world (x, z) from bathyTex (bilinear between texel centres, clamped).
float sample_bed(float x, float z) {
    const float cs = sim.bathy.z;
    const int w = int(sim.bathy_dims.x), h = int(sim.bathy_dims.y);
    const float fx = clamp((x - sim.bathy.x) / cs - 0.5, 0.0, float(w - 1));
    const float fz = clamp((z - sim.bathy.y) / cs - 0.5, 0.0, float(h - 1));
    const int x0 = min(int(fx), w - 1), z0 = min(int(fz), h - 1);
    const int x1 = min(x0 + 1, w - 1), z1 = min(z0 + 1, h - 1);
    const float tx = fx - float(x0), tz = fz - float(z0);
    const float a = bathyTex[int2(x0, z0)] * (1.0 - tx) + bathyTex[int2(x1, z0)] * tx;
    const float b = bathyTex[int2(x0, z1)] * (1.0 - tx) + bathyTex[int2(x1, z1)] * tx;
    return a * (1.0 - tz) + b * tz;
}

// Recenter by whole cells (pc.shift_x, pc.shift_z = cell offset of the new origin, CPU's sx / sz):
// new cell (i, k) takes old cell (i + sx, k + sz); cells shifted in start at rest over sample_bed()
// evaluated at the NEW cell centre (sim.grid.zw must already hold the NEW origin).
// Two passes per field group because the copy is out of place: mode g (0..2) gathers group g into
// scratch, mode g + 3 scatters it back (host order 0,3,1,4,2,5). Groups: 0 (h, hu, hv, foam),
// 1 (aux), 2 (b, p, wetness).
[shader("compute")]
[numthreads(8, 8, 1)]
void swShiftCS(uint3 id : SV_DispatchThreadID) {
    const int nx = gnx(), nz = gnz();
    const int i = int(id.x), k = int(id.y);
    if (i >= nx || k >= nz) return;
    const uint r = ridx(i, k);
    const uint grp = pc.mode % 3u;
    if (pc.mode >= 3u) {
        const float4 v = scratch[r];
        if (grp == 0u) { S0[pidx(i, k)] = float4(v.x, v.y, v.z, 0.0); foamBuf[r] = v.w; }
        else if (grp == 1u) auxBuf[r] = v;
        else { bedBuf[r] = v.x; presBuf[r] = v.y; wetBuf[r] = v.z; }
        return;
    }
    const int oi = i + pc.shift_x, ok = k + pc.shift_z;
    const bool inside = oi >= 0 && oi < nx && ok >= 0 && ok < nz;
    float4 v;
    if (inside) {
        const uint o = ridx(oi, ok);
        if (grp == 0u) { const float4 s = S0[pidx(oi, ok)]; v = float4(s.x, s.y, s.z, foamBuf[o]); }
        else if (grp == 1u) v = auxBuf[o];
        else v = float4(bedBuf[o], presBuf[o], wetBuf[o], 0.0);
    } else {
        const float wx = sim.grid.z + (float(i) + 0.5) * sim.grid.x;
        const float wz = sim.grid.w + (float(k) + 0.5) * sim.grid.x;
        const float bed = sample_bed(wx, wz);
        const float hh = max(0.0, sim.phys.y - bed);
        if (grp == 0u) v = float4(hh, 0.0, 0.0, 0.0);
        else if (grp == 1u) v = float4(0.0, 0.0, hh + bed, 0.0);
        else v = float4(bed, 0.0, hh >= gdry() ? 1.0 : 0.0, 0.0);
    }
    scratch[r] = v;
}
