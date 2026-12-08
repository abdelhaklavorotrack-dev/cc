// NOVA Ocean — GPU time evolution of the spectral (Tessendorf) ocean. Standalone compute module.
//
// The CPU (nova::physics::OceanSimulation) owns the spectrum: it uploads h0(k) and omega(k) once
// per parameter change. These kernels only evolve it in time, run the inverse FFTs, assemble the
// displacement / slope / Jacobian fields and accumulate foam, with exactly the conventions of
// physics/src/ocean.cpp so the rendered surface equals what buoyancy queries see.
//
// Conventions (must match OceanSimulation::update):
//   h~(k,t) = h0(k) e^{-i w t} + conj(h0(-k)) e^{+i w t}   (partner texel (N-x, N-z); zero on x==0 or z==0)
//   texel (x, z) holds k = 2 pi (x - N/2, z - N/2) / L; fields are row-major [z][x].
//   D = lambda IFFT(i k/|k| h~)   (x' = x + D, compresses crests)
//   J = (1 + Dxx)(1 + Dzz) - Dxz^2, with Dxx = -lambda IFFT(kx^2/|k| h~) etc.
//   inverse FFT: x[n] = sum X[k] e^{+2 pi i k n / N}, no 1/N.
// Because the spectrum is stored centred (k = 0 at texel N/2) the plain IFFT over texel index I
// yields (-1)^x * (-1)^z * the true field; oceanAssembleCS applies that sign.
//
// Real fields are packed two per complex IFFT (z = a + i b; valid because every spectrum is
// Hermitian). Spectrum layers per cascade c (layer = 4*c + slot):
//   slot 0: a = h        b = Dx
//   slot 1: a = Dz       b = dh/dx
//   slot 2: a = dh/dz    b = dDx/dx
//   slot 3: a = dDz/dz   b = dDx/dz
//
// Dispatch plan (host, per frame): Evolve -> Fft(rows) -> Fft(cols) -> Assemble. Barrier between each.
// Foam is accumulated in place (each texel read+written by the same thread), no ping-pong.

static const float kPi = 3.14159265358979323846;
static const uint kCascades = 3;
static const uint kSpectrumLayers = 12;

struct OceanSimParams {          // std140, 64 bytes
    float4 patch_size;           // xyz patch size (m) per cascade
    float4 times;                // x time (s), y dt (s), z choppiness lambda, w unused
    float4 foam;                 // x threshold, y injection (1/s), z decay (1/s), w unused
    uint4 dims;                  // x resolution N, y log2(N), zw unused
};

struct OceanPush {               // 16 bytes
    uint resolution;
    uint log2n;
    uint direction;              // FFT: 0 = along x (rows), 1 = along z (columns)
    uint pad;
};

[[vk::binding(0, 0)]] ConstantBuffer<OceanSimParams> sim;
[[vk::binding(1, 0)]] [format("rg32f")]    RWTexture2DArray<float2> h0Tex;           // 3 layers
[[vk::binding(2, 0)]] [format("r32f")]     RWTexture2DArray<float>  omegaTex;        // 3 layers
[[vk::binding(3, 0)]] [format("rg32f")]    RWTexture2DArray<float2> spectrumTex;     // 12 layers
[[vk::binding(4, 0)]] [format("rgba16f")]  RWTexture2DArray<float4> displacementTex; // 3 layers: dx, dy, dz, J
[[vk::binding(5, 0)]] [format("rg16f")]    RWTexture2DArray<float2> slopeTex;        // 3 layers: dh/dx, dh/dz
[[vk::binding(6, 0)]] [format("r32f")]     RWTexture2DArray<float>  foamTex;         // 3 layers
[[vk::push_constant]] ConstantBuffer<OceanPush> pc;

float2 cmul(float2 a, float2 b) { return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
float2 cmul_i(float2 a) { return float2(-a.y, a.x); } // i * a
// a + i b
float2 pack_pair(float2 a, float2 b) { return float2(a.x - b.y, a.y + b.x); }

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(8, 8, 1)]
void oceanEvolveCS(uint3 id : SV_DispatchThreadID) {
    const uint n = pc.resolution;
    if (id.x >= n || id.y >= n || id.z >= kCascades) return;
    const int3 t = int3(id);
    const float lambda = sim.times.z;
    const float half_n = float(n >> 1);
    const float dk = 2.0 * kPi / sim.patch_size[id.z];
    const float kx = dk * (float(id.x) - half_n);
    const float kz = dk * (float(id.y) - half_n);
    const float k = sqrt(kx * kx + kz * kz);

    const float2 h = h0Tex[t];
    float2 hm = float2(0.0, 0.0);
    if (id.x > 0 && id.y > 0) {
        const float2 q = h0Tex[int3(n - id.x, n - id.y, id.z)];
        hm = float2(q.x, -q.y);
    }
    const float w = omegaTex[t];
    const float ph = w * sim.times.x;
    float sn, cs;
    sincos(ph, sn, cs);
    const float2 ht = cmul(h, float2(cs, -sn)) + cmul(hm, float2(cs, sn));

    const float2 iht = cmul_i(ht);
    const float kinv = k > 1e-12 ? 1.0 / k : 0.0;
    const float2 dx = (lambda * kx * kinv) * iht;
    const float2 dz = (lambda * kz * kinv) * iht;
    const float2 dhx = kx * iht;
    const float2 dhz = kz * iht;
    const float2 dxx = (-lambda * kx * kx * kinv) * ht;
    const float2 dzz = (-lambda * kz * kz * kinv) * ht;
    const float2 dxz = (-lambda * kx * kz * kinv) * ht;

    const uint base = id.z * 4;
    spectrumTex[int3(id.x, id.y, base + 0)] = pack_pair(ht, dx);
    spectrumTex[int3(id.x, id.y, base + 1)] = pack_pair(dz, dhx);
    spectrumTex[int3(id.x, id.y, base + 2)] = pack_pair(dhz, dxx);
    spectrumTex[int3(id.x, id.y, base + 3)] = pack_pair(dzz, dxz);
}

// ------------------------------------------------------------------------------------------------
// Inverse FFT of one line per workgroup (Stockham radix-2, N/2 butterflies per stage, N <= 512).
// Dispatch (N, 1, 12): x = line index, z = spectrum layer. In place on spectrumTex.
groupshared float2 g_fft[2][512];

// One Stockham butterfly for thread j at stage s: reads v0 = in[j], v1 = in[j + N/2], writes
// out[d] = v0 + tw v1 and out[d + 2^s] = v0 - tw v1. Shared by the GPU kernel and the CPU test entry.
void fft_butterfly(uint s, uint j, float2 v0, float2 v1, out float2 o0, out float2 o1, out uint d) {
    const uint ns = 1u << s;
    const uint r = j & (ns - 1u);
    float sn, cs;
    sincos(2.0 * kPi * float(r) / float(ns * 2u), sn, cs);
    const float2 tv = cmul(v1, float2(cs, sn));
    o0 = v0 + tv;
    o1 = v0 - tv;
    d = ((j - r) << 1) + r;
}

[shader("compute")]
[numthreads(256, 1, 1)]
void oceanFftCS(uint3 gid : SV_GroupID, uint tid : SV_GroupIndex) {
    const uint n = pc.resolution;
    const uint half_n = n >> 1;
    const uint line = gid.x;
    const int layer = int(gid.z);
    const bool cols = pc.direction != 0;
    const bool active = tid < half_n;

    if (active) {
        const uint a = tid, b = tid + half_n;
        g_fft[0][a] = spectrumTex[cols ? int3(line, a, layer) : int3(a, line, layer)];
        g_fft[0][b] = spectrumTex[cols ? int3(line, b, layer) : int3(b, line, layer)];
    }
    uint cur = 0;
    for (uint s = 0; s < pc.log2n; ++s) {
        GroupMemoryBarrierWithGroupSync();
        if (active) {
            float2 o0, o1;
            uint d;
            fft_butterfly(s, tid, g_fft[cur][tid], g_fft[cur][tid + half_n], o0, o1, d);
            g_fft[cur ^ 1][d] = o0;
            g_fft[cur ^ 1][d + (1u << s)] = o1;
        }
        cur ^= 1;
    }
    GroupMemoryBarrierWithGroupSync();
    if (active) {
        const uint a = tid, b = tid + half_n;
        spectrumTex[cols ? int3(line, a, layer) : int3(a, line, layer)] = g_fft[cur][a];
        spectrumTex[cols ? int3(line, b, layer) : int3(b, line, layer)] = g_fft[cur][b];
    }
}

#ifdef OCEAN_CPU_TEST
// Test-only: one thread per line (no groupshared / barriers, which the slang CPU targets lack).
// Runs the same fft_butterfly() as oceanFftCS. Dispatch (N, 1, 12).
[shader("compute")]
[numthreads(1, 1, 1)]
void oceanFftLineCpuCS(uint3 gid : SV_GroupID) {
    const uint n = pc.resolution;
    const uint half_n = n >> 1;
    const int layer = int(gid.z);
    const bool cols = pc.direction != 0;
    float2 buf[2][512];
    for (uint i = 0; i < n; ++i)
        buf[0][i] = spectrumTex[cols ? int3(gid.x, i, layer) : int3(i, gid.x, layer)];
    uint cur = 0;
    for (uint s = 0; s < pc.log2n; ++s) {
        for (uint j = 0; j < half_n; ++j) {
            float2 o0, o1;
            uint d;
            fft_butterfly(s, j, buf[cur][j], buf[cur][j + half_n], o0, o1, d);
            buf[cur ^ 1][d] = o0;
            buf[cur ^ 1][d + (1u << s)] = o1;
        }
        cur ^= 1;
    }
    for (uint i = 0; i < n; ++i)
        spectrumTex[cols ? int3(gid.x, i, layer) : int3(i, gid.x, layer)] = buf[cur][i];
}
#endif

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(8, 8, 1)]
void oceanAssembleCS(uint3 id : SV_DispatchThreadID) {
    const uint n = pc.resolution;
    if (id.x >= n || id.y >= n || id.z >= kCascades) return;
    const int3 t = int3(id);
    const float sgn = ((id.x + id.y) & 1u) != 0u ? -1.0 : 1.0; // centred-spectrum sign fix
    const uint base = id.z * 4;
    const float2 p0 = sgn * spectrumTex[int3(id.x, id.y, base + 0)];
    const float2 p1 = sgn * spectrumTex[int3(id.x, id.y, base + 1)];
    const float2 p2 = sgn * spectrumTex[int3(id.x, id.y, base + 2)];
    const float2 p3 = sgn * spectrumTex[int3(id.x, id.y, base + 3)];

    const float h = p0.x, dxv = p0.y, dzv = p1.x;
    const float dhx = p1.y, dhz = p2.x;
    const float dxx = p2.y, dzz = p3.x, dxz = p3.y;
    const float jac = (1.0 + dxx) * (1.0 + dzz) - dxz * dxz;

    // Fold-safe choppy trochoidal slope: gently sharpens crests (<= 1.54x) & broadens troughs
    // WITHOUT ever flipping sign or exploding when fine cascades have negative Jacobian!
    const float sx = dhx / max(1.0 + dxx, 0.65);
    const float sz = dhz / max(1.0 + dzz, 0.65);

    displacementTex[t] = float4(dxv, h, dzv, jac);
    slopeTex[t] = float2(sx, sz);

    const float dt = sim.times.y;
    if (dt > 0.0) {
        const float decay = exp(-sim.foam.z * dt);
        const float thr = max(sim.foam.x, 1e-6);
        const float inj = saturate((thr - jac) / thr);
        foamTex[t] = clamp(foamTex[t] * decay + sim.foam.y * inj * dt, 0.0, 1.0);
    }
}

// ------------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(8, 8, 1)]
void oceanFoamClearCS(uint3 id : SV_DispatchThreadID) {
    if (id.x >= pc.resolution || id.y >= pc.resolution || id.z >= kCascades) return;
    foamTex[int3(id)] = 0.0;
}
