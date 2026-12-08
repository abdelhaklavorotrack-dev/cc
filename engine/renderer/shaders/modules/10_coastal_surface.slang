// NOVA Coastal water — main-pass blend of the GPU spectral ocean (09) with the shallow-water grid
// (shallow_water.slang) near shores. Included after 09 so 02's water helpers can call it.
// Mirrors nova::physics::CoastalWater (physics/src/coastal_water.cpp):
//     surface = sea + ocean_elevation * shoaling(depth) + w_blend * (swe pressure surface - sea)
// Everything is guarded by coastal_enabled(); when off, the ocean / legacy paths are untouched.
// Bindings 39-42 are a separate range above 09's 35-38 (see shallow_water_gpu.hpp).
//   39 uniform CoastalRenderParams         40 swe surface  (rgba32f): w - sea, u, v, foam
//   41 swe aux (rgba16f): breaking, wetness, h, -          42 bathymetry (r32f), linear filter required

struct CoastalRenderParams {     // std140, 96 bytes (mirrors CoastalRenderUniform)
    float4 swe_rect;             // x grid origin x, y origin z, z 1/(nx*dx), w 1/(nz*dx)
    float4 swe_cells;            // x nx, y nz, z cell size, w blend cells
    float4 bathy_rect;           // x origin x, y origin z, z 1/(w*texel), w 1/(h*texel)
    float4 ocean;                // x peak omega, y deep group speed, z Hs, w min depth taper
    float4 look;                 // x sea level, y wet-sand darkening, z shore foam, w swe foam
    uint4 flags;                 // x coastal_enabled
};

[[vk::binding(39, 0)]] ConstantBuffer<CoastalRenderParams> coastal_u;
[[vk::binding(40, 0)]] Sampler2D<float4> swe_surface_tex;
[[vk::binding(41, 0)]] Sampler2D<float4> swe_aux_tex;
[[vk::binding(42, 0)]] Sampler2D<float>  coastal_bathy_tex;

bool coastal_enabled() { return coastal_u.flags.x != 0u; }

// Bed height at p.xz; deep water (-1000 m, as CoastalWater without bathymetry) outside the texture.
float coastal_bed(float2 xz) {
    const float2 uv = (xz - coastal_u.bathy_rect.xy) * coastal_u.bathy_rect.zw;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) return -1000.0;
    return coastal_bathy_tex.SampleLevel(uv, 0.0);
}

// ---- shoaling: identical to CoastalWater::shoaling (linear theory at the peak wavenumber) ----------
float coastal_wavenumber(float omega, float depth) {
    const float g = 9.81;
    const float k_deep = omega * omega / g;
    float k = k_deep / sqrt(tanh(k_deep * depth));
    for (int it = 0; it < 12; ++it) {
        const float th = tanh(k * depth);
        const float f = g * k * th - omega * omega;
        const float sech2 = 1.0 - th * th;
        const float df = g * (th + k * depth * sech2);
        const float kn = k - f / df;
        k = kn > 0.0 ? kn : 0.5 * k;
    }
    return k;
}

float coastal_shoaling(float depth) {
    const float taper_d = coastal_u.ocean.w;
    const float omega = coastal_u.ocean.x;
    if (depth <= taper_d || omega <= 0.0) return 0.0;
    const float k = coastal_wavenumber(omega, depth);
    const float x = 2.0 * k * depth;
    const float ratio = x > 40.0 ? 0.0 : x / sinh(x);
    const float cg = 0.5 * omega / k * (1.0 + ratio);
    float ks = sqrt(coastal_u.ocean.y / cg);
    if (coastal_u.ocean.z > 0.0) ks = min(ks, 0.78 * depth / coastal_u.ocean.z);
    return ks * smoothstep(taper_d, 4.0 * taper_d, depth);
}

float coastal_ocean_scale(float3 p) {
    return coastal_shoaling(coastal_u.look.x - coastal_bed(p.xz));
}

// Blend weight of the shallow-water grid: 0 outside, smoothstep(0, blend_cells, distance to the edge in cells).
float coastal_swe_weight(float2 xz) {
    const float2 f = (xz - coastal_u.swe_rect.xy) / coastal_u.swe_cells.z;
    const float edge = min(min(f.x, coastal_u.swe_cells.x - f.x), min(f.y, coastal_u.swe_cells.y - f.y));
    if (edge <= 0.0) return 0.0;
    if (coastal_u.swe_cells.w <= 0.0) return 1.0;
    return smoothstep(0.0, coastal_u.swe_cells.w, edge);
}

float2 coastal_swe_uv(float2 xz) { return (xz - coastal_u.swe_rect.xy) * coastal_u.swe_rect.zw; }

// swe disturbance (pressure surface - sea), unblended, bilinear between cell centres (clamped).
float coastal_swe_surface(float2 xz) { return swe_surface_tex.SampleLevel(coastal_swe_uv(xz), 0.0).x; }

// Displacement of the surface point with rest position p: shoaled ocean displacement + swe disturbance.
float3 coastal_displacement(float3 p, float3 ocean_disp) {
    if (!coastal_enabled()) return ocean_disp;
    float3 d = ocean_disp * coastal_ocean_scale(p);
    const float w = coastal_swe_weight(p.xz);
    if (w > 0.0) d.y += w * coastal_swe_surface(p.xz);
    return d;
}

// Normal from the ocean normal (slope scaled by shoaling) plus the swe surface gradient.
float3 coastal_normal(float3 p, float3 ocean_n) {
    if (!coastal_enabled()) return ocean_n;
    const float ks = coastal_ocean_scale(p);
    float2 s = -ocean_n.xz / max(ocean_n.y, 1e-3) * ks;
    const float w = coastal_swe_weight(p.xz);
    if (w > 0.0) {
        const float e = coastal_u.swe_cells.z;
        const float gx = (coastal_swe_surface(p.xz + float2(e, 0.0)) - coastal_swe_surface(p.xz - float2(e, 0.0))) / (2.0 * e);
        const float gz = (coastal_swe_surface(p.xz + float2(0.0, e)) - coastal_swe_surface(p.xz - float2(0.0, e))) / (2.0 * e);
        s += w * float2(gx, gz);
    }
    return normalize(float3(-s.x, 1.0, -s.y));
}

// Foam: max(ocean foam * shoaling, swe foam) like CoastalWater::foam_at, plus the breaking intensity
// as shore foam. `ocean_foam_mask` is whatever the caller already computed for the ocean.
float coastal_foam(float3 p, float ocean_foam_mask) {
    if (!coastal_enabled()) return ocean_foam_mask;
    float f = ocean_foam_mask * coastal_ocean_scale(p);
    const float w = coastal_swe_weight(p.xz);
    if (w > 0.0) {
        const float2 uv = coastal_swe_uv(p.xz);
        const float swe_f = swe_surface_tex.SampleLevel(uv, 0.0).w * coastal_u.look.w;
        const float brk = swe_aux_tex.SampleLevel(uv, 0.0).x * coastal_u.look.z;
        f = max(f, saturate(max(swe_f, brk)));
    }
    return f;
}

// Wetness of dry ground [0, 1]: max(prev * decay, water was here) from the swe grid, 0 outside it.
float coastal_wetness(float3 p) {
    if (!coastal_enabled()) return 0.0;
    const float w = coastal_swe_weight(p.xz);
    if (w <= 0.0) return 0.0;
    return saturate(swe_aux_tex.SampleLevel(coastal_swe_uv(p.xz), 0.0).y) * w;
}
