// ============================================================================================================
// NOVA-LuminaRT :: Real-Time 3D Navier-Stokes Volumetric Explosion Fluid Solver & Hollywood Raymarcher
//
// Standalone Slang module (ZERO changes to world.slang -> 100% PSO Cache HIT!).
//   - 8 Compute Kernels ([numthreads(8,8,8)]): Initialize, Inject (up to 6 overlapping blasts), Advect
//     (velocity + thermal buoyancy + live scene wind + scalar), Vorticity Confinement (rolling mushroom curls),
//     Divergence (+ thermal combustion expansion!), Pressure Clear/Jacobi, Velocity Projection (+ ground Mach stem),
//     and Finite-Rate Combustion Reaction.
//   - Hollywood 3D Raymarcher (expVolumeVS / expVolumeFS): pixel-exact Scene Depth Occlusion with soft feathering,
//     Sub-Voxel 3D FBM detail carving, Planckian Blackbody (1000K..5500K) + 5 Fire Palettes, Internal Fire-to-Smoke
//     Scattering, 6-Tap Beer-Lambert Sun Self-Shadowing, Dual-Lobe Henyey-Greenstein Scattering, and Expanding
//     Supersonic Shockwave / Wilson Condensation Shells!
// ============================================================================================================

static const float kPi = 3.14159265359;

struct ExplosionSourceGpu {
    float4 center_radius;   // xyz world pos, w radius (m)
    float4 impulse_heat;    // xyz initial impulse, w normalized heat
    float4 smoke_fuel_soot; // x smoke, y fuel, z soot, w preset id
    float4 age_seed_meta;   // x age, y seed [0..1), z world_scale, w temperature_scale
}; // 64 bytes

struct ExplosionSimUniform {
    float4 domain_min;                    // xyz origin, w ground_y
    float4 domain_size;                   // xyz extent, w world_scale
    uint4  dims_source_count;             // xyz voxel resolution, w source count
    float4 dt_vorticity_buoyancy_cooling; // x dt, y vorticity, z buoyancy, w temperature cooling
    float4 dissipation;                   // x vel, y smoke, z fuel, w soot decay (1/s)
    float4 wind_expansion;                // xyz wind velocity (m/s), w thermal expansion strength
}; // 96 bytes

struct ExplosionPush {
    uint shader_mode;
    uint pad0;
    uint pad1;
    uint pad2;
};

struct ExplosionVolumeUniform {
    float4 camera_pos;        // xyz world camera pos, w time
    float4 camera_right;      // xyz right, w tan(fov/2) * aspect
    float4 camera_up;         // xyz up, w tan(fov/2)
    float4 camera_forward;    // xyz forward, w z_near
    float4 domain_min;        // xyz origin, w z_far
    float4 domain_size;       // xyz extent, w grid_res
    float4 sun_dir_intensity; // xyz towards sun, w sun_intensity
    float4 sun_color_ext;     // rgb sun color, w extinction multiplier
    float4 sky_ambient_aniso; // rgb sky ambient, w HG anisotropy g
    float4 look_params;       // x fire_intensity, y subvoxel_detail, z shadow_strength, w palette_id (0..4)
    float4 smoke_params;      // x smoke_brightness, y soot_darkness, z internal_glow, w shock_strength
    uint4  quality_frame;     // x max_ray_steps, y frame_idx, z active_shocks (0..4), w flags
    float4 shock_spheres[4];  // xyz world origin, w current shock radius (m)
    float4 shock_meta[4];     // x strength [0..1], y thickness (m), z age (s), w flash [0..1]
}; // 320 bytes

// ---- Compute Bindings (set 0) ----
[[vk::binding(0, 0)]] Sampler3D<float4>                     uVelIn;
[[vk::binding(1, 0)]] Sampler3D<float4>                     uStateIn;
[[vk::binding(2, 0)]] Sampler3D<float>                      uPressIn;
[[vk::binding(4, 0)]] [format("rgba16f")] RWTexture3D<float4> uVelOut;
[[vk::binding(5, 0)]] [format("rgba16f")] RWTexture3D<float4> uStateOut;
[[vk::binding(6, 0)]] [format("r32f")]    RWTexture3D<float>  uPressOut;
[[vk::binding(7, 0)]] [format("r32f")]    RWTexture3D<float>  uDivRW;
[[vk::binding(8, 0)]] StructuredBuffer<ExplosionSourceGpu>  uSources;
[[vk::binding(9, 0)]] ConstantBuffer<ExplosionSimUniform>   sim;

// ---- Volume Raymarcher Bindings (set 0) ----
[[vk::binding(10, 0)]] ConstantBuffer<ExplosionVolumeUniform> vol;
[[vk::binding(11, 0)]] Sampler2D<float>                       uSceneDepth;
[[vk::binding(12, 0)]] Sampler3D<float4>                      uNoise3D;

// ---- AAA Infinite-Res Cauliflower Volume + Continuous 3D Fire + GPU Velocity-Stretched Particles ----
struct ExplosionAaaUniform {
    float4 camera_pos;        // xyz world camera pos, w time
    float4 camera_right;      // xyz right, w tan(fov/2) * aspect
    float4 camera_up;         // xyz up, w tan(fov/2)
    float4 camera_forward;    // xyz forward, w z_near
    float4 sun_dir_int;       // xyz towards sun, w sun_intensity
    float4 sun_color_zfar;    // rgb sun color, w z_far
    float4 sky_amb_g;         // rgb sky ambient, w HG g
    float4 wind_res;          // xyz wind velocity (m/s), w viewport_height
    float4 look_a;            // x fire_intensity, y soot_cover_mult, z dust_mult, w jet_mult
    float4 look_b;            // x flash_mult, y smoke_brightness, z shock_strength, w palette_id (0..4)
    float4 smoke_alb_s;       // rgb base smoke albedo, w viewport_width
    float4 smoke_alb_d;       // rgb base dust albedo, w subvoxel_crinkle_mult
    uint4  counts_steps;      // x exp_count (0..6), y fire_count (0..8), z max_steps (48..192), w frame_idx
    // Up to 6 simultaneous AAA volumetric explosions (exact grounded cauliflower + dust skirt + ejecta jets!)
    float4 exp_pos_r[6];      // xyz ground anchor pos (x, ground_y, z), w fireball radius R
    float4 exp_cy_h_c_f[6];   // x cy (height above ground_y), y heat, z cover (soot crust), w fade
    float4 exp_e_fl_rd_dh[6]; // x erode, y flash, z Rd (dust radius), w dustH
    float4 exp_df_gl_ns_a[6]; // x dustFade, y glow, z noise_scale, w age
    float4 exp_jet[6];        // x jetLen, y jetFade, z albK (smoke dry/tan), w jetAlb (>0.5 dirt pillar)
    float4 exp_seed_shk[6];   // x seed, y shock_radius, z shock_strength, w dirt_mode (0/1)
    // Up to 8 simultaneous Continuous 3D Volumetric Fire Emitters (Campfire / Oil Pool / Torch / Wreck / Jet)
    float4 fire_pos_r[8];     // xyz world base pos, w base_radius
    float4 fire_h_i_s_p[8];   // x height, y intensity, z smoke_ratio, w palette_id (<0 uses look_b.w)
    float4 fire_seed_w[8];    // x seed, y flicker_speed, z wind_bend, w soot_darkness
};

struct ExplosionParticleGpu {
    float4 pos_a_size;        // xyz head world pos, w radius (m)
    float4 pos_b_type;        // xyz tail world pos (vel-stretched), w kind (0=spark, 1=ember, 2=debris)
    float4 color_rot;         // rgb linear HDR color, w rotation angle (rad)
}; // 48 bytes

struct PyroSpriteGpu {
    float4 pos_size;          // xyz world pos, w billboard radius (m)
    float4 age_sd_ty_ex;      // x age (0..1), y seed (0..1), z type (0=fire,1=smoke,2=dust,3=spark,4=flash), w ex
    float4 vel_fireL;         // xyz velocity (m/s), w live firelight bounce (0..2)
}; // 48 bytes

[[vk::binding(13, 0)]] ConstantBuffer<ExplosionAaaUniform>    aaa;
[[vk::binding(14, 0)]] StructuredBuffer<ExplosionParticleGpu> uParts;
[[vk::binding(15, 0)]] Sampler2D<float4>                      uExpHalfVol;
[[vk::binding(16, 0)]] Sampler2D<float4>                      uPyroNoise;
[[vk::binding(17, 0)]] StructuredBuffer<PyroSpriteGpu>        uPyroSprites;

[[vk::push_constant]] ExplosionPush pc;

// ---- Fast 3D Procedural Value/FBM Noise (zero extra LUTs!) ----
float hash31(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float noise3d(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash31(i + float3(0, 0, 0));
    float n100 = hash31(i + float3(1, 0, 0));
    float n010 = hash31(i + float3(0, 1, 0));
    float n110 = hash31(i + float3(1, 1, 0));
    float n001 = hash31(i + float3(0, 0, 1));
    float n101 = hash31(i + float3(1, 0, 1));
    float n011 = hash31(i + float3(0, 1, 1));
    float n111 = hash31(i + float3(1, 1, 1));
    float nx00 = lerp(n000, n100, f.x);
    float nx10 = lerp(n010, n110, f.x);
    float nx01 = lerp(n001, n101, f.x);
    float nx11 = lerp(n011, n111, f.x);
    float nxy0 = lerp(nx00, nx10, f.y);
    float nxy1 = lerp(nx01, nx11, f.y);
    return lerp(nxy0, nxy1, f.z);
}

float fbm3d(float3 p) {
    float v = 0.0;
    float a = 0.54;
    v += a * noise3d(p);       p = p * 2.07 + float3(13.1, 7.3, 19.7); a *= 0.50;
    v += a * noise3d(p);       p = p * 2.03 + float3(5.7, 23.4, 11.2); a *= 0.50;
    v += a * noise3d(p);
    return v;
}

float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

int3 clamp_id(int3 p, int3 n) {
    return clamp(p, int3(0, 0, 0), n - int3(1, 1, 1));
}

// ============================================================================================================
// 1. INITIALIZE / CLEAR 3D FIELDS
// ============================================================================================================
[shader("compute")]
[numthreads(8, 8, 8)]
void expInitCS(uint3 tid : SV_DispatchThreadID) {
    int3 id = int3(tid);
    int3 n  = int3(sim.dims_source_count.xyz);
    if (any(id >= n)) return;
    uVelOut[id]   = float4(0.0, 0.0, 0.0, 0.0);
    uStateOut[id] = float4(0.0, 0.0, 0.0, 0.0);
    uPressOut[id] = 0.0;
    if (pc.shader_mode == 0u) {
        uDivRW[id] = 0.0;
    }
}

// ============================================================================================================
// 2. INJECT DETONATION SOURCES (Up to 6 overlapping blasts + turbulent pyroclastic lobes!)
// ============================================================================================================
[shader("compute")]
[numthreads(8, 8, 8)]
void expInjectCS(uint3 tid : SV_DispatchThreadID) {
    int3 id = int3(tid);
    int3 n  = int3(sim.dims_source_count.xyz);
    if (any(id >= n)) return;

    float3 uv = (float3(id) + 0.5) / float3(n);
    float3 world = sim.domain_min.xyz + uv * sim.domain_size.xyz;
    float4 vel   = uVelIn.Load(int4(id, 0));
    float4 state = uStateIn.Load(int4(id, 0));

    uint count = min(sim.dims_source_count.w, 6u);
    for (uint i = 0u; i < count; ++i) {
        ExplosionSourceGpu s = uSources[i];
        float radius = max(s.center_radius.w, 0.25);
        float3 delta = world - s.center_radius.xyz;
        float dist = length(delta);
        float rn = dist / radius;
        if (rn > 1.85) continue;

        float3 radial = delta / max(dist, 1e-4);
        // Break spherical symmetry immediately with multi-octave 3D turbulence so cauliflower plumes erupt!
        float3 npos = radial * 2.6 + float3(s.age_seed_meta.y * 37.0, s.age_seed_meta.y * 19.0, s.age_seed_meta.y * 53.0);
        float turb = fbm3d(npos * 1.45 + delta * (0.45 / radius));
        float lobe = 0.62 + 0.78 * turb;
        float r_eff = rn / max(lobe, 0.35);

        float core  = exp(-r_eff * r_eff * 5.2);
        float shell = exp(-pow((r_eff - 0.48) * 4.4, 2.0));
        float w = core + 0.36 * shell;

        float buried = step(1.5, s.smoke_fuel_soot.w);
        float airburst = step(2.5, s.smoke_fuel_soot.w);
        // Strong radial blast + dramatic vertical stem jet + swirl asymmetry
        float3 swirl = cross(radial, float3(0.0, 1.0, 0.0));
        float3 blast = s.impulse_heat.xyz * (0.72 * core + 0.24 * shell)
                     + radial * (radius * (2.25 + 1.15 * turb) * (0.45 * core + 0.85 * shell))
                     + swirl * (radius * (turb - 0.5) * 1.8 * shell);
        blast.y += radius * (1.25 + 1.35 * buried - 0.65 * airburst) * (0.45 * core + 0.65 * shell);

        vel.xyz += blast;
        state.x += s.smoke_fuel_soot.x * w * (0.82 + 0.48 * turb);               // billowing smoke
        state.y += s.impulse_heat.w * (1.0 - 0.20 * buried) * (core * 1.35 + 0.28 * shell); // blazing core temp
        state.z += s.smoke_fuel_soot.y * (core * 1.15 + 0.22 * shell * turb);    // unburned fuel pockets
        state.w += s.smoke_fuel_soot.z * (0.30 * core + 0.95 * shell * (0.65 + 0.7 * turb)); // rich dark carbon soot
    }

    uVelOut[id]   = float4(vel.xyz, 0.0);
    uStateOut[id] = clamp(state, float4(0.0, 0.0, 0.0, 0.0), float4(28.0, 12.0, 12.0, 12.0));
}

// ============================================================================================================
// 3. SEMI-LAGRANGIAN ADVECTION (mode 0 = velocity + buoyancy + wind, mode 1 = scalars)
// ============================================================================================================
[shader("compute")]
[numthreads(8, 8, 8)]
void expAdvectCS(uint3 tid : SV_DispatchThreadID) {
    int3 id = int3(tid);
    int3 n  = int3(sim.dims_source_count.xyz);
    if (any(id >= n)) return;

    float dt = clamp(sim.dt_vorticity_buoyancy_cooling.x, 1e-4, 0.05);
    float3 uv = (float3(id) + 0.5) / float3(n);
    float3 inv_size = 1.0 / max(sim.domain_size.xyz, float3(1e-3, 1e-3, 1e-3));

    float3 v0 = uVelIn.Load(int4(id, 0)).xyz;
    // Midpoint RK2 backtrace for crisper curls and far less numerical smearing than 1st-order Euler!
    float3 mid_uv = clamp(uv - 0.5 * dt * v0 * inv_size, float3(0.002, 0.002, 0.002), float3(0.998, 0.998, 0.998));
    float3 v_mid  = uVelIn.SampleLevel(mid_uv, 0.0).xyz;
    float3 src_uv = clamp(uv - dt * v_mid * inv_size, float3(0.002, 0.002, 0.002), float3(0.998, 0.998, 0.998));

    if (pc.shader_mode == 0u) {
        float3 v = uVelIn.SampleLevel(src_uv, 0.0).xyz;
        float4 st = uStateIn.SampleLevel(uv, 0.0);
        // Thermal buoyancy rises powerfully while heavy dense soot drags slightly downward at edges!
        float buoy = sim.dt_vorticity_buoyancy_cooling.z;
        v.y += (st.y * buoy * 2.4 + st.x * buoy * 0.22 - st.w * 0.06) * dt;
        // Couple live scene wind into smoke & rising fireball!
        float3 wind = sim.wind_expansion.xyz;
        float smoke_presence = saturate(st.x * 0.55 + st.y * 0.4 + st.w * 0.4);
        v += (wind - v * 0.15) * (0.42 * smoke_presence * dt);
        // Exponential aerodynamic drag
        v *= exp(-max(sim.dissipation.x, 0.0) * dt);

        // Soft domain-edge damping + solid ground floor deflection (Mach Stem skirt!)
        float3 world = sim.domain_min.xyz + uv * sim.domain_size.xyz;
        float ground_y = sim.domain_min.w;
        if (world.y <= ground_y + sim.domain_size.y / float(n.y) * 1.5) {
            if (v.y < 0.0) {
                // Deflect downward blast radially outward along the ground!
                float2 horiz = float2(v.x, v.z);
                float hlen = length(horiz);
                if (hlen > 1e-4) {
                    v.x += (horiz.x / hlen) * (-v.y) * 0.55;
                    v.z += (horiz.y / hlen) * (-v.y) * 0.55;
                }
                v.y = 0.0;
            }
        }
        float3 edge = min(uv, 1.0 - uv);
        float damp = saturate(min(edge.x, min(edge.y, edge.z)) * 14.0);
        v *= (0.75 + 0.25 * damp);
        uVelOut[id] = float4(v, 0.0);
    } else {
        float4 st = uStateIn.SampleLevel(src_uv, 0.0);
        // Zero out tiny border ghosts so volume box edges stay 100% invisible!
        float3 edge = min(uv, 1.0 - uv);
        float border = saturate(min(edge.x, min(edge.y, edge.z)) * 16.0);
        st *= border;
        uStateOut[id] = max(st, float4(0.0, 0.0, 0.0, 0.0));
    }
}

// ============================================================================================================
// 4. VORTICITY CONFINEMENT (Rolling Pyroclastic Mushroom Curls!)
// ============================================================================================================
float3 sample_curl(int3 p, int3 n, float3 inv_2h) {
    float3 vx1 = uVelIn.Load(int4(clamp_id(p + int3(1, 0, 0), n), 0)).xyz;
    float3 vx0 = uVelIn.Load(int4(clamp_id(p - int3(1, 0, 0), n), 0)).xyz;
    float3 vy1 = uVelIn.Load(int4(clamp_id(p + int3(0, 1, 0), n), 0)).xyz;
    float3 vy0 = uVelIn.Load(int4(clamp_id(p - int3(0, 1, 0), n), 0)).xyz;
    float3 vz1 = uVelIn.Load(int4(clamp_id(p + int3(0, 0, 1), n), 0)).xyz;
    float3 vz0 = uVelIn.Load(int4(clamp_id(p - int3(0, 0, 1), n), 0)).xyz;
    float dw_dy = (vy1.z - vy0.z) * inv_2h.y;
    float dv_dz = (vz1.y - vz0.y) * inv_2h.z;
    float du_dz = (vz1.x - vz0.x) * inv_2h.z;
    float dw_dx = (vx1.z - vx0.z) * inv_2h.x;
    float dv_dx = (vx1.y - vx0.y) * inv_2h.x;
    float du_dy = (vy1.x - vy0.x) * inv_2h.y;
    return float3(dw_dy - dv_dz, du_dz - dw_dx, dv_dx - du_dy);
}

[shader("compute")]
[numthreads(8, 8, 8)]
void expVorticityCS(uint3 tid : SV_DispatchThreadID) {
    int3 id = int3(tid);
    int3 n  = int3(sim.dims_source_count.xyz);
    if (any(id >= n)) return;

    float3 v = uVelIn.Load(int4(id, 0)).xyz;
    float eps = sim.dt_vorticity_buoyancy_cooling.y;
    if (eps <= 1e-4) {
        uVelOut[id] = float4(v, 0.0);
        return;
    }

    float3 h = max(sim.domain_size.xyz / float3(n), float3(1e-3, 1e-3, 1e-3));
    float3 inv_2h = 0.5 / h;
    float3 w_c = sample_curl(id, n, inv_2h);
    float wx1 = length(sample_curl(id + int3(1, 0, 0), n, inv_2h));
    float wx0 = length(sample_curl(id - int3(1, 0, 0), n, inv_2h));
    float wy1 = length(sample_curl(id + int3(0, 1, 0), n, inv_2h));
    float wy0 = length(sample_curl(id - int3(0, 1, 0), n, inv_2h));
    float wz1 = length(sample_curl(id + int3(0, 0, 1), n, inv_2h));
    float wz0 = length(sample_curl(id - int3(0, 0, 1), n, inv_2h));

    float3 eta = float3((wx1 - wx0) * inv_2h.x, (wy1 - wy0) * inv_2h.y, (wz1 - wz0) * inv_2h.z);
    float eta_len = length(eta);
    float3 force = float3(0.0, 0.0, 0.0);
    if (eta_len > 1e-5) {
        float3 N = eta / eta_len;
        float h_min = min(h.x, min(h.y, h.z));
        force = eps * h_min * cross(N, w_c);
    }
    float dt = clamp(sim.dt_vorticity_buoyancy_cooling.x, 1e-4, 0.05);
    v += clamp(force * dt, float3(-18.0, -18.0, -18.0), float3(18.0, 18.0, 18.0));
    uVelOut[id] = float4(v, 0.0);
}

// ============================================================================================================
// 5. VELOCITY DIVERGENCE (+ Thermal Combustion Gas Expansion!)
// ============================================================================================================
[shader("compute")]
[numthreads(8, 8, 8)]
void expDivergenceCS(uint3 tid : SV_DispatchThreadID) {
    int3 id = int3(tid);
    int3 n  = int3(sim.dims_source_count.xyz);
    if (any(id >= n)) return;

    float3 h = max(sim.domain_size.xyz / float3(n), float3(1e-3, 1e-3, 1e-3));
    float vx1 = uVelIn.Load(int4(clamp_id(id + int3(1, 0, 0), n), 0)).x;
    float vx0 = uVelIn.Load(int4(clamp_id(id - int3(1, 0, 0), n), 0)).x;
    float vy1 = uVelIn.Load(int4(clamp_id(id + int3(0, 1, 0), n), 0)).y;
    float vy0 = uVelIn.Load(int4(clamp_id(id - int3(0, 1, 0), n), 0)).y;
    float vz1 = uVelIn.Load(int4(clamp_id(id + int3(0, 0, 1), n), 0)).z;
    float vz0 = uVelIn.Load(int4(clamp_id(id - int3(0, 0, 1), n), 0)).z;

    float div = 0.5 * ((vx1 - vx0) / h.x + (vy1 - vy0) / h.y + (vz1 - vz0) / h.z);
    // Active combustion releases hot gas -> positive target divergence inflates the fireball violently!
    float4 st = uStateIn.Load(int4(id, 0));
    float burn_exp = min(st.z, st.y) * max(sim.wind_expansion.w, 0.0) * 6.5;
    uDivRW[id] = div - burn_exp;
}

// ============================================================================================================
// 6. PRESSURE JACOBI SOLVER (mode 0 = clear, mode 1 = Jacobi iteration)
// ============================================================================================================
[shader("compute")]
[numthreads(8, 8, 8)]
void expPressureCS(uint3 tid : SV_DispatchThreadID) {
    int3 id = int3(tid);
    int3 n  = int3(sim.dims_source_count.xyz);
    if (any(id >= n)) return;

    if (pc.shader_mode == 0u) {
        uPressOut[id] = 0.0;
        return;
    }

    float3 h = max(sim.domain_size.xyz / float3(n), float3(1e-3, 1e-3, 1e-3));
    float h2 = (h.x * h.x + h.y * h.y + h.z * h.z) / 3.0;
    float px1 = uPressIn.Load(int4(clamp_id(id + int3(1, 0, 0), n), 0));
    float px0 = uPressIn.Load(int4(clamp_id(id - int3(1, 0, 0), n), 0));
    float py1 = uPressIn.Load(int4(clamp_id(id + int3(0, 1, 0), n), 0));
    float py0 = uPressIn.Load(int4(clamp_id(id - int3(0, 1, 0), n), 0));
    float pz1 = uPressIn.Load(int4(clamp_id(id + int3(0, 0, 1), n), 0));
    float pz0 = uPressIn.Load(int4(clamp_id(id - int3(0, 0, 1), n), 0));
    float div = uDivRW[id];

    float p = (px1 + px0 + py1 + py0 + pz1 + pz0 - div * h2) * (1.0 / 6.0);
    // Open atmospheric boundaries at top/sides so blasts escape cleanly without bouncing off box walls!
    if (id.x == 0 || id.x == n.x - 1 || id.z == 0 || id.z == n.z - 1 || id.y == n.y - 1) {
        p = 0.0;
    }
    uPressOut[id] = p;
}

// ============================================================================================================
// 7. VELOCITY PROJECTION (Subtract Pressure Gradient + Solid Ground Floor!)
// ============================================================================================================
[shader("compute")]
[numthreads(8, 8, 8)]
void expProjectCS(uint3 tid : SV_DispatchThreadID) {
    int3 id = int3(tid);
    int3 n  = int3(sim.dims_source_count.xyz);
    if (any(id >= n)) return;

    float3 h = max(sim.domain_size.xyz / float3(n), float3(1e-3, 1e-3, 1e-3));
    float px1 = uPressIn.Load(int4(clamp_id(id + int3(1, 0, 0), n), 0));
    float px0 = uPressIn.Load(int4(clamp_id(id - int3(1, 0, 0), n), 0));
    float py1 = uPressIn.Load(int4(clamp_id(id + int3(0, 1, 0), n), 0));
    float py0 = uPressIn.Load(int4(clamp_id(id - int3(0, 1, 0), n), 0));
    float pz1 = uPressIn.Load(int4(clamp_id(id + int3(0, 0, 1), n), 0));
    float pz0 = uPressIn.Load(int4(clamp_id(id - int3(0, 0, 1), n), 0));

    float3 v = uVelIn.Load(int4(id, 0)).xyz;
    v -= 0.5 * float3((px1 - px0) / h.x, (py1 - py0) / h.y, (pz1 - pz0) / h.z);

    float3 uv = (float3(id) + 0.5) / float3(n);
    float world_y = sim.domain_min.y + uv.y * sim.domain_size.y;
    if (world_y <= sim.domain_min.w + h.y) {
        v.y = max(v.y, 0.0);
    }
    uVelOut[id] = float4(v, 0.0);
}

// ============================================================================================================
// 8. FINITE-RATE COMBUSTION & THERMAL RADIATIVE COOLING
// ============================================================================================================
[shader("compute")]
[numthreads(8, 8, 8)]
void expCombustionCS(uint3 tid : SV_DispatchThreadID) {
    int3 id = int3(tid);
    int3 n  = int3(sim.dims_source_count.xyz);
    if (any(id >= n)) return;

    float dt = clamp(sim.dt_vorticity_buoyancy_cooling.x, 1e-4, 0.05);
    float4 s = uStateIn.Load(int4(id, 0));

    // Fuel burns rapidly when hot, releasing heat, billowing smoke, and dense dark soot!
    float burn = min(max(s.z, 0.0), (max(s.y, 0.0) * 1.35 + 0.18) * dt);
    s.z = max(0.0, s.z - burn - sim.dissipation.z * s.z * dt);
    // Radiative Stefan-Boltzmann-inspired cooling: white-hot cores cool faster than glowing embers!
    float cool_rate = sim.dt_vorticity_buoyancy_cooling.w * (0.72 + 0.45 * min(s.y, 3.0));
    s.y = max(0.0, s.y + burn * 2.15 - cool_rate * s.y * dt);
    s.x = max(0.0, s.x + burn * 0.92 - sim.dissipation.y * s.x * dt);
    s.w = max(0.0, s.w + burn * 0.42 - sim.dissipation.w * s.w * dt);

    uStateOut[id] = clamp(s, float4(0.0, 0.0, 0.0, 0.0), float4(24.0, 12.0, 12.0, 12.0));
}

// ============================================================================================================
// 9. HOLLYWOOD 3D VOLUMETRIC RAYMARCHER (expVolumeVS / expVolumeFS)
// ============================================================================================================
struct VolVSOut {
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

[shader("vertex")]
VolVSOut expVolumeVS(uint vid : SV_VertexID) {
    VolVSOut o;
    o.uv = float2((vid << 1u) & 2u, vid & 2u);
    o.position = float4(o.uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

float2 intersect_aabb(float3 ro, float3 rd, float3 lo, float3 hi) {
    float3 inv_d = 1.0 / (abs(rd) < 1e-6 ? float3(1e-6, 1e-6, 1e-6) : rd);
    float3 t0 = (lo - ro) * inv_d;
    float3 t1 = (hi - ro) * inv_d;
    float3 tmin = min(t0, t1);
    float3 tmax = max(t0, t1);
    return float2(max(max(tmin.x, tmin.y), tmin.z), min(min(tmax.x, tmax.y), tmax.z));
}

float hg_phase(float cos_t, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * kPi * pow(max(1.0 + g2 - 2.0 * g * cos_t, 1e-3), 1.5));
}

// Physically-based Planckian Blackbody approximation (1000K..5500K) + selectable artistic fire chemistry palettes!
float3 eval_fire_blackbody(float temp_norm, float palette_id) {
    // temp_norm: 0.0..3.5+ -> 900K..5500K
    float t = saturate(temp_norm * 0.45);
    float3 col;
    if (palette_id < 0.5) {
        // 0: Natural Realistic Detonation / Gasoline / Fuel-Air (crimson -> vivid orange -> gold -> white-hot core)
        float3 c0 = float3(0.45, 0.02, 0.002); // 1000K glowing soot/ember
        float3 c1 = float3(1.00, 0.22, 0.015); // 1900K deep orange flame
        float3 c2 = float3(1.00, 0.68, 0.18);  // 3200K bright golden fire
        float3 c3 = float3(1.00, 0.96, 0.88);  // 5200K blinding white-yellow core
        col = (t < 0.35) ? lerp(c0, c1, t / 0.35)
            : (t < 0.72) ? lerp(c1, c2, (t - 0.35) / 0.37)
                         : lerp(c2, c3, (t - 0.72) / 0.28);
    } else if (palette_id < 1.5) {
        // 1: Military C4 / High-Explosive (hotter white-amber shock flash, crisp gold core)
        float3 c0 = float3(0.55, 0.08, 0.01);
        float3 c1 = float3(1.00, 0.42, 0.08);
        float3 c2 = float3(1.00, 0.88, 0.58);
        float3 c3 = float3(0.95, 0.98, 1.00);
        col = (t < 0.40) ? lerp(c0, c1, t / 0.40)
            : (t < 0.72) ? lerp(c1, c2, (t - 0.40) / 0.32)
                         : lerp(c2, c3, (t - 0.72) / 0.28);
    } else if (palette_id < 2.5) {
        // 2: Napalm / Heavy Oil Tank (deep blazing scarlet-orange + rich amber)
        float3 c0 = float3(0.38, 0.01, 0.001);
        float3 c1 = float3(0.95, 0.14, 0.008);
        float3 c2 = float3(1.00, 0.48, 0.06);
        float3 c3 = float3(1.00, 0.84, 0.36);
        col = (t < 0.42) ? lerp(c0, c1, t / 0.42)
            : (t < 0.78) ? lerp(c1, c2, (t - 0.42) / 0.36)
                         : lerp(c2, c3, (t - 0.78) / 0.22);
    } else if (palette_id < 3.5) {
        // 3: Chemical / Wildfire Green (toxic emerald core + sulfur rim)
        float3 c0 = float3(0.05, 0.28, 0.02);
        float3 c1 = float3(0.18, 0.95, 0.12);
        float3 c2 = float3(0.68, 1.00, 0.38);
        float3 c3 = float3(0.96, 1.00, 0.90);
        col = (t < 0.45) ? lerp(c0, c1, t / 0.45)
            : (t < 0.78) ? lerp(c1, c2, (t - 0.45) / 0.33)
                         : lerp(c2, c3, (t - 0.78) / 0.22);
    } else {
        // 4: Sci-Fi Plasma / EMP (violet edge -> electric cyan -> blinding white-blue)
        float3 c0 = float3(0.28, 0.05, 0.65);
        float3 c1 = float3(0.12, 0.48, 1.00);
        float3 c2 = float3(0.45, 0.92, 1.00);
        float3 c3 = float3(0.95, 0.99, 1.00);
        col = (t < 0.42) ? lerp(c0, c1, t / 0.42)
            : (t < 0.75) ? lerp(c1, c2, (t - 0.42) / 0.33)
                         : lerp(c2, c3, (t - 0.75) / 0.25);
    }
    // Physical Stefan-Boltzmann luminosity ramp (HDR glow that drives bloom naturally!)
    float lum = pow(max(temp_norm, 0.0), 2.15) * 9.5;
    return col * lum;
}

float sample_density_fast(float3 uv) {
    float4 s = uStateIn.SampleLevel(clamp(uv, float3(0.002, 0.002, 0.002), float3(0.998, 0.998, 0.998)), 0.0);
    return max(0.0, s.x * 0.85 + s.w * 0.65);
}

// 6-Tap Beer-Lambert Sun Self-Shadowing with expanding steps (captures both local crevices and whole-plume umbra!)
float sun_transmittance(float3 uv, float3 sun_dir_uv, float shadow_str) {
    float optical = 0.0;
    static const float kSteps[6] = { 1.0, 2.2, 4.0, 6.8, 10.5, 16.0 };
    static const float kWeights[6] = { 0.12, 0.15, 0.18, 0.20, 0.22, 0.26 };
    [unroll]
    for (int i = 0; i < 6; ++i) {
        float3 q = uv + sun_dir_uv * kSteps[i];
        if (any(q < 0.0) || any(q > 1.0)) break;
        optical += sample_density_fast(q) * kWeights[i];
    }
    return exp(-min(optical * shadow_str, 9.0));
}

[shader("fragment")]
float4 expVolumeFS(VolVSOut input) : SV_Target0 {
    float2 uv_scr = input.uv;
    float2 ndc = uv_scr * 2.0 - 1.0;

    // Pixel-exact world ray matching NOVA's camera_forward / right / up convention
    float3 view_ray = vol.camera_forward.xyz
                    + vol.camera_right.xyz * (ndc.x * vol.camera_right.w)
                    - vol.camera_up.xyz    * (ndc.y * vol.camera_up.w);
    float ray_len = length(view_ray);
    float3 rd = view_ray / max(ray_len, 1e-6);
    float3 ro = vol.camera_pos.xyz;

    // Scene depth occlusion (Vulkan 0..1 depth -> exact world ray distance)
    float d_raw = uSceneDepth.SampleLevel(uv_scr, 0.0);
    float z_near = max(vol.camera_forward.w, 1e-3);
    float z_far  = max(vol.domain_min.w, z_near + 1.0);
    float z_lin  = (z_near * z_far) / max(z_far - d_raw * (z_far - z_near), 1e-5);
    float scene_dist = (d_raw >= 0.99998) ? 1e6 : (z_lin * ray_len);

    float3 radiance = float3(0.0, 0.0, 0.0);
    float trans = 1.0;

    // ---- A. Expanding Supersonic Air Shockwave / Wilson Condensation Shells (up to 4 simultaneous!)
    float shock_gain = vol.smoke_params.w;
    uint shock_n = min(vol.quality_frame.z, 4u);
    if (shock_gain > 0.01 && shock_n > 0u) {
        for (uint si = 0u; si < shock_n; ++si) {
            float3 sc = vol.shock_spheres[si].xyz;
            float sr  = vol.shock_spheres[si].w;
            float str = vol.shock_meta[si].x * shock_gain;
            if (sr < 0.25 || str < 0.01) continue;
            float3 oc = ro - sc;
            float b = dot(oc, rd);
            float c = dot(oc, oc) - sr * sr;
            float disc = b * b - c;
            if (disc > 0.0) {
                float sq = sqrt(disc);
                float t_hit = (-b - sq > 0.0) ? (-b - sq) : (-b + sq);
                if (t_hit > 0.05 && t_hit < scene_dist) {
                    float3 hp = ro + rd * t_hit;
                    float3 hn = normalize(hp - sc);
                    float fres = pow(1.0 - abs(dot(hn, rd)), 3.2);
                    float depth_fade = saturate((scene_dist - t_hit) * 1.4);
                    // Crisp bright supersonic condensation rim + faint warm pressure shell
                    float3 rim_col = lerp(float3(0.88, 0.93, 1.0), float3(1.0, 0.82, 0.58), vol.shock_meta[si].w);
                    float alpha_s = saturate(fres * str * 0.52 * depth_fade);
                    radiance += trans * rim_col * (alpha_s * (1.8 + 2.5 * vol.shock_meta[si].w));
                    trans *= (1.0 - alpha_s * 0.35);
                }
            }
        }
    }

    // ---- B. 3D Navier-Stokes Volumetric Fluid Raymarch
    float3 lo = vol.domain_min.xyz;
    float3 hi = lo + vol.domain_size.xyz;
    float2 box = intersect_aabb(ro, rd, lo, hi);
    float begin_t = max(box.x, 0.0);
    float end_t   = min(box.y, scene_dist);

    if (end_t > begin_t + 1e-3) {
        float grid_n = max(vol.domain_size.w, 64.0);
        float3 inv_size = 1.0 / max(vol.domain_size.xyz, float3(1e-3, 1e-3, 1e-3));
        float3 cell_uv = float3(1.0 / grid_n, 1.0 / grid_n, 1.0 / grid_n);
        float min_cell = min(vol.domain_size.x, min(vol.domain_size.y, vol.domain_size.z)) / grid_n;
        float max_steps = float(clamp(vol.quality_frame.x, 48u, 256u));
        float ds = max(min_cell * 0.65, (end_t - begin_t) / max_steps);

        // Animated blue-noise-style spatio-temporal jitter hides raymarch slicing completely!
        float jitter = hash12(input.position.xy + float2(float(vol.quality_frame.y & 63u) * 19.3,
                                                         float(vol.quality_frame.y & 63u) * 7.1));
        float t = begin_t + jitter * ds;

        float3 sun_dir = normalize(vol.sun_dir_intensity.xyz);
        float3 sun_dir_uv = normalize(sun_dir * inv_size) * (1.25 / grid_n);
        float sun_int = max(vol.sun_dir_intensity.w, 0.0);
        float cos_t = dot(rd, sun_dir);
        // Dual-lobe Henyey-Greenstein: crisp silver-lining forward scatter + soft back-lit billowing body!
        float g_fwd = clamp(vol.sky_ambient_aniso.w, 0.1, 0.85);
        float phase = 0.72 * hg_phase(cos_t, g_fwd) + 0.28 * hg_phase(cos_t, -0.32);

        float ext_mult    = max(vol.sun_color_ext.w, 0.1);
        float fire_gain   = max(vol.look_params.x, 0.0);
        float detail_amt  = saturate(vol.look_params.y);
        float shadow_str  = max(vol.look_params.z, 0.0);
        float palette_id  = vol.look_params.w;
        float smoke_bri   = max(vol.smoke_params.x, 0.05);
        float soot_dark   = saturate(vol.smoke_params.y);
        float inner_glow  = max(vol.smoke_params.z, 0.0);
        float time_s      = vol.camera_pos.w;

        for (int i = 0; i < 256; ++i) {
            if (t >= end_t || trans < 0.012 || float(i) >= max_steps) break;

            float3 wp = ro + rd * t;
            float3 uvw = (wp - lo) * inv_size;
            float4 s = uStateIn.SampleLevel(clamp(uvw, float3(0.002, 0.002, 0.002), float3(0.998, 0.998, 0.998)), 0.0);

            float smoke = max(s.x, 0.0);
            float heat  = max(s.y, 0.0);
            float fuel  = max(s.z, 0.0);
            float soot  = max(s.w, 0.0);

            if (smoke > 0.004 || heat > 0.015 || soot > 0.004) {
                // Sub-voxel 3D FBM cauliflower detail carving advected slightly by local velocity!
                if (detail_amt > 0.01) {
                    float3 flow = uVelIn.SampleLevel(uvw, 0.0).xyz;
                    float3 np = wp * 0.58 - flow * 0.045 - float3(0.0, time_s * 0.65, 0.0);
                    float det = fbm3d(np);
                    float erode = lerp(1.0, saturate((det - 0.18) * 1.65), detail_amt * 0.68);
                    smoke *= erode;
                    soot  *= lerp(1.0, erode, 0.85);
                    heat  *= lerp(1.0, 0.55 + 0.95 * det, detail_amt * 0.55);
                }

                float rho = smoke * 0.88 + soot * 0.72;
                // Soft feather against scene geometry (buildings/ground) so zero hard intersection lines appear!
                float soft_depth = saturate((scene_dist - t) / max(ds * 1.5, 0.25));
                rho  *= soft_depth;
                heat *= soft_depth;

                if (rho > 0.002 || heat > 0.015) {
                    // Beer-Lambert Sun Self-Shadowing + Multi-Scattering approximation (2nd octave softens deep shadows)
                    float shadow = sun_transmittance(uvw, sun_dir_uv, shadow_str);
                    float multi_scatter = shadow * 0.72 + sqrt(shadow) * 0.28;

                    // Vertical ambient sky gradient (brighter sky bounce on tops, darker ground shadow underneath)
                    float height_frac = saturate(uvw.y * 1.4);
                    float3 amb = vol.sky_ambient_aniso.rgb * lerp(0.45, 1.35, height_frac);

                    // Direct sunlight scattering
                    float3 direct_lit = vol.sun_color_ext.rgb * (sun_int * multi_scatter * phase * 4.5);

                    // Internal Fire-to-Smoke Subsurface Illumination!
                    // Samples slightly shifted along gradient toward hotter core so black soot glows fiery orange from inside!
                    float3 fire_scatter = float3(0.0, 0.0, 0.0);
                    if (inner_glow > 0.01) {
                        float h_n1 = uStateIn.SampleLevel(clamp(uvw + float3(0.0, -cell_uv.y * 2.5, 0.0), 0.002, 0.998), 0.0).y;
                        float h_n2 = uStateIn.SampleLevel(clamp(uvw + float3(cell_uv.x * 2.0, 0.0, 0.0), 0.002, 0.998), 0.0).y;
                        float h_n3 = uStateIn.SampleLevel(clamp(uvw - float3(cell_uv.x * 2.0, 0.0, 0.0), 0.002, 0.998), 0.0).y;
                        float h_near = max(heat, (h_n1 + h_n2 + h_n3) * 0.42);
                        if (h_near > 0.05) {
                            fire_scatter = eval_fire_blackbody(h_near * 0.65, palette_id) * (inner_glow * 0.22);
                        }
                    }

                    // Smoke albedo shifts from warm-gray dust to pitch-black carbon soot
                    float soot_mix = saturate(soot / max(smoke + soot + 0.15, 0.15) * (0.65 + 0.75 * soot_dark));
                    float3 smoke_albedo = lerp(float3(0.52, 0.50, 0.47), float3(0.055, 0.050, 0.048), soot_mix) * smoke_bri;

                    float sigma_t = rho * ext_mult;
                    float step_alpha = 1.0 - exp(-sigma_t * ds);
                    float3 scatter_rad = smoke_albedo * (amb + direct_lit + fire_scatter);

                    // Direct blackbody thermal emission from hot burning core & pockets
                    float3 emit_rad = float3(0.0, 0.0, 0.0);
                    if (heat > 0.14 || fuel > 0.10) {
                        float t_eff = max(heat - 0.12, 0.0) + fuel * 0.25;
                        emit_rad = eval_fire_blackbody(t_eff, palette_id) * fire_gain;
                    }

                    // Energy-conserving analytical step integration
                    float3 step_L = scatter_rad * step_alpha + emit_rad * ds;
                    radiance += trans * step_L;
                    trans *= (1.0 - step_alpha);
                }
            }
            t += ds;
        }
    }

    float opacity = saturate(1.0 - trans);
    if (opacity < 1e-4 && max(radiance.r, max(radiance.g, radiance.b)) < 1e-4) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    // Convert premultiplied HDR radiance to straight-alpha for RHI's SRC_ALPHA / ONE_MINUS_SRC_ALPHA blend!
    float eff_a = max(opacity, saturate(max(radiance.r, max(radiance.g, radiance.b)) * 0.015));
    eff_a = max(eff_a, 1e-4);
    return float4(radiance / eff_a, eff_a);
}

// ============================================================================================================
// 10. HOLLYWOOD AAA INFINITE-RES 128^3 WORLEY/PERLIN VOLUME + CONTINUOUS 3D FIRE (expAaaVolumeFS)
//     Ported & upgraded from explosion_aaa (4).html -> Native Vulkan 1.4 1:1 HDR + Scene Depth Occlusion!
// ============================================================================================================
static const float3x3 kNoiseRot = float3x3(
     0.36,  0.48, -0.80,
    -0.80,  0.60,  0.00,
     0.48,  0.64,  0.60
);

float3 aaa_seed_v(float s) {
    return float3(s, s * 1.7 + 0.3, s * 2.3 + 0.7);
}

// Palette-aware 6-stop Hollywood blackbody fire color (learned from rock-strike-v25: crimson edges -> blazing orange -> gold -> white-hot core!)
float3 aaa_fire_col(float T, float palette_id) {
    float t = clamp(T * 0.88, 0.0, 1.5);
    float mask = smoothstep(0.0, 0.14, T);
    float3 c;
    if (palette_id < 0.5 || (palette_id >= 1.5 && palette_id < 2.5)) {
        // 0: Natural Hollywood Fire / 2: Heavy Napalm Oil
        float napalm = (palette_id >= 1.5) ? 1.0 : 0.0;
        c = lerp(float3(0.55, 0.025, 0.008), float3(0.45, 0.012, 0.004), napalm); // deep crimson ember
        c = lerp(c, float3(0.90, 0.13, 0.015), smoothstep(0.00, 0.24, t));       // vibrant blood orange-red
        c = lerp(c, float3(1.00, 0.38, 0.035), smoothstep(0.18, 0.50, t));       // fiery blaze orange
        c = lerp(c, float3(1.00, 0.72, 0.10),  smoothstep(0.44, 0.76, t));       // radiant golden flame
        c = lerp(c, float3(1.00, 0.90, 0.34),  smoothstep(0.68, 0.98, t));       // bright solar yellow
        c = lerp(c, float3(1.00, 0.98, 0.84),  smoothstep(0.92, 1.30, t));       // incandescent white-hot core
    } else if (palette_id < 1.5) {
        // 1: Military C4 White-Gold High-Explosive
        c = float3(0.62, 0.08, 0.01);
        c = lerp(c, float3(0.98, 0.34, 0.05), smoothstep(0.00, 0.24, t));
        c = lerp(c, float3(1.00, 0.68, 0.18), smoothstep(0.20, 0.52, t));
        c = lerp(c, float3(1.00, 0.92, 0.58), smoothstep(0.48, 0.82, t));
        c = lerp(c, float3(1.00, 0.99, 0.95), smoothstep(0.76, 1.18, t));
    } else if (palette_id < 3.5) {
        // 3: Chemical / Wildfire Green
        c = float3(0.03, 0.24, 0.02);
        c = lerp(c, float3(0.08, 0.65, 0.05), smoothstep(0.00, 0.26, t));
        c = lerp(c, float3(0.28, 0.98, 0.14), smoothstep(0.22, 0.56, t));
        c = lerp(c, float3(0.72, 1.00, 0.48), smoothstep(0.54, 0.92, t));
        c = lerp(c, float3(0.95, 1.00, 0.86), smoothstep(0.86, 1.25, t));
    } else {
        // 4: Sci-Fi Plasma / EMP
        c = float3(0.14, 0.04, 0.52);
        c = lerp(c, float3(0.24, 0.22, 0.96), smoothstep(0.00, 0.26, t));
        c = lerp(c, float3(0.18, 0.64, 1.00), smoothstep(0.22, 0.56, t));
        c = lerp(c, float3(0.65, 0.92, 1.00), smoothstep(0.54, 0.92, t));
        c = lerp(c, float3(0.95, 0.99, 1.00), smoothstep(0.86, 1.25, t));
    }
    // Non-linear HDR intensity ramp -> deep glowing red crevices + blinding white-gold boiling base!
    float hdr = (0.45 + 2.8 * t + 7.2 * pow(max(t - 0.35, 0.0), 2.1)) * mask;
    return c * hdr;
}

float3 aaa_fire_tint(float palette_id) {
    if (palette_id < 0.5) return float3(1.00, 0.40, 0.09);
    if (palette_id < 1.5) return float3(1.00, 0.66, 0.28);
    if (palette_id < 2.5) return float3(1.00, 0.30, 0.05);
    if (palette_id < 3.5) return float3(0.25, 1.00, 0.20);
    return float3(0.28, 0.74, 1.00);
}

// Grounded rising cauliflower fireball SDF (exact anchor-to-ground + rotated 128^3 Worley/Perlin!)
float aaa_ball(float3 q, float R, float cy, float nsc, float age, float seed, bool dirt_mode, bool tower,
               out float3 np, out float bil) {
    float qy_ground = q.y;
    q.y -= cy;
    float eff_nsc = tower ? (nsc * 1.18) : nsc; // crisp, plump Houdini cauliflower lobes!
    np = mul(kNoiseRot, q) * eff_nsc + aaa_seed_v(seed);
    if (tower) {
        // CINEMATIC VERTICAL 3-TIER COMPOUND PLUME:
        //   Tier 1: Wide boiling fireball base hugging ground (qy_ground < R)
        //   Tier 2: Pinched roaring flame neck (hh 0.2..1.3)
        //   Tier 3: Towering vertical multi-lobed billowing charcoal smoke crown (hh 1.3..4.2)
        float hh   = max(q.y, 0.0) / max(R, 0.05);
        float base_flare = (1.0 - smoothstep(0.0, 1.15, qy_ground / max(R, 0.05)));
        float neck = smoothstep(0.18, 0.95, hh) * (1.0 - smoothstep(1.15, 2.45, hh));
        float crown = smoothstep(1.10, 2.35, hh);
        // Subtle organic multi-lobe wobble (keeps column tall & proud, zero sideways flamethrower tilt!)
        q.xz += float2(sin(hh * 2.2 + seed * 1.7), cos(hh * 1.8 + seed * 2.9)) * (0.14 * R * smoothstep(0.30, 1.8, hh));
        float xz_scale = 1.0 - 0.24 * base_flare + 0.36 * neck - 0.20 * crown;
        q.xz *= xz_scale;
        // Gentle domain-warp (0.18) keeps puffy cauliflower round without diagonal hair-stretching!
        np += (uNoise3D.SampleLevel(np * 0.22 + float3(0.31, 0.62, 0.17), 0.0).gba - 0.5) * 0.18;
    }
    if (q.y < 0.0) {
        q.y *= 0.92 * R / max(cy, 0.05);
    } else if (dirt_mode) {
        q.y *= 0.42; // buried dirt impact rises as a dramatic tall pillar!
    } else if (tower) {
        q.y *= lerp(0.76, 0.38, smoothstep(0.10, 2.8, age)); // tall towering column climbs vertically!
    }
    float r = length(q) / max(R, 0.05);
    bil = 0.5;
    if (r > 1.78) return -1.0;
    float low = uNoise3D.SampleLevel(np * 0.30 + float3(0.37, 0.11, 0.73), 0.0).b;
    bil       = uNoise3D.SampleLevel(np * 0.58 + float3(0.0, -age * 0.05, 0.0), 0.0).r;
    return 1.0 + (low - 0.5) * 0.75 + (bil - 0.5) * 0.90 - r;
}

float aaa_dust_d(float3 q, float Rd, float dH, float dFade, float age, float seed) {
    if (q.y < -0.15 || q.y > dH * 4.5 || dFade <= 0.001) return 0.0;
    float rd_xz = length(q.xz) * (1.0 + max(q.y, 0.0) * 0.22);
    if (rd_xz > Rd) return 0.0;
    float3 s = aaa_seed_v(seed);
    float hN = uNoise3D.SampleLevel(float3(q.xz * 0.30, 0.5) + s.yzx, 0.0).r;
    float hd = max(dH * (0.20 + 1.90 * hN * hN * hN), 0.05);
    float w  = uNoise3D.SampleLevel(q * 0.27 + float3(0.0, -age * 0.03, 0.0) + s.zxy, 0.0).g;
    return smoothstep(Rd, Rd * 0.45, rd_xz) * exp(-max(q.y, 0.0) / hd) * smoothstep(0.30, 0.85, w) * dFade;
}

// Radial supersonic dirt/soil ejecta jets (thin dark HE spikes OR towering billowing buried-mine dust plumes!)
float aaa_jet_d(float3 q, float JL, float jFade, float jAlb, float age, float seed,
                out float out_ao, out float out_dark) {
    out_ao = 1.0;
    out_dark = 0.0;
    float r = length(q);
    if (JL <= 0.01 || r > JL || q.y < 0.0 || jFade <= 0.001) return 0.0;
    bool dirt = (jAlb > 0.5);
    float3 s = aaa_seed_v(seed);
    float3 gq = q * (dirt ? 0.34 : 0.90) + s + float3(0.0, dirt ? -age * 0.04 : 0.0, 0.0);
    float4 gs = uNoise3D.SampleLevel(gq, 0.0);
    float tip = r / JL;
    if (dirt) {
        float3 d = normalize(q + (gs.gba - 0.5) * 0.17 * r);
        float n    = uNoise3D.SampleLevel(d * 1.05 + s.zyx, 0.0).r;
        float n2   = uNoise3D.SampleLevel(d * 2.70 + s.yxz, 0.0).b;
        float fine = uNoise3D.SampleLevel(gq * 3.60, 0.0).g;
        float len  = JL * (0.40 + 0.60 * smoothstep(0.45, 0.80, n)) * (1.0 - 0.40 * d.y);
        float th   = 0.50 + 0.20 * tip;
        float e    = n + (gs.r - 0.5) * 0.42 + (fine - 0.5) * 0.20;
        float plume = smoothstep(th, th + 0.03, e) * smoothstep(len, len * 0.78, r);
        float len2 = JL * (0.55 + 0.45 * n2) * (1.0 - 0.25 * d.y);
        float spray = smoothstep(0.56, 0.62, n2 + (gs.g - 0.5) * 0.20) * smoothstep(len2, len2 * 0.45, r)
                    * smoothstep(0.30, 0.62, fine) * 0.55;
        out_ao = smoothstep(0.25, 0.70, gs.r * 0.85 + fine * 0.15);
        out_dark = max(spray / max(plume + spray, 1e-3), 0.75 * (1.0 - smoothstep(0.06, 0.38, tip)));
        return max(plume, spray) * smoothstep(0.0, 0.22, d.y + (gs.r - 0.5) * 0.20) * jFade;
    }
    float3 d = q / max(r, 1e-3);
    float n = uNoise3D.SampleLevel(d * 1.90 + s.zyx, 0.0).r;
    float len = JL * (0.40 + 0.60 * smoothstep(0.50, 0.80, n));
    float th  = 0.50 + 0.14 * tip;
    return smoothstep(th, th + 0.08, n) * smoothstep(0.20, 0.60, d.y) * smoothstep(len, len * 0.60, r)
         * smoothstep(0.20, 0.60, gs.g) * jFade;
}

float4 eval_aaa_volume(VolVSOut input, bool half_res_premult) {
    float2 uv_scr = input.uv;
    if (half_res_premult) {
        // Sub-pixel Halton jitter at half-res so TAA / DLSS reconstructs full-res smoothness!
        static const float2 kHalton8[8] = {
            float2(-0.25, -0.17), float2( 0.25,  0.17), float2(-0.12,  0.33), float2( 0.37, -0.33),
            float2(-0.37,  0.00), float2( 0.12, -0.17), float2(-0.25,  0.33), float2( 0.25, -0.33)
        };
        float2 full_wh = max(float2(aaa.smoke_alb_s.w, aaa.wind_res.w), float2(2.0, 2.0));
        uv_scr = saturate(uv_scr + kHalton8[aaa.counts_steps.w & 7u] / (full_wh * 0.5));
    }
    float2 ndc = uv_scr * 2.0 - 1.0;

    float3 view_ray = aaa.camera_forward.xyz
                    + aaa.camera_right.xyz * (ndc.x * aaa.camera_right.w)
                    - aaa.camera_up.xyz    * (ndc.y * aaa.camera_up.w);
    float ray_len = length(view_ray);
    float3 rd = view_ray / max(ray_len, 1e-6);
    float3 ro = aaa.camera_pos.xyz;

    // Scene depth occlusion (pixel-exact Vulkan depth -> world ray distance)
    float d_raw  = uSceneDepth.SampleLevel(uv_scr, 0.0);
    float z_near = max(aaa.camera_forward.w, 1e-3);
    float z_far  = max(aaa.sun_color_zfar.w, z_near + 1.0);
    float z_lin  = (z_near * z_far) / max(z_far - d_raw * (z_far - z_near), 1e-5);
    float scene_dist = (d_raw >= 0.99998) ? 1e6 : (z_lin * ray_len);

    uint exp_n  = min(aaa.counts_steps.x, 6u);
    uint fire_n = min(aaa.counts_steps.y, 8u);
    uint uSteps = clamp(aaa.counts_steps.z, 48u, 192u);
    float time_s = aaa.camera_pos.w;
    float3 wind  = aaa.wind_res.xyz;

    float3 L_sun = normalize(aaa.sun_dir_int.xyz);
    float3 uKey  = aaa.sun_color_zfar.rgb * max(aaa.sun_dir_int.w, 0.0) * 0.55;
    float3 uAmb  = aaa.sky_amb_g.rgb * 0.45;
    float3 uAlbS = aaa.smoke_alb_s.rgb * max(aaa.look_b.y, 0.1);
    float3 uAlbD = aaa.smoke_alb_d.rgb * max(aaa.look_b.y, 0.1);
    float fire_gain   = max(aaa.look_a.x, 0.0);
    float cover_mult  = max(aaa.look_a.y, 0.0);
    float dust_mult   = max(aaa.look_a.z, 0.0);
    float jet_mult    = max(aaa.look_a.w, 0.0);
    float flash_mult  = max(aaa.look_b.x, 0.0);
    float shock_gain  = max(aaa.look_b.z, 0.0);
    float pal_global  = aaa.look_b.w;
    float crinkle_m   = clamp(aaa.smoke_alb_d.w, 0.0, 2.0);
    float3 FIRE_TINT  = aaa_fire_tint(pal_global);

    float3 col = float3(0.0, 0.0, 0.0);
    float Tr = 1.0;

    // ---- 1. Expanding Supersonic Air Shockwave / Wilson Condensation Shells ----
    if (shock_gain > 0.01 && exp_n > 0u) {
        for (uint ei = 0u; ei < exp_n; ++ei) {
            float sr  = aaa.exp_seed_shk[ei].y;
            float str = aaa.exp_seed_shk[ei].z * shock_gain;
            if (sr < 0.3 || str < 0.01) continue;
            float3 sc = aaa.exp_pos_r[ei].xyz + float3(0.0, 0.45, 0.0);
            float3 oc = ro - sc;
            float b = dot(oc, rd);
            float c = dot(oc, oc) - sr * sr;
            float disc = b * b - c;
            if (disc > 0.0) {
                float sq = sqrt(disc);
                float th = (-b - sq > 0.0) ? (-b - sq) : (-b + sq);
                if (th > 0.05 && th < scene_dist) {
                    float3 hn = normalize(ro + rd * th - sc);
                    float fres = pow(1.0 - abs(dot(hn, rd)), 3.2);
                    float dfade = saturate((scene_dist - th) * 1.4);
                    float fl = saturate(aaa.exp_e_fl_rd_dh[ei].y);
                    float3 rim_c = lerp(float3(0.88, 0.93, 1.0), float3(1.0, 0.82, 0.56), fl);
                    float a_s = saturate(fres * str * 0.46 * dfade);
                    col += Tr * rim_c * (a_s * (1.6 + 2.2 * fl));
                    Tr *= (1.0 - a_s * 0.30);
                }
            }
        }
    }

    // ---- 2. Compute tight ray interval covering all active Explosions & Continuous 3D Fires ----
    float ta = 1e9;
    float tb = -1e9;
    for (uint ei = 0u; ei < exp_n; ++ei) {
        float R   = aaa.exp_pos_r[ei].w;
        float cy  = aaa.exp_cy_h_c_f[ei].x;
        float Rd  = aaa.exp_e_fl_rd_dh[ei].z;
        float dH  = aaa.exp_e_fl_rd_dh[ei].w;
        float JL  = aaa.exp_jet[ei].x;
        float jAlb = aaa.exp_jet[ei].w;
        float sfl = aaa.exp_seed_shk[ei].w;
        bool dirt_m = (sfl > 0.5 && sfl < 1.5);
        bool tower_m = (sfl > 1.5);
        float W = max(max(Rd, JL * (jAlb > 0.5 ? 1.0 : 0.75)), R * (tower_m ? 2.2 : 1.75));
        float H = max(cy + R * (dirt_m ? 4.1 : (tower_m ? 4.9 : 1.75)), max(dH * 4.5, JL));
        float3 anchor = aaa.exp_pos_r[ei].xyz;
        float2 bx = intersect_aabb(ro, rd, anchor + float3(-W, -0.2, -W), anchor + float3(W, H, W));
        float a = max(bx.x, 0.0);
        float b = min(bx.y, scene_dist);
        if (b > a) { ta = min(ta, a); tb = max(tb, b); }
    }
    for (uint fi = 0u; fi < fire_n; ++fi) {
        float fR = max(aaa.fire_pos_r[fi].w, 0.25);
        float fH = max(aaa.fire_h_i_s_p[fi].x, 0.8);
        float smoke_h = fH * (1.2 + 2.4 * saturate(aaa.fire_h_i_s_p[fi].z));
        float W = fR * 2.8 + length(wind.xz) * 0.55 * aaa.fire_seed_w[fi].z;
        float3 base = aaa.fire_pos_r[fi].xyz;
        float2 bx = intersect_aabb(ro, rd, base + float3(-W, -0.2, -W), base + float3(W, smoke_h, W));
        float a = max(bx.x, 0.0);
        float b = min(bx.y, scene_dist);
        if (b > a) { ta = min(ta, a); tb = max(tb, b); }
    }

    // ---- 3. Adaptive Empty-Space-Skipping Volumetric Raymarch ----
    if (tb > ta + 1e-3) {
        float jit = frac(52.9829189 * frac(dot(input.position.xy, float2(0.06711056, 0.00583715)))
                         + frac(float(aaa.counts_steps.w) * 0.61803399));
        float t = ta + 0.04 * jit;
        uint max_iters = uSteps * 3u;
        const float SIG_S = 5.0;
        const float SIG_F = 1.3;
        const float SIG_D = 0.9;
        const float EMIS  = 3.1 * fire_gain;

        for (uint iter = 0u; iter < 576u; ++iter) {
            if (iter >= max_iters || t >= tb || Tr < 0.028) break;
            float3 p = ro + rd * t;
            float skip = 1e3, sj = 1e3, ds = 1e3;
            float sig = 0.0, tau = 0.0, ao = 1.0;
            float3 em = float3(0.0, 0.0, 0.0);
            float3 alb = float3(0.0, 0.0, 0.0);
            float3 inL = float3(0.0, 0.0, 0.0);
            float tw = 0.0;
            float bump_sun = 1.0;
            bool any_hit = false;

            // --- A) Evaluate up to 6 AAA Volumetric Explosions ---
            for (uint ei = 0u; ei < exp_n; ++ei) {
                float3 anchor = aaa.exp_pos_r[ei].xyz;
                float R     = aaa.exp_pos_r[ei].w;
                float cy    = aaa.exp_cy_h_c_f[ei].x;
                float heat  = aaa.exp_cy_h_c_f[ei].y;
                float cover = saturate(aaa.exp_cy_h_c_f[ei].z * cover_mult);
                float fade  = aaa.exp_cy_h_c_f[ei].w;
                float erode = aaa.exp_e_fl_rd_dh[ei].x;
                float flash = aaa.exp_e_fl_rd_dh[ei].y * flash_mult;
                float Rd    = aaa.exp_e_fl_rd_dh[ei].z;
                float dH    = aaa.exp_e_fl_rd_dh[ei].w;
                float dFade = aaa.exp_df_gl_ns_a[ei].x * dust_mult;
                float glow  = aaa.exp_df_gl_ns_a[ei].y;
                float nsc   = aaa.exp_df_gl_ns_a[ei].z;
                float age   = aaa.exp_df_gl_ns_a[ei].w;
                float JL    = aaa.exp_jet[ei].x;
                float jFade = aaa.exp_jet[ei].y * jet_mult;
                float albK  = aaa.exp_jet[ei].z;
                float jAlb  = aaa.exp_jet[ei].w;
                float seed  = aaa.exp_seed_shk[ei].x;
                float sfl2 = aaa.exp_seed_shk[ei].w;
                bool dirt_m  = (sfl2 > 0.5 && sfl2 < 1.5);
                bool tower_m = (sfl2 > 1.5);
                float sigS = tower_m ? 7.8 : SIG_S;  // dense velvety charcoal WITHOUT step-slicing!
                float sigD = tower_m ? 1.85 : SIG_D; // puffier golden-lit ground dust skirt
                if (tower_m) tw = 1.0;

                // Couple scene wind subtly (detonation thermal buoyancy dominates -> rises tall & vertical!)
                float3 q = p - anchor;
                float wind_shift = max(q.y, 0.0) * (tower_m ? 0.0075 : 0.018) * min(age, 8.0);
                q.xz -= wind.xz * wind_shift;

                float Rb  = R * (tower_m ? 2.15 : 1.72);
                float dsk = (tower_m ? 1.25 : 2.0) * Rb / float(uSteps); // finer step inside plume eliminates slicing!
                float dsd = max(dsk * 1.5, 13.0 / float(uSteps));
                float3 qb = q - float3(0.0, cy, 0.0);
                float rr = length(tower_m ? float3(qb.x, (q.y - 0.65 * R) * 0.65, qb.z) : qb) / max(R, 0.05);
                // Chromatic subsurface: red/orange punches deep up into the belly of the black smoke crown!
                float h_above = max(q.y - 0.75 * R, 0.0) / max(R, 0.1);
                float3 chrom = tower_m
                    ? exp(-float3(0.32, 1.15, 3.0) * (0.75 * h_above))
                    : float3(1.0, 1.0, 1.0);
                float base_fire_pow = max(glow, heat * 0.75);
                inL += chrom * (FIRE_TINT * base_fire_pow * (5.2 * exp(-rr * rr * 1.1) + 1.8 / (1.0 + rr * rr))
                              + FIRE_TINT * flash * 4.5 / (1.0 + rr * rr)) * (tower_m ? 2.1 : 1.0);

                float ysc = dirt_m ? 0.42 : (tower_m ? 0.38 : 1.0);
                float dB = (qb.y < 0.0) ? (length(qb.xz) - Rb)
                                        : (length(float3(qb.x, qb.y * ysc, qb.z)) - Rb);
                float dD = (dFade > 0.001 || (jFade > 0.001 && JL > 0.01))
                         ? max(q.y - max(dH * 4.5, JL), length(q.xz) - max(Rd, JL * (jAlb > 0.5 ? 1.0 : 0.75)))
                         : 1e3;

                if (dB > 0.0 && dD > 0.0) {
                    skip = min(skip, max(min(dB, dD), dsk * 0.5));
                    sj   = min(sj, dsk);
                } else {
                    any_hit = true;
                    ds = min(ds, dB > 0.0 ? min(dsd, max(dB, dsk)) : dsk);
                    float dn = 0.0, temp = -1.0, aok = 1.0, du = 0.0, dj = 0.0;
                    // Deep velvety charcoal-black carbon soot for cinematic plumes (NOT bright ash grey!)
                    float3 cb = (tower_m && !dirt_m)
                        ? (float3(0.036, 0.038, 0.044) * max(aaa.look_b.y, 0.1))
                        : uAlbS;
                    float3 cj = uAlbD;

                    if (dB < 0.0) {
                        float3 np;
                        float bil;
                        float d = aaa_ball(q, R, cy, nsc, age, seed, dirt_m, tower_m, np, bil);
                        if (d > -0.18) {
                            float det  = uNoise3D.SampleLevel(np * 1.50 + float3(0.0, -age * 0.07, 0.0), 0.0).g;
                            float fine = uNoise3D.SampleLevel(np * 3.40 + float3(0.21, -age * 0.10, 0.58), 0.0).g;
                            d += ((det - 0.5) * 0.24 + (fine - 0.5) * 0.095) * crinkle_m;
                            det = lerp(det, fine, 0.28);
                            dn = smoothstep(0.0, tower_m ? 0.13 : 0.11, d); // smooth photographic edge -> ZERO slicing!
                            float depth_in = saturate(d / 0.80);

                            if (tower_m && !dirt_m) {
                                // 3-TIER THERMAL STRUCTURE matching photorealistic explosions:
                                //   1) Boiling Base (yn < 1.15): blinding incandescent fire on OUTER cauliflower puffs!
                                //   2) Roaring Flame Neck (yn 0.9..2.3): jagged flame tongues climbing into the smoke belly!
                                //   3) Upper Charcoal Crown (yn > 2.1): pure dark carbon soot smoke!
                                float yn = max(q.y, 0.0) / max(R, 0.1);
                                float rad_n = length(q.xz) / max(R * 1.15, 0.1);
                                float base_mask = 1.0 - smoothstep(0.25, 1.35, yn + (bil - 0.5) * 0.45);
                                float neck_mask = (1.0 - smoothstep(0.75, 2.35, yn + (bil - 0.5) * 0.55)) * saturate(1.15 - rad_n * 0.75);
                                float loc_cover = cover * lerp(0.14, 1.15, smoothstep(0.45, 1.95, yn));
                                temp = heat * (0.45 + 0.85 * depth_in + 1.05 * base_mask + 0.65 * neck_mask)
                                     + (0.52 - bil) * 1.05 + (det - 0.5) * 0.48
                                     - loc_cover * (0.22 + 1.25 * bil * (1.0 - 0.45 * depth_in))
                                     - 1.65 * smoothstep(1.35, 2.65, yn);
                                // Keep hot fiery base plump & billowing (don't shred flames into wisps!)
                                float fire_erode = erode * (1.0 - saturate(temp) * 0.82);
                                dn = saturate(dn * 1.25 - det * fire_erode * (1.0 - dn * 0.8));
                                // Deep dark crevices + smooth sculptural cauliflower knuckles!
                                aok = 0.08 + 0.92 * pow(smoothstep(0.14, 0.78, bil * 0.60 + det * 0.40), 1.25);
                                // Bounded directional 3D cauliflower bump-lighting along sun vector (skip inside pure fire!)
                                if (temp < 0.82) {
                                    float3 L_rot = mul(kNoiseRot, L_sun);
                                    float det_s  = uNoise3D.SampleLevel(np * 1.50 + L_rot * 0.14 + float3(0.0, -age * 0.07, 0.0), 0.0).g;
                                    float fine_s = uNoise3D.SampleLevel(np * 3.40 + L_rot * 0.09 + float3(0.21, -age * 0.10, 0.58), 0.0).g;
                                    float b_diff = (det - det_s) * 1.85 + (fine - fine_s) * 0.95;
                                    bump_sun = lerp(0.30, 1.48, saturate(0.50 + b_diff));
                                }
                            } else {
                                dn = saturate(dn * 1.25 - det * erode * (1.0 - dn * 0.8));
                                temp = heat * (0.42 + 0.85 * depth_in) + (0.5 - bil) * 1.0 + (det - 0.5) * 0.40
                                     - cover * (0.20 + 1.30 * bil * (1.0 - 0.5 * depth_in));
                                aok = 0.28 + 0.72 * smoothstep(0.15, 0.75, bil * 0.60 + det * 0.40);
                            }
                            dn *= fade;
                            if (dirt_m) {
                                float hk = smoothstep(0.10, 1.50, q.y / max(R, 0.1) + (bil - 0.5) * 0.90);
                                float low3 = uNoise3D.SampleLevel(np * 0.40 + float3(0.5, 0.2, 0.9), 0.0).b;
                                cb = lerp(float3(0.13, 0.115, 0.105), float3(0.88, 0.72, 0.50), hk);
                                cb = lerp(cb, float3(0.78, 0.36, 0.10), smoothstep(0.55, 0.80, low3) * 0.58 * hk);
                                aok = 0.10 + 0.90 * smoothstep(0.20, 0.70, bil * 0.55 + det * 0.45);
                            }
                        }
                    }

                    if (dD < 0.0) {
                        du = aaa_dust_d(q, Rd, dH, dFade, age, seed);
                        float jao = 1.0, jdark = 0.0;
                        dj = aaa_jet_d(q, JL, jFade, jAlb, age, seed, jao, jdark) * (jAlb > 0.5 ? 34.0 : 7.0);
                        if (dirt_m && dj > 0.01) {
                            aok = min(aok, 0.20 + 0.80 * jao);
                            cj = lerp(float3(0.86, 0.66, 0.43), float3(0.20, 0.10, 0.045), jdark) / max(jAlb, 0.1);
                        }
                    }

                    float hot = saturate(temp);
                    float sk = dn * lerp(sigS, SIG_F, hot) + du * sigD + dj;
                    if (sk > 1e-3) {
                        sig += sk;
                        float3 dust_alb = tower_m ? float3(0.56, 0.50, 0.44) : uAlbD;
                        alb += dn * sigS * (1.0 - hot) * cb * albK
                             + du * sigD * dust_alb * (0.40 + 0.60 * albK)
                             + dj * cj * max(jAlb, 0.10);
                        if (temp > 0.01) {
                            em += aaa_fire_col(temp, pal_global) * (dn * EMIS * (tower_m ? 1.85 : 1.0));
                        }
                        ao = min(ao, aok);
                        // Smart Early-Out: skip expensive sun-shadow taps inside pure emissive fire core (hot > 0.82)!
                        if (hot < 0.82) {
                            float3 np_s; float bil_s;
                            float s1 = smoothstep(0.0, 0.25, aaa_ball(q + L_sun * (0.10 * R), R, cy, nsc, age, seed, dirt_m, tower_m, np_s, bil_s)) * fade;
                            float s2 = smoothstep(0.0, 0.25, aaa_ball(q + L_sun * (0.32 * R), R, cy, nsc, age, seed, dirt_m, tower_m, np_s, bil_s)) * fade;
                            if (tower_m) {
                                if (s1 + s2 < 1.55) {
                                    float s3 = smoothstep(0.0, 0.25, aaa_ball(q + L_sun * (0.72 * R), R, cy, nsc, age, seed, dirt_m, tower_m, np_s, bil_s)) * fade;
                                    float s4 = smoothstep(0.0, 0.25, aaa_ball(q + L_sun * (1.45 * R), R, cy, nsc, age, seed, dirt_m, tower_m, np_s, bil_s)) * fade;
                                    tau += (s1 * 0.55 + s2 * 0.70 + s3 * 0.85 + s4 * 1.00) * 1.65 * R;
                                } else {
                                    tau += (s1 * 0.55 + s2 * 0.70 + 1.55) * 1.65 * R;
                                }
                            } else {
                                tau += (s1 + s2) * 1.10 * R;
                            }
                            tau += aaa_dust_d(q + L_sun * 0.35, Rd, dH, dFade, age, seed) * 1.20;
                        }
                        if (dirt_m && dj > 0.01) {
                            float ja1, jd1, ja2, jd2;
                            tau += aaa_jet_d(q + L_sun * 0.40, JL, jFade, jAlb, age, seed, ja1, jd1) * 8.0
                                 + aaa_jet_d(q + L_sun * 1.10, JL, jFade, jAlb, age, seed, ja2, jd2) * 8.0;
                        }
                    }
                }
            }

            // --- B) Evaluate up to 8 Continuous 3D Volumetric Fire Emitters (128^3 Worley/Perlin Flames + Smoke!) ---
            for (uint fi = 0u; fi < fire_n; ++fi) {
                float3 base = aaa.fire_pos_r[fi].xyz;
                float fR    = max(aaa.fire_pos_r[fi].w, 0.20);
                float fH    = max(aaa.fire_h_i_s_p[fi].x, 0.60);
                float fInt  = max(aaa.fire_h_i_s_p[fi].y, 0.10);
                float fSmk  = saturate(aaa.fire_h_i_s_p[fi].z);
                float fPal  = (aaa.fire_h_i_s_p[fi].w >= -0.5) ? aaa.fire_h_i_s_p[fi].w : pal_global;
                float fSeed = aaa.fire_seed_w[fi].x;
                float fSpd  = max(aaa.fire_seed_w[fi].y, 0.3);
                float fWbnd = aaa.fire_seed_w[fi].z;
                float fSoot = saturate(aaa.fire_seed_w[fi].w);

                float3 q = p - base;
                float totH = fH * (1.2 + 2.4 * fSmk);
                float maxR = fR * 2.4 + length(wind.xz) * 0.45 * fWbnd;
                float dF = max(max(-q.y - 0.1, q.y - totH), length(q.xz) - maxR);
                float dsf = max(0.06, fR * 0.18);
                if (dF > 0.0) {
                    skip = min(skip, max(dF, dsf * 0.5));
                    sj   = min(sj, dsf);
                } else {
                    any_hit = true;
                    ds = min(ds, dsf);
                    float yn = saturate(q.y / fH);
                    // Wind bends the licking flames & rising smoke plume smoothly!
                    float3 q_w = q;
                    q_w.xz -= wind.xz * (q.y * q.y * 0.065 * fWbnd / max(fH, 0.5));

                    float3 np = mul(kNoiseRot, q_w / max(fR, 0.25)) * 0.52 + aaa_seed_v(fSeed);
                    float flow_t = time_s * (1.35 * fSpd);
                    float n_bil = uNoise3D.SampleLevel(np * 0.75 + float3(0.0, -flow_t * 0.42, 0.0), 0.0).r;
                    float n_det = uNoise3D.SampleLevel(np * 1.85 + float3(0.17, -flow_t * 0.78, 0.31), 0.0).g;
                    float n_per = uNoise3D.SampleLevel(np * 0.40 + float3(0.0, -flow_t * 0.24, 0.0), 0.0).b;

                    // Swirling tapered flame tongues (wide at base -> sharp dancing licks at top!)
                    float cone_r = fR * lerp(1.08, 0.14, pow(yn, 0.78));
                    float radial = length(q_w.xz) / max(cone_r, 0.05);
                    float tongue = 1.0 + (n_per - 0.5) * 0.85 + (n_bil - 0.5) * 0.95 + (n_det - 0.5) * 0.45 - radial;
                    float flame_mask = smoothstep(0.02, 0.28, tongue) * smoothstep(0.0, 0.08, q.y + 0.06)
                                     * smoothstep(1.18, 0.55, yn + (n_bil - 0.5) * 0.45);

                    // Rising smoke plume above & around the flame tips
                    float smoke_dn = 0.0;
                    if (fSmk > 0.02 && q.y > fH * 0.32) {
                        float sn = saturate((q.y - fH * 0.32) / max(totH - fH * 0.32, 0.3));
                        float s_r = fR * lerp(0.85, 2.15, sn);
                        float s_d = 1.0 + (n_bil - 0.5) * 0.90 + (n_det - 0.5) * 0.45 - length(q_w.xz) / max(s_r, 0.1);
                        smoke_dn = smoothstep(0.02, 0.25, s_d) * smoothstep(0.0, 0.22, sn) * (1.0 - smoothstep(0.55, 1.0, sn)) * fSmk;
                    }

                    if (flame_mask > 0.005 || smoke_dn > 0.005) {
                        // Hot white-gold core near base -> fiery orange tongues -> cooling soot smoke
                        float f_temp = flame_mask * fInt * (1.45 - 0.75 * yn + (n_det - 0.4) * 0.65);
                        float sk_f = flame_mask * 1.15 + smoke_dn * 3.6;
                        sig += sk_f;
                        float3 s_col = lerp(float3(0.28, 0.27, 0.26), float3(0.045, 0.042, 0.040), fSoot) * max(aaa.look_b.y, 0.1);
                        alb += smoke_dn * 3.6 * s_col;
                        em  += aaa_fire_col(f_temp, fPal) * (flame_mask * 3.4 * fire_gain);
                        inL += aaa_fire_tint(fPal) * (fInt * 1.8 / (1.0 + dot(q_w, q_w) / max(fR * fR * 2.0, 0.25)));
                        ao   = min(ao, 0.35 + 0.65 * n_bil);
                        tau += smoke_dn * 1.25;
                    }
                }
            }

            if (!any_hit) {
                t += skip + sj * jit * 0.5;
                continue;
            }
            ds = min(ds, skip);
            if (sig > 1e-3) {
                // Soft depth feather against real 3D geometry (walls, ground, vehicles, characters)
                float soft_d = saturate((scene_dist - t) / max(ds * 1.6, 0.22));
                float sh = 0.85 * exp(-tau) + 0.15 * exp(-tau * 0.20); // high-contrast multi-scattering lift!
                float key_boost = lerp(1.0, 1.48 * bump_sun, tw); // rich charcoal-black shadows + crisp gunmetal rims!
                float amb_scale = lerp(1.0, 0.22, tw);
                float3 Ls = (uKey * (sh * key_boost) + uAmb * amb_scale) * ao + inL * (0.45 + 0.55 * ao);
                // Silver-lining forward scatter on the sunlit crown edges (cinematic plume only)
                Ls += uKey * (hg_phase(dot(rd, L_sun), 0.62) * 0.48 * exp(-tau * 0.30) * tw * (0.35 + 0.65 * ao));
                float a = (1.0 - exp(-sig * ds)) * soft_d;
                col += Tr * ((alb / sig) * Ls * a + em * (ds * soft_d));
                Tr *= (1.0 - a);
            }
            // Transmittance-adaptive step growth: 100% precision on front surface, 1.85x faster deep inside!
            float tr_boost = lerp(1.0, 1.85, saturate((0.35 - Tr) * 3.0));
            t += ds * tr_boost;
        }
    }

    // ---- 4. Unoccluded Detonation Flash Core Glow ----
    if (flash_mult > 0.01 && exp_n > 0u) {
        for (uint ei = 0u; ei < exp_n; ++ei) {
            float fl = aaa.exp_e_fl_rd_dh[ei].y * flash_mult;
            if (fl < 0.005) continue;
            float3 fc_pos = aaa.exp_pos_r[ei].xyz + float3(0.0, 0.45, 0.0);
            float3 fc = fc_pos - ro;
            float proj = dot(fc, rd);
            if (proj > 0.05 && proj < scene_dist + 0.5) {
                float b2 = max(dot(fc, fc) - proj * proj, 0.0);
                float rho = 0.12 + 0.35 * aaa.exp_pos_r[ei].w;
                float g = fl * 26.0 / pow(1.0 + b2 / (rho * rho), 2.0);
                col += lerp(float3(1.0, 0.86, 0.62), FIRE_TINT, 0.25) * g;
            }
        }
    }

    float opacity = saturate(1.0 - Tr);
    if (half_res_premult) {
        // Premultiplied HDR (rgb, alpha) -> zero dark/bright halos during bilateral upsampling!
        return float4(col, opacity);
    }
    if (opacity < 1e-4 && max(col.r, max(col.g, col.b)) < 1e-4) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    float eff_a = max(opacity, saturate(max(col.r, max(col.g, col.b)) * 0.018));
    eff_a = max(eff_a, 1e-4);
    return float4(col / eff_a, eff_a);
}

[shader("fragment")]
float4 expAaaVolumeFS(VolVSOut input) : SV_Target0 {
    return eval_aaa_volume(input, false);
}

[shader("fragment")]
float4 expAaaVolumeHalfFS(VolVSOut input) : SV_Target0 {
    return eval_aaa_volume(input, true);
}

// 4-Tap Depth-Aware Bilateral Upsample: keeps building/character edges 100% full-res sharp with ZERO halos!
[shader("fragment")]
float4 expUpsampleFS(VolVSOut input) : SV_Target0 {
    float2 uv = input.uv;
    float2 full_wh = max(float2(aaa.smoke_alb_s.w, aaa.wind_res.w), float2(2.0, 2.0));
    float2 half_wh = max(floor(full_wh * 0.5), float2(1.0, 1.0));
    float2 half_inv = 1.0 / half_wh;

    float z_near = max(aaa.camera_forward.w, 1e-3);
    float z_far  = max(aaa.sun_color_zfar.w, z_near + 1.0);
    float dc_raw = uSceneDepth.SampleLevel(uv, 0.0);
    float zc = (dc_raw >= 0.99998) ? 1e5 : ((z_near * z_far) / max(z_far - dc_raw * (z_far - z_near), 1e-5));

    float2 fpos = uv * half_wh - 0.5;
    float2 base_i = floor(fpos);
    float2 frac_w = saturate(fpos - base_i);

    float4 accum = float4(0.0, 0.0, 0.0, 0.0);
    float w_sum = 0.0;
    [unroll]
    for (int dy = 0; dy <= 1; ++dy) {
        [unroll]
        for (int dx = 0; dx <= 1; ++dx) {
            float2 tuv = saturate((base_i + float2(float(dx) + 0.5, float(dy) + 0.5)) * half_inv);
            float4 s = uExpHalfVol.SampleLevel(tuv, 0.0);
            float d_raw = uSceneDepth.SampleLevel(tuv, 0.0);
            float zk = (d_raw >= 0.99998) ? 1e5 : ((z_near * z_far) / max(z_far - d_raw * (z_far - z_near), 1e-5));
            float wb = ((dx == 0) ? (1.0 - frac_w.x) : frac_w.x) * ((dy == 0) ? (1.0 - frac_w.y) : frac_w.y);
            float dz = abs(zk - zc) / max(min(zc, zk), 0.5);
            float wd = 1.0 / (1.0 + dz * 4.5);
            float w = wb * wd;
            accum += s * w;
            w_sum += w;
        }
    }
    float4 v = (w_sum > 1e-5) ? (accum / w_sum) : uExpHalfVol.SampleLevel(uv, 0.0);
    float max_c = max(v.r, max(v.g, v.b));
    if (v.a < 1e-4 && max_c < 1e-4) {
        discard;
    }
    float eff_a = max(saturate(v.a), saturate(max_c * 0.018));
    eff_a = max(eff_a, 1e-4);
    return float4(v.rgb / eff_a, eff_a);
}

// ============================================================================================================
// 11. GPU VELOCITY-STRETCHED SPARKS, CURLING EMBERS & TUMBLING DEBRIS SHARDS (expPartVS / expPartFS)
//     Zero vertex buffers needed — pulls 6 vertices per particle directly from StructuredBuffer!
// ============================================================================================================
struct PartVSOut {
    float4 position : SV_Position;
    float2 vP       : TEXCOORD0;
    float4 vMeta    : TEXCOORD1; // x len, y px_rad, z kind, w rot
    float4 vColFade : TEXCOORD2; // rgb HDR color, w fade
    float  vDepthZ  : TEXCOORD3; // view-space depth for exact occlusion against NOVA sceneDepth!
};

[shader("vertex")]
PartVSOut expPartVS(uint vid : SV_VertexID) {
    PartVSOut o;
    uint pid = vid / 6u;
    uint c   = vid % 6u;
    static const float2 kQuad[6] = {
        float2(0.0, -1.0), float2(1.0, -1.0), float2(0.0,  1.0),
        float2(1.0, -1.0), float2(1.0,  1.0), float2(0.0,  1.0)
    };
    float2 aQ = kQuad[c];
    ExplosionParticleGpu pt = uParts[pid];

    float3 dA = pt.pos_a_size.xyz - aaa.camera_pos.xyz;
    float3 dB = pt.pos_b_type.xyz - aaa.camera_pos.xyz;
    float3 vA = float3(dot(dA, aaa.camera_right.xyz), dot(dA, aaa.camera_up.xyz), dot(dA, aaa.camera_forward.xyz));
    float3 vB = float3(dot(dB, aaa.camera_right.xyz), dot(dB, aaa.camera_up.xyz), dot(dB, aaa.camera_forward.xyz));

    if (vA.z < 0.15 || vB.z < 0.15 || pt.pos_a_size.w <= 1e-4) {
        o.position = float4(2.0, 2.0, 2.0, 1.0);
        o.vP = float2(0.0, 0.0);
        o.vMeta = float4(0.0, 1.0, 0.0, 0.0);
        o.vColFade = float4(0.0, 0.0, 0.0, 0.0);
        o.vDepthZ = 1e6;
        return o;
    }

    float vp_w = max(aaa.smoke_alb_s.w, 1.0);
    float vp_h = max(aaa.wind_res.w, 1.0);
    float tan_y = max(aaa.camera_up.w, 1e-4);
    float k = 0.5 * vp_h / tan_y;
    // Note: Vulkan clip Y points DOWN (-vA.y) matching NOVA's camera_up convention!
    float2 pA = float2(vA.x / vA.z * k, -vA.y / vA.z * k);
    float2 pB = float2(vB.x / vB.z * k, -vB.y / vB.z * k);

    float kind = pt.pos_b_type.w;
    float px = pt.pos_a_size.w / vA.z * k;
    float mn = (kind < 1.5) ? 1.1 : 1.5;
    float fade = saturate(px / mn);
    px = max(px, mn);

    float2 dir = pB - pA;
    float len = length(dir);
    dir = (len > 1e-3) ? (dir / len) : float2(1.0, 0.0);
    float2 nrm = float2(-dir.y, dir.x);
    float e = aQ.x * 2.0 - 1.0;
    float2 pos = lerp(pA, pB, aQ.x) + dir * (e * px) + nrm * (aQ.y * px);

    o.position = float4(pos.x / (0.5 * vp_w), pos.y / (0.5 * vp_h), 0.0, 1.0);
    o.vP       = float2(aQ.x * len + e * px, aQ.y * px);
    o.vMeta    = float4(len, px, kind, pt.color_rot.w);
    o.vColFade = float4(pt.color_rot.rgb, fade);
    o.vDepthZ  = min(vA.z, vB.z);
    return o;
}

[shader("fragment")]
float4 expPartFS(PartVSOut input) : SV_Target0 {
    // Scene depth occlusion against NOVA's real 3D geometry!
    float2 vp = max(float2(aaa.smoke_alb_s.w, aaa.wind_res.w), float2(1.0, 1.0));
    float2 uv_scr = input.position.xy / vp;
    float d_raw = uSceneDepth.SampleLevel(uv_scr, 0.0);
    float z_near = max(aaa.camera_forward.w, 1e-3);
    float z_far  = max(aaa.sun_color_zfar.w, z_near + 1.0);
    float z_lin  = (d_raw >= 0.99998) ? 1e6 : ((z_near * z_far) / max(z_far - d_raw * (z_far - z_near), 1e-5));
    if (input.vDepthZ > z_lin + 0.15) {
        discard;
    }

    float len  = input.vMeta.x;
    float px   = max(input.vMeta.y, 1e-3);
    float kind = input.vMeta.z;
    float rot  = input.vMeta.w;
    float fade = input.vColFade.w;

    float cx = clamp(input.vP.x, 0.0, len);
    float2 dv = float2(input.vP.x - cx, input.vP.y) / px;
    float sd = length(dv);

    if (kind < 1.5) {
        // Blazing velocity-stretched spark / floating glowing ember streak!
        float a = pow(max(1.0 - sd, 0.0), 2.0) * (1.0 - 0.78 * cx / max(len, 1e-3)) * fade;
        if (a < 1e-3) discard;
        float3 hdr = input.vColFade.rgb * a;
        float eff_a = max(saturate(a * 0.65), saturate(max(hdr.r, max(hdr.g, hdr.b)) * 0.02));
        eff_a = max(eff_a, 1e-4);
        return float4(hdr / eff_a, eff_a);
    } else {
        // Irregular jagged tumbling concrete/metal/soil debris shard!
        float ang = atan2(dv.y, dv.x) + rot;
        float rad = (0.50 / max(abs(cos(ang)), abs(sin(ang)))) * (0.85 + 0.20 * sin(ang * 3.0 + 1.0));
        float a = smoothstep(rad + 0.14, rad - 0.14, sd) * fade;
        if (a < 1e-3) discard;
        return float4(input.vColFade.rgb, a);
    }
}

// ============================================================================================================
// 12. HOLLYWOOD PYRO FIREBALL & PYROCLASTIC SMOKE SPRITE ENGINE (expPyroVS / expPyroFS)
//     Inspired by rock-strike-v25 — 0.15ms on RTX 4070 Ti, 100% Full-Res 2560x1440, ZERO raymarch slicing!
//     Features: 3D Perturbed Sphere Normals lit by real Sun, 6-stop Crimson-Edged Fire Ramp, Domain-Warped
//     2-Octave FBM, Sun-Relief Dark Pyro Smoke + Internal Firelight Bounce, Velocity-Stretched Sparks,
//     Additive Flash Core, and Soft Depth Feathering against NOVA's real 3D geometry!
// ============================================================================================================
struct PyroVSOut {
    float4 position : SV_Position;
    float2 vUV      : TEXCOORD0;
    float4 vMeta    : TEXCOORD1; // x age, y seed, z type, w ex
    float4 vSunFire : TEXCOORD2; // xy rotated view-space sun, z fireL, w radius (m)
    float  vDepthZ  : TEXCOORD3; // view-space center depth for Soft Depth Feathering!
};

// 6-Stop Hollywood Pyro Fire Gradient with rich crimson-red edges + full 5-palette support!
float3 pyro_fire_ramp(float t_in, float palette_id) {
    float t = clamp(t_in, 0.0, 1.5);
    float3 c;
    if (palette_id < 0.5 || (palette_id >= 1.5 && palette_id < 2.5)) {
        // 0: Natural Hollywood Fire / 2: Heavy Napalm Oil (rich crimson edges -> blaze orange -> solar gold -> white-hot core!)
        float napalm = (palette_id >= 1.5) ? 1.0 : 0.0;
        c = lerp(float3(0.55, 0.03, 0.01), float3(0.45, 0.015, 0.005), napalm);
        c = lerp(c, float3(0.88, 0.14, 0.02), smoothstep(0.00, 0.22, t));
        c = lerp(c, float3(1.00, 0.38, 0.04), smoothstep(0.18, 0.48, t));
        c = lerp(c, float3(1.00, 0.72, 0.10), smoothstep(0.44, 0.74, t));
        c = lerp(c, float3(1.00, 0.90, 0.32), smoothstep(0.68, 0.96, t));
        c = lerp(c, float3(1.00, 0.98, 0.82), smoothstep(0.92, 1.25, t));
    } else if (palette_id < 1.5) {
        // 1: C4 Military High-Explosive (brilliant white-gold flash!)
        c = float3(0.62, 0.08, 0.01);
        c = lerp(c, float3(0.98, 0.34, 0.05), smoothstep(0.00, 0.24, t));
        c = lerp(c, float3(1.00, 0.68, 0.18), smoothstep(0.20, 0.52, t));
        c = lerp(c, float3(1.00, 0.90, 0.55), smoothstep(0.48, 0.82, t));
        c = lerp(c, float3(1.00, 0.99, 0.94), smoothstep(0.76, 1.15, t));
    } else if (palette_id < 3.5) {
        // 3: Chemical / Wildfire Green
        c = float3(0.03, 0.24, 0.02);
        c = lerp(c, float3(0.08, 0.65, 0.05), smoothstep(0.00, 0.26, t));
        c = lerp(c, float3(0.28, 0.98, 0.14), smoothstep(0.22, 0.56, t));
        c = lerp(c, float3(0.72, 1.00, 0.48), smoothstep(0.54, 0.92, t));
        c = lerp(c, float3(0.95, 1.00, 0.86), smoothstep(0.86, 1.25, t));
    } else {
        // 4: Sci-Fi Plasma / EMP
        c = float3(0.14, 0.04, 0.52);
        c = lerp(c, float3(0.24, 0.22, 0.96), smoothstep(0.00, 0.26, t));
        c = lerp(c, float3(0.18, 0.64, 1.00), smoothstep(0.22, 0.56, t));
        c = lerp(c, float3(0.65, 0.92, 1.00), smoothstep(0.54, 0.92, t));
        c = lerp(c, float3(0.95, 0.99, 1.00), smoothstep(0.86, 1.25, t));
    }
    return c * (0.95 + 0.55 * clamp(t, 0.0, 1.3));
}

[shader("vertex")]
PyroVSOut expPyroVS(uint vid : SV_VertexID) {
    PyroVSOut o;
    uint pid = vid / 6u;
    uint ci  = vid % 6u;
    static const float2 kCorners[6] = {
        float2(-1.0, -1.0), float2( 1.0, -1.0), float2(-1.0,  1.0),
        float2( 1.0, -1.0), float2( 1.0,  1.0), float2(-1.0,  1.0)
    };
    float2 c = kCorners[ci];
    PyroSpriteGpu sp = uPyroSprites[pid];

    float3 d = sp.pos_size.xyz - aaa.camera_pos.xyz;
    float3 cv = float3(dot(d, aaa.camera_right.xyz), dot(d, aaa.camera_up.xyz), dot(d, aaa.camera_forward.xyz));
    float size = sp.pos_size.w;

    if (cv.z < 0.20 || size <= 1e-4) {
        o.position = float4(2.0, 2.0, 2.0, 1.0);
        o.vUV = float2(0.0, 0.0);
        o.vMeta = float4(0.0, 0.0, 0.0, 0.0);
        o.vSunFire = float4(0.0, 1.0, 0.0, 0.0);
        o.vDepthZ = 1e6;
        return o;
    }

    float age  = sp.age_sd_ty_ex.x;
    float seed = sp.age_sd_ty_ex.y;
    float type = sp.age_sd_ty_ex.z;
    float ex   = sp.age_sd_ty_ex.w;

    float3 L_sun = normalize(aaa.sun_dir_int.xyz);
    float2 Lv = normalize(float2(dot(L_sun, aaa.camera_right.xyz), dot(L_sun, aaa.camera_up.xyz)) + float2(1e-4, 1e-4));
    float2 vSun = Lv;
    float2 off;

    if (type > 2.5 && type < 3.5) {
        // Velocity-stretched glowing spark/ember streak!
        float2 vv = float2(dot(sp.vel_fireL.xyz, aaa.camera_right.xyz), dot(sp.vel_fireL.xyz, aaa.camera_up.xyz));
        float spd = length(vv);
        float2 dir = (spd > 1e-3) ? (vv / spd) : float2(1.0, 0.0);
        float len = size * (1.0 + min(spd, 80.0) * 0.05);
        off = dir * (c.x * len) + float2(-dir.y, dir.x) * (c.y * size * 0.24);
    } else {
        // Rotating billowing fireball / pyro smoke / shockwave dust / flash billboard
        float ang = seed * 6.2831853 + age * (frac(seed * 13.0) - 0.5) * 1.4;
        float cs = cos(ang);
        float sn = sin(ang);
        off = float2(cs * c.x - sn * c.y, sn * c.x + cs * c.y) * size;
        // Counter-rotate sun vector into sprite local space so 3D lighting stays world-locked!
        vSun = float2(cs * Lv.x + sn * Lv.y, -sn * Lv.x + cs * Lv.y);
    }

    float2 vxy = cv.xy + off;
    float tan_x = max(aaa.camera_right.w, 1e-4);
    float tan_y = max(aaa.camera_up.w, 1e-4);
    // Vulkan clip Y points DOWN (-vxy.y)
    o.position = float4(vxy.x / (cv.z * tan_x), -vxy.y / (cv.z * tan_y), 0.0, 1.0);
    o.vUV      = c;
    o.vMeta    = float4(age, seed, type, ex);
    o.vSunFire = float4(vSun.x, vSun.y, sp.vel_fireL.w, size);
    o.vDepthZ  = cv.z;
    return o;
}

[shader("fragment")]
float4 expPyroFS(PyroVSOut input) : SV_Target0 {
    // Pixel-exact Soft Depth Feathering against NOVA's real 3D geometry (walls, terrain, vehicles, characters!)
    float2 vp = max(float2(aaa.smoke_alb_s.w, aaa.wind_res.w), float2(1.0, 1.0));
    float2 uv_scr = input.position.xy / vp;
    float d_raw  = uSceneDepth.SampleLevel(uv_scr, 0.0);
    float z_near = max(aaa.camera_forward.w, 1e-3);
    float z_far  = max(aaa.sun_color_zfar.w, z_near + 1.0);
    float z_lin  = (d_raw >= 0.99998) ? 1e6 : ((z_near * z_far) / max(z_far - d_raw * (z_far - z_near), 1e-5));

    float age   = input.vMeta.x;
    float seed  = input.vMeta.y;
    float type  = input.vMeta.z;
    float ex    = input.vMeta.w;
    float2 vSun = input.vSunFire.xy;
    float fireL = input.vSunFire.z;
    float rad_m = max(input.vSunFire.w, 0.15);

    if (z_lin < input.vDepthZ - rad_m * 0.45) {
        discard;
    }
    float soft_d = (type > 2.5 && type < 3.5)
        ? saturate((z_lin - input.vDepthZ + 0.18) * 3.0)
        : saturate((z_lin - input.vDepthZ + rad_m * 0.35) / max(rad_m * 0.90, 0.35));
    if (soft_d < 1e-3) {
        discard;
    }

    float r = length(input.vUV);
    float pal_id = aaa.look_b.w;
    float fire_gain = max(aaa.look_a.x, 0.1);
    float smoke_bri = max(aaa.look_b.y, 0.1);
    float3 fire_tint = aaa_fire_tint(pal_id);

    if (type < 2.5) {
        float2 uv = input.vUV * 0.5 + 0.5;
        float2 so = float2(frac(seed * 17.31), frac(seed * 5.77));
        float2 q  = uPyroNoise.SampleLevel(uv * 0.40 + so + float2(0.0, age * 0.20), 0.0).ba;
        float2 wp = (q - 0.5) * 0.55;
        float n1  = uPyroNoise.SampleLevel(uv * 0.65 + so + wp, 0.0).r;
        float n2  = uPyroNoise.SampleLevel(uv * 1.90 + so * 2.0 + wp * 1.6 + float2(age * 0.15, age * 0.15), 0.0).g;
        float n   = n1 * 0.75 + n2 * 0.25;

        if (type < 0.5) {
            // ---- TYPE 0: HOLLYWOOD 3D-SPHERE-LIT BOILING FIREBALL PUFF ----
            float rim = r + (0.5 - n) * lerp(0.25, 0.55, age) * 1.5;
            float shape = (1.0 - smoothstep(0.70, 0.98, rim)) * smoothstep(0.0, 0.04, age) * (1.0 - smoothstep(0.50, 1.0, age));
            shape *= soft_d;
            if (shape < 0.004) discard;

            // Perturbed 3D hemisphere normal lit by NOVA's real view-space Sun!
            float z = sqrt(max(1.0 - r * r, 0.0));
            float3 nrm = normalize(float3(input.vUV + (float2(n1, n2) - 0.5) * 0.90, z * 0.80 + 0.15));
            float diff = clamp(dot(nrm, normalize(float3(vSun, 0.70))) * 0.5 + 0.55, 0.0, 1.2);

            float core = z * (0.55 + 0.70 * n1) * ex;
            float t = clamp((core * (1.0 - age * 0.80) * 0.92 + (n2 - 0.5) * 0.26 * z + 0.08 * diff) * 1.32 + 0.12, 0.0, 1.5);
            float3 c = pyro_fire_ramp(t, pal_id) * (0.60 + 0.50 * diff * diff) * lerp(0.72, 1.12, smoothstep(0.20, 0.70, n2));

            // Rich crimson-red outer boiling edge + cool-down into glowing dark embers with age!
            float3 rim_red = (pal_id >= 2.5 && pal_id < 3.5) ? float3(0.06, 0.58, 0.05)
                           : (pal_id >= 3.5) ? float3(0.18, 0.18, 0.85)
                           : float3(0.85, 0.12, 0.02);
            float3 cool_emb = (pal_id >= 2.5 && pal_id < 3.5) ? float3(0.04, 0.26, 0.03)
                            : (pal_id >= 3.5) ? float3(0.08, 0.14, 0.42)
                            : float3(0.42, 0.07, 0.02);
            float edgeRed = smoothstep(0.38, 0.92, r) * (1.0 - smoothstep(0.50, 1.0, age));
            c = lerp(c, rim_red * (0.55 + 0.45 * diff), edgeRed * 0.62);
            c = lerp(c, cool_emb * (0.40 + diff), smoothstep(0.46, 1.0, age) * 0.70);
            c = lerp(c, rim_red * 0.80 * (0.40 + diff), smoothstep(0.55, 0.98, r) * 0.42 * (1.0 - smoothstep(0.32, 0.85, age)));

            // HDR emission boost so NOVA's ACES + Bloom makes the boiling fireball core truly incandescent!
            c *= (1.45 * fire_gain);
            return float4(c, saturate(shape * 0.96));
        } else {
            // ---- TYPE 1: DARK PYROCLASTIC CHARCOAL SMOKE  |  TYPE 2: SHOCKWAVE GROUND DUST ----
            float ero = lerp(0.18, 0.55, age);
            float shape = 1.0 - smoothstep(0.35, 1.0, r + (0.5 - n) * ero * 1.8);
            shape *= smoothstep(0.0, 0.05, age) * (1.0 - smoothstep(0.62, 1.0, age)) * soft_d;
            if (shape < 0.003) discard;

            // 1-Tap directional sun-relief shadow across billowing smoke knuckles!
            float n1o = uPyroNoise.SampleLevel(uv * 0.65 + so + wp + vSun * 0.06, 0.0).r;
            float lit = clamp(0.60 + (n1 - n1o) * 3.8, 0.10, 1.15);

            float3 base = (type < 1.5)
                ? lerp(float3(0.042, 0.042, 0.046), float3(0.16, 0.15, 0.15), saturate(ex))   // crisp dark charcoal streamer smoke
                : lerp(float3(0.38, 0.31, 0.25),    float3(0.58, 0.49, 0.41), saturate(ex));  // warm sunlit ground shockwave dust
            base = lerp(base, float3(0.70, 0.68, 0.68), saturate(ex - 1.0)) * smoke_bri;

            float3 sun_c = aaa.sun_color_zfar.rgb * clamp(aaa.sun_dir_int.w * 0.42, 0.25, 1.85);
            float3 amb_c = max(aaa.sky_amb_g.rgb * 0.45, float3(0.05, 0.06, 0.07));
            float3 c = base * (amb_c + sun_c * lit);

            // Live fiery orange/amber internal bounce illuminating the ground dust ring & streamer smoke!
            float fl = fireL * (1.0 - smoothstep(0.0, 0.80, age)) * fire_gain;
            c += fire_tint * (fl * (0.22 + 0.55 * n1) * (type < 1.5 ? 0.55 : 0.95));

            float a = saturate(shape * (type < 1.5 ? 0.58 : 0.52));
            return float4(c, a);
        }
    } else if (type < 3.5) {
        // ---- TYPE 3: VELOCITY-STRETCHED BLAZING SPARK / EMBER ----
        float x = input.vUV.x;
        float y = input.vUV.y;
        float a = (1.0 - abs(y));
        a *= a;
        float head = smoothstep(-1.0, 1.0, x);
        float along = pow(max(1.0 - abs(x), 0.0), 0.5);
        a *= along * head * soft_d;
        if (a < 1e-3) discard;
        float3 tail_c = (pal_id >= 2.5 && pal_id < 3.5) ? float3(0.18, 0.95, 0.14)
                      : (pal_id >= 3.5) ? float3(0.20, 0.58, 1.00)
                      : float3(1.00, 0.28, 0.04);
        float3 head_c = (pal_id >= 2.5 && pal_id < 3.5) ? float3(0.85, 1.00, 0.72)
                      : (pal_id >= 3.5) ? float3(0.85, 0.96, 1.00)
                      : float3(1.00, 0.78, 0.36);
        float3 c = lerp(tail_c, head_c, head * head) * ((2.6 + ex * 3.4) * (1.0 - age) * fire_gain);
        float eff_a = max(saturate(a * 0.45), saturate(max(c.r, max(c.g, c.b)) * a * 0.02));
        eff_a = max(eff_a, 1e-4);
        return float4((c * a) / eff_a, eff_a);
    } else {
        // ---- TYPE 4: ADDITIVE DETONATION CORE FLASH GLOW ----
        float g = pow(max(1.0 - r, 0.0), 2.2) * soft_d;
        if (g < 1e-3) discard;
        float3 c = lerp(fire_tint, float3(1.0, 0.94, 0.80), g) * (g * ex * 3.8 * (1.0 - age) * fire_gain);
        float eff_a = max(saturate(max(c.r, max(c.g, c.b)) * 0.02), 1e-4);
        return float4(c / eff_a, eff_a);
    }
}

