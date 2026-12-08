// NOVA Geometry (VGEO) — Phase 3: Conservative GPU Hierarchical-Z (HZB) Depth Pyramid Atlas
// Single R32_Float atlas (768x256 = 512x256 mip0 + mips 1..8 packed cleanly at x>=512) -> 0.75 MB VRAM!
// Standard Vulkan 0..1 depth (0=near, 1=far): each mip stores the conservative MAX depth of its footprint.

struct HzbPush {
    uint4 dims;    // x=src_w, y=src_h, z=dst_w, w=dst_h
    uint4 offsets; // x=src_ox, y=src_oy, z=dst_ox, w=dst_oy
};

[[vk::binding(0, 0)]] Sampler2D<float> src_depth;
[[vk::binding(1, 0)]] RWTexture2D<float> hzb_atlas;
[[vk::push_constant]] ConstantBuffer<HzbPush> pc;

[shader("compute")]
[numthreads(8, 8, 1)]
void hzbBuildMip0CS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.dims.z || tid.y >= pc.dims.w) return;
    const uint src_w = pc.dims.x;
    const uint src_h = pc.dims.y;
    const uint dst_w = pc.dims.z;
    const uint dst_h = pc.dims.w;

    const uint sx0 = (tid.x * src_w) / dst_w;
    const uint sx1 = min(src_w, max(sx0 + 1u, ((tid.x + 1u) * src_w + dst_w - 1u) / dst_w));
    const uint sy0 = (tid.y * src_h) / dst_h;
    const uint sy1 = min(src_h, max(sy0 + 1u, ((tid.y + 1u) * src_h + dst_h - 1u) / dst_h));

    float d_max = 0.0;
    for (uint sy = sy0; sy < sy1; ++sy) {
        for (uint sx = sx0; sx < sx1; ++sx) {
            d_max = max(d_max, src_depth.Load(int3(int(sx), int(sy), 0)));
        }
    }
    hzb_atlas[uint2(pc.offsets.z + tid.x, pc.offsets.w + tid.y)] = d_max;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void hzbDownsampleCS(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pc.dims.z || tid.y >= pc.dims.w) return;
    const uint sx0 = pc.offsets.x + tid.x * 2u;
    const uint sy0 = pc.offsets.y + tid.y * 2u;
    const uint sx1 = pc.offsets.x + min(tid.x * 2u + 1u, pc.dims.x - 1u);
    const uint sy1 = pc.offsets.y + min(tid.y * 2u + 1u, pc.dims.y - 1u);

    const float d00 = hzb_atlas[uint2(sx0, sy0)];
    const float d10 = hzb_atlas[uint2(sx1, sy0)];
    const float d01 = hzb_atlas[uint2(sx0, sy1)];
    const float d11 = hzb_atlas[uint2(sx1, sy1)];
    hzb_atlas[uint2(pc.offsets.z + tid.x, pc.offsets.w + tid.y)] = max(max(d00, d10), max(d01, d11));
}
