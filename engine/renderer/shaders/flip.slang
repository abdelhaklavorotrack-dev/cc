// NOVA Local FLIP — GPU MAC-Grid Compute Solver (WP4 — Hero Splashes & Impacts)
//
// Mirrors nova::physics::FlipSim (physics/src/flip.cpp) for real-time GPU execution (<= 4 ms active,
// 0 ms when idle). Uses fixed-point atomic P2G accumulation, Jacobi pressure projection (ping-pong
// p0 <-> p1), trilinear FLIP/PIC (0.97) G2P transfer, and RK2 midpoint advection.
//
// Dispatch order per substep:
//   1. flipClearGridCS
//   2. flipP2gCS
//   3. flipGridForceCS
//   4. flipDivergenceCS
//   5. N x flipPressureJacobiCS (alternating pc.stage = 0, 1)
//   6. flipApplyPressureCS
//   7. flipG2pAdvectCS

static const uint kCellAir   = 0u;
static const uint kCellFluid = 1u;
static const uint kCellSolid = 2u;

static const float kFixedScale = 16384.0;
static const float kInvFixedScale = 1.0 / 16384.0;

struct FlipSimParams {           // std140, 80 bytes
    float4 origin_dx;            // xyz = domain origin (m), w = cell_size dx (m)
    float4 phys;                 // x = gravity, y = density, z = flip_ratio, w = dt (substep)
    uint4  dims;                 // x = nx, y = ny, z = nz, w = particle_count
    uint4  flags;                // x = open_top, y = open_sides, z = solid_count, w = unused
    float4 sphere_solid;         // xyz = primary dynamic sphere center, w = radius (<= 0 disables)
};

struct FlipPush {                // 16 bytes
    uint stage;                  // ping-pong index for Jacobi (0: p0->p1, 1: p1->p0)
    uint count;                  // active particle or cell count
    uint pad0;
    uint pad1;
};

struct GpuFlipParticle {         // 32 bytes (2 x float4)
    float4 pos_vol;              // xyz = world position (m), w = volume (m^3)
    float4 vel_pad;              // xyz = velocity (m/s), w = unused
};

[[vk::binding(0,  0)]] ConstantBuffer<FlipSimParams>       sim;
[[vk::binding(1,  0)]] RWStructuredBuffer<GpuFlipParticle> particles;
[[vk::binding(2,  0)]] RWStructuredBuffer<int>             uFixed;    // (nx+1)*ny*nz fixed-point sum
[[vk::binding(3,  0)]] RWStructuredBuffer<int>             vFixed;    // nx*(ny+1)*nz
[[vk::binding(4,  0)]] RWStructuredBuffer<int>             wFixed;    // nx*ny*(nz+1)
[[vk::binding(5,  0)]] RWStructuredBuffer<uint>            uWeight;
[[vk::binding(6,  0)]] RWStructuredBuffer<uint>            vWeight;
[[vk::binding(7,  0)]] RWStructuredBuffer<uint>            wWeight;
[[vk::binding(8,  0)]] RWStructuredBuffer<float>           uVel;
[[vk::binding(9,  0)]] RWStructuredBuffer<float>           vVel;
[[vk::binding(10, 0)]] RWStructuredBuffer<float>           wVel;
[[vk::binding(11, 0)]] RWStructuredBuffer<float>           uOld;
[[vk::binding(12, 0)]] RWStructuredBuffer<float>           vOld;
[[vk::binding(13, 0)]] RWStructuredBuffer<float>           wOld;
[[vk::binding(14, 0)]] RWStructuredBuffer<uint>            cellType;  // nx*ny*nz
[[vk::binding(15, 0)]] RWStructuredBuffer<float>           rhsBuf;    // nx*ny*nz
[[vk::binding(16, 0)]] RWStructuredBuffer<float>           p0Buf;     // nx*ny*nz
[[vk::binding(17, 0)]] RWStructuredBuffer<float>           p1Buf;     // nx*ny*nz
[[vk::push_constant]]  ConstantBuffer<FlipPush>            pc;

uint cidx(uint i, uint j, uint k) { return (k * sim.dims.y + j) * sim.dims.x + i; }
uint uidx(uint i, uint j, uint k) { return (k * sim.dims.y + j) * (sim.dims.x + 1u) + i; }
uint vidx(uint i, uint j, uint k) { return (k * (sim.dims.y + 1u) + j) * sim.dims.x + i; }
uint widx(uint i, uint j, uint k) { return (k * sim.dims.y + j) * sim.dims.x + i; }

float sample_mac_u(float3 g) {
    const uint sx = sim.dims.x + 1u, sy = sim.dims.y, sz = sim.dims.z;
    const float gx = clamp(g.x, 0.0, float(sx - 1u) - 1e-4);
    const float gy = clamp(g.y - 0.5, 0.0, float(sy - 1u) - 1e-4);
    const float gz = clamp(g.z - 0.5, 0.0, float(sz - 1u) - 1e-4);
    const uint i0 = uint(gx), j0 = uint(gy), k0 = uint(gz);
    const uint i1 = min(i0 + 1u, sx - 1u), j1 = min(j0 + 1u, sy - 1u), k1 = min(k0 + 1u, sz - 1u);
    const float fx = gx - float(i0), fy = gy - float(j0), fz = gz - float(k0);
    const float c00 = lerp(uVel[uidx(i0, j0, k0)], uVel[uidx(i1, j0, k0)], fx);
    const float c10 = lerp(uVel[uidx(i0, j1, k0)], uVel[uidx(i1, j1, k0)], fx);
    const float c01 = lerp(uVel[uidx(i0, j0, k1)], uVel[uidx(i1, j0, k1)], fx);
    const float c11 = lerp(uVel[uidx(i0, j1, k1)], uVel[uidx(i1, j1, k1)], fx);
    return lerp(lerp(c00, c10, fy), lerp(c01, c11, fy), fz);
}

float sample_mac_v(float3 g) {
    const uint sx = sim.dims.x, sy = sim.dims.y + 1u, sz = sim.dims.z;
    const float gx = clamp(g.x - 0.5, 0.0, float(sx - 1u) - 1e-4);
    const float gy = clamp(g.y, 0.0, float(sy - 1u) - 1e-4);
    const float gz = clamp(g.z - 0.5, 0.0, float(sz - 1u) - 1e-4);
    const uint i0 = uint(gx), j0 = uint(gy), k0 = uint(gz);
    const uint i1 = min(i0 + 1u, sx - 1u), j1 = min(j0 + 1u, sy - 1u), k1 = min(k0 + 1u, sz - 1u);
    const float fx = gx - float(i0), fy = gy - float(j0), fz = gz - float(k0);
    const float c00 = lerp(vVel[vidx(i0, j0, k0)], vVel[vidx(i1, j0, k0)], fx);
    const float c10 = lerp(vVel[vidx(i0, j1, k0)], vVel[vidx(i1, j1, k0)], fx);
    const float c01 = lerp(vVel[vidx(i0, j0, k1)], vVel[vidx(i1, j0, k1)], fx);
    const float c11 = lerp(vVel[vidx(i0, j1, k1)], vVel[vidx(i1, j1, k1)], fx);
    return lerp(lerp(c00, c10, fy), lerp(c01, c11, fy), fz);
}

float sample_mac_w(float3 g) {
    const uint sx = sim.dims.x, sy = sim.dims.y, sz = sim.dims.z + 1u;
    const float gx = clamp(g.x - 0.5, 0.0, float(sx - 1u) - 1e-4);
    const float gy = clamp(g.y - 0.5, 0.0, float(sy - 1u) - 1e-4);
    const float gz = clamp(g.z, 0.0, float(sz - 1u) - 1e-4);
    const uint i0 = uint(gx), j0 = uint(gy), k0 = uint(gz);
    const uint i1 = min(i0 + 1u, sx - 1u), j1 = min(j0 + 1u, sy - 1u), k1 = min(k0 + 1u, sz - 1u);
    const float fx = gx - float(i0), fy = gy - float(j0), fz = gz - float(k0);
    const float c00 = lerp(wVel[widx(i0, j0, k0)], wVel[widx(i1, j0, k0)], fx);
    const float c10 = lerp(wVel[widx(i0, j1, k0)], wVel[widx(i1, j1, k0)], fx);
    const float c01 = lerp(wVel[widx(i0, j0, k1)], wVel[widx(i1, j0, k1)], fx);
    const float c11 = lerp(wVel[widx(i0, j1, k1)], wVel[widx(i1, j1, k1)], fx);
    return lerp(lerp(c00, c10, fy), lerp(c01, c11, fy), fz);
}

float sample_mac_du(float3 g) {
    const uint sx = sim.dims.x + 1u, sy = sim.dims.y, sz = sim.dims.z;
    const float gx = clamp(g.x, 0.0, float(sx - 1u) - 1e-4);
    const float gy = clamp(g.y - 0.5, 0.0, float(sy - 1u) - 1e-4);
    const float gz = clamp(g.z - 0.5, 0.0, float(sz - 1u) - 1e-4);
    const uint i0 = uint(gx), j0 = uint(gy), k0 = uint(gz);
    const uint i1 = min(i0 + 1u, sx - 1u), j1 = min(j0 + 1u, sy - 1u), k1 = min(k0 + 1u, sz - 1u);
    const float fx = gx - float(i0), fy = gy - float(j0), fz = gz - float(k0);
    const float c00 = lerp(uVel[uidx(i0, j0, k0)] - uOld[uidx(i0, j0, k0)], uVel[uidx(i1, j0, k0)] - uOld[uidx(i1, j0, k0)], fx);
    const float c10 = lerp(uVel[uidx(i0, j1, k0)] - uOld[uidx(i0, j1, k0)], uVel[uidx(i1, j1, k0)] - uOld[uidx(i1, j1, k0)], fx);
    const float c01 = lerp(uVel[uidx(i0, j0, k1)] - uOld[uidx(i0, j0, k1)], uVel[uidx(i1, j0, k1)] - uOld[uidx(i1, j0, k1)], fx);
    const float c11 = lerp(uVel[uidx(i0, j1, k1)] - uOld[uidx(i0, j1, k1)], uVel[uidx(i1, j1, k1)] - uOld[uidx(i1, j1, k1)], fx);
    return lerp(lerp(c00, c10, fy), lerp(c01, c11, fy), fz);
}

float sample_mac_dv(float3 g) {
    const uint sx = sim.dims.x, sy = sim.dims.y + 1u, sz = sim.dims.z;
    const float gx = clamp(g.x - 0.5, 0.0, float(sx - 1u) - 1e-4);
    const float gy = clamp(g.y, 0.0, float(sy - 1u) - 1e-4);
    const float gz = clamp(g.z - 0.5, 0.0, float(sz - 1u) - 1e-4);
    const uint i0 = uint(gx), j0 = uint(gy), k0 = uint(gz);
    const uint i1 = min(i0 + 1u, sx - 1u), j1 = min(j0 + 1u, sy - 1u), k1 = min(k0 + 1u, sz - 1u);
    const float fx = gx - float(i0), fy = gy - float(j0), fz = gz - float(k0);
    const float c00 = lerp(vVel[vidx(i0, j0, k0)] - vOld[vidx(i0, j0, k0)], vVel[vidx(i1, j0, k0)] - vOld[vidx(i1, j0, k0)], fx);
    const float c10 = lerp(vVel[vidx(i0, j1, k0)] - vOld[vidx(i0, j1, k0)], vVel[vidx(i1, j1, k0)] - vOld[vidx(i1, j1, k0)], fx);
    const float c01 = lerp(vVel[vidx(i0, j0, k1)] - vOld[vidx(i0, j0, k1)], vVel[vidx(i1, j0, k1)] - vOld[vidx(i1, j0, k1)], fx);
    const float c11 = lerp(vVel[vidx(i0, j1, k1)] - vOld[vidx(i0, j1, k1)], vVel[vidx(i1, j1, k1)] - vOld[vidx(i1, j1, k1)], fx);
    return lerp(lerp(c00, c10, fy), lerp(c01, c11, fy), fz);
}

float sample_mac_dw(float3 g) {
    const uint sx = sim.dims.x, sy = sim.dims.y, sz = sim.dims.z + 1u;
    const float gx = clamp(g.x - 0.5, 0.0, float(sx - 1u) - 1e-4);
    const float gy = clamp(g.y - 0.5, 0.0, float(sy - 1u) - 1e-4);
    const float gz = clamp(g.z, 0.0, float(sz - 1u) - 1e-4);
    const uint i0 = uint(gx), j0 = uint(gy), k0 = uint(gz);
    const uint i1 = min(i0 + 1u, sx - 1u), j1 = min(j0 + 1u, sy - 1u), k1 = min(k0 + 1u, sz - 1u);
    const float fx = gx - float(i0), fy = gy - float(j0), fz = gz - float(k0);
    const float c00 = lerp(wVel[widx(i0, j0, k0)] - wOld[widx(i0, j0, k0)], wVel[widx(i1, j0, k0)] - wOld[widx(i1, j0, k0)], fx);
    const float c10 = lerp(wVel[widx(i0, j1, k0)] - wOld[widx(i0, j1, k0)], wVel[widx(i1, j1, k0)] - wOld[widx(i1, j1, k0)], fx);
    const float c01 = lerp(wVel[widx(i0, j0, k1)] - wOld[widx(i0, j0, k1)], wVel[widx(i1, j0, k1)] - wOld[widx(i1, j0, k1)], fx);
    const float c11 = lerp(wVel[widx(i0, j1, k1)] - wOld[widx(i0, j1, k1)], wVel[widx(i1, j1, k1)] - wOld[widx(i1, j1, k1)], fx);
    return lerp(lerp(c00, c10, fy), lerp(c01, c11, fy), fz);
}

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(4, 4, 4)]
void flipClearGridCS(uint3 id : SV_DispatchThreadID) {
    const uint nx = sim.dims.x, ny = sim.dims.y, nz = sim.dims.z;
    if (id.x < nx && id.y < ny && id.z < nz) {
        const uint c = cidx(id.x, id.y, id.z);
        float3 wc = sim.origin_dx.xyz + (float3(id) + 0.5) * sim.origin_dx.w;
        const bool in_sphere = (sim.sphere_solid.w > 0.0) && (length(wc - sim.sphere_solid.xyz) <= sim.sphere_solid.w);
        cellType[c] = in_sphere ? kCellSolid : kCellAir;
        rhsBuf[c] = 0.0;
        p0Buf[c] = 0.0;
        p1Buf[c] = 0.0;
    }
    if (id.x <= nx && id.y < ny && id.z < nz) {
        const uint u = uidx(id.x, id.y, id.z);
        uFixed[u] = 0; uWeight[u] = 0u; uVel[u] = 0.0; uOld[u] = 0.0;
    }
    if (id.x < nx && id.y <= ny && id.z < nz) {
        const uint v = vidx(id.x, id.y, id.z);
        vFixed[v] = 0; vWeight[v] = 0u; vVel[v] = 0.0; vOld[v] = 0.0;
    }
    if (id.x < nx && id.y < ny && id.z <= nz) {
        const uint w = widx(id.x, id.y, id.z);
        wFixed[w] = 0; wWeight[w] = 0u; wVel[w] = 0.0; wOld[w] = 0.0;
    }
}

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(64, 1, 1)]
void flipP2gCS(uint3 id : SV_DispatchThreadID) {
    const uint pid = id.x;
    if (pid >= sim.dims.w) return;
    const GpuFlipParticle p = particles[pid];
    const float inv_dx = 1.0 / max(sim.origin_dx.w, 1e-4);
    const float3 g = (p.pos_vol.xyz - sim.origin_dx.xyz) * inv_dx;

    const uint nx = sim.dims.x, ny = sim.dims.y, nz = sim.dims.z;
    const uint ci = uint(clamp(floor(g.x), 0.0, float(nx - 1u)));
    const uint cj = uint(clamp(floor(g.y), 0.0, float(ny - 1u)));
    const uint ck = uint(clamp(floor(g.z), 0.0, float(nz - 1u)));
    const uint c = cidx(ci, cj, ck);
    if (cellType[c] != kCellSolid) cellType[c] = kCellFluid;

    // Nearest-cell 2-face splat per axis using fixed-point atomics (fast, deterministic)
    const uint ui = uint(clamp(round(g.x), 0.0, float(nx)));
    const uint vj = uint(clamp(round(g.y), 0.0, float(ny)));
    const uint wk = uint(clamp(round(g.z), 0.0, float(nz)));
    int dummy_i; uint dummy_u;
    InterlockedAdd(uFixed[uidx(ui, cj, ck)], int(round(p.vel_pad.x * kFixedScale)), dummy_i);
    InterlockedAdd(uWeight[uidx(ui, cj, ck)], 1u, dummy_u);
    InterlockedAdd(vFixed[vidx(ci, vj, ck)], int(round(p.vel_pad.y * kFixedScale)), dummy_i);
    InterlockedAdd(vWeight[vidx(ci, vj, ck)], 1u, dummy_u);
    InterlockedAdd(wFixed[widx(ci, cj, wk)], int(round(p.vel_pad.z * kFixedScale)), dummy_i);
    InterlockedAdd(wWeight[widx(ci, cj, wk)], 1u, dummy_u);
}

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(4, 4, 4)]
void flipGridForceCS(uint3 id : SV_DispatchThreadID) {
    const uint nx = sim.dims.x, ny = sim.dims.y, nz = sim.dims.z;
    const float dt = sim.phys.w;
    if (id.x <= nx && id.y < ny && id.z < nz) {
        const uint u = uidx(id.x, id.y, id.z);
        float val = (uWeight[u] > 0u) ? (float(uFixed[u]) * kInvFixedScale / float(uWeight[u])) : 0.0;
        uOld[u] = val;
        if (sim.flags.y == 0u && (id.x == 0u || id.x == nx)) val = 0.0;
        uVel[u] = val;
    }
    if (id.x < nx && id.y <= ny && id.z < nz) {
        const uint v = vidx(id.x, id.y, id.z);
        float val = (vWeight[v] > 0u) ? (float(vFixed[v]) * kInvFixedScale / float(vWeight[v])) : 0.0;
        vOld[v] = val;
        const bool flo = (id.y > 0u) && (cellType[cidx(id.x, id.y - 1u, id.z)] == kCellFluid);
        const bool fhi = (id.y < ny) && (cellType[cidx(id.x, id.y, id.z)] == kCellFluid);
        if (flo || fhi) val -= sim.phys.x * dt;
        if (id.y == 0u || (sim.flags.x == 0u && id.y == ny)) val = 0.0;
        vVel[v] = val;
    }
    if (id.x < nx && id.y < ny && id.z <= nz) {
        const uint w = widx(id.x, id.y, id.z);
        float val = (wWeight[w] > 0u) ? (float(wFixed[w]) * kInvFixedScale / float(wWeight[w])) : 0.0;
        wOld[w] = val;
        if (sim.flags.y == 0u && (id.z == 0u || id.z == nz)) val = 0.0;
        wVel[w] = val;
    }
}

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(4, 4, 4)]
void flipDivergenceCS(uint3 id : SV_DispatchThreadID) {
    const uint nx = sim.dims.x, ny = sim.dims.y, nz = sim.dims.z;
    if (id.x >= nx || id.y >= ny || id.z >= nz) return;
    const uint c = cidx(id.x, id.y, id.z);
    if (cellType[c] != kCellFluid) {
        rhsBuf[c] = 0.0;
        return;
    }
    const float inv_dx = 1.0 / max(sim.origin_dx.w, 1e-4);
    const float div = (uVel[uidx(id.x + 1u, id.y, id.z)] - uVel[uidx(id.x, id.y, id.z)] +
                       vVel[vidx(id.x, id.y + 1u, id.z)] - vVel[vidx(id.x, id.y, id.z)] +
                       wVel[widx(id.x, id.y, id.z + 1u)] - wVel[widx(id.x, id.y, id.z)]) * inv_dx;
    rhsBuf[c] = -div;
}

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(4, 4, 4)]
void flipPressureJacobiCS(uint3 id : SV_DispatchThreadID) {
    const uint nx = sim.dims.x, ny = sim.dims.y, nz = sim.dims.z;
    if (id.x >= nx || id.y >= ny || id.z >= nz) return;
    const uint c = cidx(id.x, id.y, id.z);
    const bool read0 = (pc.stage == 0u);
    if (cellType[c] != kCellFluid) {
        if (read0) p1Buf[c] = 0.0; else p0Buf[c] = 0.0;
        return;
    }
    const float dx = sim.origin_dx.w;
    const float scale = sim.phys.w / max(sim.phys.y * dx * dx, 1e-12);
    float diag = 0.0;
    float sum_n = 0.0;

    // -X / +X
    if (id.x > 0u) {
        const uint cn = cidx(id.x - 1u, id.y, id.z);
        if (cellType[cn] != kCellSolid) { diag += 1.0; if (cellType[cn] == kCellFluid) sum_n += read0 ? p0Buf[cn] : p1Buf[cn]; }
    } else if (sim.flags.y != 0u) { diag += 1.0; }
    if (id.x + 1u < nx) {
        const uint cn = cidx(id.x + 1u, id.y, id.z);
        if (cellType[cn] != kCellSolid) { diag += 1.0; if (cellType[cn] == kCellFluid) sum_n += read0 ? p0Buf[cn] : p1Buf[cn]; }
    } else if (sim.flags.y != 0u) { diag += 1.0; }

    // -Y / +Y
    if (id.y > 0u) {
        const uint cn = cidx(id.x, id.y - 1u, id.z);
        if (cellType[cn] != kCellSolid) { diag += 1.0; if (cellType[cn] == kCellFluid) sum_n += read0 ? p0Buf[cn] : p1Buf[cn]; }
    }
    if (id.y + 1u < ny) {
        const uint cn = cidx(id.x, id.y + 1u, id.z);
        if (cellType[cn] != kCellSolid) { diag += 1.0; if (cellType[cn] == kCellFluid) sum_n += read0 ? p0Buf[cn] : p1Buf[cn]; }
    } else if (sim.flags.x != 0u) { diag += 1.0; }

    // -Z / +Z
    if (id.z > 0u) {
        const uint cn = cidx(id.x, id.y, id.z - 1u);
        if (cellType[cn] != kCellSolid) { diag += 1.0; if (cellType[cn] == kCellFluid) sum_n += read0 ? p0Buf[cn] : p1Buf[cn]; }
    } else if (sim.flags.y != 0u) { diag += 1.0; }
    if (id.z + 1u < nz) {
        const uint cn = cidx(id.x, id.y, id.z + 1u);
        if (cellType[cn] != kCellSolid) { diag += 1.0; if (cellType[cn] == kCellFluid) sum_n += read0 ? p0Buf[cn] : p1Buf[cn]; }
    } else if (sim.flags.y != 0u) { diag += 1.0; }

    const float p_new = (diag > 0.0) ? ((rhsBuf[c] / scale + sum_n) / diag) : 0.0;
    if (read0) p1Buf[c] = p_new; else p0Buf[c] = p_new;
}

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(4, 4, 4)]
void flipApplyPressureCS(uint3 id : SV_DispatchThreadID) {
    const uint nx = sim.dims.x, ny = sim.dims.y, nz = sim.dims.z;
    const float grad_s = sim.phys.w / max(sim.phys.y * sim.origin_dx.w, 1e-8);
    const bool use0 = (pc.stage == 0u);

    if (id.x > 0u && id.x < nx && id.y < ny && id.z < nz) {
        const uint clo = cidx(id.x - 1u, id.y, id.z), chi = cidx(id.x, id.y, id.z);
        if (cellType[clo] != kCellSolid && cellType[chi] != kCellSolid &&
            (cellType[clo] == kCellFluid || cellType[chi] == kCellFluid)) {
            const float plo = use0 ? p0Buf[clo] : p1Buf[clo];
            const float phi = use0 ? p0Buf[chi] : p1Buf[chi];
            uVel[uidx(id.x, id.y, id.z)] -= grad_s * (phi - plo);
        }
    }
    if (id.x < nx && id.y > 0u && id.y < ny && id.z < nz) {
        const uint clo = cidx(id.x, id.y - 1u, id.z), chi = cidx(id.x, id.y, id.z);
        if (cellType[clo] != kCellSolid && cellType[chi] != kCellSolid &&
            (cellType[clo] == kCellFluid || cellType[chi] == kCellFluid)) {
            const float plo = use0 ? p0Buf[clo] : p1Buf[clo];
            const float phi = use0 ? p0Buf[chi] : p1Buf[chi];
            vVel[vidx(id.x, id.y, id.z)] -= grad_s * (phi - plo);
        }
    }
    if (id.x < nx && id.y < ny && id.z > 0u && id.z < nz) {
        const uint clo = cidx(id.x, id.y, id.z - 1u), chi = cidx(id.x, id.y, id.z);
        if (cellType[clo] != kCellSolid && cellType[chi] != kCellSolid &&
            (cellType[clo] == kCellFluid || cellType[chi] == kCellFluid)) {
            const float plo = use0 ? p0Buf[clo] : p1Buf[clo];
            const float phi = use0 ? p0Buf[chi] : p1Buf[chi];
            wVel[widx(id.x, id.y, id.z)] -= grad_s * (phi - plo);
        }
    }
}

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(64, 1, 1)]
void flipG2pAdvectCS(uint3 id : SV_DispatchThreadID) {
    const uint pid = id.x;
    if (pid >= sim.dims.w) return;
    GpuFlipParticle p = particles[pid];
    const float dx = sim.origin_dx.w;
    const float inv_dx = 1.0 / max(dx, 1e-4);
    const float dt = sim.phys.w;
    const float alpha = saturate(sim.phys.z);

    const float3 g = (p.pos_vol.xyz - sim.origin_dx.xyz) * inv_dx;
    const float3 v_pic = float3(sample_mac_u(g), sample_mac_v(g), sample_mac_w(g));
    const float3 dv = float3(sample_mac_du(g), sample_mac_dv(g), sample_mac_dw(g));
    p.vel_pad.xyz = lerp(v_pic, p.vel_pad.xyz + dv, alpha);

    // RK2 midpoint advection
    const float3 mid = p.pos_vol.xyz + 0.5 * dt * v_pic;
    const float3 gm = (mid - sim.origin_dx.xyz) * inv_dx;
    const float3 v_mid = float3(sample_mac_u(gm), sample_mac_v(gm), sample_mac_w(gm));
    p.pos_vol.xyz += dt * v_mid;

    const float eps = 1e-3 * dx;
    const float3 lo = sim.origin_dx.xyz + eps;
    const float3 hi = sim.origin_dx.xyz + float3(sim.dims.xyz) * dx - eps;
    p.pos_vol.xyz = clamp(p.pos_vol.xyz, lo, hi);

    // Push out of primary solid sphere if active
    if (sim.sphere_solid.w > 0.0) {
        const float3 d = p.pos_vol.xyz - sim.sphere_solid.xyz;
        const float dist = length(d);
        if (dist < sim.sphere_solid.w) {
            const float3 n = (dist > 1e-5) ? (d / dist) : float3(0.0, 1.0, 0.0);
            p.pos_vol.xyz = clamp(sim.sphere_solid.xyz + n * (sim.sphere_solid.w + eps), lo, hi);
            const float vn = dot(p.vel_pad.xyz, n);
            if (vn < 0.0) p.vel_pad.xyz -= vn * n;
        }
    }
    particles[pid] = p;
}
