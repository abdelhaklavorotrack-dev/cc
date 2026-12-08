// NOVA Whitewater — Phase 3 GPU Compute Solver (Ihmsen et al. 2012: Spray, Foam, Bubbles).
// Matches nova::physics::WhitewaterSim 1:1. Barrier-free per-particle step + atomic ring-buffer emit.

struct WhitewaterUniform {
    float4 phys;     // x gravity, y foam_band, z spray_drag, w bubble_buoyancy
    float4 rates;    // x bubble_drag, y foam_advect_rate, z dt, w sea_level
    float4 emit_p;   // x ta_min, y ta_max, z wc_min, w wc_max
    float4 emit_k;   // x ke_min, y ke_max, z k_ta, w k_wc
    float4 life;     // x spray_life, y foam_life, z bubble_life, w time
    uint4  dims;     // x capacity, y source_count, z frame_seed, w pad
};

struct WhitewaterGpuParticle {
    float4 pos_rad;  // xyz world position, w radius
    float4 vel_age;  // xyz velocity, w age (s)
    float4 meta;     // x lifetime, y kind (0=spray,1=foam,2=bubble), z active (0/1), w pad
};

struct WhitewaterGpuSource {
    float4 pos_ta;   // xyz position, w trapped_air
    float4 vel_wc;   // xyz velocity, w wave_crest
    float4 normal_p; // xyz normal, w pad
};

[[vk::binding(0, 0)]] ConstantBuffer<WhitewaterUniform> ww_u;
[[vk::binding(1, 0)]] RWStructuredBuffer<WhitewaterGpuParticle> ww_particles;
[[vk::binding(2, 0)]] StructuredBuffer<WhitewaterGpuSource> ww_sources;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> ww_cursor; // element 0 = atomic ring cursor

uint ww_hash(uint x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

float ww_rand01(inout uint state) {
    state = ww_hash(state);
    return float(state & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

float ww_potential(float x, float lo, float hi) {
    const float span = hi - lo;
    return span <= 1e-6 ? (x >= hi ? 1.0 : 0.0) : saturate((x - lo) / span);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void whitewaterEmitCS(uint3 tid : SV_DispatchThreadID) {
    const uint idx = tid.x;
    if (idx >= ww_u.dims.y || ww_u.dims.x == 0u || ww_u.rates.z <= 0.0) return;

    const WhitewaterGpuSource s = ww_sources[idx];
    const float ke = 0.5 * dot(s.vel_wc.xyz, s.vel_wc.xyz);
    const float i_k = ww_potential(ke, ww_u.emit_k.x, ww_u.emit_k.y);
    if (i_k <= 0.0) return;

    const float i_ta = ww_potential(s.pos_ta.w, ww_u.emit_p.x, ww_u.emit_p.y);
    const float i_wc = ww_potential(s.vel_wc.w, ww_u.emit_p.z, ww_u.emit_p.w);
    const float rate = i_k * (ww_u.emit_k.z * i_ta + ww_u.emit_k.w * i_wc);
    if (rate <= 0.0) return;

    uint rng = ww_hash(idx ^ (ww_u.dims.z * 747796405u + 2891336453u));
    const float expected = rate * ww_u.rates.z;
    const uint whole = uint(floor(expected));
    const uint count = min(whole + (ww_rand01(rng) < (expected - float(whole)) ? 1u : 0u), 16u);
    if (count == 0u) return;

    uint base_slot = 0u;
    InterlockedAdd(ww_cursor[0], count, base_slot);
    const float3 n = length(s.normal_p.xyz) > 1e-5 ? normalize(s.normal_p.xyz) : float3(0.0, 1.0, 0.0);

    for (uint k = 0u; k < count; ++k) {
        const float r1 = ww_rand01(rng) * 2.0 - 1.0;
        const float r2 = ww_rand01(rng);
        const float r3 = ww_rand01(rng) * 2.0 - 1.0;
        const bool is_bubble = (i_ta > i_wc && r2 < 0.35);
        WhitewaterGpuParticle p;
        p.pos_rad = float4(s.pos_ta.xyz + float3(r1 * 0.08, r2 * 0.06, r3 * 0.08), 0.025 + 0.045 * ww_rand01(rng));
        p.vel_age = float4(s.vel_wc.xyz + n * (0.4 + 1.2 * r2) + float3(r1 * 0.45, 0.25 * r2, r3 * 0.45), 0.0);
        const float base_life = is_bubble ? ww_u.life.z : ww_u.life.x;
        p.meta = float4(base_life * (0.7 + 0.6 * ww_rand01(rng)), is_bubble ? 2.0 : 0.0, 1.0, 0.0);
        ww_particles[(base_slot + k) % ww_u.dims.x] = p;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void whitewaterStepCS(uint3 tid : SV_DispatchThreadID) {
    const uint idx = tid.x;
    if (idx >= ww_u.dims.x || ww_u.rates.z <= 0.0) return;

    WhitewaterGpuParticle p = ww_particles[idx];
    if (p.meta.z < 0.5) return;

    const float dt = ww_u.rates.z;
    p.vel_age.w += dt;
    if (p.vel_age.w >= p.meta.x) {
        p.meta.z = 0.0;
        ww_particles[idx] = p;
        return;
    }

    const float surf_y = ww_u.rates.w;
    const float band = max(ww_u.phys.y, 1e-4);
    const float dz = p.pos_rad.y - surf_y;
    uint kind = uint(p.meta.y + 0.5);

    if (dz > band) {
        kind = 0u;
    } else if (dz < -band) {
        kind = 2u;
    } else if (kind != 1u) {
        kind = 1u;
        p.meta.x = max(p.meta.x, p.vel_age.w + ww_u.life.y * 0.5);
    }

    if (kind == 0u) {
        const float spd = length(p.vel_age.xyz);
        const float d = ww_u.phys.z * spd;
        const float3 acc = float3(-d * p.vel_age.x, -ww_u.phys.x - d * p.vel_age.y, -d * p.vel_age.z);
        p.vel_age.xyz += acc * dt;
        p.pos_rad.xyz += p.vel_age.xyz * dt;
    } else if (kind == 1u) {
        const float alpha = 1.0 - exp(-ww_u.rates.y * dt);
        p.vel_age.xz *= (1.0 - alpha);
        p.vel_age.y = 0.0;
        p.pos_rad.xz += p.vel_age.xz * dt;
        p.pos_rad.y = surf_y;
    } else {
        const float alpha = 1.0 - exp(-ww_u.rates.x * dt);
        p.vel_age.xz *= (1.0 - alpha);
        const float target_vy = ww_u.phys.w / max(ww_u.rates.x, 0.1);
        p.vel_age.y += (target_vy - p.vel_age.y) * alpha;
        p.pos_rad.xyz += p.vel_age.xyz * dt;
        if (p.pos_rad.y >= surf_y - band) {
            p.pos_rad.y = surf_y;
            kind = 1u;
            p.meta.x = max(p.meta.x, p.vel_age.w + ww_u.life.y);
        }
    }

    p.meta.y = float(kind);
    ww_particles[idx] = p;
}
